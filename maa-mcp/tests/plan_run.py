#!/usr/bin/env python3
"""M8/M9 计划顺序执行器：用既有的 maa_goto / maa_task 把 plan 跑成一条执行链。

本脚本只在真机/模拟器上运行（需要 Server 自启动并连接设备）。M8 任务本身不要求
在此环境执行它——这里只交付源码，不在 source-only 验证里调用。

安全约束（硬性）：
  A. 执行前先用 maa-alas/plan.py 的同一套校验器（plan.run(check=True)）校验源 plan；
     任何校验错误都拒绝执行，绝不让编辑过的 plan 绕过闸门。
  B/D. 绝不点 purchase / buy，也绝不执行邮件领取（TASK_MAIL_CLAIM_ALL）；M10 起领取类
     （claim/receive/confirm）与出击/战斗已获授权。单步只报告“到达/领取/空/失败”等 outcome，
     最终统计用 opened/passed，绝不写 done/completed（“到达某页”不等于业务完成）。
  C. on_fail 语义（v1 保留）：
       stop  —— 中断计划，剩余步标记未执行；
       skip  —— 失败后再锚定：先 go_home，若回主界面失败则中断计划，否则继续下一步；
       home  —— 与 skip 同样再锚定（go_home 后若下一步是 task 则先 goto 其 entry），
               二者都是“回到已知锚点”，作为不同取值保留以区分作者意图。
     每步执行前也会先 go_home（home before each step）。

M9 增量（v1 计划行为不变）：
  - outcome 是唯一真值源：缺 outcome 一律记 unknown，绝不由 ok 合成 reached；
    ok 只用于日志展示，不参与成功判定。
  - repeat：最多跑 N 次；命中 expect_outcome 即成功停；empty 提前停且不算完成
    （empty 永远不写台账）；硬失败（failed/blocked/unknown）提前停。
  - expect_outcome 不匹配（含 blocked/unknown）按 on_fail 处理，不算成功。
  - once_per_day：优先于 repeat，今天已完成直接 SKIPPED（不计入 passed）；
    只有 outcome 命中 expect_outcome 才写台账，失败不写。
  - 每步有总预算：次数上限 repeat（<=5）+ 墙钟 STEP_TIME_BUDGET_S，避免无限循环。
  - 台账损坏时 fail-closed：不连设备，直接退出 2。

用法：
  python plan_run.py plans/today.example.json
  python plan_run.py plans/today.example.json --today 2026-11-14 --ledger plans/ledger/.plan-ledger.json
"""

import argparse
import json
import sys
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
MAA_ALAS = HERE.parents[1] / "maa-alas"
if str(MAA_ALAS) not in sys.path:
    sys.path.insert(0, str(MAA_ALAS))
import plan as plan_mod  # noqa: E402  (复用同一套校验器；别名避免与 run_plan 的入参重名)

sys.path.insert(0, str(HERE))
from goto_check import Server, go_home, page, HOME_PAGE  # noqa: E402

PROPOSALS = MAA_ALAS / "tasks" / "proposals"

# 执行层禁止触碰的动作（大小写不敏感）——防御纵深，权威拒绝来自 plan 校验器。
# M10：领取/出击已授权；邮件（mail）、购买类仍禁，邮件任务另有显式名单。
FORBIDDEN_EXEC = ("purchase", "buy", "mail")
FORBIDDEN_PAGES_EXEC = ("page_mail",)
FORBIDDEN_TASKS_EXEC = ("TASK_MAIL_CLAIM_ALL",)

# 单步墙钟预算（秒）：与 repeat 次数上限共同构成每步总预算，避免无限循环。
STEP_TIME_BUDGET_S = 60.0
# 这些 outcome 说明本次尝试已终止，不再重试（unknown = 工具没给 outcome，不可信）。
HARD_STOP_OUTCOMES = ("failed", "blocked", "unknown")


def load_plan(path):
    return json.loads(Path(path).read_text(encoding="utf-8"))


def entry_of(task_id):
    proposal = PROPOSALS / (task_id + ".json")
    if not proposal.exists():
        return None
    return json.loads(proposal.read_text(encoding="utf-8")).get("entry")


def validate_source(plan_path):
    """用 plan.py 的同一校验器校验；返回 (accepted, errors)。任何错误即拒绝执行。"""
    accepted, errors = plan_mod.run(plan_path, check=True)
    return accepted, errors


