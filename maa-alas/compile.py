#!/usr/bin/env python3
"""L1 图 -> L2 pipeline：把可机械执行的边编译成 MAA 节点。"""

import argparse
import hashlib
import json
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent
if str(ROOT) not in sys.path:
    sys.path.insert(0, str(ROOT))
# M31：编译前的安全检查读同一份 config/safety.json（唯一真相）。
from safety import load as load_safety  # noqa: E402

DEFAULT_GRAPH = ROOT / "graph"
DEFAULT_TASKS = ROOT / "tasks" / "proposals"
DEFAULT_OUT = ROOT.parent / "tools" / "alas2maa" / "out"

CLASSIFY_ENTRY = "PAGE_CLASSIFY"
UNKNOWN_NODE = "PAGE_UNKNOWN"
NAV_MAX_HIT = 12
SELF_OUTPUT = "alas_nav_edges.json"
TASKS_OUTPUT = "alas_nav_tasks.json"
TASKS_INDEX_OUTPUT = "alas_nav_tasks_index.json"  # 落在 out/ 根，绝不放进 pipeline/（见 main 末尾）
TASKS_INDEX_SCHEMA = 1

# 晋升闸门写死：任务提议至少 3 个成功 episode，且没有机械失败。
# 不提供配置项——现场出问题就去放宽阈值，等同于没有闸门。
TASK_PROMOTE_SUPPORT = 3
TASK_ALLOWED_CONTRADICT = 0

# declared = 源码声明，未上真机；mechanized = 真机验证过
COMPILABLE = ("declared", "mechanized")

KEEP_FIELDS = ("recognition", "template", "roi", "threshold", "target")


class CompileError(Exception):
    pass


def load_json(path):
    return json.loads(path.read_text(encoding="utf-8"))


def load_bundle(pipeline_dir):
    """合并 bundle 里的既有节点，跳过本脚本自己的产物。"""
    nodes = {}
    for path in sorted(pipeline_dir.glob("*.json")):
        if path.name in (SELF_OUTPUT, TASKS_OUTPUT, TASKS_INDEX_OUTPUT):
            continue
        try:
            data = load_json(path)
        except json.JSONDecodeError as exc:
            raise CompileError("%s 解析失败: %s" % (path.name, exc))
        if isinstance(data, dict):
            nodes.update(data)
    return nodes


def button_node(name, src, next_nodes):
    """以 ALAS 原按钮节点为模板，生成点击后跳到 next_nodes 的导航节点。"""
    node = {}
    for key in KEEP_FIELDS:
        if key in src:
            node[key] = src[key]

    if "target" not in node:
        action = src.get("action")
        if isinstance(action, dict) and isinstance(action.get("param"), dict):
            if "target" in action["param"]:
                node["target"] = action["param"]["target"]

    has_template = bool(node.get("template"))
    has_target = isinstance(node.get("target"), list) and len(node["target"]) == 4
    if not has_template and not has_target:
        raise CompileError("节点 %s 既无模板也无 target，无法定位点击" % name)
    if not node.get("recognition"):
        node["recognition"] = "TemplateMatch" if has_template else "DirectHit"

    node["action"] = "Click"
    node["max_hit"] = NAV_MAX_HIT
    node["next"] = next_nodes
    return node


