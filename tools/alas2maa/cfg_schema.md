# 控制流图（CFG）契约 v1

把 ALAS 任务的控制流抽成"基本块 + 条件边 + 循环"，再由编译器落成带 `next`/`on_fail` 的 pipeline 节点。
**节点名只能取 `tools/alas2maa/out/pipeline/*.json` 里已有的名字**（2,285 个）。

## 顶层
```json
{
  "task": "TASK_COMMISSION",
  "entry": "page_commission",
  "entry_block": "B1",
  "blocks": { "B1": { ... } },
  "exits": ["B9"]
}
```

## 块（blocks 的每个值）
| 字段 | 必填 | 含义 |
|---|---|---|
| `kind` | 是 | `action`（点一下）/ `check`（只看不点）/ `loop`（重复直到条件成立）/ `end`（结束） |
| `do` | 是 | 依次执行的节点名数组（可为空数组，`end` 块必须为空） |
| `next` | 否 | 成功后的下一块 id；`end` 块为 `null` |
| `on_fail` | 否 | 失败（识别不到）跳转的块 id |
| `repeat` | `loop` 必填 | `{"check": ["节点名"], "max": 10}`：重复 `do` 直到 `check` 命中或超过 max |
| `note` | 否 | 一句中文，写清 ALAS 里对应的函数/条件 |

## 硬规则
1. 所有 `do` / `repeat.check` 里的节点名必须存在于节点表。
2. 所有 `next` / `on_fail` 指向的块 id 必须存在；`end` 块 `next` 必须为 `null`。
3. 从 `entry_block` 出发，每个块都要能到达某个 `exits` 里的块（不允许孤岛）。
4. `kind=loop` 必须有 `repeat`，且 `repeat.max` 在 1..50。
5. 一个任务最多 40 个块（超了说明粒度太细，合并连续动作）。
