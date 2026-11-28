#!/usr/bin/env python3
"""JIT-5 补测（测试侧，不连设备，不改 C++）：跨进程磁盘快照的失效语义。

复用 dry_run_check.Server 进程封装：只给 server 传 --framework-dir 指向 build.ps1
产出的 mock MaaFramework.dll，不调用 maa_connect，零设备依赖。每个场景各起一个
全新 server 进程，保证进程内 NodeCache 为空 —— 磁盘层才会真正被查询；
disk_status / disk_hit_last / disk_path 从 `maa_cache stats`.node_cache 读取。

钉住的场景（任一断言失败都打印具体条目 + expected vs actual）：
  A 冷启：删快照 -> server A -> 1×dry_run -> disk_status=absent，快照被创建且
          schema/stamp 合理（files == 目录 *.json 数、total_bytes == 各文件大小之和
          且 > 0、max_mtime > 0、names 非空）；
  B 跨进程命中：server B -> disk_hit_last=True、disk_status=loaded；
  C mtime 失效：改一个 pipeline JSON 的 mtime（字节不变，os.utime）-> server C
          -> disk_hit_last=False、disk_status=invalid，且快照 max_mtime 被重写成新值；
  D 内容失效：改一个 pipeline JSON 的字节（加一个空节点）-> server D
          -> disk_hit_last=False；完整还原（备份+还原，校验 sha256 与原来相同）后，
          server D' 重算 -> disk_hit_last=False，再起 server E -> disk_hit_last=True
          （即用户验证过的「重算后下个进程重新 loaded」）；
  全程断言 max_mtime > 0（防 Windows file_clock 1601 负时间 bug 回归）。

退出码 0=PASS / 1=断言失败 / 前置缺失=2。
幂等：跑完目标 JSON 的字节与 mtime 都还原，快照处于「有效」状态（能被新进程命中）。

用法（先跑 scripts/build.ps1，再在仓库根执行）：
    python maa-mcp/tests/jit5_disk_check.py
"""
import hashlib
import json
import os
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from dry_run_check import Server, EXE, MOCK, NAV_TASKS  # noqa: E402

ROOT = Path(__file__).resolve().parents[2]                 # f:/Project/maaproject
MOCK_DLL = MOCK / "MaaFramework.dll"
PIPELINE_DIR = ROOT / "tools" / "alas2maa" / "out" / "pipeline"
CACHE_DIR = ROOT / "maa-mcp" / ".cache"
SNAP = CACHE_DIR / "pipeline_nodes.json"
# 选资源包里最小的一个 JSON 做 mtime / 内容改动，减少改写量；它必须是真实节点文件。
TARGET = PIPELINE_DIR / "alas_os_combat.json"
PROBE_NODE = "ZZZ_JIT5_PROBE_NODE"

FAILS = []


def check(label, cond, expected=None, actual=None):
    ok = bool(cond)
    print("%s %s" % ("ok  " if ok else "FAIL", label))
    if not ok:
        FAILS.append(label)
        print("       expected: %s" % (expected,))
        print("       actual:   %s" % (actual,))
    return ok


def sha256(data):
    return hashlib.sha256(data).hexdigest()


def read_snapshot():
    try:
        return json.loads(SNAP.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError):
        return None


