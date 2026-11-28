#!/usr/bin/env python3
"""M8/M9 用户意图层：把「经验证的 plan」编译成顺序执行计划。

本模块只做「用户意图 -> 顺序执行计划」这一层，不改动既有的导航/任务机制
（不编辑 C++、不改动 pages/edges/proposal）。它复用 compile.py 的任务闸门，对
plan 里引用的 TASK_* 做和 compile.py 一致的接纳判定。

Plan schema v2（顶层 JSON 对象，键固定为以下五项，多键即拒绝）：
  id      计划唯一标识（字符串，建议 TASK_/PLAN_ 风格，但不强制前缀）
  title   计划标题（字符串）
  created 创建日期，格式 YYYY-MM-DD（字符串）
  entry   起始页名（字符串），必须存在于 graph/pages.json
  steps   步骤数组（至少一项），按顺序执行

每个 step（对象，键固定为以下七项，多键即拒绝）：
  kind            "task" 或 "goto"
  ref             若 kind=task 则为 TASK_*（须存在于 tasks/proposals 且过闸门）；
                  若 kind=goto 则为 page_*（须存在于 graph/pages.json）
  optional        布尔，默认 false；为 true 时单步失败不计入阻断（仍受 on_fail 约束）
  on_fail         "stop"（默认）/ "skip" / "home"，定义该步失败时的处置
  expect_outcome  v2：reached（默认）/ claimed / empty，该步算成功的 outcome
  repeat          v2：1..5（默认 1），最多尝试次数；empty 或硬失败提前停
  once_per_day    v2：布尔（默认 false），同一天成功过即跳过（需台账）

v1 计划不需要写任何 v2 字段，缺省值等于 v1 行为，仍可编译与执行。

安全规则（强制执行，违反即拒绝）：
  - task 引用必须存在于 maa-alas/tasks/proposals，且通过 compile.py 闸门
    （evidence.support >= 3 且 contradict == 0）
  - goto 引用必须存在于 graph/pages.json
  - 拒绝安全清单（config/safety.json，M31）里 disabled=true 的 id / entry / ref：
    当前等价于禁止 TASK_MAIL_CLAIM_ALL、page_mail，以及任何含 purchase / buy / mail
    的 id、entry 或 ref（大小写不敏感）；M10 起领取类（claim/receive/confirm，不含邮件）
    与出击/战斗已获授权。
  - 拒绝未知键、缺少 entry、重复 id
  - 输出确定性：同样输入两次编译字节级一致（无时间戳，plans 按键排序）

用法：
  python plan.py --plan plans/today.example.json --check     # 只校验不写
  python plan.py --plan plans/today.example.json             # 编译落盘
  python plan.py --plan plans/today.example.json --simulate  # M29 离线模拟（只读）
  python plan.py --plan plans/ --tasks maa-alas/tasks/proposals

默认输出：tools/alas2maa/out/plans/alas_nav_plans.json（--out 可改基准目录）。
编译时若发现旧版误写在 tools/alas2maa/out/pipeline/alas_nav_plans.json，会删除之，
因为 MaaFramework 会把该目录下每个 JSON 当作 pipeline 节点解析，plans 文档会破坏
整个资源 bundle 的加载。
"""

import argparse
import datetime
import json
import os
import sys
from collections import deque
from pathlib import Path

ROOT = Path(__file__).resolve().parent
if str(ROOT) not in sys.path:
    sys.path.insert(0, str(ROOT))

# 复用 compile.py 的任务闸门，保证与既有编译逻辑完全一致。
from compile import (  # noqa: E402
    TASK_PROMOTE_SUPPORT,
    TASK_ALLOWED_CONTRADICT,
    CompileError,
    load_proposals,
)
# M31：禁止项从 config/safety.json 读（唯一真相），不再硬编码常量。
from safety import load as load_safety  # noqa: E402

_SAFETY = load_safety()

DEFAULT_GRAPH = ROOT / "graph"
DEFAULT_TASKS = ROOT / "tasks" / "proposals"
# 基准输出目录（--out 可覆盖）。计划文档写到 <out>/plans/，绝不进 <out>/pipeline/，
# 否则 MaaFramework 会把 plans 文档当成 pipeline 节点解析，导致整个 bundle 加载失败。
DEFAULT_OUT = ROOT.parent / "tools" / "alas2maa" / "out"
OUTPUT_NAME = "alas_nav_plans.json"
PLANS_SUBDIR = "plans"
PIPELINE_SUBDIR = "pipeline"

