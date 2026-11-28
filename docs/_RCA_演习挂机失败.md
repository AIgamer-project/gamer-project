# RCA：`TASK_EXERCISE_RUN` 演习挂机失败（只读排查）

- 排查性质：**只读**。未改任何 `.cpp` / `.hpp` / `.json` / `.py`，未连设备、未跑真机。
- 本文件是唯一产物；下文所有 `文件:行` 均为绝对路径 `f:\Project\maaproject\...` 的相对写法。
- 覆盖：`TASK_EXERCISE_RUN` 6 次运行 —— 3 成（`160002` / `160716` / `172252`）、3 败（`160301` / `160621` / `180344`）。
- 本次**实际执行**了一次无设备、无文件写入的离线 `cv2.matchTemplate` 复核（命令与结果见 §2 Q4 / §4.1 B），用于把「需人工看图」的结论变成可复现实测结论。

## 0. 行号基准与版本 caveat（先读）

- `maa-mcp/src/progressive.cpp` 当前为 **3856 行 / 153654 字节 / mtime `2026-11-25 00:42:30`**（`stat` 实测）；6 次 episode 都发生在 `2026-11-22`。**即当前源码在这些 episode 之后被改过**，本文所有 `progressive.cpp:行` 一律以当前 3856 行版为准。
- 三条失败 reason 的字符串与当前代码路径完全对得上（`progressive.cpp:1037` = `none of [..] appeared within N ms`；`watcher.hpp:216` = `watch timeout: none of done_nodes appeared within N ms`），`watcher.hpp` mtime `2026-11-22 17:19:45`，早于 `172252`(17:22) 与 `180344`(18:03)，**是当时真正跑的那份**。故逻辑结论成立，仅行号需按当前文件定位。
- 任务书写的「`progressive.cpp:1684` 起是 watch 分支」是旧版行号；当前 watch 分支在 `progressive.cpp:1600-1730`，普通校验段在 `progressive.cpp:1732-1780`。
- 两份 proposal `maa-alas/tasks/proposals/TASK_EXERCISE_RUN.json` 与 `maa-alas/tasks/drafts/TASK_EXERCISE_RUN.json`：**各 2598 字节、mtime 同为 `2026-11-22 18:02:42.348036400`、`diff` 输出为空（EXIT=0）**，逐字节相同。
- `180344` 首行时间 `18:03:46.352`（`episodes/ep_20261122_180344/trace.jsonl:1`）晚于 proposal mtime `18:02:42` → **180344 跑的就是当前这份**；`172252`(17:22) 跑的是更早版本。

---

## 1. 三个失败各自的最可能根因

### 1.1 `ep_20261122_160301` —— 「等战斗结束」挂在战斗开始之前，且当时 proposal 根本没有点「出击」的步

**根因一句话**：那次 step5 = `ALAS_EXERCISE_START` 上挂 `expect_any=[ALAS_COMBAT_BATTLE_STATUS_S, ALAS_COMBAT_GET_ITEMS_1]` + `timeout_ms=150000`（`trace.jsonl:5`），点完只到编队/出击准备页（失败截图 `maa-alas/graph/failed_clicks/20261122_160542_ALAS_EXERCISE_START.png` 可见「编队 / 主力舰队 15836 / 右下角 出击 WEIGH ANCHOR」），而该版 trace 从 step5 直接跳到 step6 `ALAS_EXERCISE_BACK_TO_LIST`（`trace.jsonl:6`），**不存在任何 `ALAS_EXERCISE_SORTIE` 步**，战斗从未打响，两个结算节点 150s 内必然不出现。

证据：
- `episodes/ep_20261122_160301/trace.jsonl:5`：`"reason":"none of [ALAS_COMBAT_BATTLE_STATUS_S|ALAS_COMBAT_GET_ITEMS_1] appeared within 150000 ms"`，`"cost_ms":153188`，`"intent":"开始演习并等战斗结束（ALAS: BATTLE_PREPARATION→BATTLE_STATUS）"`，`"step":5`；`:7` 为同 reason 的 summary。
- 该 reason 格式出自 `progressive.cpp:1037`，调用点 `progressive.cpp:1771`（`wait_for_any_node(expect_nodes, step_timeout, ...)`）；`step_timeout` 来自 `progressive.cpp:1360`。
- 等待的两个节点都属于**战斗结束之后**：`ALAS_COMBAT_BATTLE_STATUS_S` 见 `tools/alas2maa/out/pipeline/alas_combat.json:242-261`，`ALAS_COMBAT_GET_ITEMS_1` 见 `alas_combat.json:502-521`。
- 现场截图（本次 `ViewImage` 实看）：`f:\Project\maaproject\maa-alas\graph\failed_clicks\20261122_160542_ALAS_EXERCISE_START.png` 为编队页，无任何结算/掉落/评价画面 → 战斗未开始。

### 1.2 `ep_20261122_160621` —— `expect_node` 用了一个大世界(OS)节点，演习里永不出现；同样没点「出击」

**根因一句话**：那次 step5 的 `expect_node=[ALAS_OS_COMBAT_BATTLE_PREPARATION]`（`trace.jsonl:5`）是 Operation Siren 作战准备页节点（`alas_os_combat.json:2-14`，模板 `alas/os_combat/BATTLE_PREPARATION.png`），被误用进演习任务，20s 内不可能命中；trace 同样从 step5 直接到 step6 `BACK_TO_LIST`（`trace.jsonl:6`），无 `SORTIE` 步，画面停在编队页。