def build(pages, edges, nodes, classify):
    """纯函数：同样输入必然产出同样 dict。"""
    compiled = {}
    ambiguous = []
    skipped = []
    missing = []
    conflicts = []

    page_nodes = set()
    if isinstance(classify, dict):
        page_nodes = {name for name in (classify.get("next") or [])}

    for edge in edges:
        frm = edge["from"]
        button = edge["button"]
        to = list(edge.get("to") or [])
        status = edge.get("status", "observed")

        if status not in COMPILABLE:
            skipped.append((frm, button, status))
            continue
        src = nodes.get(button)
        if not src:
            missing.append(button)
            continue

        if edge.get("ambiguous"):
            if len(to) < 2:
                raise CompileError("边 %s/%s 标了 ambiguous 但 to 只有 %d 项" % (frm, button, len(to)))
            route = "ROUTE_AFTER_" + button
            name = "NAV_CLICK_" + button
            for node_name in (route, name):
                if node_name in compiled:
                    conflicts.append(node_name)
            # 只有分类链里存在的页节点可作 next，否则框架拒绝加载整个 bundle
            reachable = ["PAGE_" + page for page in to if "PAGE_" + page in page_nodes]
            compiled[route] = {
                "recognition": "DirectHit",
                "next": reachable + [UNKNOWN_NODE],
            }
            compiled[name] = button_node(name, src, [route])
            ambiguous.append((frm, button, to, name))
            continue

        if len(to) != 1:
            raise CompileError("边 %s/%s 非歧义但 to 有 %d 项" % (frm, button, len(to)))
        name = "NAV_STEP_%s_to_%s" % (frm, to[0])
        if name in compiled:
            conflicts.append(name)
            continue
        compiled[name] = button_node(name, src, [CLASSIFY_ENTRY])

    if missing:
        raise CompileError("以下按钮在 bundle 里找不到节点: " + ", ".join(sorted(set(missing))))
    if conflicts:
        raise CompileError(
            "节点名冲突（同一 from 多个按钮到同一 to，需人工改名）: " + ", ".join(sorted(set(conflicts)))
        )

    # 断言：歧义边不得产出 NAV_STEP_<from>_to_<单页>
    for frm, button, to, name in ambiguous:
        for page in to:
            bad = "NAV_STEP_%s_to_%s" % (frm, page)
            if bad in compiled:
                raise CompileError("歧义边生成了单目标节点 %s" % bad)

    unclassified = []
    if isinstance(classify, dict):
        chain = classify.get("next")
        if not chain:
            raise CompileError("bundle 里没有 %s.next，无法保证导航后可判页" % CLASSIFY_ENTRY)
        if chain[-1] != UNKNOWN_NODE:
            raise CompileError("%s.next 末尾必须是 %s，实际是 %s" % (CLASSIFY_ENTRY, UNKNOWN_NODE, chain[-1]))
        unclassified = [page for page in pages.get("pages", {})
                        if page != "page_unknown" and "PAGE_" + page not in chain]

    return compiled, skipped, ambiguous, unclassified


def load_proposals(tasks_dir):
    """读 tasks/proposals/*.json，按 id 排序保证确定性。"""
    if not tasks_dir.is_dir():
        return []
    proposals = []
    seen = set()
    for path in sorted(tasks_dir.glob("*.json")):
        data = load_json(path)
        if not isinstance(data, dict):
            raise CompileError("%s 不是 JSON 对象" % path.name)
        task_id = data.get("id") or ""
        if not task_id.startswith("TASK_"):
            raise CompileError("%s 的 id 必须以 TASK_ 开头: %r" % (path.name, task_id))
        if task_id in seen:
            raise CompileError("proposal id 重复: %s" % task_id)
        seen.add(task_id)
        steps = data.get("steps")
        if not isinstance(steps, list) or not steps:
            raise CompileError("%s 没有 steps" % path.name)
        for index, step in enumerate(steps, 1):
            if not isinstance(step, dict):
                raise CompileError("%s 第 %d 步不是对象" % (path.name, index))
            # key 步只发按键，不点节点；其余步骤必须有 node
            if not step.get("node") and step.get("mode") != "key":
                raise CompileError("%s 第 %d 步缺 node" % (path.name, index))
        proposals.append(data)
    return sorted(proposals, key=lambda item: item["id"])


def _proposal_safety_hit(safety, proposal):
    """任务 id / entry / 采纳节点名命中安全清单则返回 (kind, value, why)，否则 None。

    只扫结构字段（node / expect / expect_node / expect_any / exit / empty_check），
    不扫 evidence（其 outcomes 键含 claimed 等会误伤），与 plan.py 的节点扫描同口径。
    """
    texts = [proposal.get("id"), proposal.get("entry")]
    for section in ("steps", "exit"):
        for step in proposal.get(section) or []:
            if isinstance(step, dict):
                for key in ("node", "expect", "expect_node"):
                    if step.get(key):
                        texts.append(step[key])
                for node in (step.get("expect_any") or []):
                    texts.append(node)
    for node in (proposal.get("empty_check") or []):
        texts.append(node)
    return safety.first_hit(texts)


