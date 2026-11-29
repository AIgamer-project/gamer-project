# -*- coding: utf-8 -*-
"""ALAS -> 我们的 UI 自动同步（保留我们的补丁）。

用法：
    python tools/alas_ui/sync_from_alas.py            # 同步并报告
    python tools/alas_ui/sync_from_alas.py --dry      # 只报告会做什么

原理：
  三方合并（git merge-file）
    base   = 上次同步时的上游文件（存在 .baseline/）
    ours   = 我们目录里的文件（含 [fork] 补丁）
    theirs = 现在的上游文件（ALAS 那一份）
  - 上游新增文件         -> 直接复制
  - 上游改了、我们没动   -> 覆盖
  - 两边都动但不相邻     -> 自动合并
  - 同区域冲突           -> 保留 ours，冲突片段写到 .conflicts/

纯数据文件（json/yaml/yml/toml/html/css/js）不做合并，直接覆盖（数据不写逻辑）。
"""
import argparse
import filecmp
import os
import shutil
import subprocess
import sys

ALAS = os.environ.get("ALAS_SRC") or r"F:\Project\maaproject\alas"
UPSTREAM = os.path.join(ALAS, "module", "webui")
FORK = os.path.join(os.path.dirname(os.path.abspath(__file__)), "webui")
BASE = os.path.join(os.path.dirname(os.path.abspath(__file__)), ".baseline")
CONFLICTS = os.path.join(os.path.dirname(os.path.abspath(__file__)), ".conflicts")
DATA_EXT = (".json", ".yaml", ".yml", ".toml", ".html", ".css", ".js", ".txt")


def _read(p):
    with open(p, encoding="utf-8", errors="ignore") as fp:
        return fp.read()


def _write(p, text):
    os.makedirs(os.path.dirname(p), exist_ok=True)
    with open(p, "w", encoding="utf-8") as fp:
        fp.write(text)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--dry", action="store_true")
    args = ap.parse_args()

    if not os.path.isdir(UPSTREAM) or not os.path.isdir(FORK):
        print("路径不存在: %s / %s" % (UPSTREAM, FORK))
        return 2

    # 首次运行：只建立基线，绝不动我们的文件（否则会把补丁冲掉）
    if not os.path.isdir(BASE) or not os.listdir(BASE):
        if args.dry:
            print("首次运行会建立基线（不修改我们的文件）")
            return 0
        os.makedirs(BASE, exist_ok=True)
        for fn in sorted(f for f in os.listdir(UPSTREAM) if f.endswith(".py")):
            shutil.copy2(os.path.join(UPSTREAM, fn), os.path.join(BASE, fn))
        try:
            head = subprocess.run(["git", "-C", ALAS, "rev-parse", "--short", "HEAD"],
                                  capture_output=True, text=True).stdout.strip()
            _write(os.path.join(BASE, "COMMIT"), head + "\n")
        except Exception:
            head = "?"
        print("基线已建立（上游 commit %s），本次不修改我们的文件" % head)
        print("DONE")
        return 0

    added, updated, merged, conflict, same = [], [], [], [], []
    files = sorted(f for f in os.listdir(UPSTREAM) if f.endswith(".py"))

    for fn in files:
        up = os.path.join(UPSTREAM, fn)
        fo = os.path.join(FORK, fn)
        ba = os.path.join(BASE, fn)

        if not os.path.exists(fo):
            added.append(fn)
            if not args.dry:
                shutil.copy2(up, fo)
            continue

        if filecmp.cmp(up, fo, shallow=False):
            same.append(fn)
            continue

        if not os.path.exists(ba) or filecmp.cmp(ba, fo, shallow=False):
            # 我们没改过这个文件 -> 直接用上游
            updated.append(fn)
            if not args.dry:
                shutil.copy2(up, fo)
            continue

        # 两边都改过 -> 三方合并
        if args.dry:
            merged.append(fn)
            continue
        tmp = os.path.join(CONFLICTS, fn + ".merged")
        os.makedirs(CONFLICTS, exist_ok=True)
        rc = subprocess.run(
            ["git", "merge-file", "-p", fo, ba, up],
            capture_output=True, text=True, encoding="utf-8", errors="ignore"
        )
        out = rc.stdout or ""
        if rc.returncode == 0:
            _write(fo, out)
            merged.append(fn)
        else:
            # 冲突：保留 ours，记录冲突片段，交人工
            _write(tmp, out)
            conflict.append(fn)

    if not args.dry:
        os.makedirs(BASE, exist_ok=True)
        for fn in files:
            shutil.copy2(os.path.join(UPSTREAM, fn), os.path.join(BASE, fn))
        # 记录上游基线 commit
        try:
            head = subprocess.run(["git", "-C", ALAS, "rev-parse", "--short", "HEAD"],
                                  capture_output=True, text=True).stdout.strip()
            _write(os.path.join(BASE, "COMMIT"), head + "\n")
        except Exception:
            pass

    print("上游文件 %d 个" % len(files))
    for label, items in (("未变", same), ("新增", added), ("仅上游改(覆盖)", updated),
                         ("双方都改(已合并)", merged), ("冲突(保留ours)", conflict)):
        if items:
            print("%-16s %d: %s" % (label, len(items), ", ".join(items[:6]) + ("..." if len(items) > 6 else "")))
    if conflict:
        print("冲突片段: %s" % CONFLICTS)
    print("DONE" + (" (dry)" if args.dry else ""))
    return 0


if __name__ == "__main__":
    sys.exit(main())