证据：
- `episodes/ep_20261122_160621/trace.jsonl:5`：`"reason":"none of [ALAS_OS_COMBAT_BATTLE_PREPARATION] appeared within 20000 ms"`，`"cost_ms":21257`，`"intent":"开始演习 → 等编队页"`；`:7` summary 同 reason。
- `tools/alas2maa/out/pipeline/alas_os_combat.json:2-14`：`"ALAS_OS_COMBAT_BATTLE_PREPARATION"`，`recognition: TemplateMatch`，`template: ["alas/os_combat/BATTLE_PREPARATION.png"]`，`roi [1001,594,257,118]`，`threshold 0.85`。文件名与模板目录 `alas/os_combat/` 均属大世界，不是演习（`alas_exercise.json` 内无此节点）。
- 现场截图（本次 `ViewImage` 实看）：`f:\Project\maaproject\maa-alas\graph\failed_clicks\20261122_160649_ALAS_EXERCISE_START.png` 同为编队页（15836 / 14418 / 出击按钮），与 `160301` 的失败帧几乎一致 → 同样卡在战斗开始前。
- 20s 来源见 §2 Q6。

### 1.3 `ep_20261122_180344` —— watch 的 `done_nodes` 漏了 S 评价结算页节点；战斗结束第一屏是 S 结算页且需要点击才会进下一屏

**根因一句话**：超时那一刻屏幕是 `VICTORY / 大获全胜 / 大号 S / 战斗评价 / 点击继续` 的结算页，而 `done_nodes=[ALAS_COMBAT_GET_ITEMS_1, ALAS_COMBAT_BATTLE_STATUS_D]`（`proposals/TASK_EXERCISE_RUN.json:39-42`）里 GET_ITEMS_1 是**下一屏**的掉落弹窗、D 与 S 是不同模板，三者都不匹配这一屏，且 watch 是纯探测循环不点击（`watcher.hpp:135-148`），于是 42 次轮询空转到 180s。

证据：
- `episodes/ep_20261122_180344/trace.jsonl:6`：`"op":"watch"`，`"done":false,"polls":42,"low_hp_hits":0,"min_hp":-1,"last_hp":-1`；`:7`：`"reason":"watch timeout: none of done_nodes appeared within 180000 ms"`，`cost_ms=183479`，`probe_ms=183434`，`failure_shot` 指向 `maa-alas/graph/failed_clicks/20261122_180657_ALAS_EXERCISE_SORTIE.png`。
- 超时帧（本次 `ViewImage` 实看）：`f:\Project\maaproject\maa-alas\graph\failed_clicks\20261122_180657_ALAS_EXERCISE_SORTIE.png` = VICTORY / 大获全胜 / 大号 **S** / 战斗评价 / 「点击继续 TOUCH TO CONTINUE」。落盘逻辑 `progressive.cpp:1795-1799`，写 trace 字段 `progressive.cpp:1885-1887`。
- **本次离线模板匹配实测**（无设备、无文件写入；见 §4.1 B 可复现命令），按 `alas_combat.json` 的 roi + `threshold 0.85`、并按 `progressive.cpp:966-970` 的 `roi_margin=30` 扩框：
  - 超时帧：`BATTLE_STATUS_S` = **0.9344 → 命中**；`BATTLE_STATUS_D` = 0.1649 / 0.4770 → 不命中；`GET_ITEMS_1` = 0.3053 → 不命中。
  - 编队页 `shots/005.png`：S = 0.5152、D = 0.7850、GET_ITEMS_1 = -0.0152 → 全不命中（说明 S 不会在出击前误触发）。
  - 战斗中帧 `episodes/ep_20261122_172252/shots/006.png`：S = 0.3658 / 0.4018 → 不命中。
  - 掉落弹窗 `shots/006.png`：`GET_ITEMS_1` = **0.9852 → 命中**，S = 0.3140、D = 0.0468 → 不命中。
- 节点定义：`ALAS_COMBAT_BATTLE_STATUS_S` = `alas_combat.json:242-261`（模板 `alas/combat/BATTLE_STATUS_S.png`，roi `[613,267,139,80]`，threshold 0.85 = `:253`）；`ALAS_COMBAT_BATTLE_STATUS_D` = `alas_combat.json:222-241`（roi `[588,161,81,186]`，threshold 0.85 = `:233`）；`ALAS_COMBAT_GET_ITEMS_1` = `alas_combat.json:502-521`（roi `[508,187,263,96]`）。A/B/C 同级节点在 `alas_combat.json:162` / `:182` / `:202`。
- watch 主循环「任一 done 命中即结束」`watcher.hpp:135-148`；超时分支 `watcher.hpp:215-219`（字符串在 `:216`）；`timeout_ms=180000` 来自 `proposals/TASK_EXERCISE_RUN.json:52`，经 `progressive.cpp:1626` 写入 `spec.timeout_ms`。
- 结论链：战斗结束 → **S 评价结算页（本次超时帧）** →（需一次「点击继续」）→ `GET_ITEMS_1` 掉落弹窗（`episodes/ep_20261122_180344/shots/006.png`，是 `trace.jsonl:8` 退出步的 shot）→（再点击）→ 后续结算。当前 `done_nodes` 把「结算页」这一屏整个漏掉，又把「掉落弹窗」放到了 watch 永远走不到的位置。

> **附：对「3 成」的修正（证据支撑，不推翻任务书口径）**
> - `160002`（`trace.jsonl:5`）step5 `ALAS_EXERCISE_START` 只有 `cost_ms:513` 的一次点击、`:6` 直接是 `GET_ITEMS_1`（`skipped:true`）——该版连战斗结束等待都没有。
> - `160716`（`trace.jsonl:6`）是 `ALAS_EXERCISE_SORTIE` 的普通点击+等待（`cost_ms:39814`），无 `op:watch`。
> - `172252`（`trace.jsonl:6`）watch 在 `polls=3` 就报 `hit_node=ALAS_COMBAT_BATTLE_STATUS_D`，而 `episodes/ep_20261122_172252/shots/006.png` 实看是**战斗进行中**画面（顶部 `04:50` 计时、伤害数字、血条）；本次离线匹配显示该帧上 `BATTLE_STATUS_D` 在 `roi_margin=30` 下得分 **0.8637 ≥ 0.85 → 误命中**。即 `172252` 的「成功」很可能是 D 模板（`21x126` 近纯色竖条）在战斗中画面的**假阳性提前退出**，不是战斗真结束。
> - 故 6 次跑的至少是四份不同 proposal，且「成」里有一次是假阳性；这解释了为何同一份当前 proposal 在 `172252` 与 `180344` 一成一败。