def build_tasks(proposals, reserved_names, safety=None, safety_skipped=None):
    """任务提议 -> TASK_* 节点。只接纳 support / contradict 达标的提议。

    闸门只读 evidence 里的 support / contradict（已是 evidence_since 时间窗内的值，
    即"今天"的有效证据）；evidence_since 仅用于打印，不改变闸门规则。

    M31：过闸门后还要过安全清单（safety，缺省从 config/safety.json 加载）；命中的
    提议绝不写进 alas_nav_tasks.json，并把 (task_id, (kind, value, why)) 记入可选的
    safety_skipped 收集器供 main 打印。缺省参数让既有纯函数单测无需改动。
    """
    if safety is None:
        safety = load_safety()
    compiled = {}
    skipped = []
    compiled_log = []
    for proposal in proposals:
        task_id = proposal["id"]
        evidence = proposal.get("evidence") or {}
        support = int(evidence.get("support") or 0)
        contradict = int(evidence.get("contradict") or 0)
        since = proposal.get("evidence_since")
        if support < TASK_PROMOTE_SUPPORT or contradict > TASK_ALLOWED_CONTRADICT:
            skipped.append((task_id, support, contradict, since))
            continue
        # M31：安全清单是编译期的硬闸门（重构前 compile.py 缺这一层）。
        hit = _proposal_safety_hit(safety, proposal)
        if hit:
            if safety_skipped is not None:
                safety_skipped.append((task_id, hit))
            continue
        if task_id in compiled or task_id in reserved_names:
            raise CompileError("TASK 节点名冲突: %s" % task_id)

        # Maa pipeline 不适合表达多步校验：节点只做占位，steps 放进 attach，
        # 实际执行由 maa_task 读 proposal。这样节点名能在 pipeline 里出现，
        # 又不会让框架把它当普通单步任务跑。
        attach = {
            "entry": proposal.get("entry"),
            "success_outcome": proposal.get("success_outcome"),
            "steps": proposal.get("steps"),
            "exit": proposal.get("exit") or [],
            "empty_check": proposal.get("empty_check") or [],
            "empty_reason": proposal.get("empty_reason"),
            "evidence": {
                "support": support,
                "contradict": contradict,
                "support_total": evidence.get("support_total"),
                "contradict_total": evidence.get("contradict_total"),
                "outcomes": evidence.get("outcomes"),
                "last_ok": evidence.get("last_ok"),
                "last_claimed": evidence.get("last_claimed"),
                "since": since,
            },
            "proposal": "tasks/proposals/%s.json" % task_id,
        }
        compiled[task_id] = {
            "recognition": "DirectHit",
            "action": "DoNothing",
            "attach": attach,
        }
        compiled_log.append((task_id, support, contradict, since))
    return compiled, skipped, compiled_log


def build_index(tasks, tasks_bytes):
    """已编译任务的扁平预索引，减少 maa_task 重复读取/解析 proposals。

    tasks_bytes 是 alas_nav_tasks.json 的落盘字节；source_sha256 用它算，运行时
    maa_task 对同一个文件算 SHA256 后比对，不一致即回退 proposal（fail-safe）。
    tasks[id] 直接取该 TASK_* 节点的 attach 对象（内容等价于 proposal 的执行字段），
    用 sorted 保证遍历顺序固定。纯函数、确定性。
    """
    return {
        "schema": TASKS_INDEX_SCHEMA,
        "source_sha256": hashlib.sha256(tasks_bytes).hexdigest(),
        "tasks": {task_id: tasks[task_id]["attach"] for task_id in sorted(tasks)},
    }


def serialise(payload):
    return json.dumps(payload, ensure_ascii=False, indent=4) + "\n"


