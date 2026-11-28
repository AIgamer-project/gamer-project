#!/usr/bin/env python3
"""JIT-1 基准：任务索引命中 vs 强制回退，device-free（mock MaaFramework，无模拟器）。

对比同一批 `maa_task dry_run` 调用在两种场景下的耗时：

* A「索引存在」：`maa_task` 先读 `out/alas_nav_tasks_index.json`（out 根，不在 pipeline/），
  经现有 JSON 缓存（TTL 10 分钟）复用，省掉每次读并解析 proposal 的固定开销。
* B「临时改名索引强制回退」：把索引文件临时改名，`maa_task` 检测不到索引，
  回退到每次读 `maa-alas/tasks/proposals/<id>.json`。

每个场景用**独立的 server 进程**（隔离 JSON 缓存），连续调用 20 次（按 3 个任务轮转），
记录总耗时 / 每次均值，并额外打印 min/median/max 抵抗噪声。同时：

* 用 `maa_cache stats` 证明场景 A 真的加载了索引、场景 B 没有（而不只是量到噪声）；
* 断言两场景逐次返回的 dry-run 结果**完全一致**（ok/route_ok/issues/...），
  证明「索引只是加速，不改默认行为正确性」；
* 断言索引在 out 根、绝不在 `pipeline/` 内，且 `pipeline/*.json` 全是节点文件
  （MaaFramework 把非节点文件混进 pipeline/ 会让整个资源包加载失败）。

用法（先跑 scripts/build.ps1 与 python maa-alas/compile.py，再在仓库根执行）：

    python maa-mcp/tests/jit_bench.py

注意：单次 `maa_task dry_run` 里 `load_pipeline_nodes`（读全部 pipeline/*.json）
是两种场景共有的主要开销，且 proposal 文件很小，因此 A/B 差值可能只有百分之几；
基准如实输出数据，不做显著性断言。
"""
import hashlib
import json
import statistics
import subprocess
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from dry_run_check import Server, EXE  # noqa: E402

ROOT = Path(__file__).resolve().parents[2]              # f:/Project/maaproject
NAV_TASKS = ROOT / "tools" / "alas2maa" / "out" / "pipeline" / "alas_nav_tasks.json"
OUT_ROOT = NAV_TASKS.parent.parent                    # 资源包 out 根
INDEX = OUT_ROOT / "alas_nav_tasks_index.json"         # 索引在 out 根，绝不放 pipeline/
INDEX_OFF = INDEX.with_name(INDEX.name + ".off")       # 临时改名目标（非 *.json，仍在 out 根）
PIPELINE_INDEX = NAV_TASKS.parent / "alas_nav_tasks_index.json"  # 旧（错误）位置，遗留残留
COMPILE = ROOT / "maa-alas" / "compile.py"

ROUNDS = 20          # 每个场景的 dry_run 调用次数
WARMUP = 3           # 每个场景的预热调用（不计入统计，稳定 OS 文件缓存）
TASK_COUNT = 3       # 轮转使用的任务数


def index_is_fresh():
    """索引存在且 source_sha256 与当前 alas_nav_tasks.json 落盘字节一致。"""
    if not INDEX.exists() or not NAV_TASKS.exists():
        return False
    try:
        want = hashlib.sha256(NAV_TASKS.read_bytes()).hexdigest()
        doc = json.loads(INDEX.read_text(encoding="utf-8"))
        return doc.get("schema") == 1 and doc.get("source_sha256") == want
    except (OSError, ValueError):
        return False


def ensure_index():
    """索引是 compile.py 派生物；缺失或摘要过期时生成一次，保证基准可独立运行。
    顺带清掉旧版误写在 pipeline/ 的索引残留（会让整个资源包加载失败）。"""
    if PIPELINE_INDEX.exists():
        PIPELINE_INDEX.unlink()
        print("cleaned legacy pipeline index: %s" % PIPELINE_INDEX)
    if index_is_fresh():
        return
    print("index missing/stale, regenerating via compile.py ...")
    run = subprocess.run(
        [sys.executable, str(COMPILE)], cwd=str(ROOT),
        stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
        encoding="utf-8", errors="replace",
    )
    if run.returncode != 0 or not index_is_fresh():
        print(run.stdout or "")
        raise SystemExit("cannot generate a fresh %s (run python maa-alas/compile.py)" % INDEX)


def pick_task_ids():
    index = json.loads(INDEX.read_text(encoding="utf-8"))
    ids = sorted((index.get("tasks") or {}).keys())
    if not ids:
        raise SystemExit("index has no compiled tasks")
    # 取 3 个（不足则轮转补齐），确定性。
    return [ids[i % len(ids)] for i in range(TASK_COUNT)]


def is_node_file(path):
    """pipeline/*.json 必须是节点文件：根为对象、每个顶层值都是节点定义对象。"""
    try:
        doc = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, ValueError):
        return False
    return isinstance(doc, dict) and all(isinstance(v, dict) for v in doc.values())


