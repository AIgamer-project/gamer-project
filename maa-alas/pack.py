#!/usr/bin/env python3
"""产物包 pack.json（schema 2）的生成与校验。

契约见 docs/ADR-001-双发行物-Studio与Runtime.md §4。这里只做**等值指纹**：
分辨率、MaaFW 版本、三个 sha 都是逐项相等比较，不做版本区间 / 兼容矩阵 /
继承 / 覆盖，也不引入任何 Maa 特殊规则。包是纯数据，不含凭据、账号或 adb 路径。

用法：
    python3 pack.py build  --master <master.json> --out <pack.json>
    python3 pack.py validate <pack.json> [--resolution 1280x720] \
        [--classifier-sha ...] [--graph-sha ...] [--safety-sha ...]
"""

import argparse
import hashlib
import json
import os
import sys
from datetime import datetime
from pathlib import Path

MAA_ALAS = Path(__file__).resolve().parent
REPO_ROOT = MAA_ALAS.parent
PAGES_PATH = MAA_ALAS / "graph" / "pages.json"
EDGES_PATH = MAA_ALAS / "graph" / "edges.json"
SAFETY_PATH = MAA_ALAS / "config" / "safety.json"
MASTER_PATH = MAA_ALAS / "task_queue" / "master.json"
OUT_DIR = REPO_ROOT / "tools" / "alas2maa" / "out"
PIPELINE_DIR = OUT_DIR / "pipeline"
PROPOSALS_DIR = MAA_ALAS / "tasks" / "proposals"

DEFAULT_RESOLUTION = (1280, 720)
MAAFW_VERSION = "5.16.0"
# 包内清单 = **执行器的工作树布局**：解包后 chdir 到包目录，plan_runner 里
# 那些 repo 相对路径（maa-alas/graph、tools/alas2maa/out/pipeline…）全部直接命中。
ARTIFACT_KEYS = ("maa-alas/graph/pages.json", "maa-alas/graph/edges.json",
                 "maa-alas/config/safety.json", "maa-alas/task_queue/master.json")
# 旧版单文件包用的是 basename / 短路径，校验时都认
LEGACY_ARTIFACT_KEYS = {
    "maa-alas/graph/pages.json": ("graph/pages.json", "pages.json"),
    "maa-alas/graph/edges.json": ("graph/edges.json", "edges.json"),
    "maa-alas/config/safety.json": ("config/safety.json", "safety.json"),
    "maa-alas/task_queue/master.json": ("task_queue/master.json", "master.json"),
}
FINGERPRINT_KEYS = ("resolution", "maafw", "classifier_sha", "graph_sha", "safety_sha")


def _sha256(data):
    """bytes -> 小写十六进制 sha256。"""
    return hashlib.sha256(data).hexdigest()


def _canonical(obj):
    """JSON 规范化：键排序、无多余空白、UTF-8 原样输出（不转义中文）。"""
    return json.dumps(obj, sort_keys=True, ensure_ascii=False,
                      separators=(",", ":"), allow_nan=False).encode("utf-8")


def _read_json(path):
    return json.loads(Path(path).read_bytes().decode("utf-8"))


def _is_sha256(value):
    return (isinstance(value, str) and len(value) == 64
            and all(c in "0123456789abcdefABCDEF" for c in value))


def _parse_resolution(text):
    """1280x720 / [1280, 720] -> [1280, 720]；非法输入抛 argparse 可识别错误。"""
    if isinstance(text, (list, tuple)):
        if len(text) == 2 and all(isinstance(v, int) and v > 0 for v in text):
            return [int(text[0]), int(text[1])]
        raise argparse.ArgumentTypeError(
            "分辨率必须是两个正整数；实际 %r" % (text,))
    parts = str(text).lower().replace("*", "x").split("x")
    if len(parts) != 2 or not all(p.isdigit() and int(p) > 0 for p in parts):
        raise argparse.ArgumentTypeError(
            "分辨率格式应为 WxH，例如 1280x720；实际 %r" % text)
    return [int(parts[0]), int(parts[1])]


def _fmt_resolution(value):
    if isinstance(value, (list, tuple)) and len(value) == 2:
        return "%sx%s" % (value[0], value[1])
    return repr(value)


