#!/usr/bin/env python3
"""JIT-6：高频用法速查数据文件生成器（只读 L0 / 编译产物，不连设备）。

「JIT 的另一种表达」不是加速缓存，而是把平时最常用的调用直接固化成一份**自解释的
数据文件**：文件头写清用途 / 调用方式 / 统计口径 / 安全边界，正文按 L0 trace 的真实
调用次数排序，人和 agent 打开就能照抄 ``call`` 字段发起调用。

统计口径（固定，勿改）：
  - 只扫 ``episodes/ep_*/trace.jsonl``（仓库根 ``episodes/``，日期覆盖
    2026-11-13..2026-11-16；``maa-alas/episodes`` 与 ``maa-mcp/episodes`` 是
    2026-11-12 的旧采集、只有 click 行，不计入，否则 first_seen 会退化到 11-12）。
  - 每行 ``action.op == "task"`` 且 ``action.task`` 为非空字符串，才算一条；取
    ``action.task``（不是 ``action.id``，也不是 ``d.id``）；**一条 trace 行算一次**。
  - ``action.task`` 缺失 / 为空的行是干扰项，直接跳过（既不计次数也不进 distinct）。

确定性：不写时间戳；``entries`` 按 (count 降序, id 升序) 排序；``plans`` 按 id 升序；
``json.dumps`` 固定 ``indent=4 / ensure_ascii=False``；同样输入两次 build 字节一致。

用法（仓库根执行）：
  python maa-alas/usage.py                    # 默认 build：扫描 + 写产物 + 打印摘要
  python maa-alas/usage.py build --top 20    # 显式 build，--top 默认 20 / 上限 100
  python maa-alas/usage.py --check           # 只校验不写盘：产物最新退出 0，否则 1（可进 CI）
  python maa-alas/usage.py --json            # 把摘要以 JSON 打到 stdout，不写盘
  python maa-alas/cli.py usage --check       # 统一入口，--check 透传

产物位置 ``maa-alas/usage/frequent-tasks.json``，**绝不**放进
``tools/alas2maa/out/pipeline/``（那里每个 JSON 都会被 MaaFramework 当节点加载）。
"""

import argparse
import json
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent          # maa-alas/
PROJECT = ROOT.parent                          # 仓库根
if str(ROOT) not in sys.path:
    sys.path.insert(0, str(ROOT))

# M31：blocked 判定读安全清单（唯一真相），与 plan / lint / compile 同源。
from safety import load as load_safety  # noqa: E402

_SAFETY = load_safety()

DEFAULT_EPISODES = PROJECT / "episodes"
DEFAULT_PROPOSALS = ROOT / "tasks" / "proposals"
DEFAULT_PLANS = PROJECT / "plans"
DEFAULT_COMPILED = PROJECT / "tools" / "alas2maa" / "out" / "pipeline" / "alas_nav_tasks.json"
DEFAULT_OUTPUT = ROOT / "usage" / "frequent-tasks.json"

DEFAULT_TOP = 20
MAX_TOP = 100

# 文件头自解释字段（核心：打开就能看懂用途、怎么调、怎么统计、安全边界）。
SCHEMA = 1
FILE_PURPOSE = "高频调用速查表：按 L0 trace 真实调用次数排序，供人/agent 直接照抄调用；本文件由 python maa-alas/usage.py 生成，勿手改"
GENERATED_BY = "python maa-alas/usage.py build"
HOW_TO_CALL = 'maa_task {"id": "<id>"} 或 maa_plan {"plan_id": "<id>"}'
COUNTING_RULE = 'episodes/ep_*/trace.jsonl 中 action.op=="task" 的 action.task 计数；一条 trace 行算一次'
SAFETY = "blocked=true 的条目只用于统计展示，禁止调用（邮件/购买类）；本文件不是授权"
PLANS_NOTE = "计划没有 trace 频次，按目录列出"
BLOCKED_CALL = "（禁止调用，仅统计）"
NO_PROPOSAL = "（无 proposal）"