---

## 2. 六个问题逐条回答

### Q1 `expect_node: ["ALAS_EXERCISE_SORTIE"]` 有没有意义？等于「必然通过」吗？

**答：等于必然通过，step4 实际没有任何落点校验。**

- `ALAS_EXERCISE_SORTIE` 在 `maa-alas/local/nodes.json:262-271` 是 `"recognition": "DirectHit"`（无模板、无 roi，只有 `target [1070,610,70,50]`）；同文件 `:252-261`（START）、`:272-281`（RESULT_OK）、`:242-251`（BACK_TO_LIST）也都是 DirectHit。DirectHit 恒命中。
- `probe_node` `progressive.cpp:908-996`：覆盖层只改 `action=DoNothing`（`:925`）、`timeout`（`:926`）、`pre/post_delay=0`（`:928-929`），**不覆盖 `recognition`**（`:930-973` 仅补 `template/threshold/roi`）；`:978` `session_.run_task(name, override_root.dump(), 5000, ...)` 跑原 recognition；`:988` `result.hit = reco_hit(*reco)`；`reco_hit` 定义 `progressive.cpp:328-332`（只读 `hit` 布尔）。→ 对 DirectHit，`probe.hit` 恒 true。
- `wait_for_any_node` `progressive.cpp:1016-1042` 在 `:1028-1035` 首轮即 `if (result.hit) return true;`；调用点 `progressive.cpp:1769-1777`。
- `expect_nodes` 来源 `progressive.cpp:1419-1427`（`expect_node` `:1420-1422` + `expect_any` `:1423-1426`）；当前值 `proposals/TASK_EXERCISE_RUN.json:29-31`。
- `progressive.cpp:908-1042` 全文无 `DirectHit` 特判/过滤 → **没有对 DirectHit 做任何处理**，`wait_for_any_node` 首轮返回，校验是零成本恒真。
- 它不是这 3 次失败的直接原因（`episodes/ep_20261122_180344/shots/005.png` 显示当时确实在编队/出击准备页，点下去是对的），但它是真实空洞：step4 落错页不会拦住。

### Q2 `160301` 的 reason 说 `[BATTLE_STATUS_S|GET_ITEMS_1]`，当前 watch `done_nodes` 却是 `[GET_ITEMS_1, BATTLE_STATUS_D]` —— 当前 proposal 是否被改过、改在哪？

**答：trace 的 `action` 字段不记录 `done_nodes`；drafts 与 proposals 当前差异为零；改动发生在「历史版本 → 当前版本」，且当前 proposal 确实被改过（相对 160301/160621）。**

1. **trace 不记 `done_nodes`**：`episodes/ep_20261122_160301/trace.jsonl:5` 的 `action` 只有 `{"op":"task","task":"TASK_EXERCISE_RUN","node":"ALAS_EXERCISE_START","mode":"click"}`。写 task 行的代码 `progressive.cpp:1839-1846`（只写 `op/task/node/mode`），写 watch 行的代码 `progressive.cpp:1709-1726`（`op/task/node` + `done/retreated/polls/low_hp_hits/min_hp/last_hp/hit_node`）——**两处都不写 `done_nodes` / `expect_any` / `timeout_ms`**，只能从 reason 格式（`progressive.cpp:1037`）反推。
2. **从 `160301` / `160002` 反推历史配置**：
   - `160301`（`trace.jsonl:5`）：`expect_any=[ALAS_COMBAT_BATTLE_STATUS_S, ALAS_COMBAT_GET_ITEMS_1]`，`timeout_ms=150000`，挂在 `ALAS_EXERCISE_START` 步。
   - `160002`（成功，`trace.jsonl:5`）：同一句 intent「开始演习并等战斗结束」但 `cost_ms:513`、`ok:true`，`:6` 直接是 `ALAS_COMBAT_GET_ITEMS_1`（skipped）→ **更早版本连战斗结束等待都没有**，只点一下就走结算步。
   - `160621`（`trace.jsonl:5`）：`expect_node=[ALAS_OS_COMBAT_BATTLE_PREPARATION]`，`timeout_ms=20000`。
   - `160716`（`trace.jsonl:6`）：等待被移到独立 `ALAS_EXERCISE_SORTIE` 步（普通点击+等待，`cost_ms:39814`），仍无 `op:watch`。
   - `172252`（`trace.jsonl:6`）/ `180344`（`trace.jsonl:6`）：才出现 `op:watch`。
