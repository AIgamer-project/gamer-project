#!/usr/bin/env python3
"""maa_runner 的 device-free 验收：包校验 / 单元解析 / 台账跳过 / 拒绝路径。

不连设备、不开 MuMu。真跑（Session::connect）不在此覆盖——那条必须真机验。
纯 stdlib，直接 `python3 maa-mcp/tests/runner_pack_test.py`。
"""

import json
import os
import shutil
import subprocess
import sys
import tempfile
from datetime import date
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]          # 仓库根
MAA_MCP = ROOT / "maa-mcp"
RUNNER = MAA_MCP / "build" / "maa_runner.exe"
PACK_PY = ROOT / "maa-alas" / "pack.py"
MASTER = ROOT / "maa-alas" / "task_queue" / "master.json"


def run(args, **kw):
    env = dict(os.environ, PYTHONIOENCODING="utf-8")
    return subprocess.run([str(a) for a in args], capture_output=True, text=True,
                          encoding="utf-8", errors="replace", env=env, **kw)


def export_pack(dst):
    proc = run([sys.executable, PACK_PY, "export-pack", "--master", MASTER, "--out-dir", dst])
    assert proc.returncode == 0, proc.stdout + proc.stderr
    return Path(dst) / "pack.json"


def case_list(pack_dir):
    proc = run([RUNNER, "--pack", pack_dir, "--list"])
    rows = [l for l in proc.stdout.splitlines() if l.strip()]
    return proc.returncode == 0 and len(rows) == 3 and rows[0].startswith("EXERCISE"), proc


def case_dry_run(pack_dir):
    proc = run([RUNNER, "--pack", pack_dir, "--unit", "EXERCISE", "--dry-run"])
    if proc.returncode != 0:
        return False, proc
    data = json.loads(proc.stdout.strip().splitlines()[-1])
    ok = (data.get("files_verified", 0) >= 50
          and data.get("action") == "dry-run"
          and data.get("would_run", {}).get("steps", [{}])[0].get("ref") == "TASK_EXERCISE_RUN"
          and data.get("done_today") is False)
    return ok, proc


def case_tamper_rejected(pack_dir):
    target = Path(pack_dir) / "maa-alas" / "graph" / "edges.json"
    original = target.read_bytes()
    target.write_bytes(original + b" ")
    try:
        proc = run([RUNNER, "--pack", pack_dir, "--dry-run"])
        ok = proc.returncode == 2 and "拒绝启动" in proc.stderr and "被改动" in proc.stderr
        return ok, proc
    finally:
        target.write_bytes(original)


def case_skip_when_done(pack_dir):
    ledger = Path(pack_dir) / ".state" / "plans" / "ledger" / ".plan-ledger.json"
    ledger.parent.mkdir(parents=True, exist_ok=True)
    key = "%s|UNIT_EXERCISE|0|TASK_EXERCISE_RUN" % date.today().isoformat()
    ledger.write_text(json.dumps({"schema": 2, "entries": {
        key: {"outcome": "reached", "ts": 1_700_000_000_000}}}), encoding="utf-8")
    proc = run([RUNNER, "--pack", pack_dir, "--unit", "EXERCISE"])
    data = {}
    if proc.stdout.strip():
        data = json.loads(proc.stdout.strip().splitlines()[-1])
    ok = proc.returncode == 3 and data.get("reason") == "done_today"
    return ok, proc


def case_no_framework_rejected(pack_dir):
    proc = run([RUNNER, "--pack", pack_dir, "--unit", "MISSION"])
    ok = proc.returncode == 2 and "--framework-dir" in proc.stderr
    return ok, proc


def main():
    if not RUNNER.exists():
        print("FAIL: 找不到 %s，先编译 maa_runner" % RUNNER)
        return 1
    tmp = tempfile.mkdtemp(prefix="maa_runner_test_")
    passed = 0
    total = 0
    try:
        pack = export_pack(tmp)
        pack_dir = pack.parent
        for name, fn in [("list", case_list), ("dry-run", case_dry_run),
                         ("tamper-rejected", case_tamper_rejected),
                         ("skip-done-today", case_skip_when_done),
                         ("no-framework-rejected", case_no_framework_rejected)]:
            total += 1
            ok, proc = fn(pack_dir)
            if ok:
                passed += 1
            else:
                print("FAIL %s: rc=%s\n  stdout=%s\n  stderr=%s"
                      % (name, proc.returncode, proc.stdout.strip()[:400],
                         proc.stderr.strip()[:400]))
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
    if passed != total:
        print("FAILED %d/%d" % (total - passed, total))
        return 1
    print("PASSED %d" % passed)
    return 0


if __name__ == "__main__":
    sys.exit(main())
