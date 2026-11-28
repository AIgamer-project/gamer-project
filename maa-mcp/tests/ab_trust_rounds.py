"""trust_prev_page 的 N 轮交替 A/B（设备在线时）。

对每个 round 交替 off/on（消除时间漂移），每次从主界面出发跑同一任务，
结束后从 trace.jsonl 统计：capture 次数、四段耗时合计、步耗合计。
输出中位数与配对差值。
"""

import json
import statistics
import sys
import time

sys.path.insert(0, r"F:\Project\maaproject\maa-mcp\tests")
import goto_check as g  # noqa: E402

TASK = sys.argv[1] if len(sys.argv) > 1 else "TASK_EXERCISE_PREPARE"
ROUNDS = int(sys.argv[2]) if len(sys.argv) > 2 else 5


def measure(trace_path):
    caps, clas, probes, clicks, costs, reused = [], [], [], [], [], 0
    for line in open(trace_path, encoding="utf-8", errors="replace"):
        try:
            d = json.loads(line)
        except Exception:
            continue
        a = d.get("action") or {}
        if a.get("summary") or a.get("op") != "task":
            continue
        caps.append(int(d.get("capture_ms") or 0))
        clas.append(int(d.get("classify_ms") or 0))
        probes.append(int(d.get("probe_ms") or 0))
        clicks.append(int(d.get("click_ms") or 0))
        costs.append(int(d.get("cost_ms") or 0))
        if d.get("reused_prev_frame"):
            reused += 1
    return {
        "steps": len(caps),
        "captures": sum(1 for c in caps if c > 0),
        "reused": reused,
        "capture_ms": sum(caps),
        "classify_ms": sum(clas),
        "probe_ms": sum(probes),
        "click_ms": sum(clicks),
        "cost_ms": sum(costs),
    }


def run(server, trust):
    info = g.page(server)
    if info.get("page") != g.HOME_PAGE:
        g.go_home(server)
    server.tool("maa_trace", {"action": "begin", "intent": "ab trust=%s" % trust})
    result = server.tool("maa_task", {"id": TASK, "trust_prev_page": trust, "intent": "ab"})
    server.tool("maa_trace", {"action": "end"})
    return result


def latest_episode():
    import glob
    import os
    eps = glob.glob(r"F:\Project\maaproject\episodes\ep_*")
    return max(eps, key=os.path.getmtime)


def main():
    server = g.Server()
    rows = {False: [], True: []}
    try:
        for r in range(ROUNDS):
            order = (False, True) if r % 2 == 0 else (True, False)
            for trust in order:
                result = run(server, trust)
                ep = latest_episode()
                m = measure(ep + r"\trace.jsonl")
                m["ok"] = result.get("ok")
                m["ep"] = ep.split("\\")[-1]
                rows[trust].append(m)
                print("r%d trust=%-5s ok=%-5s ep=%s steps=%d caps=%d reused=%d "
                      "cap=%dms probe=%dms click=%dms cost=%dms"
                      % (r, trust, m["ok"], m["ep"], m["steps"], m["captures"],
                         m["reused"], m["capture_ms"], m["probe_ms"], m["click_ms"],
                         m["cost_ms"]), flush=True)
                time.sleep(1)
    finally:
        server.close()

    def med(trust, key):
        return statistics.median([m[key] for m in rows[trust]])

    print("\n== N=%d 每侧 ==" % ROUNDS)
    keys = ["captures", "reused", "capture_ms", "classify_ms", "probe_ms", "click_ms", "cost_ms"]
    for k in keys:
        a, b = med(False, k), med(True, k)
        delta = b - a
        pct = (delta / a * 100.0) if a else 0.0
        print("%-12s off=%-8s on=%-8s delta=%+8s (%+.1f%%)"
              % (k, a, b, delta, pct))
    return 0


if __name__ == "__main__":
    sys.exit(main())
