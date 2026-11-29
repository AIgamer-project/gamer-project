# -*- coding: utf-8 -*-
"""把各批次产出的 proposal 校验后合并进仓库。

用法：python tools/alas2maa/merge_proposals.py [--dry]
- 扫描 F:/_xfer/cb/out/batch_*/*.json
- 用 check_proposals 的规则校验，通过的复制到 maa-alas/tasks/proposals/
- 同名文件默认不覆盖（已有的人工版本优先），加 --force 才覆盖
"""
import argparse
import os
import shutil
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from check_proposals import check_file, load_nodes  # noqa: E402

SRC_ROOT = r"F:\_xfer\cb\out"
DST = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..",
                   "maa-alas", "tasks", "proposals")
PIPE = os.path.join(os.path.dirname(os.path.abspath(__file__)), "out", "pipeline")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--dry", action="store_true")
    ap.add_argument("--force", action="store_true")
    args = ap.parse_args()

    nodes = load_nodes(PIPE)
    dst = os.path.abspath(DST)
    os.makedirs(dst, exist_ok=True)

    copied, skipped, failed = [], [], []
    for batch in sorted(os.listdir(SRC_ROOT)):
        d = os.path.join(SRC_ROOT, batch)
        if not os.path.isdir(d):
            continue
        for fn in sorted(os.listdir(d)):
            if not fn.endswith(".json"):
                continue
            src = os.path.join(d, fn)
            errs = check_file(src, nodes)
            if errs:
                failed.append((batch, fn, errs[:2]))
                continue
            target = os.path.join(dst, fn)
            if os.path.exists(target) and not args.force:
                skipped.append((batch, fn))
                continue
            if not args.dry:
                shutil.copy2(src, target)
            copied.append((batch, fn))

    print("节点表 %d 个 | 合并 %d | 已存在跳过 %d | 校验失败 %d"
          % (len(nodes), len(copied), len(skipped), len(failed)))
    for b, f in copied:
        print("  + %s/%s" % (b, f))
    for b, f in skipped:
        print("  = %s/%s (已存在)" % (b, f))
    for b, f, e in failed:
        print("  ! %s/%s -> %s" % (b, f, e))
    return 0 if not failed else 1


if __name__ == "__main__":
    sys.exit(main())