PLAN_SCHEMA = 2

# 顶层与 step 的允许键（白名单，多余即拒绝）。
TOP_KEYS = ("id", "title", "created", "entry", "steps")
STEP_KEYS = ("kind", "ref", "optional", "on_fail",
             "expect_outcome", "repeat", "once_per_day")
KINDS = ("task", "goto")
ON_FAILS = ("stop", "skip", "home")
# v2 新增的 step 字段；补这些字段不算“计划内容变更”。
V2_STEP_KEYS = ("expect_outcome", "repeat", "once_per_day")
# v2：一步算成功的 outcome 取值；repeat 的合法上限。
EXPECT_OUTCOMES = ("reached", "claimed", "empty")
REPEAT_MIN = 1
REPEAT_MAX = 5

# once_per_day 台账：默认放 <计划目录>/ledger/，不落 plans/ 根目录（根目录被 glob 当计划扫）。
LEDGER_SUBDIR = "ledger"
LEDGER_NAME = ".plan-ledger.json"
LEDGER_SCHEMA = 1

# 禁止项见 config/safety.json（M31）：_SAFETY.tokens / .pages / .tasks 只含 disabled=true。
# M10 口径不变：领取（claim/receive/confirm）与出击已授权，邮件与购买类仍禁。

class PlanError(Exception):
    """plan 校验/编译失败。"""


def load_json(path):
    return json.loads(path.read_text(encoding="utf-8"))


def load_pages(graph_dir):
    """返回 page 名集合（含 alias 目标）。"""
    data = load_json(Path(graph_dir) / "pages.json")
    pages = data.get("pages", {})
    names = set(pages.keys())
    for info in pages.values():
        alias = info.get("alias_of")
        if alias:
            names.add(alias)
    return names


def load_proposal_index(tasks_dir):
    """读 proposals 并构建 id -> proposal 映射，同时记录过闸门的集合。"""
    proposals = load_proposals(Path(tasks_dir))
    by_id = {}
    gated = set()
    for proposal in proposals:
        task_id = proposal["id"]
        by_id[task_id] = proposal
        evidence = proposal.get("evidence") or {}
        support = int(evidence.get("support") or 0)
        contradict = int(evidence.get("contradict") or 0)
        if support >= TASK_PROMOTE_SUPPORT and contradict <= TASK_ALLOWED_CONTRADICT:
            gated.add(task_id)
    return by_id, gated


def _has_forbidden(text, kinds=("tokens",)):
    """命中安全清单则返回 (kind, value, why)，否则 None。

    默认只查 tokens，与重构前的 FORBIDDEN_TOKENS 子串口径完全一致。
    """
    return _SAFETY.hit(text, kinds=kinds)


def _node_has_forbidden(proposal):
    """扫描提案的节点名与 expect 页，返回首个命中的 (kind, value, why)；无则 None。

    只扫结构字段（node / expect / expect_node / expect_any / exit / empty_check），
    不扫 evidence（其 outcomes 键含 claimed 等会误伤）。用于拦截改名后的
    purchase-like 任务（如节点 ALAS_UI_FAKE_PURCHASE）。
    """
    candidates = []
    for step in proposal.get("steps") or []:
        if isinstance(step, dict):
            for key in ("node", "expect", "expect_node"):
                if step.get(key):
                    candidates.append(step[key])
            for node in (step.get("expect_any") or []):
                candidates.append(node)
    for step in proposal.get("exit") or []:
        if isinstance(step, dict):
            for key in ("node", "expect", "expect_node"):
                if step.get(key):
                    candidates.append(step[key])
    for node in (proposal.get("empty_check") or []):
        candidates.append(node)
    return _SAFETY.first_hit(candidates, kinds=("tokens",))