def is_forbidden(ref):
    lowered = (ref or "").lower()
    # 双保险：邮件页/邮件任务显式名单 + 词表（mail/purchase/buy）。
    if (ref or "") in FORBIDDEN_TASKS_EXEC or (ref or "") in FORBIDDEN_PAGES_EXEC:
        return True
    return any(token in lowered for token in FORBIDDEN_EXEC)


def exec_step(server, step):
    """执行单步，返回结果 dict。被禁引用直接挡下，不调用任何工具。"""
    ref = step["ref"]
    if is_forbidden(ref):
        return {"ok": False, "blocked": True, "page": None,
                "outcome": "blocked", "reason": "禁止执行（安全约束）: %s" % ref}
    if step["kind"] == "task":
        return server.tool("maa_task", {"id": ref, "intent": "plan-step %s" % ref})
    return server.tool("maa_goto", {"target": ref, "intent": "plan-step %s" % ref})


def reanchor(server, steps, index):
    """失败后再锚定：先回主界面；回不去则中断（返回 True=已中断）。
    若下一步是 task 且 entry 非主界面，则先 goto 其 entry。"""
    home_info = go_home(server)
    if home_info.get("page") != HOME_PAGE:
        return True  # 回主界面失败 -> 中断
    nxt = steps[index + 1] if index + 1 < len(steps) else None
    if nxt and nxt.get("kind") == "task":
        entry = entry_of(nxt["ref"])
        if entry and entry != HOME_PAGE:
            server.tool("maa_goto", {"target": entry, "intent": "re-anchor to next entry"})
    return False


def step_repeat(step):
    """取 repeat 次数；非法值退化为 1（校验器已保证合法，这里兼容手写 dict）。"""
    raw = step.get("repeat", 1)
    if isinstance(raw, bool) or not isinstance(raw, int):
        return 1
    return raw if 1 <= raw <= 5 else 1