CALL_TASK = 'maa_task {"id": "%s"}'
CALL_PLAN = 'maa_plan {"plan_id": "%s"}'


def clamp_top(value):
    """把 --top 收敛到 1..MAX_TOP，非法值回落到 DEFAULT_TOP。"""
    try:
        n = int(value)
    except (TypeError, ValueError):
        n = DEFAULT_TOP
    return max(1, min(n, MAX_TOP))


def _date_from_name(episode_name):
    """从 ``ep_YYYYMMDD_HHMMSS...`` 目录名兜底取日期；取不到返回 None。"""
    m = re.match(r"ep_(\d{4})(\d{2})(\d{2})_", episode_name or "")
    if m:
        return "%s-%s-%s" % (m.group(1), m.group(2), m.group(3))
    return None


def scan_episodes(episodes_root):
    """扫 ``ep_*/trace.jsonl``，返回 (counts, date_by_id, episode_count)。

    counts: {task_id: 次数}；date_by_id: {task_id: [YYYY-MM-DD, ...]}；
    episode_count: 扫到的 trace 文件数（含只有 click 行、零 task 调用的 episode）。
    """
    counts = {}
    date_by_id = {}
    root = Path(episodes_root)
    files = sorted(root.glob("ep_*/trace.jsonl")) if root.exists() else []
    for trace in files:
        file_date = _date_from_name(trace.parent.name)
        try:
            lines = trace.read_text(encoding="utf-8").splitlines()
        except OSError:
            continue
        for line in lines:
            line = line.strip()
            if not line:
                continue
            try:
                d = json.loads(line)
            except (ValueError, TypeError):
                continue
            if not isinstance(d, dict):
                continue
            action = d.get("action")
            if not isinstance(action, dict) or action.get("op") != "task":
                continue
            tid = action.get("task")
            # action.task 缺失 / 非字符串 / 空串：干扰项，跳过。
            if not isinstance(tid, str) or not tid:
                continue
            counts[tid] = counts.get(tid, 0) + 1
            t = d.get("t")
            date = t[:10] if isinstance(t, str) and len(t) >= 10 else file_date
            if date:
                date_by_id.setdefault(tid, []).append(date)
    return counts, date_by_id, len(files)


def load_proposals(proposals_dir):
    """读 proposals/*.json，构建 id -> proposal 映射；不存在返回空。"""
    out = {}
    pdir = Path(proposals_dir)
    if not pdir.exists():
        return out
    for path in sorted(pdir.glob("*.json")):
        try:
            data = json.loads(path.read_text(encoding="utf-8"))
        except (OSError, ValueError):
            continue
        if isinstance(data, dict) and isinstance(data.get("id"), str):
            out[data["id"]] = data
    return out


def load_compiled(compiled_file):
    """读 alas_nav_tasks.json 的键集合；文件缺失 / 损坏返回空集合。"""
    path = Path(compiled_file)
    if not path.exists():
        return set()
    try:
        data = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, ValueError):
        return set()
    return set(data.keys()) if isinstance(data, dict) else set()


def load_plans(plans_root):
    """从 plans/**/*.json 列出可用计划；按 id 去重、排序，返回 items 列表。

    跳过以 '.' 开头的台账文件；既接受单个 plan 对象，也接受 ``{"plans": [...]}``
    容器。计划没有 trace 频次，纯粹按目录列出。
    """
    proot = Path(plans_root)
    if not proot.exists():
        return []
    by_id = {}
    for path in sorted(proot.rglob("*.json")):
        if path.name.startswith("."):
            continue
        try:
            data = json.loads(path.read_text(encoding="utf-8"))
        except (OSError, ValueError):
            continue
        candidates = []
        if isinstance(data, dict) and isinstance(data.get("plans"), list):
            candidates = data["plans"]
        elif isinstance(data, dict):
            candidates = [data]
        for plan in candidates:
            if not isinstance(plan, dict):
                continue
            pid = plan.get("id")
            if not isinstance(pid, str) or not pid:
                continue
            title = plan.get("title")
            steps = plan.get("steps")
            by_id[pid] = {
                "id": pid,
                "title": title if isinstance(title, str) else "",
                "steps": len(steps) if isinstance(steps, list) else 0,
                "call": CALL_PLAN % pid,
            }
    return [by_id[k] for k in sorted(by_id)]