def load_compiled_tasks(out_dir):
    """读 out/pipeline/alas_nav_tasks.json 的已编译任务集合；文件缺失返回 None。"""
    path = Path(out_dir) / "pipeline" / "alas_nav_tasks.json"
    if not path.exists():
        return None
    try:
        data = load_json(path)
    except (json.JSONDecodeError, OSError):
        return None
    if isinstance(data, dict):
        return set(data.keys())
    return set()


def _check_created(value):
    import re
    if not isinstance(value, str) or not re.fullmatch(r"\d{4}-\d{2}-\d{2}", value):
        raise PlanError("created 必须是 YYYY-MM-DD 格式: %r" % (value,))


def today_iso():
    """返回当天本地日期（YYYY-MM-DD），台账按它分天。"""
    return datetime.date.today().isoformat()


def ledger_default_path(plan_file):
    """台账放在计划目录的 ledger 子目录，避免被 glob("*.json") 当计划解析。"""
    return Path(plan_file).resolve().parent / LEDGER_SUBDIR / LEDGER_NAME


def ledger_key(date, plan_id, index, ref):
    """台账键 = date（本地时区）+ plan id + step index + ref（四段用 | 连接）。"""
    return "%s|%s|%d|%s" % (date, plan_id, index, ref)


def ledger_load(path):
    """读台账；文件缺失返回空台账，内容损坏则 fail-closed 抛 PlanError。"""
    entries = {}
    p = Path(path)
    if not p.exists():
        return entries
    try:
        data = load_json(p)
    except (json.JSONDecodeError, OSError) as exc:
        # fail-closed：损坏的台账不能被当成“今天什么都没做”，否则会重复执行。
        raise PlanError("台账损坏，拒绝继续: %s（%s）" % (p, exc))
    if not isinstance(data, dict) or not isinstance(data.get("entries"), dict):
        raise PlanError("台账结构非法，拒绝继续: %s" % p)
    for key, value in data["entries"].items():
        if not isinstance(value, dict):
            raise PlanError("台账条目非法，拒绝继续: %s -> %r" % (key, value))
        entries[key] = value
    return entries


def ledger_save(path, entries):
    """原子写：先写临时文件再 os.replace，避免半截台账。"""
    p = Path(path)
    p.parent.mkdir(parents=True, exist_ok=True)
    ordered = {key: entries[key] for key in sorted(entries)}
    text = json.dumps({"schema": LEDGER_SCHEMA, "entries": ordered},
                      ensure_ascii=False, indent=4) + "\n"
    tmp = p.with_name(p.name + ".tmp")
    tmp.write_text(text, encoding="utf-8")
    os.replace(str(tmp), str(p))


def ledger_should_skip(entries, date, plan_id, index, step):
    """once_per_day 且当天已记录过该步 -> True（优先于 repeat，直接跳过）。"""
    if not step.get("once_per_day"):
        return False
    return ledger_key(date, plan_id, index, step.get("ref")) in entries


def ledger_record(entries, date, plan_id, index, step, outcome):
    """只有 outcome 命中 expect_outcome、且 empty 不算完成，才写台账。"""
    if not step.get("once_per_day"):
        return False
    # empty 表示“本来就没有可做的事”，不算完成，不落台账。
    if outcome == "empty":
        return False
    if outcome != step.get("expect_outcome", "reached"):
        return False
    entries[ledger_key(date, plan_id, index, step.get("ref"))] = {"outcome": outcome}
    return True