def run_plan(server, plan, ledger_path=None, today=None,
             time_budget_s=STEP_TIME_BUDGET_S):
    """按顺序执行计划；返回 (required_passed, required_total)。

    optional 步骤允许失败：其成败单独统计，不影响 required 的 opened 与退出码。
    ledger_path 为 None 时不读写台账（纯源码测试用）；today 缺省取本地当天。
    time_budget_s 为每步墙钟预算（秒），与 repeat 次数上限共同防死循环。
    """
    steps = plan.get("steps") or []
    plan_id = plan.get("id")
    total = len(steps)
    # 统计拆分：required（optional=false）决定退出码，optional 只做展示。
    required_total = sum(1 for s in steps if not s.get("optional"))
    optional_total = total - required_total
    required_passed = 0
    optional_opened = 0
    optional_failed = 0
    optional_skipped = 0
    stopped = False

    entries = plan_mod.ledger_load(ledger_path) if ledger_path else {}
    date = today or plan_mod.today_iso()

    print("plan %s / entry=%s / steps=%d（required %d / optional %d）"
          % (plan_id, plan.get("entry"), total, required_total, optional_total))
    print("%-3s %-6s %-26s %-5s %-5s %-10s %-18s %s"
          % ("#", "kind", "ref", "opt", "ok", "outcome", "page", "note"))

    for index, step in enumerate(steps):
        is_optional = bool(step.get("optional"))
        if stopped:
            if is_optional:
                optional_skipped += 1  # 未执行的可选步按 skipped 记，不算失败
            print("%-3d %-6s %-26s %-5s %-5s %-10s %-18s %s"
                  % (index, step.get("kind"), step.get("ref"),
                     "Y" if is_optional else "-", "-", "-", "-", "未执行（计划中断）"))
            continue

        # once_per_day 优先于 repeat：当天已成功过就直接 SKIPPED，不计入 passed。
        if ledger_path and plan_mod.ledger_should_skip(entries, date, plan_id, index, step):
            if is_optional:
                optional_skipped += 1
            print("%-3d %-6s %-26s %-5s %-5s %-10s %-18s %s"
                  % (index, step.get("kind"), step.get("ref"),
                     "Y" if is_optional else "-", "-", "-", "-", "SKIPPED"))
            continue

        expect = step.get("expect_outcome", "reached")
        attempts = step_repeat(step)
        matched = False
        outcome = "unknown"
        landed = None
        reason = ""
        used = 0
        budget_hit = False
        started = time.monotonic()

        # repeat：命中 expect 即停；empty 或硬失败提前停；仅“到了但 outcome 不符”才重试。
        for _ in range(attempts):
            if used:
                # 每步总预算：次数之外再加墙钟上限，避免工具卡住后无限重试。
                if time.monotonic() - started >= time_budget_s:
                    budget_hit = True
                    break
            used += 1
            go_home(server)  # home before each attempt
            result = exec_step(server, step)
            # outcome 是唯一真值源：缺失一律 unknown，绝不按 ok 合成 reached。
            outcome = result.get("outcome") or "unknown"
            landed = result.get("page")
            reason = result.get("reason") or ""
            if outcome == expect and outcome != "empty":
                matched = True
                break
            if outcome == "empty":
                break  # 空分支提前停，且不算完成、不写台账
            if outcome in HARD_STOP_OUTCOMES or outcome not in plan_mod.EXPECT_OUTCOMES:
                break  # 硬失败（含 blocked/unknown）提前停
        note = ""
        if matched:
            if is_optional:
                optional_opened += 1
            else:
                required_passed += 1
            # 只有命中 expect_outcome 才写台账，失败/不匹配/empty 一律不写。
            if ledger_path and plan_mod.ledger_record(entries, date, plan_id, index, step, outcome):
                plan_mod.ledger_save(ledger_path, entries)
            if used > 1:
                note = "命中 expect=%s（尝试 %d 次）" % (expect, used)
        else:
            if is_optional:
                optional_failed += 1  # optional 允许失败，只单独计数
            on_fail = "skip" if is_optional else step.get("on_fail", "stop")
            if on_fail == "stop":
                stopped = True
                note = reason or ("失败且 on_fail=stop，计划中断")
            else:  # skip / home：再锚定
                if reanchor(server, steps, index):
                    stopped = True
                    note = "回主界面失败，计划中断"
                else:
                    note = (reason + "；已回主界面继续").strip("；")
            if expect != outcome:
                note = ("expect=%s 实际=%s；" % (expect, outcome) + note).strip("；")
            if budget_hit:
                note = ("步预算 %ss 用尽；" % time_budget_s + note).strip("；")

        print("%-3d %-6s %-26s %-5s %-5s %-10s %-18s %s"
              % (index, step.get("kind"), step.get("ref"),
                 "Y" if step.get("optional") else "-",
                 "Y" if matched else ("B" if outcome == "blocked" else "X"),
                 outcome, str(landed), note))

    # 最终统计：required 决定退出码；optional 单独计数。绝不写 done/completed。
    parts = ["opened %d/%d required" % (required_passed, required_total)]
    if optional_opened:
        parts.append("%d optional opened" % optional_opened)
    if optional_failed:
        parts.append("%d optional failed" % optional_failed)
    if optional_skipped:
        parts.append("%d optional skipped" % optional_skipped)
    print(", ".join(parts))
    return required_passed, required_total


def main():
    parser = argparse.ArgumentParser(description="M8/M9 计划顺序执行")
    parser.add_argument("plan", help="plan JSON 文件路径")
    parser.add_argument("--ledger", default=None,
                        help="once_per_day 台账路径，默认 <plan 所在目录>/.plan-ledger.json")
    parser.add_argument("--today", default=None,
                        help="台账日期 YYYY-MM-DD，默认本地当天（便于复现）")
    args = parser.parse_args()

    accepted, errors = validate_source(args.plan)
    if errors or not accepted:
        print("拒绝执行（校验未通过）：")
        for name, reason in errors:
            print("  %s: %s" % (name, reason))
        return 2

    ledger_path = args.ledger or str(plan_mod.ledger_default_path(args.plan))
    # fail-closed：台账损坏时直接退出，不连接设备、不执行任何步骤。
    try:
        plan_mod.ledger_load(ledger_path)
    except plan_mod.PlanError as exc:
        print("拒绝执行（台账异常）：%s" % exc)
        return 2

    server = Server()
    try:
        passed, total = run_plan(server, load_plan(args.plan),
                                 ledger_path=ledger_path, today=args.today)
    except plan_mod.PlanError as exc:
        print("拒绝执行（台账异常）：%s" % exc)
        return 2
    finally:
        server.close()
    return 0 if passed == total else 1


if __name__ == "__main__":
    sys.exit(main())