def blocked_info(task_id):
    """命中安全清单的 disabled 条目 -> (True, 该条 why)；否则 (False, None)。

    检查顺序保持重构前口径：先精确 tasks，再 token 子串。
    """
    hit = _SAFETY.hit(task_id, kinds=("tasks", "tokens"))
    if hit:
        return True, hit[2]
    return False, None


def _purpose(proposal):
    """从 proposal 的 steps[].intent / success_outcome 组合出一句话。

    优先取带 ``goal: true`` 的步骤意图（最能代表任务目标），退到最后一个有意图的
    步骤；proposal 不存在返回 ``（无 proposal）``。
    """
    if proposal is None:
        return NO_PROPOSAL
    steps = proposal.get("steps") or []
    goal_intent = None
    for step in steps:
        if isinstance(step, dict) and step.get("goal") and step.get("intent"):
            goal_intent = step["intent"]
            break
    if goal_intent is None:
        for step in reversed(steps):
            if isinstance(step, dict) and step.get("intent"):
                goal_intent = step["intent"]
                break
    outcome = proposal.get("success_outcome") or "未标注"
    if goal_intent:
        return "%s（成功结果：%s）" % (goal_intent, outcome)
    return "成功结果：%s" % outcome


def build_payload(ctx):
    """按 ctx（各路径 + top）构造完整产物字典（纯函数，不写盘）。"""
    counts, date_by_id, episode_count = scan_episodes(ctx["episodes"])
    total = sum(counts.values())
    proposals = load_proposals(ctx["proposals"])
    compiled = load_compiled(ctx["compiled"])
    plans = load_plans(ctx["plans"])
    top = ctx["top"]

    all_dates = [d for ds in date_by_id.values() for d in ds]
    first_seen = min(all_dates) if all_dates else None
    last_seen = max(all_dates) if all_dates else None

    ordered = sorted(counts.items(), key=lambda kv: (-kv[1], kv[0]))
    entries = []
    for rank, (tid, count) in enumerate(ordered[:top], 1):
        blocked, reason = blocked_info(tid)
        ds = date_by_id.get(tid) or []
        entries.append({
            "rank": rank,
            "id": tid,
            "kind": "task",
            "count": count,
            "share": round(count / total, 4) if total else 0.0,
            "first_seen": min(ds) if ds else None,
            "last_seen": max(ds) if ds else None,
            "purpose": _purpose(proposals.get(tid)),
            "call": BLOCKED_CALL if blocked else CALL_TASK % tid,
            "compiled": tid in compiled,
            "blocked": blocked,
            "blocked_reason": reason,
        })

    return {
        "schema": SCHEMA,
        "file_purpose": FILE_PURPOSE,
        "generated_by": GENERATED_BY,
        "how_to_call": HOW_TO_CALL,
        "counting_rule": COUNTING_RULE,
        "source": {
            "episodes": episode_count,
            "task_calls": total,
            "distinct_tasks": len(counts),
            "first_seen": first_seen,
            "last_seen": last_seen,
            "top": top,
        },
        "safety": SAFETY,
        "entries": entries,
        "plans": {
            "note": PLANS_NOTE,
            "items": plans,
        },
    }


def serialise(payload):
    """确定性序列化：无时间戳，固定缩进，末尾单换行。"""
    return json.dumps(payload, ensure_ascii=False, indent=4) + "\n"


def generate(ctx):
    """返回 (text, payload)；text 为待落盘的 UTF-8 文本内容。"""
    payload = build_payload(ctx)
    return serialise(payload), payload


