"""量 演习（TASK_EXERCISE_PREPARE）的耗时：回家、任务、逐步成本。"""

import glob
import json
import os
import statistics
import sys
import time

sys.path.insert(0, r"F:\Project\maaproject\maa-mcp\tests")
import goto_check as g  # noqa: E402

ROUNDS = int(sys.argv[1]) if len(sys.argv) > 1 else 3


def episode_steps():
    eps = sorted(glob.glob(r"F:\Project\maaproject\episodes\ep_*"), key=os.path.getmtime)[-1]
    rows = []
    for line in open(os.path.join(eps, "trace.jsonl"), encoding="utf-8", errors="replace"):
        try:
            d = json.loads(line)
        except Exception:
            continue
        a = d.get("action") or {}
        if a.get("op") == "task" and not a.get("summary"):
            rows.append((a.get("node"), int(d.get("cost_ms") or 0),
                         int(d.get("capture_ms") or 0), int(d.get("classify_ms") or 0),
                         int(d.get("probe_ms") or 0), int(d.get("click_ms") or 0)))
    return os.path.basename(eps), rows


def main():
    server = g.Server()
    home_t, task_t = [], []
    try:
        if g.page(server).get("page") != g.HOME_PAGE:
            g.go_home(server)
        for i in range(ROUNDS):
            t0 = time.time()
            g.go_home(server)
            home_t.append(time.time() - t0)

            t0 = time.time()
            r = server.tool("maa_task", {"id": "TASK_EXERCISE_PREPARE", "intent": "计时"})
            task_t.append(time.time() - t0)

            ep, rows = episode_steps()
            print("r%d go_home=%.2fs task=%.2fs ok=%s page=%s steps=%s ep=%s"
                  % (i, home_t[-1], task_t[-1], r.get("ok"), r.get("page"), r.get("steps"), ep))
            for node, cost, cap, cls, probe, click in rows:
                print("     %-34s cost=%-5d cap=%-4d cls=%-4d probe=%-4d click=%d"
                      % (node, cost, cap, cls, probe, click))
    finally:
        server.close()

    print("\nmedian: go_home=%.2fs  task=%.2fs" % (statistics.median(home_t), statistics.median(task_t)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