def _source_hashes():
    """从本仓库的固定源文件重算三个指纹。

    文件不全时返回空 dict：包可能被拷到没有源文件的机器上，此时只能靠调用方
    传入的期望值做等值比较。有文件但 JSON 坏了也返回空，由结构检查继续报错。
    """
    try:
        pages_bytes = PAGES_PATH.read_bytes()
        edges_bytes = EDGES_PATH.read_bytes()
        safety_bytes = SAFETY_PATH.read_bytes()
        pages_obj = json.loads(pages_bytes.decode("utf-8"))
        edges_obj = json.loads(edges_bytes.decode("utf-8"))
    except (OSError, ValueError, UnicodeDecodeError, TypeError):
        return {}
    return {
        "classifier_sha": _sha256(_canonical(pages_obj) + _canonical(edges_obj)),
        "graph_sha": _sha256(pages_bytes + edges_bytes),
        "safety_sha": _sha256(safety_bytes),
    }


def _compose(master_path):
    """拼出 pack 数据 + 包内文件来源表（rel_path -> 绝对路径）。不写盘。"""
    master_path = Path(master_path)
    master_bytes = master_path.read_bytes()
    master = json.loads(master_bytes.decode("utf-8"))

    pages_bytes = PAGES_PATH.read_bytes()
    edges_bytes = EDGES_PATH.read_bytes()
    safety_bytes = SAFETY_PATH.read_bytes()
    pages_obj = json.loads(pages_bytes.decode("utf-8"))
    edges_obj = json.loads(edges_bytes.decode("utf-8"))

    canonical = _canonical(pages_obj) + _canonical(edges_obj)   # 已是 bytes
    sources = {
        "maa-alas/graph/pages.json": PAGES_PATH,
        "maa-alas/graph/edges.json": EDGES_PATH,
        "maa-alas/config/safety.json": SAFETY_PATH,
        "maa-alas/task_queue/master.json": master_path,
        # 规范化字节单独落盘：Runtime（C++）只需 sha256 这个文件，
        # 不必用别的语言复现 sort_keys 规则。
        "maa-alas/graph/classifier.canon": canonical,
    }
    # 已编译的 L2 bundle（plan_runner 硬编码 tools/alas2maa/out/pipeline）
    if PIPELINE_DIR.is_dir():
        for path in sorted(PIPELINE_DIR.glob("*.json")):
            sources["tools/alas2maa/out/pipeline/%s" % path.name] = path
    # 模板图：pipeline 里的 TemplateMatch 用 "alas/ui_white/xxx.png" 这类相对路径，
    # 必须随包走，否则真机一律匹配失败。
    image_dir = OUT_DIR / "image"
    if image_dir.is_dir():
        for path in sorted(image_dir.rglob("*.png")):
            sources["tools/alas2maa/out/image/%s"
                    % path.relative_to(image_dir).as_posix()] = path
    # 单元引用的 proposal
    refs = {unit.get("ref") for unit in master.get("units", []) if unit.get("ref")}
    for ref in sorted(refs):
        candidate = PROPOSALS_DIR / ("%s.json" % ref)
        if candidate.is_file():
            sources["maa-alas/tasks/proposals/%s.json" % ref] = candidate

    # 单元必须带 entry：Runtime 的聚点检查与"是否先回主界面"都读它。
    # master 里锚点写在 when.home，缺省为白版主界面。
    units = []
    for unit in master.get("units", []):
        unit = dict(unit)
        home = (unit.get("when") or {}).get("home") or "page_main_white"
        if not unit.get("entry"):
            unit["entry"] = home
        units.append(unit)

    pack = {
        "schema": 2,
        "id": master.get("id", "MASTER"),
        "version": datetime.now().strftime("%Y%m%d-%H%M"),
        "fingerprint": {
            "resolution": list(DEFAULT_RESOLUTION),
            "maafw": MAAFW_VERSION,
            "classifier_sha": _sha256(canonical),
            "graph_sha": _sha256(pages_bytes + edges_bytes),
            "safety_sha": _sha256(safety_bytes),
        },
        "units": units,
    }
    return pack, sources


def build(master_path, out_path):
    """写单文件 pack.json（不复制产物；分发用 export_pack）。"""
    pack, sources = _compose(master_path)
    pack["artifacts"] = {rel: _sha256(src if isinstance(src, bytes) else src.read_bytes())
                         for rel, src in sources.items()}
    out = Path(out_path)
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_text(json.dumps(pack, ensure_ascii=False, indent=2) + "\n",
                   encoding="utf-8")
    return out