3. **drafts vs proposals 差异 = 0**：`diff` 空、`EXIT=0`，两者同为 2598 字节 / mtime `2026-11-22 18:02:42.348036400` → 查这两份文件查不出改动。默认读取目录是 `maa-alas/tasks/proposals`（`progressive.cpp:2205` 的 `dir` 默认值），所以补丁必须两份同步，否则下次从 drafts 复制会回退。
4. **改动在「历史版本 → 当前版本」，具体四处**：
   - `ALAS_EXERCISE_START` 步的 expect：`[BATTLE_STATUS_S, GET_ITEMS_1]`+150000（160301）→ `[ALAS_OS_COMBAT_BATTLE_PREPARATION]`+20000（160621）→ 当前 `expect_node=["ALAS_EXERCISE_SORTIE"]` + `timeout_ms:20000`（`proposals/TASK_EXERCISE_RUN.json:28-33`）。
   - 新增独立的 `ALAS_EXERCISE_SORTIE` watch 步（`:35-54`）——160301/160621 的 trace 里完全没有这个步。
   - `done_nodes` 从 160301 想要等的 `[BATTLE_STATUS_S, GET_ITEMS_1]` 变成当前的 `[GET_ITEMS_1, BATTLE_STATUS_D]`（`:39-42`）：**S 被删、D 被加**。
   - 三个 `click_if_present` 步各加了 `timeout_ms:8000`（`:59` / `:66` / `:73`）并新增 `ALAS_EXERCISE_RESULT_OK` 步（`:69-75`）。
   - 全库 grep：`ALAS_COMBAT_BATTLE_STATUS_S` / `ALAS_OS_COMBAT_BATTLE_PREPARATION` / `150000` 均不出现在当前任何 proposal 里（只出现在 trace、`alas_combat.json:242`、`alas_os_combat.json:2`）。
5. `18:02:42` 那次改动的精确 diff 无法恢复（工作目录非 git 仓库）；但 `180344`（18:03:46，晚于 mtime）跑的就是当前这份，故当前文件即导致 `180344` 的那份。

### Q3 `min_hp=-1` 是什么意思？`-1` 能否被误判成「血量低」？

**答：`-1` 是 `Result` 的初值，含义是「整场 watch 从未成功读到血量」；绝不会被当成低血量；而且本 proposal 下 HP 分支根本没进过。**

先纠正文件指向：step 级 watch（带 `done_nodes`/`hp_node`/`min_hp`）实现是 **`maa-mcp/include/maa_mcp/watcher.hpp`**（header-only，`namespace maa::watch` 在 `:25`，`run` 在 `:119-222`），**不是** `maa-mcp/include/maa_mcp/watch.hpp` / `maa-mcp/src/watch.cpp` —— 后者是 `maa_watch` 后台重试管理器（`watch.hpp:24-39` 的 `Manager`；`watch.cpp:1-7`、`:153-220`、`:222-307`），全文无 `hp` / `done_nodes` / `min_hp`。全库 grep `min_hp` 只命中 `watcher.hpp:54` 与 `progressive.cpp:1721`。

- 初值：`watcher.hpp:54` `double min_hp = -1.0;`、`:55` `double last_hp = -1.0;`。
- 只有读到合法血量才更新：`watcher.hpp:163` `if (hp >= 0.0) { ... }` 内才执行 `:164-166`（`if (out.min_hp < 0.0 || hp < out.min_hp) out.min_hp = hp;`）与 `:167`（`last_hp`）。`hp_fraction` 在 roi 越界/通道不足返回 `-1.0`（`watcher.hpp:74-75`），空槽/起点近黑返回 `0.0`（`:88-95`），正常返回 `0~1`（`:113`），`:162` 取左右两次 `max`。
- **`-1` 不会被误判为低血**：低血判定 `const bool low = hp <= spec.hp_threshold;` 在 `watcher.hpp:168`，位于 `watcher.hpp:163` 的 `if (hp >= 0.0)` 内部；`-1.0` 过不了这道门，整段 `:169-210`（计数与撤退）全跳过；触发撤退的 `low_hp_hits >= hp_confirm`（`:182-204`）也进不去。
- **本 proposal 下 HP 分支是死代码，这才是 `min_hp=-1` 的真正来源**：`watcher.hpp:151` 的门闩是 `if (roi_ok && !spec.retreat_node.empty())`，而 `spec.retreat_node` 只从 `watch_spec` 的 `retreat_node` 字段读（`progressive.cpp:1615`），当前 proposal **只有 `retreat_sequence`**（`proposals/TASK_EXERCISE_RUN.json:47-50`）、**没有 `retreat_node`**（grep 该字段在 proposal 里 0 命中）→ `spec.retreat_node` 为空 → 门闩恒 false → `min_hp` 保持 `-1.0`。
- 交叉验证：成功的 `episodes/ep_20261122_172252/trace.jsonl:6` 同样是 `min_hp:-1, last_hp:-1` → **`-1` 不是失败信号，是常量**。
- 历史旁证：`maa-mcp/tests/_diag_hp_node.py:1`、`maa-mcp/tests/_diag_hp2.py:1` 曾把 `min_hp=-1` 归因为「血条 ROI 拿不到」；按 `watcher.hpp:151` + `progressive.cpp:1615`，ROI 拿不拿得到都不影响结果，因为分支压根没进。
- 附带结论：低血量撤退（`retreat_sequence`，`watcher.hpp:184-191`）在本 proposal 下**永不触发**。这是独立遗留缺陷，不是这三次失败的原因。

### Q4 战斗结束后先出现哪个？watch 是不是因为「先出结算页」空转到 180s？

**答：是。第一屏是 S 评价结算页，不是 `GET_ITEMS_1`，也不是 D；且这一屏要求一次点击才会进下一屏，而 watch 不点击。**

先纠正任务书对截图的标注（以 `episodes/ep_20261122_180344/trace.jsonl` 为准）：

| 文件（绝对路径） | 实际归属 | 画面（本次 ViewImage 实看） |
|---|---|---|
| `f:\Project\maaproject\episodes\ep_20261122_180344\shots\005.png` | step5 `ALAS_EXERCISE_START` 的 `shot`（`trace.jsonl:5`） | 编队/出击准备页（主力舰队 6409、先锋舰队 5835、右下「出击 WEIGH ANCHOR」）——「出击前」标注**正确** |
| `f:\Project\maaproject\episodes\ep_20261122_180344\shots\006.png` | **step8 `ALAS_EXERCISE_BACK_TO_LIST` 的 `shot`（`trace.jsonl:8`），不是超时帧** | 「获得道具 / GET ITEMS」弹窗（功勋 ×80、点击继续） |
| `f:\Project\maaproject\maa-alas\graph\failed_clicks\20261122_180657_ALAS_EXERCISE_SORTIE.png` | **真正的超时帧**，`trace.jsonl:7` 的 `failure_shot` | VICTORY / 大获全胜 / 大号 **S** / 战斗评价 / 点击继续 |

