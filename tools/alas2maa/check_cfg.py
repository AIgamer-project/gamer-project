# -*- coding: utf-8 -*-
"""CFG 校验器：校验 hy4flash 抽出的控制流图。

用法：python tools/alas2maa/check_cfg.py <cfg_dir|file>
返回码 0 = 全部通过。规则见 cfg_schema.md。
"""
import argparse
import json
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from check_proposals import load_nodes  # noqa: E402

PIPE = os.path.join(os.path.dirname(os.path.abspath(__file__)), "out", "pipeline")
KINDS = ("action", "check", "loop", "end")
MAX_BLOCKS = 40


def check_cfg(path, nodes):
    errs = []
    try:
        with open(path, encoding="utf-8") as fp:
            d = json.load(fp)
    except Exception as exc:
        return ["json 解析失败: %s" % exc]

    for k in ("task", "entry", "entry_block", "blocks", "exits"):
        if k not in d:
            errs.append("缺字段 %s" % k)
    if errs:
        return errs

    blocks = d["blocks"]
    if not isinstance(blocks, dict) or not blocks:
        return ["blocks 为空"]
    if len(blocks) > MAX_BLOCKS:
        errs.append("块数 %d 超过上限 %d" % (len(blocks), MAX_BLOCKS))
    if d["entry_block"] not in blocks:
        errs.append("entry_block 不存在: %s" % d["entry_block"])

    exits = set(d.get("exits") or [])
    for e in exits:
        if e not in blocks:
            errs.append("exits 指向不存在的块: %s" % e)

    for bid, b in blocks.items():
        if not isinstance(b, dict):
            errs.append("%s 不是对象" % bid)
            continue
        kind = b.get("kind")
        if kind not in KINDS:
            errs.append("%s kind 非法: %r" % (bid, kind))
        do = b.get("do")
        if not isinstance(do, list):
            errs.append("%s do 必须是数组" % bid)
            do = []
        for n in do:
            if n not in nodes:
                errs.append("%s.do 节点不在表里: %s" % (bid, n))
        nxt = b.get("next", "__missing__")
        if kind == "end":
            if nxt is not None:
                errs.append("%s 是 end，next 必须为 null" % bid)
        else:
            if nxt == "__missing__" or nxt is None:
                errs.append("%s 非 end 块必须有 next" % bid)
            elif nxt not in blocks:
                errs.append("%s.next 指向不存在的块: %s" % (bid, nxt))
        of = b.get("on_fail")
        if of is not None and of not in blocks:
            errs.append("%s.on_fail 指向不存在的块: %s" % (bid, of))
        if kind == "loop":
            rep = b.get("repeat")
            if not isinstance(rep, dict):
                errs.append("%s 是 loop 但没有 repeat" % bid)
            else:
                for n in rep.get("check") or []:
                    if n not in nodes:
                        errs.append("%s.repeat.check 节点不在表里: %s" % (bid, n))
                mx = rep.get("max")
                if not isinstance(mx, int) or not (1 <= mx <= 50):
                    errs.append("%s.repeat.max 非法: %r" % (bid, mx))
        if kind == "end" and do:
            errs.append("%s 是 end，do 必须为空" % bid)

    # 可达性：每个块都要能到某个 exit
    if not errs:
        def targets(bid):
            b = blocks[bid]
            out = []
            for k in ("next", "on_fail"):
                v = b.get(k)
                if v:
                    out.append(v)
            return out

        can_exit = set(exits)
        changed = True
        while changed:
            changed = False
            for bid, b in blocks.items():
                if bid in can_exit:
                    continue
                if any(t in can_exit for t in targets(bid)):
                    can_exit.add(bid)
                    changed = True
        for bid in blocks:
            if bid not in can_exit:
                errs.append("%s 无法到达任何 exit" % bid)
        if d["entry_block"] not in can_exit:
            errs.append("entry_block 到不了 exit")

    return errs


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("path")
    ap.add_argument("--nodes", default=PIPE)
    args = ap.parse_args()

    nodes = load_nodes(args.nodes)
    if not nodes:
        print("FATAL: 节点表为空")
        return 1

    files = []
    if os.path.isdir(args.path):
        files = [os.path.join(args.path, f) for f in sorted(os.listdir(args.path)) if f.endswith(".json")]
    else:
        files = [args.path]
    if not files:
        print("FATAL: 没有 json")
        return 1

    bad = 0
    for p in files:
        errs = check_cfg(p, nodes)
        if errs:
            bad += 1
            print("FAIL %s" % os.path.basename(p))
            for e in errs[:8]:
                print("      - %s" % e)
        else:
            print("ok   %s" % os.path.basename(p))
    print("\n总计 %d，失败 %d" % (len(files), bad))
    return 0 if bad == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
