import glob
import json
import os
import statistics

eps = sorted(glob.glob(r"F:\Project\maaproject\episodes\ep_*"), key=os.path.getmtime)[-2:]
for ep in eps:
    trace = os.path.join(ep, "trace.jsonl")
    if not os.path.exists(trace):
        continue
    rows = []
    for line in open(trace, encoding="utf-8", errors="replace"):
        try:
            d = json.loads(line)
        except Exception:
            continue
        a = d.get("action") or {}
        if a.get("summary"):
            continue
        if a.get("op") != "task":
            continue
        rows.append(d)
    caps = [int(r.get("capture_ms") or 0) for r in rows]
    clas = [int(r.get("classify_ms") or 0) for r in rows]
    probes = [int(r.get("probe_ms") or 0) for r in rows]
    clicks = [int(r.get("click_ms") or 0) for r in rows]
    costs = [int(r.get("cost_ms") or 0) for r in rows]
    reused = [bool(r.get("reused_prev_frame")) for r in rows]
    print("== %s" % os.path.basename(ep))
    print("  steps=%d capture_count=%d reused=%d" % (len(rows), sum(1 for c in caps if c > 0), sum(reused)))
    print("  capture_ms=%s" % caps)
    print("  classify_ms=%s" % clas)
    print("  probe_ms=%s  click_ms=%s" % (probes, clicks))
    print("  cost_ms=%s  sum=%d mean=%.0f" % (costs, sum(costs), statistics.fmean(costs) if costs else 0))
