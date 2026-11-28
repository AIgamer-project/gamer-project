#!/usr/bin/env python3
"""compile.py 的任务闸门自测：合成 proposal / graph / pipeline，不碰真机与真实产物。"""

import json
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
COMPILE = HERE.parent / "compile.py"
sys.path.insert(0, str(HERE.parent))
import induct_tasks  # noqa: E402
from compile import build_tasks  # noqa: E402


def write_json(path, data):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(data, ensure_ascii=False, indent=4) + "\n", encoding="utf-8")


def proposal(task_id, support, contradict, outcome_note="", outcomes=None, since=None):
    evidence = {"support": support, "contradict": contradict, "last_ok": None}
    if outcomes:
        evidence["outcomes"] = outcomes
    data = {
        "id": task_id,
        "entry": "page_main_white",
        "success_outcome": "reached",
        "steps": [{"node": "ALAS_UI_WHITE_MAIN_GOTO_CAMPAIGN_WHITE", "expect": "page_campaign_menu"}],
        "evidence": evidence,
        "status": "observed",
        "note": outcome_note,
    }
    if since is not None:
        data["evidence_since"] = since
    return data


def build_fixture(root):
    graph = root / "graph"
    write_json(graph / "pages.json", {
        "schema": 1, "server": "cn",
        "pages": {
            "page_mail": {"check": [], "family": "mail", "priority": 1},
            "page_unknown": {"check": [], "family": "unknown", "priority": 999},
        },
    })
    write_json(graph / "edges.json", {"schema": 1, "server": "cn", "edges": []})

    pipeline = root / "out" / "pipeline"
    write_json(pipeline / "alas_nav_classify.json", {
        "PAGE_CLASSIFY": {
            "recognition": "DirectHit",
            "next": ["PAGE_page_mail", "PAGE_UNKNOWN"],
        },
        "PAGE_page_mail": {
            "recognition": "DirectHit",
            "action": "DoNothing",
            "next": [],
        },
        "PAGE_UNKNOWN": {"recognition": "DirectHit", "action": "DoNothing", "next": []},
    })

    tasks = root / "tasks"
    write_json(tasks / "TASK_ACCEPTED.json", proposal("TASK_ACCEPTED", 3, 0))
    write_json(tasks / "TASK_TOO_FEW.json", proposal("TASK_TOO_FEW", 2, 0))
    write_json(tasks / "TASK_CONTRADICT.json", proposal("TASK_CONTRADICT", 9, 1))
    # rejected 再多也不能涨 support，闸门必须拒绝
    write_json(tasks / "TASK_REJECTED.json",
               proposal("TASK_REJECTED", 0, 0, outcomes={"claimed": 0, "rejected": 10, "failed": 0}))
    # M7：带 evidence_since 的 proposal，窗口内 contradict=0 应被采纳（即便全历史有旧失败）
    write_json(tasks / "TASK_WINDOWED.json", proposal("TASK_WINDOWED", 3, 0, since="2026-11-14T11:30:00"))
    # 同上但无 evidence_since：全历史 contradict=1 仍应被拒
    write_json(tasks / "TASK_WINDOWED_REJECTED.json", proposal("TASK_WINDOWED_REJECTED", 3, 1))
    # 窗口内 support<3 应被拒（即便全历史 support 充足），验证闸门用的是窗口值
    write_json(tasks / "TASK_WIN_FEW.json", proposal("TASK_WIN_FEW", 2, 0, since="2026-11-14T11:30:00"))
    return graph, tasks, root / "out"


def run_compile(graph, tasks, out):
    return subprocess.run(
        [sys.executable, str(COMPILE), "--graph", str(graph), "--tasks", str(tasks), "--out", str(out)],
        capture_output=True, text=True, encoding="utf-8", errors="replace")


