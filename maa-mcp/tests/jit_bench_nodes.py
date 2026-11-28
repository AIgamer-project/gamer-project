#!/usr/bin/env python3
"""JIT-3 基准：节点集合缓存命中 vs 强制失效，device-free（mock MaaFramework，无模拟器）。

同一批任务连续调用 `maa_task dry_run`，对比两种场景的耗时：

* A「节点集合缓存生效」：默认调用，第一次 dry_run 扫描并解析 pipeline/*.json，
  节点名集合进入 hy4 实现的 node_cache，后续调用命中复用（省掉 load_pipeline_nodes）。
* B「强制缓存失效」：每次 dry_run 前 `maa_cache {op:clear}`，使节点集合缓存每轮 miss。

每个场景用**独立的 server 进程**（隔离进程内缓存），先预热再计时 20 次（按 2 个任务轮转），
记录 total / mean / min / median / max 并给出 delta（B/A 与百分比）。同时：

* 断言 A/B 每次返回的 dry-run JSON **逐字节相同**（用工具返回的原始文本比对，不做键排序归一化），
  证明「节点集合缓存只是加速，不改默认行为正确性」；
* 断言 A 结束时 `maa_cache stats` 的 loaded 非空且暴露节点集合缓存的 total_bytes，
  打印实际 loaded 内容与 total_bytes 作为缓存证据（而不是只量到噪声）；
* PASS 只取决于正确性不变式（一致性 + A 缓存证据），**不对是否提速做断言**（只打印）。

失效口径（由 hy4 实现决定，脚本自动探测）：
* 首选：`maa_cache clear` 能清掉节点集合缓存 -> 每次调用前 clear 一次。
* 退化：若 clear 后 stats 里 total_bytes 仍>0（clear 不清 node cache），
  则每次调用前 clear 两次模拟冷启动，并在输出注明所用方法。

node_cache 尚未就绪时：优雅 SKIP（打印缺什么信号、需要 hy4 补什么），不崩溃、不假 PASS。

用法（先跑 scripts/build.ps1 与 python maa-alas/compile.py，再在仓库根执行）：

    python maa-mcp/tests/jit_bench_nodes.py
"""
import hashlib
import json
import statistics
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from dry_run_check import Server, EXE  # noqa: E402

ROOT = Path(__file__).resolve().parents[2]              # f:/Project/maaproject
NAV_TASKS = ROOT / "tools" / "alas2maa" / "out" / "pipeline" / "alas_nav_tasks.json"

ROUNDS = 20          # 每个场景的计时 dry_run 调用次数
WARMUP = 3           # 每个场景的预热调用（不计入统计，稳定 OS 文件缓存）
TASK_COUNT = 2       # 轮转使用的任务数


class RawServer(Server):
    """复用 dry_run_check.Server 的进程封装，额外保留工具返回的原始 JSON 文本。

    逐字节一致性必须比对线上原始文本；Server.tool() 只给解析后的 dict，
    json.dumps 会丢掉原始键序/空白，不能满足「逐字节相同」。
    """

    def tool_pair(self, name, arguments):
        result = self._request("tools/call", {"name": name, "arguments": arguments})
        if result.get("isError"):
            text = "".join(p.get("text", "") for p in result.get("content", []))
            raise SystemExit("%s failed: %s" % (name, text))
        for part in result.get("content", []):
            if part.get("type") == "text":
                raw = part["text"]
                return json.loads(raw), raw
        return {}, ""


def pick_task_ids():
    nav = json.loads(NAV_TASKS.read_text(encoding="utf-8"))
    ids = sorted(nav.keys())
    if not ids:
        raise SystemExit("alas_nav_tasks.json has no tasks")
    return [ids[i % len(ids)] for i in range(TASK_COUNT)]


