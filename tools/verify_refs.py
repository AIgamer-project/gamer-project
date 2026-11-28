"""引用核验：把文档里的 `file.py:123` / `file.cpp:123` 逐条回读，判断行号是否指向真实内容。

用法：
    python tools/verify_refs.py docs/_审计_重复截图与重复分类.md
    python tools/verify_refs.py <file.md> --root F:\\Project\\maaproject

判定：
  OK    文件存在且行号在范围内
  BAD   文件不存在，或行号越界
输出最后一行：`TOTAL OK=n BAD=m`（BAD 必须为 0 才算通过，退出码 0/1）。
"""

import argparse
import os
import re
import sys
from pathlib import Path

# 匹配 path.ext:line 或 path:line（允许 Windows 反斜杠与目录）
PATTERN = re.compile(r"([A-Za-z0-9_./\\\-]+\.[A-Za-z0-9_]+):(\d+)(?:-(\d+))?")


def build_index(root: Path):
    """basename -> [paths]，用于解析只写文件名的短路径。"""
    index = {}
    for path in root.rglob("*"):
        if path.is_file():
            index.setdefault(path.name, []).append(path)
    return index


def count_lines(path: Path):
    try:
        return sum(1 for _ in open(path, encoding="utf-8", errors="replace"))
    except OSError:
        return -1


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("document")
    ap.add_argument("--root", default=r"F:\Project\maaproject")
    args = ap.parse_args()

    root = Path(args.root)
    doc = Path(args.document)
    if not doc.is_file():
        print("verify_refs: 文档不存在: %s" % doc, file=sys.stderr)
        return 2

    index = build_index(root)
    text = doc.read_text(encoding="utf-8", errors="replace")
    ok = 0
    bad = 0
    for match in PATTERN.finditer(text):
        raw, start, end = match.group(1), int(match.group(2)), match.group(3)
        candidate = root / raw.replace("/", os.sep)
        if not candidate.is_file():
            hits = index.get(Path(raw).name, [])
            # 短路径：只在 basename 唯一时可用于定位
            if len(hits) == 1:
                candidate = hits[0]
            elif len(hits) > 1 and any(str(h).endswith(raw.replace("/", os.sep)) for h in hits):
                candidate = next(h for h in hits if str(h).endswith(raw.replace("/", os.sep)))
            else:
                bad += 1
                print("BAD  %s:%s  文件不存在（basename 命中 %d）" % (raw, start, len(hits)))
                continue
        total = count_lines(candidate)
        limit = int(end) if end else start
        if total <= 0 or limit > total:
            bad += 1
            print("BAD  %s:%s  行号越界（文件共 %d 行）" % (raw, limit, total))
            continue
        ok += 1
        line = open(candidate, encoding="utf-8", errors="replace").read().splitlines()[start - 1]
        print("OK   %s:%s  %s" % (raw, start, line.strip()[:80]))

    print("TOTAL OK=%d BAD=%d" % (ok, bad))
    return 0 if bad == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
