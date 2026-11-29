# -*- coding: utf-8 -*-
"""验收器：校验 ALAS->节点图 的 proposal 产物。

用法：
    python tools/alas2maa/check_proposals.py <proposal_dir> [--nodes tools/alas2maa/out/pipeline]
返回码 0 = 全部通过，1 = 有失败。逐文件打印 FAIL 原因。

规则（与 maa-alas/plan.py 的 Plan schema v2 对齐）：
  - 顶层必须有 id / entry / steps（steps 至少 1 项）
  - steps[i] 必须有 node，且 node 必须存在于 pipeline 节点表里
  - 不允许 forbidden 字段（tokens / 密码 / 邮件发送），防止 agent 把禁词写进流程
  - entry 必须是 page_ 开头的已知页面
"""
import argparse
import json
import os
import re
import sys

PAGE_RE = re.compile(r"^page_[a-z0-9_]+$")
FORBIDDEN = ("tokens", "password", "send_mail", "purchase")


def load_nodes(pipeline_dir):
    names = set()
    for fn in os.listdir(pipeline_dir):
        if not fn.endswith(".json"):
            continue
        try:
            with open(os.path.join(pipeline_dir, fn), encoding="utf-8") as fp:
                data = json.load(fp)
        except Exception:
            continue
        if isinstance(data, dict):
            names.update(data.keys())
    return names


def check_file(path, nodes):
    errs = []
    try:
        with open(path, encoding="utf-8") as fp:
            d = json.load(fp)
    except Exception as exc:
        return ["json 解析失败: %s" % exc]

    if not isinstance(d, dict):
        return ["顶层不是对象"]

    if "id" not in d:
        errs.append("缺少 id")
    entry = d.get("entry")
    if not entry or not PAGE_RE.match(str(entry)):
        errs.append("entry 不是合法 page_*: %r" % entry)
    steps = d.get("steps")
    if not isinstance(steps, list) or not steps:
        errs.append("steps 缺失或为空")
        return errs

    for i, st in enumerate(steps):
        if not isinstance(st, dict):
            errs.append("steps[%d] 不是对象" % i)
            continue
        node = st.get("node")
        if not node:
            errs.append("steps[%d] 缺 node" % i)
        elif node not in nodes:
            errs.append("steps[%d] node 不在节点表: %s" % (i, node))

    text = json.dumps(d, ensure_ascii=False).lower()
    for bad in FORBIDDEN:
        if bad in text:
            errs.append("含禁词: %s" % bad)
    return errs


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("dir")
    ap.add_argument("--nodes", default="tools/alas2maa/out/pipeline")
    args = ap.parse_args()

    nodes = load_nodes(args.nodes)
    if not nodes:
        print("FATAL: 节点表为空（%s）" % args.nodes)
        return 1
    print("节点表: %d 个" % len(nodes))

    files = sorted(f for f in os.listdir(args.dir) if f.endswith(".json"))
    if not files:
        print("FATAL: 目录里没有 json（%s）" % args.dir)
        return 1

    bad = 0
    for fn in files:
        errs = check_file(os.path.join(args.dir, fn), nodes)
        if errs:
            bad += 1
            print("FAIL %s" % fn)
            for e in errs[:6]:
                print("      - %s" % e)
        else:
            print("ok   %s" % fn)
    print("\n总计 %d，失败 %d" % (len(files), bad))
    return 0 if bad == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
