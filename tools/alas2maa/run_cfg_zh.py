# -*- coding: utf-8 -*-
"""并行派免费模型翻译节点图（每片一个独立对话，互不共享上下文）。

用法：
  python tools/alas2maa/run_cfg_zh.py --only 0          # 先跑一片做样本
  python tools/alas2maa/run_cfg_zh.py                   # 跑全部分片
  python tools/alas2maa/run_cfg_zh.py --check           # 只验收
"""
import argparse
import json
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PROMPTS = ROOT / "tools" / "alas2maa" / "prompts" / "cfg_zh"
LOGS = ROOT / "tools" / "alas2maa" / "out" / "cfg_zh" / "logs"
SHARDS = ROOT / "tools" / "alas2maa" / "out" / "cfg_zh_shards.json"
DISPATCH = ROOT / "tools" / "dispatch_agent.py"
MODEL = "hy4flash-free"


def run_check():
    proc = subprocess.run([sys.executable, str(ROOT / "tools" / "alas2maa" / "check_cfg_zh.py"),
                           "--all"], cwd=str(ROOT))
    return proc.returncode


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--only", type=int, default=None, help="只跑某一片（样本先行）")
    ap.add_argument("--parallel", type=int, default=8)
    ap.add_argument("--check", action="store_true")
    ap.add_argument("--force", action="store_true", help="已完成的分片也重跑")
    ap.add_argument("--timeout", type=int, default=1800)
    ns = ap.parse_args()

    if ns.check:
        return run_check()

    shards = json.loads(SHARDS.read_text(encoding="utf-8"))["shards"]

    def shard_ok(s):
        sys.path.insert(0, str(ROOT / "tools" / "alas2maa"))
        import check_cfg_zh
        for t in s["tasks"]:
            zh = ROOT / "tools" / "alas2maa" / "out" / "cfg_zh" / ("%s.json" % t)
            if not zh.is_file():
                return False
            _, problems = check_cfg_zh.check_one(zh)
            if problems:
                return False
        return True

    todo = [s for s in shards if ns.only is None or s["idx"] == ns.only]
    if not ns.force:
        done = [s["idx"] for s in todo if shard_ok(s)]
        todo = [s for s in todo if s["idx"] not in done]
        if done:
            print("跳过已完成的分片：%s" % done)
    LOGS.mkdir(parents=True, exist_ok=True)

    procs = []
    for s in todo:
        prompt = PROMPTS / ("shard_%d.md" % s["idx"])
        if not prompt.is_file():
            print("缺任务书：%s（先跑 prepare_cfg_zh.py）" % prompt, file=sys.stderr)
            return 2
        log = LOGS / ("shard_%d.log" % s["idx"])
        argv = [sys.executable, str(DISPATCH), "--prompt", str(prompt),
                "--model", MODEL, "--log", str(log)]
        print("dispatch shard %d: %d tasks -> %s" % (s["idx"], len(s["tasks"]), log.name))
        procs.append((s, subprocess.Popen(argv, cwd=str(ROOT))))

    started = time.time()
    results = []
    for s, p in procs:
        try:
            rc = p.wait(timeout=max(60, ns.timeout - int(time.time() - started)))
        except subprocess.TimeoutExpired:
            p.kill()
            rc = -9
        results.append((s["idx"], rc, round(time.time() - started, 1)))
        print("shard %d finished rc=%s at %ss" % (s["idx"], rc, results[-1][2]))

    print("--- 验收 ---")
    rc_check = run_check()
    print("--- 分片退出码 ---")
    for idx, rc, el in results:
        print("shard %d rc=%s %.1fs" % (idx, rc, el))
    return rc_check


if __name__ == "__main__":
    sys.exit(main())