def normalize_step(step, index):
    if not isinstance(step, dict):
        raise PlanError("steps[%d] 不是对象" % index)
    extra = set(step.keys()) - set(STEP_KEYS)
    if extra:
        raise PlanError("steps[%d] 含未知键: %s" % (index, ", ".join(sorted(extra))))
    kind = step.get("kind")
    if kind not in KINDS:
        raise PlanError("steps[%d].kind 必须是 %s，实际 %r" % (index, "/".join(KINDS), kind))
    ref = step.get("ref")
    if not isinstance(ref, str) or not ref:
        raise PlanError("steps[%d].ref 必须是非空字符串" % index)
    # 布尔陷阱：optional 必须是真正的布尔，字符串 "false" 也视为 true。
    optional_raw = step.get("optional", False)
    if not isinstance(optional_raw, bool):
        raise PlanError("steps[%d].optional 必须是布尔（true/false），不能是 %r"
                        % (index, type(optional_raw).__name__))
    on_fail = step.get("on_fail", "stop")
    if not isinstance(on_fail, str) or on_fail not in ON_FAILS:
        raise PlanError("steps[%d].on_fail 必须是 %s，实际 %r"
                        % (index, "/".join(ON_FAILS), on_fail))
    # v2：expect_outcome 必须显式落在允许集合内，避免把 done/completed 写进计划。
    expect_outcome = step.get("expect_outcome", "reached")
    if not isinstance(expect_outcome, str) or expect_outcome not in EXPECT_OUTCOMES:
        raise PlanError("steps[%d].expect_outcome 必须是 %s，实际 %r"
                        % (index, "/".join(EXPECT_OUTCOMES), expect_outcome))
    # v2：repeat 是整数且 1..5；bool 是 int 子类，必须先排除 true/false。
    repeat_raw = step.get("repeat", 1)
    if isinstance(repeat_raw, bool) or not isinstance(repeat_raw, int):
        raise PlanError("steps[%d].repeat 必须是整数 %d..%d，不能是 %r"
                        % (index, REPEAT_MIN, REPEAT_MAX, type(repeat_raw).__name__))
    if repeat_raw < REPEAT_MIN or repeat_raw > REPEAT_MAX:
        raise PlanError("steps[%d].repeat 超出范围 %d..%d: %r"
                        % (index, REPEAT_MIN, REPEAT_MAX, repeat_raw))
    # v2：once_per_day 同样是严格布尔，字符串 "false" 不会被当成假。
    once_raw = step.get("once_per_day", False)
    if not isinstance(once_raw, bool):
        raise PlanError("steps[%d].once_per_day 必须是布尔（true/false），不能是 %r"
                        % (index, type(once_raw).__name__))
    return {
        "kind": kind,
        "ref": ref,
        "optional": optional_raw,
        "on_fail": on_fail,
        "expect_outcome": expect_outcome,
        "repeat": repeat_raw,
        "once_per_day": once_raw,
    }


def validate_plan(plan, page_names, proposal_by_id, gated, compiled_task_ids=None):
    """校验单个 plan，返回规范化后的 plan 字典；失败抛 PlanError。

    compiled_task_ids：已编译进 alas_nav_tasks.json 的任务集合；为 None 时跳过
    成员检查（如 out 目录尚未编译）。非 None 时，task 引用必须为其成员。
    """
    if not isinstance(plan, dict):
        raise PlanError("plan 顶层必须是 JSON 对象")
    extra = set(plan.keys()) - set(TOP_KEYS)
    if extra:
        raise PlanError("plan 含未知键: %s" % ", ".join(sorted(extra)))

    plan_id = plan.get("id")
    if not isinstance(plan_id, str) or not plan_id:
        raise PlanError("id 必须是非空字符串")
    hit = _has_forbidden(plan_id)
    if hit:
        raise PlanError("id 含禁止词 %s（原因：%s）" % (hit[1], hit[2]))

    title = plan.get("title")
    if not isinstance(title, str) or not title:
        raise PlanError("title 必须是非空字符串")

    created = plan.get("created")
    _check_created(created)

    entry = plan.get("entry")
    if not isinstance(entry, str) or not entry:
        raise PlanError("entry 必须是非空字符串")
    if entry not in page_names:
        raise PlanError("entry 不是已知页: %s" % entry)
    if entry in _SAFETY.pages:
        raise PlanError("entry 是被点名禁止的页: %s（原因：%s）"
                        % (entry, _SAFETY.reason_of("pages", entry)))
    hit = _has_forbidden(entry)
    if hit:
        raise PlanError("entry 含禁止词 %s（原因：%s）" % (hit[1], hit[2]))

    steps = plan.get("steps")
    if not isinstance(steps, list) or not steps:
        raise PlanError("steps 必须是非空数组")

    normalized = []
    for index, step in enumerate(steps, 0):
        ns = normalize_step(step, index)
        ref = ns["ref"]
        hit = _has_forbidden(ref)
        if hit:
            raise PlanError("steps[%d].ref 含禁止词 %s（原因：%s）"
                            % (index, hit[1], hit[2]))
        if ref in _SAFETY.tasks:
            raise PlanError("steps[%d].ref 是被点名禁止的任务: %s（原因：%s）"
                            % (index, ref, _SAFETY.reason_of("tasks", ref)))
        if ns["kind"] == "task":
            if not ref.startswith("TASK_"):
                raise PlanError("steps[%d] task 引用必须以 TASK_ 开头: %s" % (index, ref))
            if ref not in proposal_by_id:
                raise PlanError("steps[%d] 未知的 TASK 引用: %s" % (index, ref))
            if ref not in gated:
                ev = proposal_by_id[ref].get("evidence") or {}
                raise PlanError(
                    "steps[%d] TASK 未过闸门: %s（需 support>=%d, contradict<=%d，实际 support=%s contradict=%s）"
                    % (index, ref, TASK_PROMOTE_SUPPORT, TASK_ALLOWED_CONTRADICT,
                       ev.get("support"), ev.get("contradict")))
            # B: 拦截改名后的 claim-like 任务（扫描提案节点名/ expect 页）。
            off = _node_has_forbidden(proposal_by_id[ref])
            if off:
                raise PlanError("steps[%d] 任务 %s 的提案含禁止节点/页: %s（原因：%s）"
                                % (index, ref, off[1], off[2]))
            # B: 必须是已编译成员（在 alas_nav_tasks.json 中），而非仅在 proposals 目录。
            if compiled_task_ids is not None and ref not in compiled_task_ids:
                raise PlanError("steps[%d] 任务 %s 未在 alas_nav_tasks.json 中编译（非已验证成员）"
                                % (index, ref))
        else:  # goto
            if ref not in page_names:
                raise PlanError("steps[%d] 未知的 page 引用: %s" % (index, ref))
            if ref in _SAFETY.pages:
                raise PlanError("steps[%d] page 是被点名禁止的页: %s（原因：%s）"
                                % (index, ref, _SAFETY.reason_of("pages", ref)))
        normalized.append(ns)

    return {
        "id": plan_id,
        "title": title,
        "created": created,
        "entry": entry,
        "steps": normalized,
    }