def main():
    parser = argparse.ArgumentParser(description="L1 图 -> L2 pipeline")
    parser.add_argument("--graph", default=str(DEFAULT_GRAPH))
    parser.add_argument("--tasks", default=str(DEFAULT_TASKS))
    parser.add_argument("--out", default=str(DEFAULT_OUT))
    parser.add_argument("--name", default=SELF_OUTPUT)
    parser.add_argument("--check", action="store_true", help="只校验不写文件")
    args = parser.parse_args()

    graph_dir = Path(args.graph)
    pipeline_dir = Path(args.out) / "pipeline"
    if not pipeline_dir.is_dir():
        raise SystemExit("找不到 pipeline 目录: %s" % pipeline_dir)

    pages = load_json(graph_dir / "pages.json")
    edges = load_json(graph_dir / "edges.json").get("edges", [])
    nodes = load_bundle(pipeline_dir)
    classify = nodes.get(CLASSIFY_ENTRY)
    if classify is None:
        classify_path = pipeline_dir / "alas_nav_classify.json"
        classify = load_json(classify_path) if classify_path.exists() else None

    compiled, skipped, ambiguous, unclassified = build(pages, edges, nodes, classify)

    proposals = load_proposals(Path(args.tasks))
    safety = load_safety()
    safety_skipped = []
    tasks, task_skipped, task_compiled = build_tasks(
        proposals, set(compiled) | set(nodes), safety=safety,
        safety_skipped=safety_skipped)

    # 断言：同样输入两次编译字节级一致
    again, _, _, _ = build(pages, edges, nodes, classify)
    if serialise(again) != serialise(compiled):
        raise SystemExit("编译不确定：两次结果不同")
    tasks_text = serialise(tasks)
    tasks_bytes = tasks_text.encode("utf-8")
    again_tasks, _, _ = build_tasks(
        proposals, set(compiled) | set(nodes), safety=safety)
    if serialise(again_tasks) != tasks_text:
        raise SystemExit("任务编译不确定：两次结果不同")

    # 索引同样两次生成字节一致：source_sha256 取自确定性 tasks_bytes。
    index = build_index(tasks, tasks_bytes)
    index_text = serialise(index)
    index_bytes = index_text.encode("utf-8")
    again_index = build_index(again_tasks, serialise(again_tasks).encode("utf-8"))
    if serialise(again_index) != index_text:
        raise SystemExit("任务索引编译不确定：两次结果不同")

    print("edges %d / 编译 %d 节点 / 歧义 %d / 跳过 %d"
          % (len(edges), len(compiled), len(ambiguous), len(skipped)))
    print("tasks %d / 编译 %d 节点 / 未达标 %d"
          % (len(proposals), len(tasks), len(task_skipped)))
    for task_id, support, contradict, since in task_compiled:
        since_note = "" if since is None else "（窗口自 %s）" % since
        print("  采纳 %-24s support=%d contradict=%d%s"
              % (task_id, support, contradict, since_note))
    for task_id, support, contradict, since in task_skipped:
        since_note = "" if since is None else "（窗口自 %s）" % since
        print("  跳过 %-24s support=%d contradict=%d（需 support>=%d, contradict=%d）%s"
              % (task_id, support, contradict, TASK_PROMOTE_SUPPORT, TASK_ALLOWED_CONTRADICT,
                 since_note))
    for task_id, hit in safety_skipped:
        print("  安全跳过 %-21s 命中 %s=%s（原因：%s）"
              % (task_id, hit[0], hit[1], hit[2]))
    if unclassified:
        head = ", ".join(unclassified[:6])
        more = "" if len(unclassified) <= 6 else " 等 %d 页" % len(unclassified)
        print("  提示: %d 页不在分类链里，导航到它们判不出结果: %s%s"
              % (len(unclassified), head, more))
    for frm, button, to, name in ambiguous:
        print("  歧义 %-24s %-46s -> %s => %s" % (frm, button, ",".join(to), name))
    if skipped:
        print("  跳过 %d 条（状态不可编译）" % len(skipped))

    if args.check:
        print("check only, not written")
        return 0

    target = pipeline_dir / args.name
    text = serialise(compiled)
    if target.exists() and target.read_text(encoding="utf-8") == text:
        print("unchanged: %s" % target)
    else:
        target.write_text(text, encoding="utf-8")
        print("written: %s" % target)

    # 两个任务产物都用二进制写：保证 alas_nav_tasks.json 的落盘字节与
    # source_sha256 的输入字节完全一致（不受 Windows 文本模式 CRLF 转换影响）。
    tasks_target = pipeline_dir / TASKS_OUTPUT
    if tasks_target.exists() and tasks_target.read_bytes() == tasks_bytes:
        print("unchanged: %s" % tasks_target)
    else:
        tasks_target.write_bytes(tasks_bytes)
        print("written: %s" % tasks_target)

    # 索引不进 pipeline/：MaaFramework 会把 pipeline/*.json 全当节点文件加载，
    # {schema,tasks} 扁平索引不是节点文件，会让整个资源包加载失败。索引写到 out 根。
    index_target = pipeline_dir.parent / TASKS_INDEX_OUTPUT
    # 旧版误写在 pipeline/ 的残留同样会炸 bundle，编译时清掉（只删这一个文件）。
    legacy_index = pipeline_dir / TASKS_INDEX_OUTPUT
    if legacy_index.exists():
        legacy_index.unlink()
        print("cleaned legacy: %s" % legacy_index)
    if index_target.exists() and index_target.read_bytes() == index_bytes:
        print("unchanged: %s" % index_target)
    else:
        index_target.write_bytes(index_bytes)
        print("written: %s" % index_target)
    return 0


if __name__ == "__main__":
    sys.exit(main())
