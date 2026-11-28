#!/usr/bin/env python3
"""JIT-1 回归：扁平任务索引绝不能放进 MaaFramework 资源包的 pipeline/ 目录。

device-free / CI-safe：不连设备、不启动 MCP server、不依赖 mock framework 解析文件。

根因（实测可复现）：MaaFramework 把 pipeline/ 下每个 *.json 当节点文件加载；
{schema, tasks} 索引不是节点文件，混进去会让整个资源包加载失败
（failed to load resource bundle），所有需要 maa_connect 的工具全挂。

为什么选「纯文件布局 + 加载规则模型」而不是 mock framework：
build.ps1 产出的 mock MaaFramework.dll 的 MaaResourcePostBundle 直接把 loaded
置 true，根本不读 pipeline/*.json，用它无法复现「放进 pipeline 就加载失败」。
因此这里用忠实于该规则的纯函数 is_node_file()/bundle_loadable() 建模加载判定：
在临时目录里断言「索引在 out 根 -> 可加载」「索引在 pipeline/ -> 加载失败」，
并对真实仓库布局与 compile.py 产物做断言，全程无设备、无网络、无 framework dll。

用法（先跑 scripts/build.ps1 与 python maa-alas/compile.py，再在仓库根执行）：

    python maa-mcp/tests/task_index_bundle_test.py
"""
import json
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]                 # f:/Project/maaproject
OUT = ROOT / "tools" / "alas2maa" / "out"                  # 资源包根
PIPELINE = OUT / "pipeline"
INDEX_NAME = "alas_nav_tasks_index.json"
INDEX_AT_ROOT = OUT / INDEX_NAME
COMPILE = ROOT / "maa-alas" / "compile.py"


def is_node_file(path):
    """MaaFramework 把 pipeline/*.json 当节点文件：根为对象，每个顶层值是一个
    节点定义对象。索引 {schema:int, source_sha256:str, tasks:{...}} 含非对象
    顶层值，不是节点文件 -> 整个 bundle 加载失败。"""
    try:
        doc = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, ValueError):
        return False
    return isinstance(doc, dict) and all(isinstance(v, dict) for v in doc.values())


def bundle_loadable(out_root):
    """按 MaaFramework 的资源包加载规则建模：pipeline/ 下每个 *.json 都必须是
    节点文件，否则（含非节点文件）整个 bundle 加载失败。返回 (ok, culprit)。"""
    pipeline = out_root / "pipeline"
    if not pipeline.is_dir():
        return False, "no pipeline/ dir"
    for path in sorted(pipeline.glob("*.json")):
        if not is_node_file(path):
            return False, path.name
    return True, ""


def make_node_bundle(out_root):
    """造一个最小但合法的资源包：pipeline/ 放节点文件，索引放 out 根。"""
    pipeline = out_root / "pipeline"
    pipeline.mkdir(parents=True, exist_ok=True)
    (pipeline / "alas_nav_classify.json").write_text(
        json.dumps({"PAGE_CLASSIFY": {"recognition": "DirectHit", "next": ["PAGE_UNKNOWN"]},
                    "PAGE_UNKNOWN": {"recognition": "DirectHit"}}, ensure_ascii=False, indent=4),
        encoding="utf-8")
    (pipeline / "alas_nav_tasks.json").write_text(
        json.dumps({"TASK_X": {"recognition": "DirectHit", "action": "DoNothing",
                               "attach": {"steps": [{"node": "N"}]}}},
                   ensure_ascii=False, indent=4),
        encoding="utf-8")
    index = {"schema": 1, "source_sha256": "0" * 64,
             "tasks": {"TASK_X": {"steps": [{"node": "N"}]}}}
    return index


def run_compile(*extra):
    return subprocess.run(
        [sys.executable, str(COMPILE), *extra], cwd=str(ROOT),
        stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
        encoding="utf-8", errors="replace",
    )


def last_line(run):
    lines = (run.stdout or "").strip().splitlines()
    return lines[-1] if lines else ""


