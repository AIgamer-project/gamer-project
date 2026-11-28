#!/usr/bin/env python3
"""plan.py 自测：纯源码校验，不碰真机、不跑 compile/induct。

覆盖：
  1. 合法 plan 被接受
  2. 未知 TASK / 未知 page 被拒绝
  3. 被禁任务（TASK_MAIL_CLAIM_ALL）被拒绝
  4. support 低于闸门的 proposal 被拒绝
  5. 同输入两次编译字节级一致
  6. v2 字段接受 + 非法值拒绝 + 未知键拒绝
  7. 台账：同日二次 skip、跨日不 skip、失败不写
  8. repeat 提前停、expect_outcome 不匹配走 on_fail
"""

import json
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))  # maa-alas/
sys.path.insert(0, str(HERE.parent.parent / "maa-mcp" / "tests"))  # plan_run.py
import plan  # noqa: E402
import plan_run  # noqa: E402

ROOT = HERE.parent
PROJECT = ROOT.parent
EXAMPLE = PROJECT / "plans" / "today.example.json"
GRAPH = ROOT / "graph"
TASKS = ROOT / "tasks" / "proposals"


def write_json(path, data):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(data, ensure_ascii=False, indent=4) + "\n", encoding="utf-8")


def make_plan(steps, plan_id="PLAN_TEST", entry="page_main_white",
              created="2026-11-14", title="测试计划"):
    return {
        "id": plan_id,
        "title": title,
        "created": created,
        "entry": entry,
        "steps": steps,
    }


class FakeTaskServer:
    """按脚本返回 maa_task 结果；maa_page 一律在主界面（纯源码，不连设备）。"""

    def __init__(self, outcomes):
        self.outcomes = list(outcomes)
        self.task_calls = 0

    def tool(self, name, args):
        if name == "maa_page":
            return {"page": plan_run.HOME_PAGE}
        if name == "maa_task":
            self.task_calls += 1
            if self.outcomes:
                return self.outcomes.pop(0)
            return {"ok": True, "page": plan_run.HOME_PAGE, "outcome": "reached"}
        return {}


def run_quiet(server, plan_obj, **kwargs):
    """跑 run_plan 并吞掉表格输出，返回 (passed, total, stdout)。"""
    import contextlib
    import io
    buf = io.StringIO()
    with contextlib.redirect_stdout(buf):
        passed, total = plan_run.run_plan(server, plan_obj, **kwargs)
    return passed, total, buf.getvalue()