def find_total_bytes(obj):
    """递归收集 stats JSON 里所有数字型 total_bytes（对 hy4 的确切 schema 保持宽松）。"""
    found = []
    if isinstance(obj, dict):
        for key, val in obj.items():
            if key == "total_bytes" and isinstance(val, (int, float)) and not isinstance(val, bool):
                found.append(val)
            else:
                found.extend(find_total_bytes(val))
    elif isinstance(obj, list):
        for val in obj:
            found.extend(find_total_bytes(val))
    return found


def node_cache_ready(task_id):
    """探测 hy4 的 node_cache 是否已接入：单次 dry_run 后 stats 是否暴露正的 total_bytes。"""
    server = RawServer()
    try:
        server.tool_pair("maa_task", {"id": task_id, "dry_run": True})
        stats, _ = server.tool_pair("maa_cache", {"op": "stats"})
    finally:
        server.close()
    return stats, find_total_bytes(stats)


def clear_efficacy(task_id):
    """clear 后节点集合缓存是否真的清空：清空后不应再有正的 total_bytes。"""
    server = RawServer()
    try:
        server.tool_pair("maa_task", {"id": task_id, "dry_run": True})
        _, _ = server.tool_pair("maa_cache", {"op": "stats"})
        server.tool("maa_cache", {"op": "clear"})
        after, _ = server.tool_pair("maa_cache", {"op": "stats"})
    finally:
        server.close()
    return not any(t > 0 for t in find_total_bytes(after))


def run_scenario(label, task_ids, clear_times):
    """独立 server 进程：WARMUP + ROUNDS 次调用，clear_times=0/1/2。

    clear 的耗时不计入 dry_run 计时（它是重置冷启动的代价，不是被测调用本身）。
    """
    server = RawServer()
    parsed_results, raw_results, durs = [], [], []
    try:
        for i in range(WARMUP + ROUNDS):
            tid = task_ids[i % len(task_ids)]
            for _ in range(clear_times):
                server.tool("maa_cache", {"op": "clear"})
            if i < WARMUP:
                server.tool("maa_task", {"id": tid, "dry_run": True})
                continue
            t0 = time.perf_counter()
            parsed, raw = server.tool_pair("maa_task", {"id": tid, "dry_run": True})
            durs.append((time.perf_counter() - t0) * 1000.0)
            parsed_results.append(parsed)
            raw_results.append(raw)
        stats, _ = server.tool_pair("maa_cache", {"op": "stats"})
    finally:
        server.close()
    return {
        "label": label, "durs": durs, "parsed": parsed_results, "raw": raw_results,
        "stats": stats, "total_ms": sum(durs), "mean_ms": statistics.mean(durs),
        "min_ms": min(durs), "median_ms": statistics.median(durs), "max_ms": max(durs),
    }


def show(row):
    print("[%s]" % row["label"])
    print("  calls=%d total=%.3f ms mean=%.4f ms (min=%.4f median=%.4f max=%.4f)"
          % (len(row["durs"]), row["total_ms"], row["mean_ms"],
             row["min_ms"], row["median_ms"], row["max_ms"]))


def delta(x, y):
    return y - x, (y / x * 100.0) if x else 0.0, (y / x) if x else 0.0