def collect_plan_files(plan_path):
    """返回计划文件列表；plan_path 可为文件或目录。

    只扫目录一层的 *.json，台账在 <dir>/ledger/ 子目录且文件名以 . 开头，不会被误读。
    这里再显式排除台账名，双保险。
    """
    path = Path(plan_path)
    if path.is_dir():
        return sorted(p for p in path.glob("*.json") if p.name != LEDGER_NAME)
    return [path]


def legacy_view(plan_obj):
    """去掉 v2 专属 step 字段后的视图，用于判定“仅补齐 v2 字段”的兼容变更。"""
    if not isinstance(plan_obj, dict):
        return plan_obj
    view = {key: value for key, value in plan_obj.items() if key != "steps"}
    view["steps"] = [
        {key: value for key, value in step.items() if key not in V2_STEP_KEYS}
        for step in (plan_obj.get("steps") or []) if isinstance(step, dict)
    ]
    return view


def explode_plans(plan_doc, plan_set):
    """--plan-set：从 {"plans": [...]} 容器里取出多个计划；否则原样单个计划。"""
    if not plan_set:
        return [plan_doc]
    if not isinstance(plan_doc, dict):
        raise PlanError("plan-set 顶层必须是对象")
    plans = plan_doc.get("plans")
    if not isinstance(plans, list) or not plans:
        raise PlanError("plan-set 需包含非空 plans 数组")
    return plans