def cmd_build(ctx):
    text, payload = generate(ctx)
    out = Path(ctx["out"])
    encoded = text.encode("utf-8")
    out.parent.mkdir(parents=True, exist_ok=True)
    if out.exists() and out.read_bytes() == encoded:
        print("unchanged: %s" % out)
    else:
        out.write_bytes(encoded)  # 写精确字节，避免 Windows 文本模式把 \n 变 \r\n
        print("written: %s" % out)
    _print_summary(payload, out)
    return 0


def cmd_check(ctx):
    """只校验不写盘：产物逐字节等于应生成内容 -> 0，否则 1。"""
    text, _ = generate(ctx)
    out = Path(ctx["out"])
    encoded = text.encode("utf-8")
    if out.exists() and out.read_bytes() == encoded:
        print("fresh: %s" % out)
        return 0
    print("stale: %s（产物缺失或内容不是最新，请运行 python maa-alas/usage.py 重建）" % out)
    return 1


def cmd_json(ctx):
    """把摘要以 JSON 打到 stdout，不写盘。"""
    _, payload = generate(ctx)
    summary = {
        "source": payload["source"],
        "entries": [
            {"rank": e["rank"], "id": e["id"], "count": e["count"],
             "share": e["share"], "blocked": e["blocked"]}
            for e in payload["entries"]
        ],
        "plans": len(payload["plans"]["items"]),
        "entries_in_file": len(payload["entries"]),
    }
    print(json.dumps(summary, ensure_ascii=False, indent=2))
    return 0


def _print_summary(payload, out):
    src = payload["source"]
    print("高频用法速查表（JIT-6）：episodes=%d task_calls=%d distinct_tasks=%d top=%d first_seen=%s last_seen=%s"
          % (src["episodes"], src["task_calls"], src["distinct_tasks"], src["top"],
             src["first_seen"], src["last_seen"]))
    for e in payload["entries"][:5]:
        flag = " [blocked]" if e["blocked"] else ""
        print("  #%-2d %-28s count=%-4d share=%.4f%s"
              % (e["rank"], e["id"], e["count"], e["share"], flag))
    print("产物: %s" % out)


def make_context(args):
    return {
        "episodes": args.episodes,
        "proposals": args.proposals,
        "plans": args.plans,
        "compiled": args.compiled,
        "out": args.out,
        "top": clamp_top(args.top),
    }


def main(argv=None):
    parser = argparse.ArgumentParser(
        description="JIT-6 高频用法速查数据文件生成器（只读 L0/编译产物，不连设备）")
    parser.add_argument("command", nargs="?", default="build", choices=["build"],
                        help="子命令，默认 build")
    parser.add_argument("--top", type=int, default=DEFAULT_TOP,
                        help="entries 条数，默认 %d，上限 %d" % (DEFAULT_TOP, MAX_TOP))
    parser.add_argument("--check", action="store_true",
                        help="只校验不写盘：产物最新退出 0，否则 1（可进 CI）")
    parser.add_argument("--json", action="store_true", dest="as_json",
                        help="把摘要以 JSON 打到 stdout，不写盘")
    # 路径覆盖：主要供单测用临时 fixture 注入；生产走默认值。
    parser.add_argument("--episodes", default=str(DEFAULT_EPISODES))
    parser.add_argument("--proposals", default=str(DEFAULT_PROPOSALS))
    parser.add_argument("--plans", default=str(DEFAULT_PLANS))
    parser.add_argument("--compiled", default=str(DEFAULT_COMPILED))
    parser.add_argument("--out", default=str(DEFAULT_OUTPUT))
    args = parser.parse_args(argv)

    ctx = make_context(args)
    if args.check:
        return cmd_check(ctx)
    if args.as_json:
        return cmd_json(ctx)
    return cmd_build(ctx)


if __name__ == "__main__":
    sys.exit(main())