判断链：
1. 超时帧是 S 结算页，带「点击继续 TOUCH TO CONTINUE」→ 它要求一次点击才进下一屏；而 `watcher.hpp:135-148` 只做 `probe`，唯一点击是低血撤退（`watcher.hpp:184-191`），本 proposal 下又被 `watcher.hpp:151` 关掉 → **watch 全程不点击**。
2. **本次离线 matchTemplate 实测**（命令见 §4.1 B；roi 与 threshold 取自 `alas_combat.json:247-253` / `:227-233` / `:507-513`，扩框 30 取自 `progressive.cpp:966-970`）：

   | 帧 | `BATTLE_STATUS_S` | `BATTLE_STATUS_D` | `GET_ITEMS_1` |
   |---|---|---|---|
   | 超时帧（S 结算页） | **0.9344 命中** | 0.1649 / 0.4770 | 0.3053 |
   | `180344/shots/006.png`（掉落弹窗） | 0.3140 | 0.0468 | **0.9852 命中** |
   | `180344/shots/005.png`（编队页） | 0.5152 | 0.7850 | -0.0152 |
   | `172252/shots/006.png`（战斗中） | 0.3658 / 0.4018 | **0.8637 命中（假阳性）** | 0.1914 |

   模板本体：`tools/alas2maa/out/image/alas/combat/BATTLE_STATUS_S.png` 为 `79x20` 近纯色浅黄绿横条、`.../BATTLE_STATUS_D.png` 为 `21x126` 近纯色灰竖条（本次 ViewImage 实看）——**D ≠ S，任务书里「BATTLE_STATUS_D（S 评价，胜利结算）」的括注不成立**：S 结算页要用 S 节点。
3. `ALAS_COMBAT_GET_ITEMS_1` 的 roi `[508,187,263,96]`（`alas_combat.json:507-512`）对应 `006.png` 的「获得道具」横幅；`006.png` 属于退出步（`trace.jsonl:8`），即**点击「点击继续」之后**才出现，已在 watch 放弃之后。
4. 于是 `watcher.hpp:136-148` 每轮探的两个 done 都不命中，`watcher.hpp:132-133` 累加到 `polls=42`（`trace.jsonl:6`），`watcher.hpp:215-219` 在 `180000ms`（`proposals/TASK_EXERCISE_RUN.json:52`）到点返回 `done=false`。
5. 顺序结论：**战斗结束 → S/D/A/B/C 评价结算页 →（点击继续）→ GET_ITEMS_1 掉落弹窗 →（点击继续）→ EXP/结果页 → 演习列表**。当前 `done_nodes` 把「结算页」整屏漏了（只留 D 一种评价且该模板在 S 帧不命中），把「掉落弹窗」放到了到达不了的位置。
6. `172252` 的「D 命中」经实测是 `0.8637`（战斗中帧、扩框 30）的假阳性，不构成「D 能当结算页」的反例（`alas_combat.json:233` threshold 0.85）。

### Q5 编号核对：`ALAS_EXERCISE_SORTIE` 是不是被 watch 一次、又被 `click_if_present` 再点一次？

**答：不是。任务书的编号与「二次点击」表述都不对，以文件为准纠正。**

- `maa-alas/tasks/proposals/TASK_EXERCISE_RUN.json:5-76` 的 `steps` 是 0-indexed 9 步 + `exit`（`:77-82`）：
  - `steps[4]` = `ALAS_EXERCISE_START`，`expect_node:["ALAS_EXERCISE_SORTIE"]`、`timeout_ms:20000`（`:28-33`）；
  - `steps[5]` = `ALAS_EXERCISE_SORTIE`，**唯一一个带 `watch` 的步**（`:35-54`），默认 `mode:"click"`（`progressive.cpp:1353`）；
  - `steps[6]` = `ALAS_COMBAT_GET_ITEMS_1`，`mode:"click_if_present"`, `optional:true`（`:55-61`）；
  - `steps[7]` = `ALAS_COMBAT_EXP_INFO_S`（`:62-68`）、`steps[8]` = `ALAS_EXERCISE_RESULT_OK`（`:69-75`），`exit` = `ALAS_EXERCISE_BACK_TO_LIST`（`:79`）。
- 所以 `ALAS_EXERCISE_SORTIE` **只作为 step 出现一次**（`steps[5]`），其后一步是 `GET_ITEMS_1`；**不存在对 SORTIE 的第二次 `click_if_present`**。任务书自己那句「step6 是 `GET_ITEMS_1`，不是」是对的；错的是「又在 step6 被再点一次」，且「step5 是 watch 步」也错（watch 步是 `steps[5]`，1-indexed 为 step6）。
- 造成「两次」错觉的是 trace：`episodes/ep_20261122_180344/trace.jsonl:6`（`op:watch`, `step:6`）与 `:7`（`op:task`, `node:ALAS_EXERCISE_SORTIE`, `step:7`）**是同一个 `run_proposal_step` 调用写的两行** —— watch 结果行 `progressive.cpp:1709-1726` 与主 task 行 `progressive.cpp:1838-1888` 各自 `recorder_.append` 一次，recorder 每次 append 递增 `step`。二者 `intent` 同为「出击」、`node` 同为 `ALAS_EXERCISE_SORTIE` 可证。
- 另需说明：watch 步本身**先点一次自己的节点再进 watch**：`progressive.cpp:1401-1406` 先 `probe_node(node)`，`:1429` 判命中（DirectHit 恒命中），`progressive.cpp:1536-1598` 的 click 分支在 `:1589` `session_.click(cx, cy, err)`、`:1593` `clicked=true`，之后才在 `progressive.cpp:1600-1602` 进入 watch 分支。即 `steps[5]` = 「点 出击 → 盯战斗」，**一次点击**。
- 编号对照：trace 的 `step` 是 1-indexed 且被 watch 行占掉一个号，所以 `steps[5]` 在 `180344` 表现为 `step:6` + `step:7` 两行；任务书表格里的「step5 `ALAS_EXERCISE_START`」用的是 1-indexed（= `steps[4]`），与 proposal 列表里的「4 `ALAS_EXERCISE_START`」是同一条，两套数法混用但各自自洽。