def run(plan_path, graph_dir=DEFAULT_GRAPH, tasks_dir=DEFAULT_TASKS,
        out_dir=DEFAULT_OUT, check=False, plan_set=False):
    """校验并（可选）编译 plan。返回 (accepted_plans, errors)。

    check=True 时不写盘、不报重复 id 冲突，仅做校验。
    plan_set=True 时接受 {"plans": [...]} 多计划容器。
    """
    page_names = load_pages(graph_dir)
    proposal_by_id, gated = load_proposal_index(tasks_dir)
    compiled_task_ids = load_compiled_tasks(out_dir)

    files = collect_plan_files(plan_path)
    if not files:
        raise PlanError("未找到任何 plan 文件: %s" % plan_path)

    accepted = []
    errors = []
    seen_ids = {}
    for path in files:
        try:
            plans = explode_plans(load_json(path), plan_set)
        except PlanError as exc:
            errors.append((path.name, str(exc)))
            continue
        except (json.JSONDecodeError, OSError) as exc:
            errors.append((path.name, "读取/解析失败: %s" % exc))
            continue
        for plan in plans:
            try:
                norm = validate_plan(plan, page_names, proposal_by_id, gated, compiled_task_ids)
            except PlanError as exc:
                errors.append((path.name, str(exc)))
                continue
            if norm["id"] in seen_ids:
                errors.append((path.name, "重复 id: %s（与 %s 冲突）"
                               % (norm["id"], seen_ids[norm["id"]])))
                continue
            seen_ids[norm["id"]] = path.name
            accepted.append(norm)

    if errors:
        return accepted, errors

    payload = build_payload(accepted)

    if check:
        return accepted, errors

    out_dir = Path(out_dir)
    plans_dir = out_dir / PLANS_SUBDIR
    plans_dir.mkdir(parents=True, exist_ok=True)

    # 清理旧版误写进 pipeline 的 plans 文档，避免破坏 bundle 加载（只删这一个文件）。
    legacy = out_dir / PIPELINE_SUBDIR / OUTPUT_NAME
    if legacy.exists():
        legacy.unlink()
        print("cleaned legacy: %s" % legacy)

    target = plans_dir / OUTPUT_NAME
    existing = {}
    if target.exists():
        try:
            existing = load_json(target).get("plans", {})
        except (json.JSONDecodeError, OSError):
            existing = {}
    merged = dict(existing)
    for norm in accepted:
        if norm["id"] in merged and merged[norm["id"]] != norm:
            # 兼容 v1 -> v2：只补 expect_outcome/repeat/once_per_day 视为允许的变更。
            if legacy_view(merged[norm["id"]]) == legacy_view(norm):
                print("upgraded: %s（仅补齐 v2 字段）" % norm["id"])
            else:
                raise PlanError("输出已存在不同内容的同 id 计划: %s（如确需覆盖，先删除该 id 后重编译）"
                                % norm["id"])
        merged[norm["id"]] = norm

    ordered = {key: merged[key] for key in sorted(merged)}
    payload = {"schema": PLAN_SCHEMA, "plans": ordered}
    text = serialise(payload)
    if target.exists() and target.read_text(encoding="utf-8") == text:
        print("unchanged: %s" % target)
    else:
        target.write_text(text, encoding="utf-8")
        print("written: %s" % target)
    return accepted, errors


def build_payload(plans):
    return {"schema": PLAN_SCHEMA, "plans": {p["id"]: p for p in plans}}


def serialise(payload):
    return json.dumps(payload, ensure_ascii=False, indent=4) + "\n"


# ---------------------------------------------------------------------------
# M29：离线计划模拟（source-only，不连设备、不写任何文件）
# ---------------------------------------------------------------------------

def _is_page(value):
    return isinstance(value, str) and value.startswith("page_")


def load_graph(graph_dir):
    """只读加载 L1 图，返回 (adjacency, canonical)。

    - adjacency 只收「单义边」（ambiguous:false 且 to 恰有一个落点），与
      coverage.py 的可达性口径一致；歧义边落点由当期活动决定，不算稳定路径。
    - canonical 把 pages.json 的 alias_of 别名折到代表页（page_main -> page_main_white
      等），对齐 maa_goto「落点与目标在同一别名组即算到达」的判定。
    """
    pages = load_json(Path(graph_dir) / "pages.json").get("pages") or {}
    alias = {}
    for name, info in pages.items():
        if isinstance(info, dict) and info.get("alias_of"):
            alias[name] = info["alias_of"]

    def canonical(page):
        seen = set()
        while page in alias and page not in seen:
            seen.add(page)
            page = alias[page]
        return page

    adjacency = {}
    edges = load_json(Path(graph_dir) / "edges.json").get("edges") or []
    for edge in edges:
        if not isinstance(edge, dict):
            continue
        to = edge.get("to") or []
        src = edge.get("from")
        if (edge.get("ambiguous") is False and len(to) == 1
                and _is_page(src) and _is_page(to[0])):
            adjacency.setdefault(canonical(src), set()).add(canonical(to[0]))
    return adjacency, canonical


