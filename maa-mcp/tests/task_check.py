#!/usr/bin/env python3
"""maa_task 验收脚本：真机执行 tasks/proposals 里的线性任务。

用法：
    python task_check.py page
    python task_check.py run TASK_EXERCISE_PREPARE 10
    python task_check.py fail TASK_EXERCISE_PREPARE     # 错误入口 + 续跑
    python task_check.py resume TASK_EXERCISE_PREPARE   # 链中途失败 + 从当前页续跑

每次 run 都是一个独立 episode（maa_trace begin/end），trace 里的
action.op="task" 行会被 maa-alas/induct_tasks.py 统计成 evidence。
"""

import json
import os
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from goto_check import Server, go_home, page  # noqa: E402

HOME_PAGE = "page_main_white"
REPO = Path(__file__).resolve().parents[2]
PROPOSALS = REPO / "maa-alas" / "tasks" / "proposals"
FIXTURES = Path(__file__).resolve().parent / "fixtures" / "proposals"


def entry_of(task_id, tasks_dir=None):
    directory = Path(tasks_dir) if tasks_dir else PROPOSALS
    return json.loads((directory / (task_id + ".json")).read_text(encoding="utf-8")).get("entry")


def at_home(server):
    info = page(server)
    if info.get("page") == HOME_PAGE:
        return info
    return go_home(server)


def one_task(server, task_id, entry, intent=None, tasks_dir=None):
    info = page(server)
    if info.get("page") != HOME_PAGE:
        info = go_home(server)
    if info.get("page") != HOME_PAGE:
        return {"ok": False, "page": info.get("page"), "reason": "无法回主界面"}
    if entry and entry != HOME_PAGE:
        nav = server.tool("maa_goto", {"target": entry, "intent": "goto entry for " + task_id})
        if not nav.get("ok"):
            return {"ok": False, "page": nav.get("page"), "reason": "goto %s failed" % entry}

    server.tool("maa_trace", {"action": "begin", "intent": intent or ("task " + task_id)})
    arguments = {"id": task_id, "intent": intent or ("task " + task_id)}
    if tasks_dir:
        arguments["dir"] = str(tasks_dir)
    result = server.tool("maa_task", arguments)
    server.tool("maa_trace", {"action": "end"})
    return result


def cmd_page(server):
    print(json.dumps(page(server), ensure_ascii=False, indent=2))
    return 0


def cmd_run(server, task_id, rounds):
    entry = entry_of(task_id)
    rows = []
    passed = 0
    for index in range(1, rounds + 1):
        started = time.perf_counter()
        result = one_task(server, task_id, entry, intent="%s round %d" % (task_id, index))
        cost = (time.perf_counter() - started) * 1000
        ok = bool(result.get("ok"))
        passed += 1 if ok else 0
        row = {
            "round": index,
            "ok": ok,
            "page": result.get("page"),
            "steps": result.get("steps"),
            "failed_step": result.get("failed_step"),
            "outcome": result.get("outcome"),
            "degraded": result.get("degraded"),
            "reason": result.get("reason"),
            "cost_ms": int(cost),
        }
        rows.append(row)
        print("  %2d ok=%-5s page=%-22s steps=%-2s failed=%-4s outcome=%-8s %s"
              % (index, ok, row["page"], row["steps"], row["failed_step"],
                 row["outcome"], row["reason"] or ""), flush=True)
        at_home(server)
    print("passed %d/%d (%.0f%%)" % (passed, rounds, 100.0 * passed / max(rounds, 1)))
    print(json.dumps(rows, ensure_ascii=False))
    return 0 if passed == rounds else 1


def cmd_fail(server, task_id):
    """错误入口：从非 entry 页启动 -> 必须 ok:false/degraded；再回 entry 续跑成功。"""
    entry = entry_of(task_id)
    wrong = "page_fleet" if entry != "page_fleet" else "page_dock"
    info = at_home(server)
    nav = server.tool("maa_goto", {"target": wrong, "intent": "forced failure: go to wrong page"})
    print("goto wrong page %s -> %s" % (wrong, json.dumps(
        {k: nav.get(k) for k in ("ok", "page")}, ensure_ascii=False)))
    first = server.tool("maa_task", {"id": task_id, "intent": "forced failure from wrong page"})
    print("forced:", json.dumps(first, ensure_ascii=False))

    nav = server.tool("maa_goto", {"target": entry, "intent": "resume: goto entry"})
    print("resume goto %s -> %s" % (entry, json.dumps(
        {k: nav.get(k) for k in ("ok", "page", "steps")}, ensure_ascii=False)))
    second = server.tool("maa_task", {"id": task_id, "intent": "resume after failure"})
    print("resumed:", json.dumps(second, ensure_ascii=False))
    at_home(server)
    ok = (first.get("ok") is False and first.get("degraded") is True
          and nav.get("ok") is True and second.get("ok") is True)
    return 0 if ok else 1


def cmd_resume(server, task_id):
    """链中途失败：用 fixture 的错期望跑到中间页，再 maa_goto 目标页续跑。"""
    entry = entry_of(task_id)
    target = json.loads((PROPOSALS / (task_id + ".json")).read_text(encoding="utf-8"))["steps"][-1]["expect"]
    info = at_home(server)
    print("start page=%s entry=%s target=%s" % (info.get("page"), entry, target))
    first = one_task(server, "TASK_EXERCISE_BAD", entry, tasks_dir=FIXTURES)
    print("bad task:", json.dumps(first, ensure_ascii=False))
    nav = server.tool("maa_goto", {"target": target, "intent": "resume from current page"})
    print("resume goto %s from %s -> %s" % (target, first.get("page"), json.dumps(
        {k: nav.get(k) for k in ("ok", "page", "steps")}, ensure_ascii=False)))
    at_home(server)
    ok = (first.get("ok") is False and first.get("degraded") is True
          and nav.get("ok") is True and nav.get("page") == target)
    return 0 if ok else 1


def main():
    argv = sys.argv[1:]
    if not argv:
        print(__doc__)
        return 2
    server = Server()
    try:
        cmd = argv[0]
        if cmd == "page":
            return cmd_page(server)
        if cmd == "run":
            return cmd_run(server, argv[1], int(argv[2]) if len(argv) > 2 else 10)
        if cmd == "fail":
            return cmd_fail(server, argv[1])
        if cmd == "resume":
            return cmd_resume(server, argv[1])
        print("unknown command: %s" % cmd)
        return 2
    finally:
        server.close()


if __name__ == "__main__":
    sys.exit(main())