### Q6 `160621` 的 20s 超时从哪来？

**答：来自 proposal 里显式写的 `timeout_ms: 20000`，不是 `args.timeout_ms` 默认 12000；任务书「step4 没有写 timeout_ms」是转录遗漏。**

- 默认值链路：`progressive.cpp:2207` `const int default_timeout = std::max(read_int(args, "timeout_ms", 12000), 1000);` → 传给 `run_proposal_step` 的 `default_timeout`（调用点 `progressive.cpp:2320` / `:2426`，参数声明 `progressive.cpp:1339`）→ `progressive.cpp:1360` `const int step_timeout = std::max(read_int(step, "timeout_ms", default_timeout), 500);` → `progressive.cpp:1771` `wait_for_any_node(expect_nodes, step_timeout, found, verify_reason)` → `progressive.cpp:1022` 的 `deadline` → `progressive.cpp:1037` 把 `timeout_ms` 原样写进 reason。
- **当前文件确实有 `20000`**：`maa-alas/tasks/proposals/TASK_EXERCISE_RUN.json:32` 与 `maa-alas/tasks/drafts/TASK_EXERCISE_RUN.json:32` 都是 `"timeout_ms": 20000`（两文件一致）。即 `read_int(step,"timeout_ms",default_timeout)` 取到 20000，**12000 默认被覆盖**，20000 不是算出来的。
- `160621` 的 `trace.jsonl:5` reason `... within 20000 ms`、`cost_ms:21257`（≈20s + 一次点击/收尾），与 `step_timeout=20000` 一致；当时 expect 是 `ALAS_OS_COMBAT_BATTLE_PREPARATION`（§1.2），字段值 20000 与现在相同 → `timeout_ms:20000` 从 `160621` 那版一直保留到当前文件。
- 另两个超时同理有出处：`150000`（`160301`，`trace.jsonl:5`）是当时那版 step5 的 `timeout_ms`（现文件已无此值）；`180000`（`180344`）来自 watch 自己的 `timeout_ms`（`proposals/TASK_EXERCISE_RUN.json:52`），经 `progressive.cpp:1626` `spec.timeout_ms = read_int(*watch_spec, "timeout_ms", step_timeout)` 覆盖 —— **watch 的 timeout 不走 `args.timeout_ms` 默认链**，只有 proposal 没写时才回退到 `step_timeout`。

---

## 3. 最小补丁草稿（可直接贴给另一个工程师执行）

### 3.1 结论先行

> **这个不需要改 C++，只改 proposal。** 三个失败全是 proposal 数据问题：`160301` 等待挂在战斗开始前的 START 步且当时无「出击」步、`160621` 用了 OS 节点且同样无「出击」步、`180344` 的 `done_nodes` 漏了 S 评价结算页节点。`progressive.cpp` / `watcher.hpp` 的执行逻辑与三条 reason 完全一致，没有代码缺陷参与这三次失败。

### 3.2 改哪个文件、哪一段、改成什么

改 **2 个文件、同一段**（当前逐字节相同，必须同步；默认读 `maa-alas/tasks/proposals`，`progressive.cpp:2205`）：

- `maa-alas/tasks/proposals/TASK_EXERCISE_RUN.json:39-42`
- `maa-alas/tasks/drafts/TASK_EXERCISE_RUN.json:39-42`

把 `watch.done_nodes` 从

```json
"done_nodes": [ "ALAS_COMBAT_GET_ITEMS_1", "ALAS_COMBAT_BATTLE_STATUS_D" ]
```

改成

```json
"done_nodes": [ "ALAS_COMBAT_BATTLE_STATUS_S", "ALAS_COMBAT_GET_ITEMS_1", "ALAS_COMBAT_BATTLE_STATUS_D" ]
```

**只加一个元素 `ALAS_COMBAT_BATTLE_STATUS_S`，其余字段（`hp_node` / `hp_threshold` / `hp_confirm` / `hp_confirm_window_ms` / `retreat_sequence` / `poll_ms` / `timeout_ms`）一律不动，不删 D。**

依据：
- `watcher.hpp:136-148` 按顺序探测、任一命中即 `done=true` 返回；S 节点有定义（`alas_combat.json:242-261`）且模板存在（`tools/alas2maa/out/image/alas/combat/BATTLE_STATUS_S.png`，`79x20`），无需新增资源。
- S 放首位让 S 结算页第 1 轮就命中；不删 D 是为保留 D/败北评价的兜底（`172252` 实证 D 能被 probe 到，`trace.jsonl:6`）。
- **不误触发已实测**：S 模板在编队页 0.5152、战斗中帧 0.4018，均 < 0.85（`alas_combat.json:253`），不会在出击前/战斗中提前 done；只在 S 结算页 0.9344 命中。

### 3.3 改后的 `TASK_EXERCISE_RUN.json` 片段（`steps[5]`，对应 `proposals/TASK_EXERCISE_RUN.json:35-54`）

