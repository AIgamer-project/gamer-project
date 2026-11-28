#!/usr/bin/env python3
"""L0 episode -> tasks/proposals/*.json 的 evidence。

口径（写死，不做配置）：
- support   : 真正完成目标的 episode 数（claimed / empty / reached），rejected 不算
- contradict: 机械链自身失败的 episode 数（节点识别不到、期望超时且不是 goal 步）
- rejected  : 链走通但游戏拒绝的 episode 数（例如背包/船坞满），只记录，不涨 support
- last_ok   : 最近一次 support 的日期

goal 步（proposal 里标 "goal": true）失败记 rejected，不记 contradict：
它是业务结果，不是线性链坏了。compile.py 只认 support/contradict，
所以被游戏拒绝的任务不会被误晋升。
"""

import argparse
import json
from pathlib import Path

import paths

ROOT = Path(__file__).resolve().parent
DEFAULT_TASKS = ROOT / "tasks" / "proposals"
DEFAULT_EPISODES = paths.default_episode_roots()

# 只有真正完成目标的 outcome 才涨 support。rejected 是业务拒绝，不涨。
# M10：empty（空邮箱/空列表）不再计入 support，避免空跑把邮件任务推过闸门。
SUPPORT_OUTCOMES = ("claimed", "reached")


def load_episodes(episodes_dir):
    """返回 {episode_id: {task_id: summary}}。

    每条 summary 额外带 ep_started（来自 meta.json 的 started_at，由录制端写入、
    不可被 trace 注入），作为时间窗的权威锚点；t 仅作兜底。
    """
    episodes = {}
    if not episodes_dir.is_dir():
        return episodes
    for path in sorted(episodes_dir.glob("ep_*")):
        trace = path / "trace.jsonl"
        if not trace.is_file():
            continue
        started_at = ""
        meta_path = path / "meta.json"
        if meta_path.is_file():
            try:
                started_at = (json.loads(meta_path.read_text(encoding="utf-8")).get("started_at")
                              or "")
            except (json.JSONDecodeError, OSError):
                started_at = ""
        found = {}
        for line in trace.read_text(encoding="utf-8", errors="replace").splitlines():
            line = line.strip()
            if not line:
                continue
            try:
                row = json.loads(line)
            except json.JSONDecodeError:
                continue
            action = row.get("action") or {}
            if action.get("op") != "task" or not action.get("summary"):
                continue
            task_id = action.get("task")
            if not task_id:
                continue
            found[task_id] = {
                "outcome": action.get("outcome"),
                "mechanical_ok": bool(action.get("mechanical_ok")),
                "ok": bool(row.get("ok")),
                "episode": path.name,
                "ep_started": started_at,
                "t": row.get("t") or "",
                "reason": row.get("reason") or "",
            }
        if found:
            episodes[path.name] = found
    return episodes


_EP_DIR_RE = None


def _dir_ts(episode_id):
    """ep_YYYYMMDD_HHMMSS -> ISO 本地时间戳；不匹配返回 None。"""
    import re
    match = re.match(r"^ep_(\d{8})_(\d{6})$", episode_id or "")
    if not match:
        return None
    d, t = match.group(1), match.group(2)
    return "%s-%s-%sT%s:%s:%s" % (d[0:4], d[4:6], d[6:8], t[0:2], t[2:4], t[4:6])


def _resolve_ts(summary):
    """取时间窗用的权威时间戳：meta.started_at 优先，行 t 兜底，目录名最后。"""
    return (summary.get("ep_started") or summary.get("t") or _dir_ts(summary.get("episode")) or "")


def aggregate(episodes, task_id, since=None):
    """统计某任务的 support / contradict。

    时间窗锚点按 安全顺序 解析：meta.started_at（录制端写入，不可注入）>
    行 t（兜底）> 目录名 ep_YYYYMMDD_HHMMSS。三者都不可解析则 fail-closed：
    该 episode 不计入窗口，并累计到 no_timestamp 以便可见。
    since 为 None 时退化为旧行为（窗内 == 全历史），现有测试不受影响。
    """
    support = 0
    contradict = 0
    support_total = 0
    contradict_total = 0
    no_timestamp = 0
    outcomes = {"claimed": 0, "empty": 0, "reached": 0, "rejected": 0, "failed": 0}
    last_ok = None
    last_claimed = None
    support_episodes = []
    for episode_id in sorted(episodes):
        summary = episodes[episode_id].get(task_id)
        if not summary:
            continue
        outcome = summary["outcome"]
        ts = _resolve_ts(summary)
        if not ts:
            no_timestamp += 1
        day = ts[:10]
        if since is None:
            in_window = True
        elif ts:
            in_window = ts >= since
        else:
            in_window = False  # fail-closed：无时间戳的 episode 不进窗口
        if not summary["mechanical_ok"] or outcome not in outcomes:
            # 机械链自身失败的 episode：全历史与窗内都计入
            contradict_total += 1
            if in_window:
                contradict += 1
                outcomes["failed"] += 1
            continue
        # 链走通的 episode
        if outcome in SUPPORT_OUTCOMES:
            support_total += 1
            if in_window:
                support += 1
                support_episodes.append(episode_id)
                if day and (last_ok is None or day > last_ok):
                    last_ok = day
        if outcome in ("claimed", "empty") and day and (last_claimed is None or day > last_claimed):
            last_claimed = day
        if in_window:
            outcomes[outcome] += 1
    return {
        "support": support,
        "contradict": contradict,
        "support_total": support_total,
        "contradict_total": contradict_total,
        "no_timestamp": no_timestamp,
        "outcomes": outcomes,
        "last_ok": last_ok,
        "last_claimed": last_claimed,
        "episodes": support_episodes,
    }


def serialise(proposal):
    return json.dumps(proposal, ensure_ascii=False, indent=4) + "\n"


def main():
    parser = argparse.ArgumentParser(description="episode trace -> proposal evidence")
    parser.add_argument("--tasks", default=str(DEFAULT_TASKS))
    parser.add_argument("--episodes", nargs="+", default=[str(path) for path in DEFAULT_EPISODES])
    parser.add_argument("--dry-run", action="store_true", help="只打印统计，不写文件")
    args = parser.parse_args()

    episodes = {}
    for directory in args.episodes:
        for episode_id, found in load_episodes(Path(directory)).items():
            episodes[episode_id] = found

    tasks_dir = Path(args.tasks)
    proposals = sorted(tasks_dir.glob("*.json")) if tasks_dir.is_dir() else []
    if not proposals:
        print("没有 proposal: %s" % tasks_dir)
        return 1

    for path in proposals:
        proposal = json.loads(path.read_text(encoding="utf-8"))
        task_id = proposal.get("id") or path.stem
        since = proposal.get("evidence_since")
        evidence = aggregate(episodes, task_id, since=since)
        win = "" if since is None else "（窗口自 %s）" % since
        print("%-24s support=%d contradict=%d outcomes=%s last_ok=%s%s"
              % (task_id, evidence["support"], evidence["contradict"],
                 evidence["outcomes"], evidence["last_ok"], win))
        if evidence["episodes"]:
            print("  episodes: %s" % ", ".join(evidence["episodes"][-5:]))
        proposal["evidence"] = evidence
        # 回写 evidence_since，避免下次归纳把它丢掉
        if since is not None:
            proposal["evidence_since"] = since
        if not args.dry_run:
            text = serialise(proposal)
            if path.read_text(encoding="utf-8") != text:
                path.write_text(text, encoding="utf-8")
                print("  written: %s" % path.name)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
