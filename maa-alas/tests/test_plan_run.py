#!/usr/bin/env python3
"""plan_run.py 自测（纯源码，不连真机）：

  2. 校验器与执行器用同一套拒绝策略：执行器拒绝校验器拒绝的 plan，
     含布尔陷阱（"optional":"false" 字符串）与禁止任务。
  3. skip/home 再锚定顺序：先 go_home 再到下一步 task 的 entry；go_home 失败则中断。
"""

import json
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]  # 项目根
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(HERE.parent))  # maa-alas/
sys.path.insert(0, str(ROOT / "maa-mcp" / "tests"))  # plan_run.py
import plan  # noqa: E402
import plan_run  # noqa: E402

EXAMPLE = ROOT / "plans" / "today.example.json"
GRAPH = ROOT / "maa-alas" / "graph"
TASKS = ROOT / "maa-alas" / "tasks" / "proposals"


def write_plan(path, steps, plan_id="PLAN_RT", entry="page_main_white",
               created="2026-11-14", title="rt"):
    data = {"id": plan_id, "title": title, "created": created,
            "entry": entry, "steps": steps}
    Path(path).write_text(json.dumps(data, ensure_ascii=False, indent=4) + "\n",
                         encoding="utf-8")


class FakeServer:
    """记录 tool 调用；maa_task 第一次失败、第二次成功（用于验证计划继续）。"""

    def __init__(self):
        self.calls = []
        self.task_calls = 0

    def tool(self, name, args):
        self.calls.append((name, args))
        if name == "maa_page":
            return {"page": plan_run.HOME_PAGE}
        if name == "maa_task":
            self.task_calls += 1
            if self.task_calls == 1:
                return {"ok": False, "page": "page_unknown",
                        "outcome": "failed", "reason": "forced fail"}
            return {"ok": True, "page": plan_run.HOME_PAGE, "outcome": "reached"}
        if name == "maa_goto":
            return {"ok": True, "page": args.get("target")}
        return {}


class FakeHome:
    """可控的 go_home：前 fail_after 次返回主界面，之后返回失败（模拟回不去）。"""

    def __init__(self, fail_after=999):
        self.calls = 0
        self.fail_after = fail_after

    def __call__(self, server):
        self.calls += 1
        if self.calls > self.fail_after:
            return {"page": "page_unknown"}
        return {"page": plan_run.HOME_PAGE}


def results():
    out = []

    # 2a. 校验器拒绝布尔陷阱（optional 为字符串 "false"）
    with tempfile.TemporaryDirectory() as d:
        p = Path(d) / "booltrap.json"
        write_plan(p, [{"kind": "task", "ref": "TASK_COMMISSION_OPEN",
                       "optional": "false", "on_fail": "stop"}])
        _, errors = plan.run(p, GRAPH, TASKS, check=True)
        out.append(("validator rejects string-bool", bool(errors), "errors=%s" % errors))

    # 2b. 执行器用同一校验器，同样拒绝该 plan（拒绝执行）
    with tempfile.TemporaryDirectory() as d:
        p = Path(d) / "booltrap.json"
        write_plan(p, [{"kind": "task", "ref": "TASK_COMMISSION_OPEN",
                       "optional": "false", "on_fail": "stop"}])
        accepted, errors = plan_run.validate_source(str(p))
        out.append(("runner refuses string-bool", bool(errors) or not accepted,
                    "accepted=%s errors=%s" % (len(accepted), errors)))

    # 2c. 执行器接受合法 plan
    accepted, errors = plan_run.validate_source(str(EXAMPLE))
    out.append(("runner accepts valid plan", (not errors and accepted),
                "errors=%s" % errors))

    # 2d. 执行器拒绝被禁任务（与校验器一致）
    with tempfile.TemporaryDirectory() as d:
        p = Path(d) / "forbidden.json"
        write_plan(p, [{"kind": "task", "ref": "TASK_MAIL_CLAIM_ALL", "on_fail": "stop"}])
        accepted, errors = plan_run.validate_source(str(p))
        out.append(("runner refuses forbidden task", bool(errors) or not accepted,
                    "errors=%s" % errors))

    # 3a. skip 再锚定：go_home 后再继续下一步（step1 仍执行）
    fake_home = FakeHome()
    plan_run.go_home = fake_home
    server = FakeServer()
    plan_obj = {"id": "P", "entry": "page_main_white", "steps": [
        {"kind": "task", "ref": "TASK_COMMISSION_OPEN", "on_fail": "skip"},
        {"kind": "task", "ref": "TASK_COMMISSION_OPEN", "on_fail": "skip"},
    ]}
    passed, total = plan_run.run_plan(server, plan_obj)
    ok = (fake_home.calls >= 2 and server.task_calls == 2 and passed == 1 and total == 2)
    out.append(("skip re-anchor continues", ok,
                "home_calls=%d task_calls=%d passed=%d" % (fake_home.calls, server.task_calls, passed)))

    # 3b. skip 时回主界面失败 -> 中断，step1 不执行
    fake_home = FakeHome(fail_after=1)  # 第一次（step0 顶部）成功，re-anchor 时失败
    plan_run.go_home = fake_home
    server = FakeServer()
    passed, total = plan_run.run_plan(server, plan_obj)
    ok = (server.task_calls == 1 and passed == 0 and total == 2)
    out.append(("skip abort on home fail", ok,
                "task_calls=%d passed=%d" % (server.task_calls, passed)))

    # 3c. home 再锚定：re-anchor 时 goto 下一步 task 的 entry
    plan_run.entry_of = lambda tid: "page_campaign_menu"  # 模拟非主界面 entry
    fake_home = FakeHome()
    plan_run.go_home = fake_home
    server = FakeServer()
    plan_obj_home = {"id": "P", "entry": "page_main_white", "steps": [
        {"kind": "task", "ref": "TASK_COMMISSION_OPEN", "on_fail": "home"},
        {"kind": "task", "ref": "TASK_COMMISSION_OPEN", "on_fail": "skip"},
    ]}
    plan_run.run_plan(server, plan_obj_home)
    goto_targets = [a.get("target") for name, a in server.calls if name == "maa_goto"]
    ok = ("page_campaign_menu" in goto_targets)
    out.append(("home re-anchor goto entry", ok, "goto_targets=%s" % goto_targets))

    return out


def main():
    rows = results()
    failed = 0
    for name, ok, detail in rows:
        flag = "PASS" if ok else "FAIL"
        if not ok:
            failed += 1
        print("[%s] %-28s %s" % (flag, name, detail))
    print("failed %d/%d" % (failed, len(rows)))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