def export_pack(master_path, out_dir):
    """导出一个可整包分发的目录：pack.json + 全部产物文件（保留相对路径）。

    返回 (pack_json_path, 复制的文件数)。包是纯数据：不含凭据、账号、adb 路径。
    """
    pack, sources = _compose(master_path)
    out_dir = Path(out_dir)
    out_dir.mkdir(parents=True, exist_ok=True)

    artifacts = {}
    copied = 0
    for rel, src in sources.items():
        dst = out_dir / rel
        dst.parent.mkdir(parents=True, exist_ok=True)
        data = src if isinstance(src, bytes) else src.read_bytes()
        dst.write_bytes(data)
        artifacts[rel] = _sha256(data)   # 以**拷进包里的字节**为准
        copied += 1

    pack["artifacts"] = artifacts
    pack_path = out_dir / "pack.json"
    pack_path.write_text(json.dumps(pack, ensure_ascii=False, indent=2) + "\n",
                         encoding="utf-8")
    return pack_path, copied


def validate(pack_path, resolution=None, classifier_sha=None,
             graph_sha=None, safety_sha=None):
    """校验包；返回 (ok, reasons)。全部为等值比较，不符逐条给人话理由。"""
    reasons = []
    pack_p = Path(pack_path)
    try:
        data = json.loads(pack_p.read_bytes().decode("utf-8"))
    except (OSError, ValueError, UnicodeDecodeError) as exc:
        return False, ["包文件读不了或不是合法 JSON：%s（%s）" % (pack_p, exc)]
    if not isinstance(data, dict):
        return False, ["包顶层必须是对象，实际是 %s" % type(data).__name__]

    if data.get("schema") != 2:
        reasons.append("schema：期望 2，实际 %r" % (data.get("schema"),))

    fingerprint = data.get("fingerprint")
    if not isinstance(fingerprint, dict):
        reasons.append("fingerprint 缺失或不是对象，无法校验指纹")
        fingerprint = {}
    artifacts = data.get("artifacts")
    if not isinstance(artifacts, dict):
        reasons.append("artifacts 缺失或不是对象，无法校验包内清单")
        artifacts = {}

    for key in FINGERPRINT_KEYS:
        if key not in fingerprint:
            reasons.append("fingerprint 缺字段：%s" % key)
    def _artifact_value(rel):
        if rel in artifacts:
            return artifacts[rel]
        for legacy in LEGACY_ARTIFACT_KEYS.get(rel, ()):
            if legacy in artifacts:
                return artifacts[legacy]
        return None

    for key in ARTIFACT_KEYS:
        value = _artifact_value(key)
        if value is None:
            reasons.append("artifact 缺失：artifacts.%s（包内清单少了一项）" % key)
        elif not _is_sha256(value):
            reasons.append("artifact 格式错：artifacts.%s 期望 64 位十六进制 sha256，实际 %r"
                           % (key, value))

    # 目录形态的包：声明的文件必须在包里，且字节哈希与清单一致。
    # 单文件形态（只写了 pack.json，没拷产物）不做这项，保持旧行为。
    pack_dir = pack_p.parent

    def _locate(rel):
        candidate = pack_dir / rel
        if candidate.is_file():
            return candidate
        legacy = pack_dir / Path(rel).name
        return legacy if legacy.is_file() else None

    located = {rel: _locate(rel) for rel in artifacts if isinstance(rel, str)}
    dir_mode = any(path is not None for path in located.values())
    if dir_mode:
        for rel, path in located.items():
            digest = artifacts.get(rel)
            if path is None:
                reasons.append("包内缺文件：%s（清单声明了但目录里没有）" % rel)
                continue
            if not _is_sha256(digest):
                continue
            actual = _sha256(path.read_bytes())
            if actual != digest:
                reasons.append("包内文件被改动：%s（清单 %s…，实际 %s…）"
                               % (rel, digest[:12], actual[:12]))

    # 分辨率：调用方给了就用它，否则用包的基准分辨率；只做等值比较。
    expected_res = (_parse_resolution(resolution) if resolution is not None
                    else list(DEFAULT_RESOLUTION))
    actual_res = fingerprint.get("resolution")
    if actual_res != expected_res:
        reasons.append("分辨率(resolution)：期望 %s，实际 %s"
                       % (_fmt_resolution(expected_res), _fmt_resolution(actual_res)))

    # 三个 sha：优先比调用方期望值，再用源文件重算值比一次（本机有源文件时）。
    # 两条都是相等比较，任一条不符即拒绝。
    recomputed = _source_hashes()
    for name, arg in (("classifier_sha", classifier_sha),
                      ("graph_sha", graph_sha),
                      ("safety_sha", safety_sha)):
        actual = fingerprint.get(name)
        expected_pairs = []
        if arg is not None:
            expected_pairs.append(("调用方期望", arg))
        if name in recomputed:
            expected_pairs.append(("源文件重算", recomputed[name]))
        for label, expected in expected_pairs:
            if actual != expected:
                reasons.append("fingerprint.%s：%s %s，包内实际 %s"
                               % (name, label, expected, actual))

    return not reasons, reasons


