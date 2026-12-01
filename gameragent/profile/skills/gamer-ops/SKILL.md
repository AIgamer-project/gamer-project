---
name: gamer-ops
description: Use when driving the game through maa-core primitives.
version: 1.0.0
---

# 用 maa-core 原语干活

## 铁律

1. **先看再动**：任何点击前必须 `maa_page`（或 `maa_screenshot`）确认当前页；
   页面未知就停，不要"猜着点"。
2. **导航走路由**：跨页面用 `maa_goto` / `maa_route`，不要自己拼点击序列；
   路由失败时用 `maa_route` 看它为什么说没路（缺边/别名）。
3. **动作只落原语**：click / swipe / key / long_press / input_text 都有预算与越界检查，
   不要绕过核心直接调 adb。
4. **证据要落地**：走过的路写进 trace（`maa_trace`），新发现写成 proposal，
   固化由编译器负责，不由 agent 直接改 pipeline。
5. **失败即停**：连续两次同样失败，停下来报告，不要重试到动作预算耗尽。

## 典型链路

```
maa_page            → 当前页 + 置信度
maa_route           → 到目标页的机械路径（含歧义边提示）
maa_goto            → 按路径执行（内部会重分类校验落点）
maa_click_node      → 单点一个节点（需要 expect_page 时带上）
maa_run_task        → 跑一个已编译任务（单元级）
maa_trace / maa_usage → 复盘与成本
```

## 禁区

- 不点 `*_CONFIRM*` / `*_BUY*` / `*_PURCHASE*`（除非任务书明确要求且已核过节点语义）；
- 不用 `maa_start_emulator` / `maa_stop_emulator`（那属于运维，不是 agent 决策）；
- 不在页面未知状态下发任何"中性点击"以外的动作。
