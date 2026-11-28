#!/usr/bin/env python3
"""打演习：一条命令，真正出击 N 局（每局消耗 1 次演习次数）。

    python3 tools/shoot_exercise.py            # 默认 10 局（把次数打光）
    python3 tools/shoot_exercise.py --n 3      # 只打 3 局
    python3 tools/shoot_exercise.py --dry      # 只部署+干跑，不出击

做的事：
  1. 用 maa-alas/pack.py 导出产物包（含 36 个已编译任务、模板图、返回边）
  2. zip → scp 到远端 → 远端解包
  3. 远端逐局执行 maa_runner --unit EXERCISE_RUN（每局独立 state，避免 once_per_day 跳过）
  4. 拉回每局日志，本地解析成表格：exit / 用时 / outcome / 落点 / 错误

远端前置：SSH fs@192.168.1.5（见 docs/ADR-001 §7.5），MuMu adbd 127.0.0.1:16384。
"""

import argparse
import json
import pathlib
import re
import shutil
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
PACK_LOCAL = pathlib.Path("F:/_xfer/pack_run")
ZIP_LOCAL = pathlib.Path("F:/_xfer/pack_run.zip")
RUNNER = ROOT / "maa-mcp" / "build" / "maa_runner.exe"
REMOTE_PS1 = pathlib.Path("F:/_xfer/remote_shoot.ps1")
HOST = "fs@192.168.1.5"
REMOTE_XFER = "D:/project/_xfer"
REMOTE_EXE = "D:/project/maaproject/maa-mcp/build/maa_runner.exe"


def sh(cmd, timeout=900, check=True):
    proc = subprocess.run(cmd, capture_output=True, text=True, encoding="utf-8",
                          errors="replace", timeout=timeout)
    noise = re.compile(r"post-quantum|store now|openssh.com|may need to be upgraded")
    out = "\n".join(l for l in (proc.stdout or "").splitlines() if not noise.search(l))
    if check and proc.returncode != 0:
        print(out)
        print(proc.stderr[-800:], file=sys.stderr)
        raise SystemExit("命令失败: %s" % " ".join(map(str, cmd)))
    return out


def scp(local, remote):
    sh(["scp", "-o", "BatchMode=yes", str(local), "fs@192.168.1.5:" + remote], timeout=600)


def export_pack():
    shutil.rmtree(PACK_LOCAL, ignore_errors=True)
    out = sh([sys.executable, str(ROOT / "maa-alas" / "pack.py"), "export-pack",
              "--master", str(ROOT / "maa-alas" / "task_queue" / "master.proposed.json"),
              "--out-dir", str(PACK_LOCAL)])
    print(out.strip().splitlines()[-1])
    shutil.make_archive(str(ZIP_LOCAL.with_suffix("")), "zip", str(PACK_LOCAL))


def deploy():
    if not RUNNER.exists():
        raise SystemExit("找不到 %s，先跑 scripts/build.ps1" % RUNNER)
    scp(RUNNER, REMOTE_EXE)
    scp(ZIP_LOCAL, REMOTE_XFER + "/pack_run.zip")
    scp(REMOTE_PS1, REMOTE_XFER + "/remote_shoot.ps1")


def shoot(n):
    out = sh(["ssh", "-o", "BatchMode=yes", HOST,
              'powershell -NoProfile -ExecutionPolicy Bypass -File '
              'D:\\project\\_xfer\\remote_shoot.ps1 -N %d' % n], timeout=3600)
    print(out.strip())


def fetch_and_report(n):
    lines = []
    for i in range(1, n + 1):
        local = pathlib.Path("F:/_xfer/battle_%d.log" % i)
        try:
            sh(["scp", "-o", "BatchMode=yes", "%s:D:/project/_xfer/battle_%d.log" % (HOST, i), str(local)],
               timeout=120, check=False)
        except subprocess.TimeoutExpired:
            continue
        if not local.exists():
            continue
        raw = local.read_bytes()
        text = None
        for enc in ("utf-8-sig", "utf-16", "utf-16-le"):
            try:
                text = raw.decode(enc).strip().lstrip("\ufeff")
                break
            except Exception:
                continue
        if not text:
            continue
        try:
            data = json.loads(text)
        except Exception:
            lines.append((i, "?", "?", "解析失败", "", ""))
            continue
        res = data.get("result", {})
        steps = res.get("steps", [])
        outcome = ",".join(s.get("outcome", "?") for s in steps)
        page = ",".join(s.get("page", "") or "-" for s in steps)
        reason = ",".join(s.get("reason", "") or "-" for s in steps)
        lines.append((i, data.get("ok"), res.get("ok"), outcome, page, reason))

    print("\n%-4s %-6s %-6s %-10s %-24s %s" % ("局", "runner", "业务", "outcome", "落点", "原因"))
    ok = 0
    for i, r_ok, biz, outcome, page, reason in lines:
        if biz is True:
            ok += 1
        print("%-4s %-6s %-6s %-10s %-24s %s" % (i, r_ok, biz, outcome, page, reason[:40]))
    print("\n成功 %d/%d" % (ok, len(lines)))
    return lines


def main():
    ap = argparse.ArgumentParser(description="打演习（真出击）")
    ap.add_argument("--n", type=int, default=10, help="打几局，默认 10")
    ap.add_argument("--dry", action="store_true", help="只部署 + 干跑，不出击")
    ap.add_argument("--skip-export", action="store_true", help="复用已导出的包")
    args = ap.parse_args()

    if not args.skip_export:
        print("[1/4] 导出产物包")
        export_pack()
    print("[2/4] 部署到远端")
    deploy()
    if args.dry:
        shoot(0)
        print("干跑完成（未出击）")
        return 0
    print("[3/4] 出击 %d 局" % args.n)
    shoot(args.n)
    print("[4/4] 汇总")
    fetch_and_report(args.n)
    return 0


if __name__ == "__main__":
    sys.exit(main())
