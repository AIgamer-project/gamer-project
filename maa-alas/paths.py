#!/usr/bin/env python3
"""采集端写过的 episode 根目录，所有归纳脚本共用一份定义。

历史上从不同工作目录启动过采集，trace 分散在三个目录；三套默认根会让同一批
操作算出不同的 evidence。这里集中定义，调用方自行跳过不存在的目录。
"""

from pathlib import Path

PROJECT = Path(__file__).resolve().parent.parent

EPISODE_ROOTS = (
    PROJECT / "episodes",
    PROJECT / "maa-alas" / "episodes",
    PROJECT / "maa-mcp" / "episodes",
)


def default_episode_roots():
    """返回全部 episode 根（Path 列表），顺序固定。"""
    return list(EPISODE_ROOTS)
