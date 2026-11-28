#!/usr/bin/env python3
"""JIT-2 基准：路由缓存命中 vs no_cache 直算，device-free（mock MaaFramework，无模拟器）。

同一 (from,to) 连续调用 `maa_route` 30 次，对比两种场景的耗时：

* A「no_cache」：每次调用都 `no_cache=true`，绕过路由缓存、每次重跑 BFS。
* B「cached」：默认调用，第一次 miss 计算并写入缓存，之后全部命中直接返回。

每个场景用**独立的 server 进程**（隔离进程内路由缓存），先预热再连续调用 30 次，
记录 total / mean（附 min/median/max 抗噪声）并给出 delta。脚本同时断言两条
**正确性不变式**（PASS 只取决于它们，不取决于是否提速）：

1. 两种场景逐次返回的结果（去掉 `cached` 字段后）完全一致——证明「缓存不改路由结果」；
2. no_cache 场景 `cached` 恒为 false、cached 场景 `cached` 恒为 true、且目标可达。

用法（先跑 scripts/build.ps1，再在仓库根执行）：

    python maa-mcp/tests/jit_bench_route.py

基准如实打印数据：BFS 只是整次 MCP 调用里很小的一部分（stdio 往返 / JSON 序列化 /
ensure_graph 是两场景共有的主要开销），因此 delta 可能只有百分之几、甚至因噪声为负，
**不做显著性断言、不粉饰**。若无提速会明确打印出来。
"""
import json
import statistics
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from dry_run_check import Server, EXE  # noqa: E402

ROOT = Path(__file__).resolve().parents[2]              # f:/Project/maaproject
EDGES = ROOT / "maa-alas" / "graph" / "edges.json"
PAGES = ROOT / "maa-alas" / "graph" / "pages.json"

ROUNDS = 30          # 每个场景的计时调用次数
WARMUP = 3           # 每个场景的预热调用（不计入统计）
MAX_HUBS = 3         # 用于发现 (from,to) 的候选起点数
MAX_TOS = 60         # 每个起点最多探测的目标页数


def load_graph():
    """复刻 ensure_graph 的过滤口径，返回若干高连通起点与全部 canonical 目标页。"""
    pages = json.loads(PAGES.read_text(encoding="utf-8"))
    edges = json.loads(EDGES.read_text(encoding="utf-8"))
    aliases = {
        name: info["alias_of"]
        for name, info in (pages.get("pages") or {}).items()
        if isinstance(info, dict) and "alias_of" in info
    }

    def canon(page):
        return aliases.get(page, page)

    from_count = {}
    tos = set()
    for e in edges.get("edges", []):
        if e.get("status") not in ("declared", "mechanized"):
            continue
        f = e.get("from")
        if not isinstance(f, str) or f in aliases:
            continue  # ensure_graph 会跳过别名页的出边
        from_count[f] = from_count.get(f, 0) + 1
        for t in e.get("to", []) or []:
            if isinstance(t, str):
                tos.add(canon(t))
    hubs = [p for p, _ in sorted(from_count.items(), key=lambda kv: (-kv[1], kv[0]))][:MAX_HUBS]
    return hubs, sorted(tos)[:MAX_TOS]


def discover(server):
    """用真实 C++ BFS 探测，挑一条可达且步数最多的 (from,to)。"""
    hubs, tos = load_graph()
    best = None
    for f in hubs:
        for t in tos:
            if f == t:
                continue
            r = server.tool("maa_route", {"from": f, "to": t, "no_cache": True})
            if r.get("ok") and r.get("reachable"):
                steps = int(r.get("steps", 0))
                if best is None or steps > best[0]:
                    best = (steps, f, t)
    return best


def run_scenario(label, frm, to, no_cache):
    """独立 server 进程，跑 WARMUP + ROUNDS 次调用，返回耗时与逐次结果。"""
    server = Server()
    args = {"from": frm, "to": to}
    if no_cache:
        args["no_cache"] = True
    durs, results = [], []
    try:
        for _ in range(WARMUP):
            server.tool("maa_route", args)
        for _ in range(ROUNDS):
            t0 = time.perf_counter()
            results.append(server.tool("maa_route", args))
            durs.append((time.perf_counter() - t0) * 1000.0)
    finally:
        server.close()
    return {
        "label": label,
        "durs": durs,
        "results": results,
        "total_ms": sum(durs),
        "mean_ms": statistics.mean(durs),
        "min_ms": min(durs),
        "median_ms": statistics.median(durs),
        "max_ms": max(durs),
    }