def bfs_route(adjacency, canonical, src, dst):
    """从 src 到 dst 的最短边数（BFS，确定性）；同页 0，无路返回 None。"""
    if not _is_page(src) or not _is_page(dst):
        return None
    start, goal = canonical(src), canonical(dst)
    if start == goal:
        return 0
    queue = deque([(start, 0)])
    seen = {start}
    while queue:
        page, depth = queue.popleft()
        for nxt in sorted(adjacency.get(page, ())):
            if nxt in seen:
                continue
            if nxt == goal:
                return depth + 1
            seen.add(nxt)
            queue.append((nxt, depth + 1))
    return None


def task_landing(proposal):
    """任务的落点页：steps 里最后一步的 expect（无则退到 exit 的 expect）；
    仍取不到页面时用 success_outcome 兜底（字面口径，通常是 outcome 标签而非页名）。"""
    for section in ("steps", "exit"):
        for step in reversed(proposal.get(section) or []):
            if isinstance(step, dict) and _is_page(step.get("expect")):
                return step["expect"]
    return proposal.get("success_outcome")


def simulate_plan(plan, proposal_by_id, compiled_ids, adjacency, canonical):
    """模拟单个 plan 的逐步落点，返回 (simulated, issues, unreachable)。

    current 从上一步的落点接着走；goto 的 route_steps 是「current -> 目标页」的
    BFS 边数，task 的 route_steps 是「current -> 任务 entry」的 BFS 边数
    （entry 等于 current 时为 0），随后任务内部的 steps 把落点带到 to。
    optional / on_fail / once_per_day 只回显，不改变模拟结果。
    """
    current = plan.get("entry")
    simulated, issues, unreachable = [], [], []
    for index, raw in enumerate(plan.get("steps") or []):
        step = raw if isinstance(raw, dict) else {}
        kind, ref = step.get("kind"), step.get("ref")
        from_page = current
        to_page = None
        route_steps = -1
        if kind == "goto":
            to_page = ref
            length = bfs_route(adjacency, canonical, from_page, to_page)
            if length is None:
                unreachable.append({"index": index, "kind": kind, "ref": ref,
                                    "from": from_page, "to": to_page,
                                    "reason": "no BFS route in edges.json"})
            else:
                route_steps = length
        elif kind == "task":
            proposal = proposal_by_id.get(ref)
            if proposal is None:
                issues.append("steps[%d] 缺失任务提议: %s" % (index, ref))
            else:
                if ref not in compiled_ids:
                    issues.append("steps[%d] 任务未在 alas_nav_tasks.json 中编译: %s"
                                  % (index, ref))
                to_page = task_landing(proposal)
                if not _is_page(to_page):
                    issues.append("steps[%d] 任务 %s 无可用落点页: %r"
                                  % (index, ref, to_page))
                length = bfs_route(adjacency, canonical, from_page,
                                   proposal.get("entry"))
                if length is None:
                    unreachable.append({"index": index, "kind": kind, "ref": ref,
                                        "from": from_page,
                                        "to": proposal.get("entry"),
                                        "reason": "no BFS route to task entry"})
                else:
                    route_steps = length
        else:
            issues.append("steps[%d] 未知 kind: %r" % (index, kind))
        simulated.append({
            "kind": kind,
            "ref": ref,
            "from": from_page,
            "to": to_page,
            "route_steps": route_steps,
            # 以下三个字段只回显，不参与模拟结果。
            "optional": bool(step.get("optional", False)),
            "on_fail": step.get("on_fail", "stop"),
            "once_per_day": bool(step.get("once_per_day", False)),
        })
        if to_page:
            current = to_page
    return simulated, issues, unreachable