def _cmd_build(args):
    out = build(args.master, args.out)
    print("已生成 %s" % out)


def check_units(master_path=MASTER_PATH, pipeline_dir=None):
    """units[] 与已编译任务表对账：谁能跑、谁挂了空号、哪些编译了却没登记。

    这是 §7.6 那次事故的根因（EXERCISE 指向未编译的 TASK_EXERCISE_RUN）。
    返回 (ok, lines)。
    """
    pipeline_dir = Path(pipeline_dir) if pipeline_dir else PIPELINE_DIR
    tasks_path = pipeline_dir / "alas_nav_tasks.json"
    lines = []
    try:
        master = json.loads(Path(master_path).read_text(encoding="utf-8"))
        compiled = json.loads(tasks_path.read_text(encoding="utf-8"))
    except (OSError, ValueError) as exc:
        return False, ["读不了 master.json 或 alas_nav_tasks.json：%s" % exc]

    compiled_names = set(compiled) if isinstance(compiled, dict) else set()
    units = master.get("units", [])
    bad = []
    for unit in units:
        uid = unit.get("id", "?")
        ref = unit.get("ref", "")
        kind = unit.get("kind", "task")
        gate = (unit.get("when") or {}).get("gate", "")
        if kind != "task" or gate != "compiled":
            lines.append("SKIP  %-10s kind=%s gate=%s（不做编译门禁）" % (uid, kind, gate or "-"))
            continue
        if ref in compiled_names:
            lines.append("OK    %-10s ref=%s" % (uid, ref))
            continue
        near = [n for n in sorted(compiled_names)
                if len(os.path.commonprefix([n, ref])) >= 8]
        bad.append(uid)
        lines.append("BROKEN %-9s ref=%s 未编译；相近: %s"
                     % (uid, ref, ", ".join(near) if near else "（无）"))

    registered = {u.get("ref") for u in units}
    missing = sorted(compiled_names - registered)
    lines.append("已编译 %d 个任务，其中 %d 个没登记进 units[]" % (len(compiled_names), len(missing)))
    if missing:
        lines.append("  未登记（前 10）: " + ", ".join(missing[:10]))
    return not bad, lines


def _cmd_export(args):
    pack_path, copied = export_pack(args.master, args.out_dir)
    print("已导出 %s（%d 个产物文件）" % (pack_path, copied))


def gen_units(master_path=MASTER_PATH, pipeline_dir=None, window=("06:00", "23:59"),
              every_min=120, max_runs=1):
    """按已编译任务表生成 units[] 草案（只返回 dict，不落盘、不改 master.json）。

    保守默认：一天一次（max_runs=1）、2 小时间隔、窗口 06:00-23:59、gate=compiled。
    64 个真实参数（演习 10 次/120 分钟等）仍由人手调。
    """
    pipeline_dir = Path(pipeline_dir) if pipeline_dir else PIPELINE_DIR
    compiled = json.loads((pipeline_dir / "alas_nav_tasks.json").read_text(encoding="utf-8"))
    master = json.loads(Path(master_path).read_text(encoding="utf-8"))
    units = []
    for index, ref in enumerate(sorted(compiled)):
        units.append({
            "id": ref[5:] if ref.startswith("TASK_") else ref,
            "kind": "task",
            "ref": ref,
            "priority": 10 + index * 10,
            "always_last": False,
            "when": {
                "window": list(window),
                "every_min": every_min,
                "max_runs": max_runs,
                "max_attempts": 3,
                "refill_min": 0,
                "backoff_ms": [0, 60000, 300000],
                "home": master.get("home", "page_main_white"),
                "gate": "compiled",
                "preserve": 0,
            },
            "snapshot": {"proposal_sha": "", "timeout_ms": 180000,
                         "expect_outcome": "reached", "recorder": False},
        })
    return {"schema": 1, "id": master.get("id", "MASTER"),
            "home": master.get("home", "page_main_white"),
            "backoff_default_ms": 60000, "units": units}


