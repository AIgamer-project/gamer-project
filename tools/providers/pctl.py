# -*- coding: utf-8 -*-
"""模块注册表：把核心/模块/UI/agent 都当成"可拆装的提供者"。

设计要点（对应 docs/module-boundary.md）：
  - agent 不链接 C++，只通过 MCP 说话；核心不在线就降级到别的 provider；
  - provider 声明 capabilities，agent 按能力挑执行器，而不是按硬编码名字；
  - 每个 provider 独立进程、独立生命周期，可单独启停/替换。

用法：
  python tools/providers/pctl.py list
  python tools/providers/pctl.py describe maa-core
  python tools/providers/pctl.py health            # 全部
  python tools/providers/pctl.py start maa-core --dry
"""
import argparse
import json
import os
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
REGISTRY = ROOT / "tools" / "providers" / "providers.json"
KINDS = ("mcp-stdio", "module", "web", "python-agent")


def load(path=None):
    with open(path or REGISTRY, encoding="utf-8") as fp:
        return json.load(fp)


def resolve(provider):
    """把 provider 的相对路径解析成绝对路径；返回缺失项列表。"""
    missing = []
    if "exec" in provider:
        exe = provider["exec"][0]
        if os.path.isabs(exe) or "/" in exe or "\\" in exe:
            p = ROOT / exe if not os.path.isabs(exe) else Path(exe)
            if not p.exists():
                missing.append("exec 缺失：%s" % p)
        else:                                  # 纯命令名（python / node …）
            import shutil
            if not shutil.which(exe):
                missing.append("命令不在 PATH：%s" % exe)
    if "manifest" in provider:
        m = ROOT / provider["manifest"]
        if not m.is_file():
            missing.append("manifest 缺失：%s" % m)
    if "path" in provider:
        d = ROOT / provider["path"]
        if not d.exists():
            missing.append("path 缺失：%s" % d)
    return missing


def health(provider):
    """返回 (ok, reasons)。不启动任何进程，只做静态与轻量探测。"""
    reasons = resolve(provider)
    kind = provider.get("kind")
    if kind not in KINDS:
        reasons.append("未知 kind %r（可用：%s）" % (kind, ", ".join(KINDS)))

    if kind == "mcp-stdio" and not reasons:
        probe = (provider.get("health") or {}).get("probe")
        raw = provider["exec"][0]
        if os.path.isabs(raw) or "/" in raw or "\\" in raw:
            exe = ROOT / raw
        else:
            import shutil
            exe = Path(shutil.which(raw) or raw)
        if probe:
            try:
                proc = subprocess.run([str(exe), probe], capture_output=True, timeout=20)
                if proc.returncode != 0:
                    reasons.append("probe %s 退出码 %s" % (probe, proc.returncode))
            except Exception as exc:
                reasons.append("probe 失败：%s" % exc)
        else:
            # 没有 probe：只核对脚本参数（如 tools/agent/core_hub.py）存在，不空跑解释器
            for arg in provider["exec"][1:]:
                if arg.endswith(".py"):
                    if not (ROOT / arg).is_file():
                        reasons.append("脚本缺失：%s" % arg)

    if kind == "module" and not reasons:
        sys.path.insert(0, str(ROOT / "tools" / "modules"))
        import manifest_schema
        try:
            manifest = manifest_schema.load(str(ROOT / provider["manifest"]))
            ok, errs = manifest_schema.validate(manifest)
            if not ok:
                reasons.extend(errs)
        except Exception as exc:
            reasons.append("清单读不了：%s" % exc)
    return (not reasons), reasons


def cmd_list(ns):
    reg = load(ns.registry)
    print("%-14s %-12s %-8s %s" % ("id", "kind", "optional", "desc"))
    for p in reg["providers"]:
        print("%-14s %-12s %-8s %s" % (p["id"], p.get("kind"), p.get("optional"), p.get("desc")))


def cmd_describe(ns):
    reg = load(ns.registry)
    p = next((x for x in reg["providers"] if x["id"] == ns.id), None)
    if p is None:
        print("unknown provider %r" % ns.id, file=sys.stderr)
        return 2
    ok, reasons = health(p)
    print(json.dumps({"provider": p, "healthy": ok, "reasons": reasons},
                     ensure_ascii=False, indent=2))
    return 0 if ok else 1


def cmd_health(ns):
    reg = load(ns.registry)
    bad = 0
    required_bad = 0
    for p in reg["providers"]:
        ok, reasons = health(p)
        tag = "OK  " if ok else "MISS"
        print("%s %-14s %s" % (tag, p["id"], "；".join(reasons[:2])))

        if not ok:
            bad += 1
            if not p.get("optional"):
                required_bad += 1
    print("health: %d/%d 可用，%d 缺失（其中必需 %d）"
          % (len(reg["providers"]) - bad, len(reg["providers"]), bad, required_bad))
    return 1 if required_bad else 0


def cmd_start(ns):
    reg = load(ns.registry)
    p = next((x for x in reg["providers"] if x["id"] == ns.id), None)
    if p is None:
        print("unknown provider %r" % ns.id, file=sys.stderr)
        return 2
    ok, reasons = health(p)
    if not ok:
        print("provider 不可用：%s" % "；".join(reasons), file=sys.stderr)
        return 1
    if p["kind"] == "module":
        argv = [sys.executable, str(ROOT / "tools" / "module" / "host.py"),
                "--manifest", str(ROOT / p["manifest"]), "--task", ns.task,
                "--max-seconds", str(ns.max_seconds)]
    elif p["kind"] in ("mcp-stdio", "web"):
        argv = [str(ROOT / p["exec"][0])] + list(p["exec"][1:])
    else:
        print("kind %s 不需要由 pctl 启动（由宿主/调度器负责）" % p["kind"])
        return 0
    print("start: %s" % " ".join(argv))
    if ns.dry:
        return 0
    return subprocess.call(argv)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--registry", default=None)
    sub = ap.add_subparsers(dest="cmd", required=True)
    sub.add_parser("list")
    d = sub.add_parser("describe"); d.add_argument("id")
    sub.add_parser("health")
    s = sub.add_parser("start"); s.add_argument("id")
    s.add_argument("--task", default="demo")
    s.add_argument("--max-seconds", type=int, default=120)
    s.add_argument("--dry", action="store_true")
    ns = ap.parse_args()
    return {"list": cmd_list, "describe": cmd_describe,
            "health": cmd_health, "start": cmd_start}[ns.cmd](ns)


if __name__ == "__main__":
    sys.exit(main())
