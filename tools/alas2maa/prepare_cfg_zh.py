# -*- coding: utf-8 -*-
"""为"翻译 ALAS 节点图"生成分片与任务书（免费模型并行跑）。

产物：
  tools/alas2maa/out/cfg_zh_shards.json     分片清单
  tools/alas2maa/prompts/cfg_zh/shard_N.md  每片的完整任务书（自包含）
"""
import argparse
import json
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
CFG = ROOT / "tools" / "alas2maa" / "out" / "cfg"
OUT = ROOT / "tools" / "alas2maa" / "out" / "cfg_zh"
PROMPTS = ROOT / "tools" / "alas2maa" / "prompts" / "cfg_zh"

SCHEMA = '''{
  "task": "TASK_XXX",
  "summary": "一句话说明这个任务在游戏里做什么（中文）",
  "blocks": {
    "B1": {
      "zh": "这一步在游戏里做什么（1-2 句中文，说人话）",
      "nodes": { "ALAS_SOME_NODE": "节点中文名" }
    }
  }
}'''

BRIEF = """# 任务：把 ALAS 控制流图翻译成中文（分片 {idx}/{total}）

你是**翻译器**，不是程序员。仓库根目录：`F:\\Project\\maaproject`（所有路径相对它）。

## 背景
`tools/alas2maa/out/cfg/` 下每个 JSON 是一个游戏任务的控制流图（块=步骤，块里的 `do`=这一步要点的节点名）。
节点名是 ALAS 的英文代号（例如 `ALAS_RETIRE_DOCK_FILTER`），现在要翻成中文给界面用。

## 你负责的输入（只读，不要改）
{file_list}

## 你唯一的输出（只写这些文件，别的一律不碰）
{out_list}

## 输出格式（严格按这个 schema，字段名不许改）
```json
{schema}
```

## 翻译规则
1. `blocks` 必须**原样保留**所有块 id（B1、B2…），一个都不能少、不能多。
2. 每个块 `do` 里的**每一个节点名**都必须在 `nodes` 里有一条中文名（key 是原节点名，一个字符都不改）。
3. `zh` 写"这一步在游戏里做什么"，1–2 句中文，操作视角；`note` 是线索（ALAS 代码的注释），可参考但不要照抄英文函数名。
4. `summary` 一句话说清这个任务的目的（例如"让舰船自动觉醒"）。
5. 吃不准的节点按名字直译（`DOCK_FILTER`=船坞筛选，`DOCK_EMPTY`=船坞已空），**不要编造游戏里没有的行为**。
6. 全部中文用简体；节点名、块 id、task 名保持原样（英文/编号）。

## 自检（必须执行，结果必须全部 OK，不 OK 就改到 OK）
```bash
python tools/alas2maa/check_cfg_zh.py tools/alas2maa/out/cfg_zh/<你产出的文件>
```
自检会核对：块 id 是否齐全、每个节点是否都有中文名、中文是否非空。只要你负责的每个文件都 `OK`，才算完成。

## 交付
- 在原位写文件（覆盖即可），不要新建别的文件、不要改 cfg/ 源文件、不要动仓库其它目录。
- 全部写完后，最后一行输出：`DONE shard {idx}`。
"""


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--shards", type=int, default=8)
    ns = ap.parse_args()

    tasks = []
    for f in sorted(CFG.glob("*.json")):
        data = json.loads(f.read_text(encoding="utf-8"))
        blocks = data.get("blocks") or {}
        nodes = sum(len(b.get("do") or []) for b in blocks.values())
        tasks.append({"task": data["task"], "file": f.name, "bytes": f.stat().st_size,
                      "blocks": len(blocks), "nodes": nodes})
    tasks.sort(key=lambda t: (-t["bytes"], t["task"]))

    bins = [{"idx": i, "tasks": [], "bytes": 0} for i in range(ns.shards)]
    for t in tasks:                                  # 贪心：塞进当前最轻的一片
        light = min(bins, key=lambda b: b["bytes"])
        light["tasks"].append(t["task"])
        light["bytes"] += t["bytes"]

    OUT.mkdir(parents=True, exist_ok=True)
    PROMPTS.mkdir(parents=True, exist_ok=True)
    shards_path = ROOT / "tools" / "alas2maa" / "out" / "cfg_zh_shards.json"
    shards_path.write_text(json.dumps({"shards": bins}, ensure_ascii=False, indent=2) + "\n",
                           encoding="utf-8")

    for b in bins:
        idx = b["idx"]
        fl = "\n".join("- `tools/alas2maa/out/cfg/%s.json`（%d 块 / %d 个节点）"
                       % (t, next(x["blocks"] for x in tasks if x["task"] == t),
                          next(x["nodes"] for x in tasks if x["task"] == t))
                       for t in b["tasks"])
        ol = "\n".join("- `tools/alas2maa/out/cfg_zh/%s.json`" % t for t in b["tasks"])
        brief = BRIEF.format(idx=idx, total=ns.shards, file_list=fl, out_list=ol, schema=SCHEMA)
        (PROMPTS / ("shard_%d.md" % idx)).write_text(brief, encoding="utf-8")

    print("shards:", ns.shards, "| tasks:", len(tasks))
    for b in bins:
        print("  shard %d: %d tasks, %d KB -> %s"
              % (b["idx"], len(b["tasks"]), b["bytes"] // 1024, ", ".join(b["tasks"])))
    print("briefs:", str(PROMPTS))


if __name__ == "__main__":
    main()