def results():
    out = []

    # 1. 加载规则单元：节点文件被接受、索引文档（非节点文件）被拒
    with tempfile.TemporaryDirectory() as d:
        out_root = Path(d)
        index = make_node_bundle(out_root)
        (out_root / INDEX_NAME).write_text(json.dumps(index), encoding="utf-8")
        node_ok = is_node_file(out_root / "pipeline" / "alas_nav_tasks.json")
        idx_path = out_root / "index_doc.json"
        idx_path.write_text(json.dumps(index), encoding="utf-8")
        index_rejected = not is_node_file(idx_path)
        out.append(("load rule: node file ok / index doc rejected",
                    node_ok and index_rejected,
                    "node_ok=%s index_rejected=%s" % (node_ok, index_rejected)))

    # 2. 场景 A：索引在 out 根 -> resource bundle 可加载，且索引不在 pipeline/
    with tempfile.TemporaryDirectory() as d:
        out_root = Path(d)
        index = make_node_bundle(out_root)
        (out_root / INDEX_NAME).write_text(json.dumps(index), encoding="utf-8")
        loadable, culprit = bundle_loadable(out_root)
        a_ok = loadable and not (out_root / "pipeline" / INDEX_NAME).exists()
        out.append(("A: index at out root -> bundle loadable", a_ok,
                    "loadable=%s culprit=%r" % (loadable, culprit)))

    # 3. 场景 B：同一索引放进 pipeline/ -> 加载失败（复现 failed to load resource bundle）
    with tempfile.TemporaryDirectory() as d:
        out_root = Path(d)
        index = make_node_bundle(out_root)
        (out_root / "pipeline" / INDEX_NAME).write_text(json.dumps(index), encoding="utf-8")
        loadable, culprit = bundle_loadable(out_root)
        b_ok = (not loadable) and culprit == INDEX_NAME
        out.append(("B: index in pipeline/ -> bundle load fails", b_ok,
                    "loadable=%s culprit=%r" % (loadable, culprit)))

    # 4. compile.py：索引写到 out 根、清理 pipeline/ 旧残留，产物 bundle 可加载
    with tempfile.TemporaryDirectory() as d:
        out_root = Path(d) / "out"
        pipeline = out_root / "pipeline"
        pipeline.mkdir(parents=True, exist_ok=True)
        for src in sorted(PIPELINE.glob("*.json")):
            if src.name == INDEX_NAME:
                continue  # 旧残留不复制，下面故意预置
            shutil.copy2(src, pipeline / src.name)
        stale = pipeline / INDEX_NAME                 # 预置旧版误写在 pipeline 的索引
        stale.write_text(json.dumps({"schema": 1, "source_sha256": "x", "tasks": {}}),
                         encoding="utf-8")
        run = run_compile("--out", str(out_root))
        new_index = out_root / INDEX_NAME
        c_ok = (run.returncode == 0 and new_index.exists()
                and not stale.exists()
                and not list(pipeline.glob("*index*"))
                and bundle_loadable(out_root)[0])
        detail = "rc=%d new=%s stale=%s" % (run.returncode, new_index.exists(), stale.exists())
        if run.returncode != 0:
            detail += " | " + last_line(run)
        out.append(("compile.py writes out root + cleans legacy", c_ok, detail))

    # 5. 真实仓库布局（只读，CI-safe）：pipeline/ 内没有索引、且全是节点文件 ->
    #    resource bundle 可加载。索引是否写到 out 根由上一条 compile.py 用例覆盖；
    #    这里不改写真实产物（避免影响 dry_run 的任务集合），index 在 out 根仅作信息。
    at_root = INDEX_AT_ROOT.exists()
    no_index_in_pipeline = not list(PIPELINE.glob("*index*"))
    loadable, culprit = bundle_loadable(OUT)
    r_ok = no_index_in_pipeline and loadable
    detail = ("index_at_out_root=%s no_index_in_pipeline=%s loadable=%s culprit=%r"
              % (at_root, no_index_in_pipeline, loadable, culprit))
    out.append(("real repo: pipeline clean, bundle loadable", r_ok, detail))

    return out


def main():
    rows = results()
    failed = 0
    for name, ok, detail in rows:
        print("[%s] %-52s %s" % ("PASS" if ok else "FAIL", name, detail))
        if not ok:
            failed += 1
    print("failed %d/%d" % (failed, len(rows)))
    print("task_index_bundle_test:", "PASS" if failed == 0 else "FAIL")
    return 1 if failed else 0


if __name__ == "__main__":
    raise SystemExit(main())