def show(row):
    print("[%s]" % row["label"])
    print("  calls=%d total=%.3f ms mean=%.4f ms "
          "(min=%.4f median=%.4f max=%.4f)"
          % (len(row["durs"]), row["total_ms"], row["mean_ms"],
             row["min_ms"], row["median_ms"], row["max_ms"]))


def strip_cached(result):
    return {k: v for k, v in result.items() if k != "cached"}


def main():
    if not EXE.exists():
        print("missing %s — run scripts/build.ps1 first" % EXE)
        return 2
    if not EDGES.exists() or not PAGES.exists():
        print("missing graph files — run python maa-alas/compile.py first")
        return 2

    # 发现阶段用独立 server，避免污染两个计时场景的进程内缓存。
    probe = Server()
    try:
        pair = discover(probe)
    finally:
        probe.close()
    if not pair:
        print("FAIL: no reachable (from,to) pair found in graph")
        return 1
    steps, frm, to = pair

    print("=== JIT-2 bench: maa_route, %d calls, device-free ===" % ROUNDS)
    print("pair: %s -> %s (steps=%d)" % (frm, to, steps))
    print("")

    a = run_scenario("A no_cache (BFS each call)", frm, to, True)      # 基线
    show(a)
    print("")
    b = run_scenario("B cached (hits)", frm, to, False)                 # 缓存
    show(b)
    print("")

    def delta(x, y):
        d = y - x
        pct = (d / x * 100.0) if x else 0.0
        ratio = (y / x) if x else 0.0
        return d, pct, ratio

    # B = cached, A = no_cache；delta<0 表示 cached 更快（有提速）。
    print("=== comparison (A = no_cache, B = cached) ===")
    dt, pt, rt = delta(a["total_ms"], b["total_ms"])
    dm, pm, rm = delta(a["mean_ms"], b["mean_ms"])
    print("total : A=%.3f ms  B=%.3f ms  delta=%+.3f ms (%+.1f%%, B/A=%.2fx)"
          % (a["total_ms"], b["total_ms"], dt, pt, rt))
    print("mean  : A=%.4f ms B=%.4f ms delta=%+.4f ms (%+.1f%%, B/A=%.2fx)"
          % (a["mean_ms"], b["mean_ms"], dm, pm, rm))
    if dm >= 0:
        print("note  : cached 未提速（mean delta=%+.4f ms）；BFS 在本调用中占比很小，"
              "耗时被 stdio/JSON/ensure_graph 共同开销与噪声淹没，如实记录。" % dm)
    else:
        print("note  : cached 有提速（mean delta=%+.4f ms），但幅度仍受共同开销限制。" % dm)
    print("")

    # ---- 正确性不变式 -------------------------------------------------------
    nc_flags_ok = all(r.get("cached") is False for r in a["results"])
    cached_flags_ok = all(r.get("cached") is True for r in b["results"])
    reachable_ok = all(r.get("reachable") is True for r in a["results"] + b["results"])
    identical = len(a["results"]) == len(b["results"]) and all(
        json.dumps(strip_cached(x), sort_keys=True, ensure_ascii=False)
        == json.dumps(strip_cached(y), sort_keys=True, ensure_ascii=False)
        for x, y in zip(a["results"], b["results"])
    )
    print("=== correctness invariants ===")
    print("results_identical_no_cache_vs_cached=%s" % identical)
    print("no_cache_all_cached_false=%s" % nc_flags_ok)
    print("cached_all_cached_true=%s" % cached_flags_ok)
    print("reachable_all_true=%s" % reachable_ok)

    ok = identical and nc_flags_ok and cached_flags_ok and reachable_ok
    print("jit_bench_route:", "PASS" if ok else "FAIL")
    if not ok:
        if not identical:
            print("FAIL cached result differs from no_cache result")
        if not nc_flags_ok:
            print("FAIL no_cache reported cached=true somewhere")
        if not cached_flags_ok:
            print("FAIL cached scenario had a miss (cached=false) in measured calls")
        if not reachable_ok:
            print("FAIL target became unreachable")
    return 0 if ok else 1


if __name__ == "__main__":
    raise SystemExit(main())