def index_invariant():
    """JIT-1 回归不变量：有索引时索引必须在 out 根、绝不在 pipeline/ 内，
    且 pipeline/*.json 全是节点文件。MaaFramework 把每个 pipeline/*.json 当节点
    加载，非节点文件会让整个资源包加载失败、所有 maa_connect 工具全挂。"""
    pipeline = NAV_TASKS.parent
    at_root = INDEX.exists() and INDEX.parent == OUT_ROOT
    not_in_pipeline = not (pipeline / INDEX.name).exists()
    non_node = sorted(p.name for p in pipeline.glob("*.json") if not is_node_file(p))
    ok = at_root and not_in_pipeline and not non_node
    return ok, at_root, not_in_pipeline, non_node


def cache_has_index(server):
    # 缓存键是 "<index path>|<size:mtime>|<size:mtime>"（绑定文件指纹），
    # 因此用包含判断而非 endswith。
    stats = server.tool("maa_cache", {"op": "stats"})
    return any(
        "alas_nav_tasks_index.json" in str(row.get("path", ""))
        for row in (stats.get("loaded") or [])
    )


def run_scenario(label, task_ids):
    """独立 server 进程，跑 WARMUP + ROUNDS 次调用，返回耗时与逐次结果。"""
    server = Server()
    durs = []
    results = []
    try:
        for i in range(WARMUP):
            server.tool("maa_task", {"id": task_ids[i % len(task_ids)], "dry_run": True})
        for i in range(ROUNDS):
            tid = task_ids[i % len(task_ids)]
            t0 = time.perf_counter()
            results.append(server.tool("maa_task", {"id": tid, "dry_run": True}))
            durs.append((time.perf_counter() - t0) * 1000.0)
        loaded = cache_has_index(server)
    finally:
        server.close()
    return {
        "label": label,
        "durs": durs,
        "results": results,
        "index_loaded": loaded,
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
    print("  index_loaded_in_cache=%s" % row["index_loaded"])


def main():
    if not EXE.exists():
        print("missing %s — run scripts/build.ps1 first" % EXE)
        return 2
    if not NAV_TASKS.exists():
        print("missing %s — run compile.py first" % NAV_TASKS)
        return 2
    ensure_index()

    inv_ok, inv_root, inv_not_pipe, inv_non_node = index_invariant()
    print("index_invariant: at_out_root=%s not_in_pipeline=%s non_node_json=%s -> %s"
          % (inv_root, inv_not_pipe, inv_non_node, "PASS" if inv_ok else "FAIL"))
    print("")

    task_ids = pick_task_ids()
    print("=== JIT-1 bench: maa_task dry_run, %d calls x %d tasks, device-free ==="
          % (ROUNDS, len(task_ids)))
    print("tasks: %s" % ", ".join(task_ids))
    print("index: %s" % INDEX)
    print("")

    # ---- 场景 A：索引存在（默认）-------------------------------------------
    a = run_scenario("A index present", task_ids)
    show(a)
    print("")

    # ---- 场景 B：临时改名索引，强制回退 -------------------------------------
    # 用 with/finally 保证无论基准中途是否异常，索引文件一定被改回原名。
    if INDEX_OFF.exists():
        INDEX_OFF.unlink()
    INDEX.rename(INDEX_OFF)
    try:
        b = run_scenario("B index renamed (forced fallback)", task_ids)
    finally:
        if INDEX_OFF.exists():
            INDEX_OFF.rename(INDEX)
    show(b)
    print("")

    # ---- 对比 ---------------------------------------------------------------
    def delta(x, y):
        d = y - x
        pct = (d / x * 100.0) if x else 0.0
        ratio = (y / x) if x else 0.0
        return d, pct, ratio

    print("=== comparison (B = fallback, A = index) ===")
    dt, pt, rt = delta(a["total_ms"], b["total_ms"])
    dm, pm, rm = delta(a["mean_ms"], b["mean_ms"])
    print("total : A=%.3f ms  B=%.3f ms  delta=%+.3f ms (%+.1f%%, B/A=%.2fx)"
          % (a["total_ms"], b["total_ms"], dt, pt, rt))
    print("mean  : A=%.4f ms B=%.4f ms delta=%+.4f ms (%+.1f%%, B/A=%.2fx)"
          % (a["mean_ms"], b["mean_ms"], dm, pm, rm))

    # ---- 正确性不变式：两场景逐次结果完全一致 -------------------------------
    identical = len(a["results"]) == len(b["results"]) and all(
        json.dumps(x, sort_keys=True, ensure_ascii=False)
        == json.dumps(y, sort_keys=True, ensure_ascii=False)
        for x, y in zip(a["results"], b["results"])
    )
    print("results_identical_A_B=%s" % identical)

    ok = (a["index_loaded"] and not b["index_loaded"] and identical and inv_ok)
    print("jit_bench:", "PASS" if ok else "FAIL")
    if not ok:
        if not a["index_loaded"]:
            print("FAIL index was not loaded in scenario A")
        if b["index_loaded"]:
            print("FAIL index still cached in scenario B (rename did not force fallback)")
        if not identical:
            print("FAIL dry_run results differ between index and fallback")
        if not inv_ok:
            print("FAIL index layout invariant (must be at out root, not in pipeline)")
    return 0 if ok else 1


if __name__ == "__main__":
    raise SystemExit(main())