def live_stamp():
    """用与 C++ pipeline_stamp 相同的口径算期望值（目录内全部 *.json）。"""
    jsons = [p for p in PIPELINE_DIR.glob("*.json")]
    sizes = [p.stat().st_size for p in jsons]
    mtimes_ms = [p.stat().st_mtime_ns // 1_000_000 for p in jsons]
    return {
        "files": len(jsons),
        "total_bytes": sum(sizes),
        "max_mtime": max(mtimes_ms) if mtimes_ms else 0,
    }


def probe(task_id):
    """起一个全新 server，做 1 次 dry_run，返回该次 node_cache 的 disk_* 诊断。"""
    server = Server()
    try:
        server.tool("maa_task", {"id": task_id, "dry_run": True})
        stats = server.tool("maa_cache", {"op": "stats"}) or {}
        nc = stats.get("node_cache") or {}
        return {
            "status": nc.get("disk_status"),
            "hit": nc.get("disk_hit_last"),
            "path": nc.get("disk_path"),
        }
    finally:
        server.close()


def set_mtime_ns(path, atime_ns, mtime_ns):
    os.utime(path, ns=(atime_ns, mtime_ns))


def main():
    # ---- exit 2: 前置产物未就绪 ----
    for label, path in [
        ("server exe", EXE),
        ("mock MaaFramework.dll", MOCK_DLL),
        ("compiled nav index", NAV_TASKS),
        ("pipeline dir", PIPELINE_DIR),
        ("mtime/content target", TARGET),
    ]:
        if not path.exists():
            print("missing %s: %s — run scripts/build.ps1 / compile first" % (label, path))
            return 2

    nav = json.loads(NAV_TASKS.read_text(encoding="utf-8"))
    task_ids = sorted(nav.keys())
    if not task_ids:
        print("no compiled tasks in %s — run compile first" % NAV_TASKS)
        return 2
    task_id = task_ids[0]

    # ---- 快照路径静态断言（JIT-1 教训：绝不能落进 pipeline/） ----
    print("=== JIT-5 disk snapshot semantics (device-free, mock MaaFramework) ===")
    check("snapshot path == <repo>/maa-mcp/.cache/pipeline_nodes.json",
          SNAP == ROOT / "maa-mcp" / ".cache" / "pipeline_nodes.json",
          str(ROOT / "maa-mcp" / ".cache" / "pipeline_nodes.json"), str(SNAP))
    inside_pipeline = PIPELINE_DIR in SNAP.parents or SNAP.parent == PIPELINE_DIR
    check("snapshot NOT inside tools/alas2maa/out/pipeline/",
          not inside_pipeline, "outside pipeline/", str(SNAP))

    # ---- 备份目标 JSON 的字节 + mtime（finally 无条件还原） ----
    orig_bytes = TARGET.read_bytes()
    orig_sha = sha256(orig_bytes)
    st = TARGET.stat()
    orig_atime_ns, orig_mtime_ns = st.st_atime_ns, st.st_mtime_ns

    try:
        # ---- A 冷启：删快照 -> disk_status=absent + 快照被正确创建 ----
        SNAP.unlink(missing_ok=True)
        a = probe(task_id)
        check("A disk_path reported == SNAP", a["path"] == str(SNAP), str(SNAP), a["path"])
        check("A disk_status == absent", a["status"] == "absent", "absent", a["status"])
        check("A disk_hit_last == False", a["hit"] is False, False, a["hit"])
        snap_a = read_snapshot()
        check("A snapshot created", snap_a is not None, "valid json", snap_a)
        snap_a = snap_a or {}
        exp = live_stamp()
        check("A schema == 1", snap_a.get("schema") == 1, 1, snap_a.get("schema"))
        check("A dir == pipeline dir", snap_a.get("dir") == str(PIPELINE_DIR),
              str(PIPELINE_DIR), snap_a.get("dir"))
        check("A files == *.json count", snap_a.get("files") == exp["files"],
              exp["files"], snap_a.get("files"))
        check("A total_bytes > 0", (snap_a.get("total_bytes") or 0) > 0,
              "> 0", snap_a.get("total_bytes"))
        check("A total_bytes == sum of *.json sizes",
              snap_a.get("total_bytes") == exp["total_bytes"],
              exp["total_bytes"], snap_a.get("total_bytes"))
        check("A max_mtime > 0 (no 1601 negative-time regression)",
              (snap_a.get("max_mtime") or 0) > 0, "> 0", snap_a.get("max_mtime"))
        names = snap_a.get("names")
        check("A names non-empty list", isinstance(names, list) and len(names) > 0,
              "non-empty list", type(names).__name__)

        # ---- B 跨进程命中 ----
        b = probe(task_id)
        check("B disk_hit_last == True", b["hit"] is True, True, b["hit"])
        check("B disk_status == loaded", b["status"] == "loaded", "loaded", b["status"])

        # ---- C mtime 失效：字节不变，只改 mtime ----
        old_max_ms = snap_a.get("max_mtime") or 0
        new_epoch = max(time.time(), old_max_ms / 1000.0 + 2.0)
        set_mtime_ns(TARGET, orig_atime_ns, int(new_epoch * 1_000_000_000))
        check("C bytes unchanged after os.utime",
              sha256(TARGET.read_bytes()) == orig_sha, orig_sha,
              sha256(TARGET.read_bytes()))
        c = probe(task_id)
        check("C disk_hit_last == False", c["hit"] is False, False, c["hit"])
        check("C disk_status == invalid", c["status"] == "invalid", "invalid", c["status"])
        snap_c = read_snapshot() or {}
        c_max = snap_c.get("max_mtime") or 0
        check("C snapshot max_mtime > 0", c_max > 0, "> 0", c_max)
        check("C snapshot max_mtime rewritten to new mtime",
              c_max >= old_max_ms + 1000 and abs(c_max - int(new_epoch * 1000)) <= 2000,
              "~%d (old=%d)" % (int(new_epoch * 1000), old_max_ms), c_max)
        # 立刻还原 mtime，让最终库文件元数据干净
        set_mtime_ns(TARGET, orig_atime_ns, orig_mtime_ns)

        # ---- D 内容失效：加一个空节点（字节变化） ----
        doc = json.loads(orig_bytes.decode("utf-8"))
        doc[PROBE_NODE] = {"recognition": "DirectHit", "action": "DoNothing", "next": []}
        TARGET.write_text(json.dumps(doc, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
        check("D bytes actually changed", sha256(TARGET.read_bytes()) != orig_sha,
              "different from original", sha256(TARGET.read_bytes()))
        d = probe(task_id)
        check("D disk_hit_last == False (content changed)", d["hit"] is False, False, d["hit"])
        check("D disk_status == invalid", d["status"] == "invalid", "invalid", d["status"])

        # ---- 完整还原（备份+还原），校验 sha256 ----
        TARGET.write_bytes(orig_bytes)
        set_mtime_ns(TARGET, orig_atime_ns, orig_mtime_ns)
        restored_sha = sha256(TARGET.read_bytes())
        check("restore sha256 == original", restored_sha == orig_sha, orig_sha, restored_sha)

        # ---- D' 还原后的重算进程（用户手工验证：先重算，再下一进程命中） ----
        dr = probe(task_id)
        check("D' recompute disk_hit_last == False", dr["hit"] is False, False, dr["hit"])

        # ---- E 重算后的下一个进程重新命中 ----
        e = probe(task_id)
        check("E disk_hit_last == True (re-loaded after restore)", e["hit"] is True, True, e["hit"])
        check("E disk_status == loaded", e["status"] == "loaded", "loaded", e["status"])
        snap_e = read_snapshot() or {}
        check("final snapshot max_mtime > 0", (snap_e.get("max_mtime") or 0) > 0,
              "> 0", snap_e.get("max_mtime"))

    finally:
        # 幂等：无条件把目标 JSON 还原成初始字节 + mtime
        TARGET.write_bytes(orig_bytes)
        set_mtime_ns(TARGET, orig_atime_ns, orig_mtime_ns)
        # 让快照回到「有效」状态：删掉（可能过期的）快照并用一次冷启重建。
        SNAP.unlink(missing_ok=True)
        try:
            probe(task_id)
        except SystemExit:
            pass

    print("=== summary ===")
    if FAILS:
        print("failed %d assertion(s):" % len(FAILS))
        for label in FAILS:
            print("  FAIL %s" % label)
    print("jit5_disk_check:", "PASS" if not FAILS else "FAIL")
    return 1 if FAILS else 0


if __name__ == "__main__":
    raise SystemExit(main())
