# -*- coding: utf-8 -*-
"""CFG -> 可执行 plan（我们的 runner 用的 {"nodes":[...]} 格式）。

用法：python tools/alas2maa/cfg_to_plan.py <cfg.json> [--out DIR]

映射规则：
  action/check 块 -> 按 do 顺序逐个 {"run": 节点}
  loop 块        -> {"run_any": do, "rounds": max, "stop_when": check[0]}（check 命中即退出）
  end 块         -> 结束
  on_fail        -> 在对应块之后追加该失败分支的步骤（带 "on_fail_of" 标记，便于人工核对）

注意：plan 是把 CFG 线性化后的执行序；跳转不会真的回跳（runner 不含 label），
      所以 on_fail 分支被内联成"失败后补做"的步骤，保证可跑且可读。
"""
import argparse
import json
import os
import sys


def load(path):
    with open(path, encoding="utf-8") as fp:
        return json.load(fp)


def compile_cfg(cfg):
    blocks = cfg["blocks"]
    steps = []
    seen = set()

    def emit(bid, tag=None):
        if bid in seen:
            return
        seen.add(bid)
        b = blocks[bid]
        kind = b.get("kind")
        do = list(b.get("do") or [])
        note = b.get("note")

        if kind == "end":
            steps.append({"end": True, "block": bid, "note": note})
            return

        if kind == "loop":
            rep = b.get("repeat") or {}
            step = {
                "run_any": do,
                "rounds": int(rep.get("max") or 10),
                "iter_timeout": 2500,
                "idle_rounds": 2,
                "block": bid,
            }
            if rep.get("check"):
                step["stop_when"] = rep["check"][0]
            if note:
                step["note"] = note
            steps.append(step)
        else:
            for n in do:
                st = {"run": n, "block": bid}
                if tag:
                    st["on_fail_of"] = tag
                if note:
                    st["note"] = note
                steps.append(st)

        nxt = b.get("next")
        of = b.get("on_fail")
        if nxt:
            emit(nxt)
        if of and of not in seen:
            emit(of, tag=bid)

    emit(cfg["entry_block"])
    return {
        "task": cfg.get("task"),
        "entry": cfg.get("entry"),
        "source": os.path.basename(cfg.get("__path__", "")),
        "nodes": steps,
    }


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("cfg")
    ap.add_argument("--out", default="tools/alas2maa/out/plans")
    args = ap.parse_args()

    cfg = load(args.cfg)
    cfg["__path__"] = args.cfg
    plan = compile_cfg(cfg)

    os.makedirs(args.out, exist_ok=True)
    name = "%s.json" % (cfg.get("task") or "UNKNOWN")
    dst = os.path.join(args.out, name)
    with open(dst, "w", encoding="utf-8") as fp:
        json.dump(plan, fp, ensure_ascii=False, indent=2)

    loops = sum(1 for s in plan["nodes"] if "run_any" in s)
    runs = sum(1 for s in plan["nodes"] if "run" in s)
    ends = sum(1 for s in plan["nodes"] if s.get("end"))
    print("写出 %s" % dst)
    print("步骤 %d（单点 %d / 轮询 %d / 结束 %d）" % (len(plan["nodes"]), runs, loops, ends))
    return 0


if __name__ == "__main__":
    sys.exit(main())