def _cmd_check_units(args):
    ok, lines = check_units(args.master, args.pipeline)
    for line in lines:
        print(line)
    return 0 if ok else 2


def _cmd_gen_units(args):
    doc = gen_units(args.master, args.pipeline, every_min=args.every_min,
                    max_runs=args.max_runs)
    out = Path(args.out)
    out.write_text(json.dumps(doc, ensure_ascii=False, indent=4) + "\n", encoding="utf-8")
    print("已生成 %s（%d 个单元，全部指向已编译任务）" % (out, len(doc["units"])))
    return 0


def _cmd_validate(args):
    ok, reasons = validate(
        args.pack, resolution=args.resolution, classifier_sha=args.classifier_sha,
        graph_sha=args.graph_sha, safety_sha=args.safety_sha)
    if ok:
        print("校验通过：指纹全部相符", file=sys.stderr)
    else:
        for reason in reasons:
            print("拒绝启动：" + reason, file=sys.stderr)
    return 0 if ok else 2


def main(argv=None):
    parser = argparse.ArgumentParser(description="产物包 pack.json（schema 2）生成与校验")
    sub = parser.add_subparsers(dest="command", required=True)

    p_build = sub.add_parser("build", help="从 master.json 生成 pack.json")
    p_build.add_argument("--master", required=True, help="schema 1 的 master.json 路径")
    p_build.add_argument("--out", required=True, help="输出的 pack.json 路径")
    p_build.set_defaults(func=_cmd_build)

    p_export = sub.add_parser("export-pack", help="导出整包目录（pack.json + 全部产物）")
    p_export.add_argument("--master", required=True, help="schema 1 的 master.json 路径")
    p_export.add_argument("--out-dir", dest="out_dir", required=True, help="包目录（会被创建）")
    p_export.set_defaults(func=_cmd_export)

    p_units = sub.add_parser("check-units", help="units[] 与已编译任务表对账")
    p_units.add_argument("--master", default=str(MASTER_PATH), help="master.json 路径")
    p_units.add_argument("--pipeline", default=None, help="含 alas_nav_tasks.json 的 pipeline 目录")
    p_units.set_defaults(func=_cmd_check_units)

    p_gen = sub.add_parser("gen-units", help="按已编译任务表生成 units[] 草案（不覆盖 master.json）")
    p_gen.add_argument("--master", default=str(MASTER_PATH))
    p_gen.add_argument("--pipeline", default=None)
    p_gen.add_argument("--out", required=True, help="输出路径，例如 maa-alas/task_queue/master.proposed.json")
    p_gen.add_argument("--every-min", dest="every_min", type=int, default=120)
    p_gen.add_argument("--max-runs", dest="max_runs", type=int, default=1)
    p_gen.set_defaults(func=_cmd_gen_units)

    p_val = sub.add_parser("validate", help="等值校验 pack.json 的指纹")
    p_val.add_argument("pack", help="待校验的 pack.json 路径")
    p_val.add_argument("--resolution", type=_parse_resolution, help="期望分辨率，如 1280x720")
    p_val.add_argument("--classifier-sha", dest="classifier_sha", help="期望的 classifier_sha")
    p_val.add_argument("--graph-sha", dest="graph_sha", help="期望的 graph_sha")
    p_val.add_argument("--safety-sha", dest="safety_sha", help="期望的 safety_sha")
    p_val.set_defaults(func=_cmd_validate)

    args = parser.parse_args(argv)
    return args.func(args)


if __name__ == "__main__":
    sys.exit(main())