def main():
    failures = []
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        graph, tasks, out = build_fixture(root)

        first = run_compile(graph, tasks, out)
        if first.returncode != 0:
            print(first.stdout)
            print(first.stderr)
            return 1
        target = out / "pipeline" / "alas_nav_tasks.json"
        payload = json.loads(target.read_text(encoding="utf-8"))

        if sorted(payload) != ["TASK_ACCEPTED", "TASK_WINDOWED"]:
            failures.append("闸门结果应为 TASK_ACCEPTED + TASK_WINDOWED，实际 %s" % sorted(payload))
        node = payload.get("TASK_ACCEPTED") or {}
        if node.get("recognition") != "DirectHit" or node.get("action") != "DoNothing":
            failures.append("TASK_ACCEPTED 节点类型不对: %s" % node)
        attach = node.get("attach") or {}
        if attach.get("entry") != "page_main_white" or not attach.get("steps"):
            failures.append("attach 缺 entry/steps")
        if attach.get("success_outcome") != "reached":
            failures.append("attach.success_outcome 应为 proposal 的 reached，实际 %r"
                            % attach.get("success_outcome"))
        if (attach.get("evidence") or {}).get("support") != 3:
            failures.append("attach.evidence.support 应为 3")
        # TASK_WINDOWED 的 attach 应带 evidence_since
        win_node = payload.get("TASK_WINDOWED") or {}
        if (win_node.get("attach") or {}).get("proposal") != "tasks/proposals/TASK_WINDOWED.json":
            failures.append("TASK_WINDOWED attach 缺 proposal 路径")
        if (win_node.get("attach") or {}).get("evidence", {}).get("since") != "2026-11-14T11:30:00":
            failures.append("TASK_WINDOWED attach.evidence.since 应为窗口 2026-11-14T11:30:00: %s"
                            % (win_node.get("attach") or {}).get("evidence"))
        # 采纳/跳过行应体现窗口
        if "窗口自 2026-11-14T11:30:00" not in first.stdout:
            failures.append("采纳行未显示 evidence_since 窗口: %s" % first.stdout)

        bytes_first = target.read_bytes()
        second = run_compile(graph, tasks, out)
        if second.returncode != 0:
            failures.append("第二次编译失败")
        elif target.read_bytes() != bytes_first:
            failures.append("两次编译字节不一致")

        check = subprocess.run(
            [sys.executable, str(COMPILE), "--graph", str(graph), "--tasks", str(tasks),
             "--out", str(out), "--check"],
            capture_output=True, text=True, encoding="utf-8", errors="replace")
        if check.returncode != 0:
            failures.append("--check 退出码非 0：%s" % check.stderr)
        if target.read_bytes() != bytes_first:
            failures.append("--check 不应写文件")

        print(first.stdout.encode("utf-8", "replace").decode("utf-8", "replace"))
        print("tasks payload: %s" % sorted(payload))

        # induct_tasks：rejected 只进 outcomes，不涨 support；reached 才算
        def summary(outcome, mechanical_ok, episode, t, ep_started=""):
            return {"outcome": outcome, "mechanical_ok": mechanical_ok, "ok": outcome == "reached",
                    "episode": episode, "ep_started": ep_started, "t": t, "reason": ""}

        episodes = {
            "ep_1": {"TASK_X": summary("rejected", True, "ep_1", "2026-11-13T10:00:00")},
            "ep_2": {"TASK_X": summary("rejected", True, "ep_2", "2026-11-13T10:01:00")},
        }
        ev = induct_tasks.aggregate(episodes, "TASK_X")
        if ev["support"] != 0 or ev["outcomes"]["rejected"] != 2:
            failures.append("rejected 不应涨 support: %s" % ev)

        episodes["ep_3"] = {"TASK_X": summary("reached", True, "ep_3", "2026-11-13T10:02:00")}
        episodes["ep_4"] = {"TASK_X": summary("failed", False, "ep_4", "2026-11-13T10:03:00")}
        ev = induct_tasks.aggregate(episodes, "TASK_X")
        if ev["support"] != 1 or ev["contradict"] != 1:
            failures.append("reached 应计 support、机械失败应计 contradict: %s" % ev)
        if ev["outcomes"].get("reached") != 1 or ev["outcomes"].get("rejected") != 2:
            failures.append("outcomes 分布不对: %s" % ev)

        # M10：empty（空邮箱连着跑）不再计入 support，也不能把任务推过闸门
        empty_eps = {
            "ep_e1": {"TASK_EMPTY": summary("empty", True, "ep_e1", "2026-11-14T10:00:00")},
            "ep_e2": {"TASK_EMPTY": summary("empty", True, "ep_e2", "2026-11-14T10:01:00")},
            "ep_e3": {"TASK_EMPTY": summary("empty", True, "ep_e3", "2026-11-14T10:02:00")},
        }
        ev_empty = induct_tasks.aggregate(empty_eps, "TASK_EMPTY")
        if ev_empty["support"] != 0 or ev_empty["outcomes"].get("empty") != 3:
            failures.append("3 次 empty 不应涨 support: %s" % ev_empty)
        empty_compiled, empty_skipped, _ = build_tasks([proposal("TASK_EMPTY", 0, 0)], set())
        if "TASK_EMPTY" in empty_compiled or "TASK_EMPTY" not in {item[0] for item in empty_skipped}:
            failures.append("support=0 的 empty 任务应被跳过，不能编译: %s" % empty_compiled)

        # M13：步级 empty_if_missing 应原样透传进 attach.steps（compile 逐字拷贝 steps）
        with tempfile.TemporaryDirectory() as sub_tmp:
            sub = Path(sub_tmp)
            sub_graph, sub_tasks, sub_out = build_fixture(sub)
            missing_prop = {
                "id": "TASK_EMPTY_MISSING",
                "entry": "page_main_white",
                "success_outcome": "claimed",
                "steps": [{"node": "ALAS_REWARD_MISSION_MULTI", "empty_if_missing": True,
                           "goal": True, "expect_node": "ALAS_UI_MISSION_CONTINUE"}],
                "evidence": {"support": 3, "contradict": 0, "last_ok": None},
                "status": "observed",
            }
            write_json(sub_tasks / "TASK_EMPTY_MISSING.json", missing_prop)
            single = run_compile(sub_graph, sub_tasks, sub_out)
            if single.returncode != 0:
                failures.append("empty_if_missing 编译失败: %s" % single.stderr)
            else:
                miss_payload = json.loads(
                    (sub_out / "pipeline" / "alas_nav_tasks.json").read_text(encoding="utf-8"))
                miss_node = miss_payload.get("TASK_EMPTY_MISSING") or {}
                miss_steps = (miss_node.get("attach") or {}).get("steps") or []
                if not miss_steps or not miss_steps[0].get("empty_if_missing"):
                    failures.append("attach.steps 未透传 empty_if_missing: %s" % miss_steps)

        # M7：evidence_since 时间窗——旧 contradict 被排除，但全历史仍保留
        win_ep = {
            "ep_old_fail": {"TASK_Y": summary("failed", False, "ep_old_fail", "2026-11-13T10:00:00")},
            "ep_new_1": {"TASK_Y": summary("reached", True, "ep_new_1", "2026-11-14T11:40:00")},
            "ep_new_2": {"TASK_Y": summary("reached", True, "ep_new_2", "2026-11-14T11:41:00")},
            "ep_new_3": {"TASK_Y": summary("reached", True, "ep_new_3", "2026-11-14T11:42:00")},
        }
        since = "2026-11-14T11:30:00"
        ev_win = induct_tasks.aggregate(win_ep, "TASK_Y", since=since)
        if ev_win["support"] != 3 or ev_win["contradict"] != 0:
            failures.append("窗内应 support=3 contradict=0: %s" % ev_win)
        if ev_win["support_total"] != 3 or ev_win["contradict_total"] != 1:
            failures.append("全历史应 support_total=3 contradict_total=1: %s" % ev_win)
        # 无 since：旧 contradict 计入，窗内==全历史
        ev_all = induct_tasks.aggregate(win_ep, "TASK_Y")
        if ev_all["contradict"] != 1 or ev_all["support"] != 3:
            failures.append("无 since 应计入旧 contradict: %s" % ev_all)
        if ev_all["support_total"] != 3 or ev_all["contradict_total"] != 1:
            failures.append("无 since 时 total 应与窗内一致: %s" % ev_all)

        # 闸门: 带 since（窗口 contradict=0）-> 采纳；无 since（contradict=1）-> 拒绝；窗口 support<3 -> 拒绝
        win_props = [
            proposal("TASK_A", 3, 0, since="2026-11-14T11:30:00"),   # 采纳
            proposal("TASK_B", 3, 1),                                 # 拒绝（无 since）
            proposal("TASK_C", 2, 0, since="2026-11-14T11:30:00"),   # 拒绝（窗口 support<3）
        ]
        compiled, skipped, compiled_log = build_tasks(win_props, set())
        if "TASK_A" not in compiled:
            failures.append("带 since 且窗口达标应被采纳")
        if "TASK_B" in compiled:
            failures.append("无 since 且 contradict=1 应被拒绝")
        if "TASK_C" in compiled:
            failures.append("窗口 support<3 应被拒绝")
        skipped_ids = {item[0] for item in skipped}
        if "TASK_B" not in skipped_ids or "TASK_C" not in skipped_ids:
            failures.append("TASK_B/TASK_C 应在跳过列表: %s" % skipped_ids)

        # 安全锚点：时间窗以 meta.started_at 为准，trace 行 t 可伪造不影响判定
        since_s = "2026-11-14T11:30:00"
        sec = {
            "ep_after": {"TASK_Z": summary("reached", True, "ep_after",
                                           "2026-11-13T01:00:00",  # 伪造的早 t
                                           ep_started="2026-11-14T11:40:00")},  # 真实晚于 since
            "ep_before": {"TASK_Z": summary("reached", True, "ep_before",
                                            "2026-11-15T01:00:00",  # 伪造的晚 t
                                            ep_started="2026-11-13T10:00:00")},  # 真实早于 since
        }
        ev_sec = induct_tasks.aggregate(sec, "TASK_Z", since=since_s)
        if ev_sec["support"] != 1 or ev_sec["support_total"] != 2:
            failures.append("meta 锚点应只纳入 ep_after: %s" % ev_sec)
        if ev_sec["contradict"] != 0:
            failures.append("安全用例 contradict 应为 0: %s" % ev_sec)

        # 无时间戳：fail-closed 排除出窗口，并计入 no_timestamp
        nots = {"ep_x": {"TASK_W": summary("reached", True, "ep_1", "", ep_started="")}}
        ev_nts = induct_tasks.aggregate(nots, "TASK_W", since=since_s)
        if ev_nts["support"] != 0 or ev_nts["support_total"] != 1:
            failures.append("无时间戳应排除出窗口但计入全历史: %s" % ev_nts)
        if ev_nts["no_timestamp"] != 1:
            failures.append("no_timestamp 应=1: %s" % ev_nts)

    if failures:
        for item in failures:
            print("FAIL:", item)
        return 1
    print("ok: 闸门 / attach / 确定性 / --check 全部通过")
    return 0


if __name__ == "__main__":
    sys.exit(main())
