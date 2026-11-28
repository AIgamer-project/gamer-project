# 演习逻辑对照：ALAS 原版 vs 我们的编译产物

> 2026-11-28。起因：真机把「刷新对手」白刷了一次 —— 我们的编译产物把 ALAS 的门控逻辑丢了。
> 本文把 `alas/module/exercise/` 的逻辑逐条挖出来，对照我们的 `master.json` / proposals / 引擎。
> 源文件：`alas/module/exercise/exercise.py`(242 行)、`combat.py`(192 行)、`opponent.py`(122 行)。

## 一、ALAS 的完整流程（带行号）

### 1. `run()` — 主循环（exercise.py:197-242）

| # | 动作 | 行号 | 说明 |
|---|---|---|---|
| 1 | `ui_ensure(page_exercise)` | 198 | 确保在演习页 |
| 2 | `_get_opponent_change_count()` | 200 | 同一天沿用已用刷新次数；**换服务器日清零** |
| 3 | `_get_exercise_strategy()` | 203 | `aggressive` → `preserve=0`；否则 `preserve=5` + 元帅时间窗 |
| 4 | OCR `PERIOD_REMAIN` | 205 | 赛季剩余时长 |
| 5 | 元帅窗口内 或 剩余 < 6h → `preserve=0` | 208-218 | 梭哈，不留次数 |
| 6 | `while 1: OCR REMAIN; if REMAIN <= preserve: break` | 220-223 | **先看还有几次可打** |
| 7 | `_exercise_once()` 或 `_exercise_easiest_else_exp()` | 226-229 | 见下 |
| 8 | `if not success: break`（刷新耗尽） | 230-232 | |
| 9 | 收尾：写回 `OpponentRefreshValue`，按「剩余≤preserve 或 刷新≥5」延迟到服务器更新 | 237-242 | 调度语义 |

### 2. `_exercise_once()` — 刷新在这里（exercise.py:103-123）

```python
self._opponent_fleet_check_all()          # ← 先"看"：4 个对手逐个探查
while 1:
    for opponent in self._opponent_sort(): # 按策略排序后逐个打
        success = self._combat(opponent)
        if success: return True
    if self.opponent_change_count >= 5:    # ← 5 次上限
        return False
    self._new_opponent()                   # ← 只有"4 个全打不过"才刷
    self._opponent_fleet_check_all()
```

### 3. `_new_opponent()`（exercise.py:81-89）

点 `NEW_OPPONENT` → `opponent_change_count += 1` → **写 config** `Exercise_OpponentRefreshValue` → `ensure_no_info_bar(3s)`。

### 4. `_opponent_fleet_check_all()`（opponent.py:98-109）

对 4 个对手：`点开 OPPONENT[i,0]` → 详情页 OCR **舰队战力(power)** + **等级(level)** → `BACK_ARROW` 退回。这是"看"的那一步。

### 5. `get_priority()` / `_opponent_sort()`（opponent.py:75-91, 111-122）

- `easiest*`：`(1 - 等级和/MAX_LVL_SUM)*100 - 平均战力`
- 其他：`等级和 / 6`
- 排序：优先级降序，逐个打。

### 6. `_combat()`（combat.py:169-192）

`_choose_opponent(index)` → `Exercise_OpponentTrial` 次重试（`_combat_preparation` + `_combat_execute`）→ 全失败 `_preparation_quit()`。

### 7. `_combat_execute()`（combat.py:35-134）— 战斗判定/撤退

| 信号 | 行为 |
|---|---|
| `_in_exercise()` / `BATTLE_PREPARATION` | 结束循环 |
| `BATTLE_STATUS_S` / `BATTLE_STATUS_D` | 点 `CLICK_SAFE_AREA`；**D = 输** |
| `GET_ITEMS_1`（仅结算后） | 点安全区 |
| `EXP_INFO_S` / `EXP_INFO_D` / `OPTS_INFO_D` | 点 |
| `handle_combat_quit` / `quit_reconfirm` | 手动撤退 |
| **低血**：`_at_low_hp` + `Timer(1.5s, count=2)` | 触发则点暂停 → 撤退 |
| 弹窗 | 紧急委托 / 大舰队 / 投票 / 任务 |

### 8. 配置项（`Exercise_*`）

`OpponentChooseMode`(leftmost/weakest/easiest_else_exp) · `OpponentTrial` · `LowHpThreshold` ·
`ExerciseStrategy`(aggressive/sun18…fri18) · `OpponentRefreshValue` / `OpponentRefreshRecord` · 保留次数 `preserve`。

## 二、我们这边对应到什么程度

| ALAS 逻辑 | `master.json` 字段 | 编译产物 / 引擎 | 状态 |
|---|---|---|---|
| 一天打几次 | `when.max_runs`（现设 **10**） | `maa_queue` 判 `max_runs` | ✅ 已验证（10 次后 `reason=max_runs`） |
| 恢复节奏 | `when.every_min`（现设 **120**）/ `when.refill_min` | `every_min` 已实现；`refill` 未实现 | ⚠️ 部分（靠 every_min 控速） |
| 可运营时段 | `when.window` | 已实现 | ✅ |
| 保留次数 `preserve` | `when.preserve`（现设 0） | **无消费者** | ❌ |
| 刷新上限 5 次 | 无 | proposal 曾写成 `click_if_present` | ❌ 已删步止血，逻辑仍未实现 |
| 刷新计数跨天持久 | 无 | 无 | ❌ |
| 4 对手战力/等级探查 | 无 | 无 | ❌ |
| 对手排序策略 | 无 | 无 | ❌ |
| 战败换下一个对手 | 无 | 无 | ❌ |
| `OpponentTrial` 重试 | 无 | 无 | ❌ |
| 低血撤退（1.5s×2 确认） | `snapshot.watch.hp_threshold=0.35` | 单点阈值，无二次确认 | ⚠️ |
| 结算判定 S/D | `snapshot.watch.done_nodes` | 有节点，但 `EXP_INFO_S` 模板已过期(0.471) | ⚠️ |

**结论**：编译产物只能表达"点击链"，ALAS 的这些**判定 / 计数 / 循环 / 持久化**必须变成引擎能力或 pipeline 条件节点。这不是补数据能解决的。

## 三、本轮的配置决定

`maa-alas/task_queue/master.proposed.json`：

```jsonc
"EXERCISE_PREPARE": { "when": {
    "window": ["06:00","23:59"], "max_runs": 10, "every_min": 120,
    "refill_min": 120, "max_attempts": 3, "preserve": 0, "gate": "compiled" } }
"EXERCISE_OPEN":   { "when": { "max_runs": 1, "every_min": 120 } }   // 导航任务，一天一次
```

验证（`maa_queue --dry-run`）：
- 当日已有 10 条成功 → `{"due":false,"reason":"max_runs"}`
- 当日 1 条成功 → `{"due":false,"reason":"every_min_not_yet","next_due":"+120min"}`

## 四、下一步（按性价比）

1. **刷新门控**：战力探查 + 5 次上限 + 跨天持久计数（先写设备无关单测）
2. **低血撤退 + 结算状态机**：用真机帧重测 `BATTLE_STATUS_S/D`、`PAUSE` 消失信号
3. `preserve` / 元帅时间窗