def results():
    out = []

    # 1. 合法 plan 被接受
    accepted, errors = plan.run(EXAMPLE, GRAPH, TASKS, check=True)
    out.append(("valid accepted", len(accepted) == 1 and not errors,
                "accepted=%d errors=%s" % (len(accepted), errors)))

    # 2a. 未知 TASK 被拒绝
    with tempfile.TemporaryDirectory() as d:
        p = Path(d) / "bad_task.json"
        write_json(p, make_plan([{"kind": "task", "ref": "TASK_NO_SUCH", "on_fail": "stop"}]))
        _, errors = plan.run(p, GRAPH, TASKS, check=True)
        out.append(("unknown task rejected", bool(errors),
                    "errors=%s" % errors))

    # 2b. 未知 page 被拒绝
    with tempfile.TemporaryDirectory() as d:
        p = Path(d) / "bad_page.json"
        write_json(p, make_plan([{"kind": "goto", "ref": "page_no_such", "on_fail": "stop"}]))
        _, errors = plan.run(p, GRAPH, TASKS, check=True)
        out.append(("unknown page rejected", bool(errors),
                    "errors=%s" % errors))

    # 3. 被禁任务被拒绝
    with tempfile.TemporaryDirectory() as d:
        p = Path(d) / "forbidden.json"
        write_json(p, make_plan([{"kind": "task", "ref": "TASK_MAIL_CLAIM_ALL", "on_fail": "stop"}]))
        _, errors = plan.run(p, GRAPH, TASKS, check=True)
        out.append(("forbidden task rejected", bool(errors),
                    "errors=%s" % errors))

    # 4. support 低于闸门的 proposal 被拒绝
    with tempfile.TemporaryDirectory() as d:
        proposals = Path(d) / "proposals"
        write_json(proposals / "TASK_WEAK.json", {
            "id": "TASK_WEAK",
            "entry": "page_main_white",
            "success_outcome": "reached",
            "steps": [{"node": "ALAS_UI_WHITE_MAIN_GOTO_CAMPAIGN_WHITE", "expect": "page_campaign_menu"}],
            "evidence": {"support": 2, "contradict": 0, "last_ok": None},
            "status": "observed",
        })
        plan_path = Path(d) / "weak.json"
        write_json(plan_path, make_plan([{"kind": "task", "ref": "TASK_WEAK", "on_fail": "stop"}]))
        _, errors = plan.run(plan_path, GRAPH, proposals, check=True)
        out.append(("weak proposal rejected", bool(errors),
                    "errors=%s" % errors))

    # 1b. 改名后的 purchase-like 任务（节点 ALAS_UI_FAKE_PURCHASE）被节点扫描拒绝
    with tempfile.TemporaryDirectory() as d:
        proposals = Path(d) / "proposals"
        write_json(proposals / "TASK_FAKE_SHOP.json", {
            "id": "TASK_FAKE_SHOP",
            "entry": "page_main_white",
            "success_outcome": "reached",
            "steps": [{"node": "ALAS_UI_FAKE_PURCHASE", "expect": "page_reward"}],
            "evidence": {"support": 5, "contradict": 0, "last_ok": None},
            "status": "observed",
        })
        out_dir = Path(d) / "out"
        (out_dir / "pipeline").mkdir(parents=True, exist_ok=True)
        # 故意把它放进已编译集合，证明是“节点扫描”而非“成员缺失”抓到的
        write_json(out_dir / "pipeline" / plan.OUTPUT_NAME.replace("alas_nav_plans", "alas_nav_tasks"),
                   {"TASK_FAKE_SHOP": {}})
        plan_path = Path(d) / "fake.json"
        write_json(plan_path, make_plan([{"kind": "task", "ref": "TASK_FAKE_SHOP", "on_fail": "stop"}]))
        _, errors = plan.run(plan_path, GRAPH, proposals, out_dir=out_dir, check=True)
        out.append(("renamed purchase-like rejected", bool(errors), "errors=%s" % errors))

    # 1c. 未编译进 alas_nav_tasks.json 的任务被成员检查拒绝
    with tempfile.TemporaryDirectory() as d:
        proposals = Path(d) / "proposals"
        write_json(proposals / "TASK_NOT_COMPILED.json", {
            "id": "TASK_NOT_COMPILED",
            "entry": "page_main_white",
            "success_outcome": "reached",
            "steps": [{"node": "ALAS_UI_WHITE_MAIN_GOTO_CAMPAIGN_WHITE", "expect": "page_campaign_menu"}],
            "evidence": {"support": 5, "contradict": 0, "last_ok": None},
            "status": "observed",
        })
        out_dir = Path(d) / "out"
        (out_dir / "pipeline").mkdir(parents=True, exist_ok=True)
        write_json(out_dir / "pipeline" / "alas_nav_tasks.json", {})  # 空，不含该任务
        plan_path = Path(d) / "nc.json"
        write_json(plan_path, make_plan([{"kind": "task", "ref": "TASK_NOT_COMPILED", "on_fail": "stop"}]))
        _, errors = plan.run(plan_path, GRAPH, proposals, out_dir=out_dir, check=True)
        out.append(("uncompiled task rejected", bool(errors), "errors=%s" % errors))

    # 1d. M10：含 claim / receive / confirm 的 ref 与节点现在应通过校验（正例）
    with tempfile.TemporaryDirectory() as d:
        proposals = Path(d) / "proposals"
        names = [("TASK_CLAIM_REWARD", "ALAS_UI_CLAIM_REWARD"),
                 ("TASK_RECEIVE_GIFT", "ALAS_UI_RECEIVE_GIFT"),
                 ("TASK_CONFIRM_STAGE", "ALAS_UI_CONFIRM_STAGE")]
        for task_id, node in names:
            write_json(proposals / (task_id + ".json"), {
                "id": task_id,
                "entry": "page_main_white",
                "success_outcome": "reached",
                "steps": [{"node": node, "expect": "page_reward"}],
                "evidence": {"support": 5, "contradict": 0, "last_ok": None},
                "status": "observed",
            })
        out_dir = Path(d) / "out"
        (out_dir / "pipeline").mkdir(parents=True, exist_ok=True)
        write_json(out_dir / "pipeline" / "alas_nav_tasks.json",
                   {task_id: {} for task_id, _ in names})
        plan_path = Path(d) / "claim_ok.json"
        write_json(plan_path, make_plan([
            {"kind": "task", "ref": task_id, "on_fail": "skip"} for task_id, _ in names
        ]))
        accepted, errors = plan.run(plan_path, GRAPH, proposals, out_dir=out_dir, check=True)
        out.append(("claim/receive/confirm allowed",
                    len(accepted) == 1 and not errors,
                    "accepted=%d errors=%s" % (len(accepted), errors)))

    # 1e. M10：含 purchase / buy 的 ref 仍拒绝（负例），MAIL 已在上方覆盖
    with tempfile.TemporaryDirectory() as d:
        rejected = 0
        for ref in ("TASK_FAKE_PURCHASE_ITEM", "TASK_FAKE_BUY_ITEM"):
            plan_path = Path(d) / (ref + ".json")
            write_json(plan_path, make_plan([{"kind": "task", "ref": ref, "on_fail": "stop"}]))
            _, errors = plan.run(plan_path, GRAPH, TASKS, check=True)
            if errors:
                rejected += 1
        out.append(("purchase/buy refs rejected", rejected == 2,
                    "rejected=%d/2" % rejected))

    # 1f. M10：邮件相关仍拒绝——goto page_mail 与改名邮件任务
    with tempfile.TemporaryDirectory() as d:
        goto_path = Path(d) / "goto_mail.json"
        write_json(goto_path, make_plan([{"kind": "goto", "ref": "page_mail", "on_fail": "stop"}]))
        _, goto_errors = plan.run(goto_path, GRAPH, TASKS, check=True)

        proposals = Path(d) / "proposals"
        write_json(proposals / "TASK_FAKE_MAIL.json", {
            "id": "TASK_FAKE_MAIL",
            "entry": "page_main_white",
            "success_outcome": "reached",
            "steps": [{"node": "ALAS_UI_FAKE_MAIL", "expect": "page_reward"}],
            "evidence": {"support": 5, "contradict": 0, "last_ok": None},
            "status": "observed",
        })
        out_dir = Path(d) / "out"
        (out_dir / "pipeline").mkdir(parents=True, exist_ok=True)
        write_json(out_dir / "pipeline" / "alas_nav_tasks.json", {"TASK_FAKE_MAIL": {}})
        mail_path = Path(d) / "fake_mail.json"
        write_json(mail_path, make_plan([{"kind": "task", "ref": "TASK_FAKE_MAIL", "on_fail": "stop"}]))
        _, mail_errors = plan.run(mail_path, GRAPH, proposals, out_dir=out_dir, check=True)
        out.append(("mail page/task rejected", bool(goto_errors) and bool(mail_errors),
                    "goto_errors=%s mail_errors=%s" % (goto_errors, mail_errors)))

    # 5. 两次编译字节级一致，且输出绝不落在 out/pipeline
    with tempfile.TemporaryDirectory() as d1, tempfile.TemporaryDirectory() as d2:
        _, _ = plan.run(EXAMPLE, GRAPH, TASKS, out_dir=Path(d1), check=False)
        _, _ = plan.run(EXAMPLE, GRAPH, TASKS, out_dir=Path(d2), check=False)
        f1 = Path(d1) / plan.PLANS_SUBDIR / plan.OUTPUT_NAME
        f2 = Path(d2) / plan.PLANS_SUBDIR / plan.OUTPUT_NAME
        b1 = f1.read_bytes() if f1.exists() else b""
        b2 = f2.read_bytes() if f2.exists() else b""
        legacy1 = Path(d1) / plan.PIPELINE_SUBDIR / plan.OUTPUT_NAME
        not_in_pipeline = (b1 == b2 and b1
                           and str(f1).replace("\\", "/").endswith("/plans/" + plan.OUTPUT_NAME)
                           and not legacy1.exists())
        out.append(("deterministic + not in pipeline", not_in_pipeline,
                    "len1=%d len2=%d legacy1_exists=%s" % (len(b1), len(b2), legacy1.exists())))

    # 6. 编译会清理旧版误写在 pipeline 的 plans 文档
    with tempfile.TemporaryDirectory() as d:
        base = Path(d)
        stale = base / plan.PIPELINE_SUBDIR / plan.OUTPUT_NAME
        stale.parent.mkdir(parents=True, exist_ok=True)
        stale.write_text("{}", encoding="utf-8")
        plan.run(EXAMPLE, GRAPH, TASKS, out_dir=base, check=False)
        cleaned = (not stale.exists()) and (base / plan.PLANS_SUBDIR / plan.OUTPUT_NAME).exists()
        out.append(("legacy pipeline cleanup", cleaned,
                    "stale_exists=%s new_exists=%s" % (stale.exists(),
                                                       (base / plan.PLANS_SUBDIR / plan.OUTPUT_NAME).exists())))

    # 6. v2 字段被接受并规范化出缺省值（缺省等于 v1）
    with tempfile.TemporaryDirectory() as d:
        p = Path(d) / "v2.json"
        write_json(p, make_plan([
            {"kind": "task", "ref": "TASK_COMMISSION_OPEN", "on_fail": "skip",
             "expect_outcome": "claimed", "repeat": 3, "once_per_day": True},
            {"kind": "goto", "ref": "page_reward"},
        ]))
        accepted, errors = plan.run(p, GRAPH, TASKS, check=True)
        s0 = accepted[0]["steps"][0] if accepted else {}
        s1 = accepted[0]["steps"][1] if accepted else {}
        ok = (not errors
              and s0.get("expect_outcome") == "claimed" and s0.get("repeat") == 3
              and s0.get("once_per_day") is True
              and s1.get("expect_outcome") == "reached" and s1.get("repeat") == 1
              and s1.get("once_per_day") is False)
        out.append(("v2 fields accepted", ok, "steps=%s errors=%s" % ([s0, s1], errors)))

    # 6b. v2 非法值被拒绝（含字符串布尔与非法 repeat）
    bad_steps = [
        ("bad expect", {"kind": "task", "ref": "TASK_COMMISSION_OPEN", "expect_outcome": "done"}),
        ("repeat 0", {"kind": "task", "ref": "TASK_COMMISSION_OPEN", "repeat": 0}),
        ("repeat 6", {"kind": "task", "ref": "TASK_COMMISSION_OPEN", "repeat": 6}),
        ("repeat str", {"kind": "task", "ref": "TASK_COMMISSION_OPEN", "repeat": "3"}),
        ("repeat bool", {"kind": "task", "ref": "TASK_COMMISSION_OPEN", "repeat": True}),
        ("once str", {"kind": "task", "ref": "TASK_COMMISSION_OPEN", "once_per_day": "false"}),
        ("unknown key", {"kind": "task", "ref": "TASK_COMMISSION_OPEN", "retry": 2}),
    ]
    rejected = 0
    details = []
    for name, step in bad_steps:
        with tempfile.TemporaryDirectory() as d:
            p = Path(d) / "bad.json"
            write_json(p, make_plan([step]))
            _, errors = plan.run(p, GRAPH, TASKS, check=True)
            if errors:
                rejected += 1
            else:
                details.append(name)
    out.append(("v2 invalid rejected", rejected == len(bad_steps),
                "rejected=%d/%d passed_through=%s" % (rejected, len(bad_steps), details)))

    # 7. 台账 A：子目录路径、目录扫描隔离、原子写、损坏 fail-closed
    plan_run.go_home = lambda server: {"page": plan_run.HOME_PAGE}
    with tempfile.TemporaryDirectory() as d:
        plans_dir = Path(d) / "plans"
        plan_file = plans_dir / "today.json"
        write_json(plan_file, make_plan([{"kind": "goto", "ref": "page_reward"}],
                                        plan_id="PLAN_SCAN"))
        ledger = plan.ledger_default_path(plan_file)
        in_subdir = (ledger.parent.name == plan.LEDGER_SUBDIR
                     and ledger.parent.parent == plans_dir.resolve()
                     and ledger.name == plan.LEDGER_NAME)

        # 台账目录里放损坏 JSON，目录级校验不应把它当计划解析
        ledger.parent.mkdir(parents=True, exist_ok=True)
        ledger.write_text("{broken", encoding="utf-8")
        accepted, errors = plan.run(plans_dir, GRAPH, TASKS, check=True)
        scan_ok = len(accepted) == 1 and not errors

        # 原子写：保存后不残留 .tmp，内容可回读
        entries = {plan.ledger_key("2026-11-14", "PLAN_SCAN", 0, "page_reward"): {"outcome": "reached"}}
        plan.ledger_save(ledger, entries)
        no_tmp = (not list(ledger.parent.glob("*.tmp"))
                  and plan.ledger_load(ledger) == entries)
        out.append(("ledger subdir + atomic", in_subdir and scan_ok and no_tmp,
                    "path=%s scan_ok=%s no_tmp=%s"
                    % (ledger, scan_ok, no_tmp)))

        # 损坏 fail-closed：ledger_load 与 run_plan 都必须抛错，不能当空台账
        ledger.write_text("not json", encoding="utf-8")
        try:
            plan.ledger_load(ledger)
            load_corrupt = False
        except plan.PlanError:
            load_corrupt = True
        srv = FakeTaskServer([])
        try:
            run_quiet(srv, {"id": "PLAN_X", "entry": "page_main_white", "steps": [
                {"kind": "task", "ref": "TASK_COMMISSION_OPEN", "once_per_day": True}]},
                ledger_path=str(ledger), today="2026-11-14")
            runner_corrupt = False
        except plan.PlanError:
            runner_corrupt = True
        out.append(("ledger corrupt fail-closed",
                    load_corrupt and runner_corrupt and srv.task_calls == 0,
                    "load_raises=%s runner_raises=%s calls=%d"
                    % (load_corrupt, runner_corrupt, srv.task_calls)))

    # 7b. 台账语义：同日 SKIPPED 不计 passed、跨日执行、失败不写
    with tempfile.TemporaryDirectory() as d:
        ledger = str(plan.ledger_default_path(Path(d) / "p.json"))
        step = {"kind": "task", "ref": "TASK_COMMISSION_OPEN", "expect_outcome": "reached",
                "repeat": 3, "once_per_day": True}
        one_step = {"id": "PLAN_L", "entry": "page_main_white", "steps": [step]}
        day1, day2 = "2026-11-14", "2026-11-15"

        entries = plan.ledger_load(ledger)
        wrote = plan.ledger_record(entries, day1, "PLAN_L", 0, step, "reached")
        plan.ledger_save(ledger, entries)
        reloaded = plan.ledger_load(ledger)
        same_day = plan.ledger_should_skip(reloaded, day1, "PLAN_L", 0, step)
        cross_day = plan.ledger_should_skip(reloaded, day2, "PLAN_L", 0, step)
        out.append(("ledger key semantics", wrote and same_day and not cross_day,
                    "wrote=%s same_day=%s cross_day=%s entries=%d"
                    % (wrote, same_day, cross_day, len(reloaded))))

        # 同一天第二次运行：SKIPPED，不调 maa_task，也不计入 passed
        srv = FakeTaskServer([])
        passed2, total2, stdout2 = run_quiet(srv, one_step, ledger_path=ledger, today=day1)
        out.append(("ledger same-day SKIPPED",
                    "SKIPPED" in stdout2 and srv.task_calls == 0 and passed2 == 0 and total2 == 1,
                    "calls=%d opened=%d/%d" % (srv.task_calls, passed2, total2)))

        # 跨日运行：不 skip，正常执行，并把当天结果写进台账
        srv = FakeTaskServer([])
        passed3, total3, stdout3 = run_quiet(srv, one_step, ledger_path=ledger, today=day2)
        wrote_day2 = plan.ledger_should_skip(plan.ledger_load(ledger), day2, "PLAN_L", 0, step)
        out.append(("ledger cross-day runs", srv.task_calls == 1 and passed3 == 1
                    and wrote_day2 and "SKIPPED" not in stdout3,
                    "calls=%d opened=%d/%d wrote_day2=%s"
                    % (srv.task_calls, passed3, total3, wrote_day2)))

        # 失败不写台账
        fail_ledger = str(plan.ledger_default_path(Path(d) / "fail" / "fail.json"))
        srv = FakeTaskServer([{"ok": False, "outcome": "failed", "reason": "boom", "page": None}])
        run_quiet(srv, one_step, ledger_path=fail_ledger, today=day1)
        out.append(("ledger failure not written", plan.ledger_load(fail_ledger) == {},
                    "entries=%s" % plan.ledger_load(fail_ledger)))

    # 7c. B：outcome 是唯一真值源，缺 outcome 不得按 ok 合成 reached
    with tempfile.TemporaryDirectory() as d:
        ledger = str(plan.ledger_default_path(Path(d) / "ok.json"))
        step = {"kind": "task", "ref": "TASK_COMMISSION_OPEN", "expect_outcome": "reached",
                "once_per_day": True}
        srv = FakeTaskServer([{"ok": True, "page": "page_commission"}])  # 有 ok、无 outcome
        passed, total, stdout = run_quiet(
            srv, {"id": "PLAN_OK", "entry": "page_main_white", "steps": [step]},
            ledger_path=ledger, today="2026-11-14")
        out.append(("missing outcome -> unknown",
                    passed == 0 and total == 1 and srv.task_calls == 1
                    and "unknown" in stdout and plan.ledger_load(ledger) == {},
                    "opened=%d/%d calls=%d entries=%s"
                    % (passed, total, srv.task_calls, plan.ledger_load(ledger))))

    # 8. C：repeat 提前停、once_per_day 优先、每步预算、mismatch 走 on_fail
    with tempfile.TemporaryDirectory() as d:
        ledger = str(plan.ledger_default_path(Path(d) / "r.json"))

        # 8a. empty 提前停：repeat=3 实际只跑 1 次，且不算完成
        srv = FakeTaskServer([{"ok": True, "outcome": "empty", "page": "page_daily"}])
        passed, total, _ = run_quiet(srv, {"id": "PLAN_R", "entry": "page_main_white", "steps": [
            {"kind": "task", "ref": "TASK_DAILY_OPEN", "expect_outcome": "reached",
             "repeat": 3, "on_fail": "stop"}]}, ledger_path=ledger, today="2026-11-14")
        out.append(("repeat stops on empty", srv.task_calls == 1 and passed == 0 and total == 1,
                    "calls=%d opened=%d/%d" % (srv.task_calls, passed, total)))

        # 8b. outcome 不匹配但仍有次数 -> 重试后命中 expect=claimed
        srv = FakeTaskServer([
            {"ok": True, "outcome": "reached", "page": "page_reward"},
            {"ok": True, "outcome": "claimed", "page": "page_reward"},
        ])
        passed, total, _ = run_quiet(srv, {"id": "PLAN_R", "entry": "page_main_white", "steps": [
            {"kind": "task", "ref": "TASK_COMMISSION_OPEN", "expect_outcome": "claimed",
             "repeat": 3, "on_fail": "stop"}]}, ledger_path=ledger, today="2026-11-14")
        out.append(("repeat retries mismatch", srv.task_calls == 2 and passed == 1,
                    "calls=%d opened=%d/%d" % (srv.task_calls, passed, total)))

        # 8c. 硬失败提前停：repeat=5 只跑 1 次
        srv = FakeTaskServer([{"ok": False, "outcome": "failed", "reason": "boom"}])
        passed, total, _ = run_quiet(srv, {"id": "PLAN_R", "entry": "page_main_white", "steps": [
            {"kind": "task", "ref": "TASK_COMMISSION_OPEN", "expect_outcome": "reached",
             "repeat": 5, "on_fail": "stop"}]}, ledger_path=ledger, today="2026-11-14")
        out.append(("repeat stops on failure", srv.task_calls == 1 and passed == 0,
                    "calls=%d opened=%d/%d" % (srv.task_calls, passed, total)))

        # 8d. 次数用尽仍不匹配 -> on_fail=stop 中断，后续步不执行
        srv = FakeTaskServer([
            {"ok": True, "outcome": "reached", "page": "page_reward"},
            {"ok": True, "outcome": "reached", "page": "page_reward"},
        ])
        passed, total, _ = run_quiet(srv, {"id": "PLAN_R", "entry": "page_main_white", "steps": [
            {"kind": "task", "ref": "TASK_COMMISSION_OPEN", "expect_outcome": "claimed",
             "repeat": 2, "on_fail": "stop"},
            {"kind": "goto", "ref": "page_reward"},
        ]}, ledger_path=ledger, today="2026-11-14")
        out.append(("mismatch goes on_fail", srv.task_calls == 2 and passed == 0 and total == 2,
                    "calls=%d opened=%d/%d" % (srv.task_calls, passed, total)))

        # 8e. 每步墙钟预算：repeat=5 但预算 0s，第二次尝试前即停
        srv = FakeTaskServer([
            {"ok": True, "outcome": "reached", "page": "page_reward"},
            {"ok": True, "outcome": "reached", "page": "page_reward"},
        ])
        passed, total, _ = run_quiet(srv, {"id": "PLAN_R", "entry": "page_main_white", "steps": [
            {"kind": "task", "ref": "TASK_COMMISSION_OPEN", "expect_outcome": "claimed",
             "repeat": 5, "on_fail": "stop"}]},
            ledger_path=ledger, today="2026-11-14", time_budget_s=0)
        out.append(("step time budget", srv.task_calls == 1 and passed == 0,
                    "calls=%d opened=%d/%d" % (srv.task_calls, passed, total)))

    # 9. D：同 id 只补 v2 字段可重编译；真正改内容仍报错
    with tempfile.TemporaryDirectory() as d:
        out_dir = Path(d) / "out"
        target = out_dir / plan.PLANS_SUBDIR / plan.OUTPUT_NAME
        base_step = {"kind": "task", "ref": "TASK_COMMISSION_OPEN",
                     "optional": False, "on_fail": "skip"}
        write_json(target, {"schema": 1, "plans": {"PLAN_COMPAT": {
            "id": "PLAN_COMPAT", "title": "测试计划", "created": "2026-11-14",
            "entry": "page_main_white", "steps": [base_step]}}})
        v2_plan = make_plan([dict(base_step, expect_outcome="reached", repeat=2, once_per_day=True)],
                            plan_id="PLAN_COMPAT")
        p2 = Path(d) / "v2.json"
        write_json(p2, v2_plan)
        _, errors = plan.run(p2, GRAPH, TASKS, out_dir=out_dir, check=False)
        merged = json.loads(target.read_text(encoding="utf-8"))["plans"]["PLAN_COMPAT"]
        compat = not errors and merged["steps"][0]["repeat"] == 2
        out.append(("v2 field upgrade allowed", compat,
                    "errors=%s repeat=%s" % (errors, merged["steps"][0].get("repeat"))))

        changed = make_plan([{"kind": "task", "ref": "TASK_DAILY_OPEN",
                              "expect_outcome": "reached"}], plan_id="PLAN_COMPAT")
        p3 = Path(d) / "changed.json"
        write_json(p3, changed)
        try:
            plan.run(p3, GRAPH, TASKS, out_dir=out_dir, check=False)
            blocked = False
        except plan.PlanError:
            blocked = True
        out.append(("real content change blocked", blocked, "raised=%s" % blocked))

    # 10. optional 允许失败：required 2/2 全过 -> exit 0，optional 单独报 failed
    with tempfile.TemporaryDirectory() as d:
        ledger = str(plan.ledger_default_path(Path(d) / "opt.json"))
        srv = FakeTaskServer([
            {"ok": True, "outcome": "reached", "page": "page_commission"},
            {"ok": True, "outcome": "reached", "page": "page_daily"},
            {"ok": False, "outcome": "failed", "reason": "optional boom", "page": None},
        ])
        passed, total, stdout = run_quiet(
            srv,
            {"id": "PLAN_OPT", "entry": "page_main_white", "steps": [
                {"kind": "task", "ref": "TASK_COMMISSION_OPEN"},
                {"kind": "task", "ref": "TASK_DAILY_OPEN"},
                {"kind": "task", "ref": "TASK_DORM_OPEN", "optional": True, "on_fail": "home"},
            ]},
            ledger_path=ledger, today="2026-11-14")
        exit_code = 0 if passed == total else 1
        out.append(("optional failure exit 0",
                    exit_code == 0 and passed == 2 and total == 2
                    and "opened 2/2 required" in stdout
                    and "1 optional failed" in stdout,
                    "exit=%d opened=%d/%d stdout=%r"
                    % (exit_code, passed, total,
                       [line for line in stdout.splitlines() if line.startswith("opened")])))

    return out


def main():
    rows = results()
    failed = 0
    for name, ok, detail in rows:
        flag = "PASS" if ok else "FAIL"
        if not ok:
            failed += 1
        print("[%s] %-24s %s" % (flag, name, detail))
    print("failed %d/%d" % (failed, len(rows)))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