def simulate(plan_path, graph_dir=DEFAULT_GRAPH, tasks_dir=DEFAULT_TASKS,
             out_dir=DEFAULT_OUT, plan_set=False):
    """M29 离线模拟：只读，不连设备、不写盘。

    返回 (results, exit_code)。results 每个计划一个对象
    {ok, plan, simulated, issues, unreachable}；--plan-set 多计划时按顺序列出多个
    对象。任一对象有 issue/unreachable 即 exit_code=1。
    """
    try:
        adjacency, canonical = load_graph(graph_dir)
        proposal_by_id, _ = load_proposal_index(tasks_dir)
        compiled_ids = load_compiled_tasks(out_dir)
    except (OSError, json.JSONDecodeError, ValueError, CompileError) as exc:
        return ([{"ok": False, "plan": None, "simulated": [],
                  "issues": ["加载图/提议/编译清单失败: %s" % exc],
                  "unreachable": []}], 1)
    if compiled_ids is None:
        compiled_ids = set()

    files = collect_plan_files(plan_path)
    if not files:
        raise PlanError("未找到任何 plan 文件: %s" % plan_path)

    results = []
    for path in files:
        try:
            plans = explode_plans(load_json(path), plan_set)
        except PlanError as exc:
            results.append({"ok": False, "plan": path.name, "simulated": [],
                            "issues": ["展开失败: %s" % exc], "unreachable": []})
            continue
        except (json.JSONDecodeError, OSError) as exc:
            results.append({"ok": False, "plan": path.name, "simulated": [],
                            "issues": ["读取/解析失败: %s" % exc], "unreachable": []})
            continue
        for plan in plans:
            if not isinstance(plan, dict):
                results.append({"ok": False, "plan": None, "simulated": [],
                                "issues": ["plan 不是对象"], "unreachable": []})
                continue
            simulated, issues, unreachable = simulate_plan(
                plan, proposal_by_id, compiled_ids, adjacency, canonical)
            results.append({
                "ok": not issues and not unreachable,
                "plan": plan.get("id"),
                "simulated": simulated,
                "issues": issues,
                "unreachable": unreachable,
            })
    return results, 1 if any(not r["ok"] for r in results) else 0


def simulate_cli(args):
    """--simulate 的 CLI 入口：逐计划打印 JSON，返回退出码。"""
    try:
        results, exit_code = simulate(args.plan, args.graph, args.tasks, args.out,
                                      plan_set=args.plan_set)
    except PlanError as exc:
        print(json.dumps({"ok": False, "plan": None, "simulated": [],
                          "issues": ["拒绝: %s" % exc], "unreachable": []},
                         ensure_ascii=False, indent=2))
        return 1
    for result in results:
        print(json.dumps(result, ensure_ascii=False, indent=2))
    return exit_code


def main():
    parser = argparse.ArgumentParser(description="M8 plan 校验/编译")
    parser.add_argument("--plan", required=True, help="plan 文件或目录")
    parser.add_argument("--graph", default=str(DEFAULT_GRAPH))
    parser.add_argument("--tasks", default=str(DEFAULT_TASKS))
    parser.add_argument("--out", default=str(DEFAULT_OUT),
                        help="基准输出目录，计划写入 <out>/plans/alas_nav_plans.json")
    parser.add_argument("--check", action="store_true", help="只校验不写文件")
    parser.add_argument("--plan-set", action="store_true",
                        help="按 {\"plans\": [...]} 多计划容器解析（routines.json）")
    parser.add_argument("--simulate", action="store_true",
                        help="M29 离线模拟：只读预测每步落点与 BFS 路线，不连设备、不写盘")
    args = parser.parse_args()

    # --simulate 是独立的只读分支，优先于 --check / 编译，且不触碰既有写盘逻辑。
    if args.simulate:
        return simulate_cli(args)

    try:
        accepted, errors = run(args.plan, args.graph, args.tasks, args.out, args.check,
                               plan_set=args.plan_set)
    except PlanError as exc:
        print("拒绝: %s" % exc)
        return 1

    print("接受 %d 个计划 / 拒绝 %d 个" % (len(accepted), len(errors)))
    for plan in accepted:
        print("  通过 %-28s entry=%-18s steps=%d" % (plan["id"], plan["entry"], len(plan["steps"])))
    for name, reason in errors:
        print("  拒绝 %-28s %s" % (name, reason))
    if args.check:
        print("check only, not written")
    return 1 if errors else 0


if __name__ == "__main__":
    sys.exit(main())