```json
        {
            "node": "ALAS_EXERCISE_SORTIE",
            "intent": "出击",
            "watch": {
                "done_nodes": [
                    "ALAS_COMBAT_BATTLE_STATUS_S",
                    "ALAS_COMBAT_GET_ITEMS_1",
                    "ALAS_COMBAT_BATTLE_STATUS_D"
                ],
                "hp_node": "ALAS_EXERCISE_ATTACKER_HP_AREA_New",
                "hp_threshold": 0.35,
                "hp_confirm": 2,
                "hp_confirm_window_ms": 3000,
                "retreat_sequence": [
                    "ALAS_COMBAT_UI_QUIT",
                    "ALAS_COMBAT_QUIT_RECONFIRM"
                ],
                "poll_ms": 300,
                "timeout_ms": 180000
            }
        },
```

### 3.4 为什么能修好三个失败里的至少两个

| 失败 | 补丁后的行为 | 证据 |
|---|---|---|
| `180344`（**确定性修复**） | 超时帧就是 S 结算页；`done_nodes` 现在含 S，离线匹配 S=**0.9344 ≥ 0.85**，`watcher.hpp:136-148` **第 1 轮即 `done=true`**，不再空转 42 次到 180s | `failed_clicks/20261122_180657_ALAS_EXERCISE_SORTIE.png`；`alas_combat.json:242-253`；`watcher.hpp:136-148`；`proposals/...:39-42` |
| `160301`（**结构性修复**） | 那次想等的正是 `[BATTLE_STATUS_S, GET_ITEMS_1]`（`trace.jsonl:5`），但挂在战斗开始前的 START 步、且当时无「出击」步；现行结构已把等待搬到 `steps[5]` 的 watch（`proposals/...:35-54`，该步先点 出击 再 watch，`progressive.cpp:1589`/`:1600-1602`），补丁再把 `BATTLE_STATUS_S` 放进 `done_nodes` → 它当年要等的两个节点现在在**正确时机**（战斗结束那一屏）都可用，150s 空等不可能复现 | `episodes/ep_20261122_160301/trace.jsonl:5`；`progressive.cpp:1037`；`proposals/...:35-42`；`160542_ALAS_EXERCISE_START.png` |
| `160621`（**已由现行结构消除**） | `ALAS_OS_COMBAT_BATTLE_PREPARATION`（`alas_os_combat.json:2`）已不在任何 proposal（全库 grep 仅命中 trace 与节点定义）；当前 step4 expect 为 `ALAS_EXERCISE_SORTIE`（`proposals/...:29-31`），等待改在 `steps[5]` watch，补丁不动它 | `proposals/...:29-31`；`alas_os_combat.json:2-14` |

即：**`180344` 与 `160301` 两个失败不再复现，`160621` 亦已由当前结构消除（3/3）**。按任务书要求不重跑、不连设备；`160301`/`160621` 当年跑的是更早 proposal（§2 Q2），此处是按当前代码路径的推理，不是实测复现。

### 3.5 明确「不改」的部分（避免工程师顺手改坏）

1. **不改 `progressive.cpp` / `watcher.hpp`**：三次失败与 C++ 无关（3.1）。
2. **不改 step4 的 `expect_node: ["ALAS_EXERCISE_SORTIE"]`**：虽是恒真校验（Q1），但不是这三次失败的原因；换成真实模板属另一项改动，会引入新落点判定风险。若要单独修，应改 proposal `expect` 指向 `page_exercise_prepare`，或在 `progressive.cpp:1769-1777` 对 DirectHit 做过滤 —— 都需另开任务。
3. **不改 `retreat_sequence` / 不加 `retreat_node`**：Q3 已证明 `watcher.hpp:151` 门闩让 HP 分支恒不进入（`min_hp=-1`、撤退永不触发），是**独立遗留缺陷**。最小修法是在 watch 里补 `"retreat_node": "<任一非空节点名>"`（`progressive.cpp:1615` 读到非空即满足 `watcher.hpp:151`），无需改 C++；但它会启用读血条与撤退、改变行为，建议单独验证后再合入。
4. **不改 `timeout_ms: 20000` / `180000`**：Q6 已证明 20000 是显式字段（`proposals/...:32`），180000 是 watch 自己的字段（`:52`），都不是默认值错误。
5. **不在本次删除 `ALAS_COMBAT_BATTLE_STATUS_D`**：Q4 实测 D 模板在 `roi_margin=30`（`progressive.cpp:966-970`）下于战斗中帧得分 0.8637 ≥ 0.85（`alas_combat.json:233`），存在假阳性提前退出风险（`172252` 即疑似此因）。这是**独立的成功判定质量问题**，建议作为后续任务：补 `ALAS_COMBAT_BATTLE_STATUS_A/B/C`（`alas_combat.json:162` / `:182` / `:202`）覆盖全部评价，并逐个用 §4.1 B 的离线匹配确认不会在战斗中帧误命中后再决定是否降级/移除 D。

---

## 4. 验证方案

### 4.1 不需要真机

**(A) 固定帧回放 + 假回调单测 —— 证明「改完 watch 会在 N=1 次轮询内命中」**

`watcher.hpp:10` 明示「本模块不做截图/点击本身，只吃三个回调，因此可以在无设备环境下用假回调单测」；`watcher.hpp:119-120` 的 `run(spec, probe, click, shot, roi_of, out, err)` 是入口。现成 harness 在 `maa-mcp/tests/watcher_test.cpp:51-79`（`run_case` 的 `Fake` + 四个假回调），`:89`、`:107`、`:130`、`:149` 已有 `spec.done_nodes` 用例，`:121` 有 `CHECK(out.min_hp >= 0.0 && out.min_hp < 0.4)` 的断言范例。