def main():
    if not EXE.exists():
        print("missing %s — run scripts/build.ps1 first" % EXE)
        return 2
    if not NAV_TASKS.exists():
        print("missing %s — run compile.py first" % NAV_TASKS)
        return 2

    task_ids = pick_task_ids()

    # ---- node_cache 就绪探测（未就绪则优雅 SKIP） --------------------------
    try:
        probe_stats, probe_tbs = node_cache_ready(task_ids[0])
    except KeyboardInterrupt:
        raise
    except BaseException as exc:
        print("jit_bench_nodes: SKIP — 探测 maa_cache stats 失败：%s" % exc)
        return 3
    ready = any(t > 0 for t in probe_tbs)
    if not ready:
        print("=== JIT-3 bench: node cache, device-free ===")
        print("tasks: %s" % ", ".join(task_ids))
        print("jit_bench_nodes: SKIP — node_cache 尚未就绪（不判 PASS，也不伪造失败数据）")
        print("  缺失信号：`maa_cache stats` 未暴露正的 total_bytes（当前 total_bytes=%s）" % probe_tbs)
        print("  当前 stats: %s" % json.dumps(probe_stats, ensure_ascii=False))
        print("  需要 hy4：新增 include/maa_mcp/node_cache.hpp，并在 progressive.cpp 的 "
              "pipeline_nodes() 缓存节点集合；maa_cache stats 需暴露节点集合条目与 total_bytes。")
        return 3

    # ---- clear 口径探测（决定单 clear 还是双 clear 模拟冷启动） -------------
    try:
        single_ok = clear_efficacy(task_ids[0])
    except KeyboardInterrupt:
        raise
    except BaseException as exc:
        print("jit_bench_nodes: SKIP — 探测 maa_cache clear 失败：%s" % exc)
        return 3
    clear_times = 1 if single_ok else 2
    method = ("maa_cache clear x1 before each call" if single_ok else
              "maa_cache clear x2 before each call (cold-start simulation: "
              "single clear did not drop the node cache)")

    print("=== JIT-3 bench: maa_task dry_run, %d calls x %d tasks, device-free ==="
          % (ROUNDS, len(task_ids)))
    print("tasks: %s" % ", ".join(task_ids))
    print("invalidation_method: %s" % method)
    print("probe total_bytes: %s" % probe_tbs)
    print("")

    a = run_scenario("A node cache warm (default)", task_ids, 0)
    show(a)
    print("")
    b = run_scenario("B forced cold (clear before each call)", task_ids, clear_times)
    show(b)
    print("")

    # ---- 耗时对比（只打印，不断言提速） ------------------------------------
    print("=== comparison (B = forced cold, A = warm) ===")
    for name in ("total", "mean", "min", "median", "max"):
        x, y = a[name + "_ms"], b[name + "_ms"]
        d, pct, ratio = delta(x, y)
        print("%-6s: A=%.4f ms B=%.4f ms delta=%+.4f ms (%+.1f%%, B/A=%.2fx)"
              % (name, x, y, d, pct, ratio))
    print("note  : 只对耗时做如实打印，不做提速断言（stdio 往返/JSON 序列化/ensure_graph 是共同下限）。")
    print("")

    # ---- 正确性不变式 1：A/B 逐字节一致 ------------------------------------
    identical = len(a["raw"]) == len(b["raw"]) and all(
        x == y for x, y in zip(a["raw"], b["raw"])
    )
    print("=== correctness invariants ===")
    print("results_identical_A_B(byte-exact)=%s" % identical)
    if not identical:
        for i, (x, y) in enumerate(zip(a["raw"], b["raw"])):
            if x != y:
                print("  first diff at call %d: A_sha=%s B_sha=%s"
                      % (i, hashlib.sha256(x.encode()).hexdigest()[:12],
                         hashlib.sha256(y.encode()).hexdigest()[:12]))
                break

    # ---- 正确性不变式 2：A 有缓存证据（loaded 非空 + total_bytes） ---------
    a_loaded = a["stats"].get("loaded") or []
    a_tbs = find_total_bytes(a["stats"])
    a_cache_ok = bool(a_loaded) and any(t > 0 for t in a_tbs)
    print("A cache evidence: loaded=%s" % json.dumps(a_loaded, ensure_ascii=False))
    print("A cache evidence: total_bytes=%s" % a_tbs)

    ok = identical and a_cache_ok
    print("jit_bench_nodes:", "PASS" if ok else "FAIL")
    if not identical:
        print("FAIL dry_run JSON differs byte-for-byte between warm and cold")
    if not a_cache_ok:
        print("FAIL scenario A has no node-cache evidence (loaded empty or total_bytes<=0)")
    return 0 if ok else 1


if __name__ == "__main__":
    raise SystemExit(main())