新增一个用例（无需真机、无需新建文件，改 `watcher_test.cpp` 属后续任务）：用补丁后的 `done_nodes` 构造 `Spec`，`ProbeFn` 只对 `ALAS_COMBAT_BATTLE_STATUS_S` 返回 `hit=true`（模拟超时帧），断言 `out.done==true && out.polls==1 && out.node=="ALAS_COMBAT_BATTLE_STATUS_S"`；再用**旧** `done_nodes`（`GET_ITEMS_1` + `BATTLE_STATUS_D`）跑同一探针，断言 `out.done==false && out.polls` 增长到超时（`watcher.hpp:215-219`）。这组对照直接证明补丁生效且旧配置必然超时。

> 关于任务书点名的 `f:\Project\maaproject\episodes\ep_20261122_180344\shots\005.png`：它是**出击前**编队页（`trace.jsonl:5`），不含结算画面，喂给 watch 只能得到 `done=false`；要证明「命中」必须用 S 结算帧 `f:\Project\maaproject\maa-alas\graph\failed_clicks\20261122_180657_ALAS_EXERCISE_SORTIE.png`。`005.png` 在本方案里作**负样本**：断言补丁后 watch 在出击前帧**不应**提前 done（离线实测 S=0.5152 < 0.85，已先行验证）。

**(B) 离线模板匹配 —— 本次已实际执行，结果即上表**

不连设备、无文件写入，纯 `cv2.matchTemplate(TM_CCOEFF_NORMED)`；按 `alas_combat.json` 的 roi（S `:247-252`、D `:227-232`、GET_ITEMS_1 `:507-512`）裁帧，按 `progressive.cpp:966-970` 的 `roi_margin=30` 各算一次，阈值 0.85（`alas_combat.json:253` / `:233` / `:513`）：

```bash
cd /f/Project/maaproject && python - <<'PY'
import cv2
frames = {
 "timeout_S": "maa-alas/graph/failed_clicks/20261122_180657_ALAS_EXERCISE_SORTIE.png",
 "getitems":  "episodes/ep_20261122_180344/shots/006.png",
 "formation": "episodes/ep_20261122_180344/shots/005.png",
 "incombat":  "episodes/ep_20261122_172252/shots/006.png",
}
tpls = {"S": ("tools/alas2maa/out/image/alas/combat/BATTLE_STATUS_S.png",(613,267,139,80)),
        "D": ("tools/alas2maa/out/image/alas/combat/BATTLE_STATUS_D.png",(588,161,81,186)),
        "GET_ITEMS_1": ("tools/alas2maa/out/image/alas/combat/GET_ITEMS_1.png",(508,187,263,96))}
for fn,fp in frames.items():
    f=cv2.imread(fp)
    for tn,(tp,(x,y,w,h)) in tpls.items():
        t=cv2.imread(tp); m=30
        crop=f[max(0,y-m):y+h+m, max(0,x-m):x+w+m]
        _,mx,_,_=cv2.minMaxLoc(cv2.matchTemplate(crop,t,cv2.TM_CCOEFF_NORMED))
        print(fn,tn,"%.4f"%mx,"HIT" if mx>=0.85 else "")
PY
```

本次实测输出（节选）：`timeout_S S 0.9344 HIT`、`timeout_S D 0.1649`、`timeout_S GET_ITEMS_1 0.3053`、`getitems GET_ITEMS_1 0.9852 HIT`、`formation S 0.5152`、`incombat D 0.8637 HIT(假阳性)`。**这已经构成「不需要真机的验证」**：补丁把 S 加入 done_nodes 后，超时帧在第 1 轮即命中；旧配置在该帧上两个 done 都 < 0.85，必然空转到 180s。

### 4.2 需要真机（一条）

在 MuMu 上用补丁后的 `TASK_EXERCISE_RUN` 跑一次**能打出 S 评价**的演习（选固定弱对手；`刷对手` 步为 `ALAS_EXERCISE_NEW_OPPONENT`，`proposals/TASK_EXERCISE_RUN.json:16-21`），验收：

1. trace 出现 `{"op":"watch", "done":true, "hit_node":"ALAS_COMBAT_BATTLE_STATUS_S", "polls":<=N}`（字段由 `progressive.cpp:1717-1725` 写入；`episodes/ep_20261122_172252/trace.jsonl:6` 是同格式 done 样本）；
2. 不再出现 `watch timeout: none of done_nodes appeared within 180000 ms`（`watcher.hpp:216`）；
3. summary `outcome:"reached"`（`episodes/ep_20261122_172252/trace.jsonl:11` 为对照）。

再补跑一次低评价/败北，确认 `ALAS_COMBAT_BATTLE_STATUS_D` 仍在 `done_nodes` 里能兜底命中，即补丁不破坏原路径；同时抓 watch 结束瞬间的截图与 `failed_clicks/20261122_180657_ALAS_EXERCISE_SORTIE.png` 对照，确认 S 帧确实是战斗结束第一屏。

---

## 5. 一句话 RCA

六次跑的是**至少四份不同的 proposal**；三次失败同源 —— **「战斗结束」的判定节点集合/挂载时机错了**（`160301` 挂在战斗开始前且当时无「出击」步、`160621` 用了 OS 节点且同样无「出击」步、`180344` 漏了 S 评价结算页节点而只留 D 与下一屏的 GET_ITEMS_1）；最小修复是 **proposal-only**：在 `TASK_EXERCISE_RUN.json` 的 `watch.done_nodes` 补 `ALAS_COMBAT_BATTLE_STATUS_S`（`maa-alas/tasks/proposals/TASK_EXERCISE_RUN.json:39-42` 与 drafts 同步），不需要改 C++；S 模板在超时帧 0.9344 命中已由本次离线匹配实测。
