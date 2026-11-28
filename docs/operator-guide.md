# 运维手册（M21-T3）

> 适用范围：本仓库的 plan / task / watch 日常运维。以下命令均在仓库根 `f:\Project\maaproject` 执行（PowerShell 5）。
> 本轮已在本机执行所有只读校验命令；MCP 的设备端 `maa_plan` / `maa_watch` 未在本轮做真机验证，能力边界以 `maa-mcp/README.md` 与 `docs/progressive-automation.md` 为准。

## 1. 看状态

```powershell
python maa-alas/project_status.py           # 人类可读面板
python maa-alas/project_status.py --json    # 机器可读 JSON
python maa-alas/project_status.py --check   # compiled 缺口或链断裂时退出码 1
```

- 当前基线：`proposals 35 / compiled 31 / labels 113`。
- `--check` 只把 **compiled 缺口** 和 **chain 断裂** 当失败；`未达标 proposals`（如 `TASK_WEEKLY_CLAIM`）单独展示，不会让退出码变 1。
- 统一入口：`python maa-alas/cli.py status [--json|--check]`（转发 `project_status.py`；退出码 `0` 全过 / `1` 有问题 / `2` 参数错）。
- 其余子命令：`cli.py lint`、`cli.py plan-check <path> [--plan-set]`、`cli.py compile-check`、`cli.py watch-note`，均只转发不重复实现。

## 2. 跑计划

```powershell
python maa-alas/plan.py --plan plans/daily_nav.json --check   # 只校验，不写盘
python maa-alas/plan.py --plan plans/sortie_prep.json --check
python maa-alas/plan.py --plan plans --check                  # 校验该目录下全部 *.json 计划
python maa-alas/plan.py --plan plans/daily_nav.json           # 编译并写入 out/plans/alas_nav_plans.json
python maa-alas/cli.py plan-check plans/daily_nav.json        # 统一入口，等价于上面的 --check
```

- 离线模拟（不连设备）：`python maa-alas/plan.py --plan plans/daily_nav.json --simulate`，只读预测每步落点与 BFS 路线，有 issue/unreachable 时退出码 1（见 `docs/progressive-automation.md` §M29）。
- 现有计划：`plans/daily_nav.json`、`plans/sortie_prep.json`；`plans/pending/weekly_claim.json` 仍是待定稿，当前会被拒绝（`TASK_WEEKLY_CLAIM support=1`，未过 `support>=3, contradict=0` 闸门）。
- `plan.py` 与 `compile.py` 同口径校验：task 引用必须存在于 `tasks/proposals`、过闸门、且已出现在 `out/pipeline/alas_nav_tasks.json`。
- MCP 执行：`maa_plan {plan: "plans/daily_nav.json"}` 或 `maa_plan {plan_id: "PLAN_DAILY_NAV"}`；可选 `once_per_day`、`session_note`。
- `plan_id` 只扫描 `plans/*.json` 顶层，不递归 `plans/pending/`；待定计划请传完整 `plan` 路径。
- 台账位于**计划文件同级**的 `ledger/.plan-ledger.json`：`plans/daily_nav.json` 对应 `plans/ledger/.plan-ledger.json`；`plans/pending/weekly_claim.json` 对应 `plans/pending/ledger/.plan-ledger.json`。
- `once_per_day` 的台账键为 `日期|计划id|步骤序号|ref`；只有 outcome 命中 `expect_outcome` 且不是 `empty` 才落账。当天再次执行会跳过并返回 `all_skipped=true`（幂等成功）。
- 台账损坏时 fail-closed，拒绝执行，不要手工伪造；MCP 返回 `ok / plan / steps / passed / required_total / ledger_skipped / all_skipped / note`。

## 3. 等待刷新

MCP `maa_watch`（服务端内建看守）：

```json
{"name":"maa_watch","arguments":{"op":"start","plan":"plans/daily_nav.json","interval_ms":300000,"deadline_ms":21600000,"stop_on":"any_success"}}
```

| 参数 | 说明 |
| --- | --- |
| `op` | `start` / `status` / `stop` / `list`，默认 `status` |
| `plan` / `task` | 二选一；`plan` 走 maa_plan（含台账），`task` 走 maa_task（无台账） |
| `interval_ms` | 重试间隔，默认 300000（5 分钟），下限 100 |
| `deadline_ms` | 最长等待，默认 21600000（6 小时） |
| `stop_on` | `claimed` / `reached` / `empty` / `any_success`，默认 `any_success` |
| `dry_run` | 只验证启动链路，不碰设备 |
| `id` | `status` / `stop` 指定 watch，省略取当前 watch |

- `start` 返回 `{ok, watch}`；`status` 返回 `{id, plan, task, started_at, attempts, running, last_outcome, last_page, stopped, stop_reason, next_run_ms}`；`list` 返回 `{count, watches:[...]}`。单设备锁：同一时刻只允许一个 watch，第二个 `start` 返回 `{ok:false, busy:true, active:<id>}`。
- `stop` 会置停止标志并 **join** 后台线程；正在执行的设备调用会等其返回，不会被强杀。
- 计划任一步命中 `stop_on` 即停；计划因台账 `all_skipped` 时停止，`stop_reason=ledger_skipped`。**内部 watch 优先，外部 Python 守护仅兜底**，两者不要同时盯同一目标；watch 运行期间也不要手工调用 `maa_task` / `maa_plan` / `maa_goto`。

## 4. 重编译

以 `--help` 为准，正确顺序如下：

```powershell
python maa-alas/induct.py --help
python maa-alas/induct.py --dry-run            # 只打印 episode/page/edge 统计
python maa-alas/induct.py                      # 写 graph/pages.json + graph/edges.json
python maa-alas/induct_tasks.py --help
python maa-alas/induct_tasks.py --dry-run      # 只打印 evidence 统计
python maa-alas/induct_tasks.py                # 回写 proposals/*.json 的 evidence
python maa-alas/compile.py --check             # 只校验，不写盘
python maa-alas/cli.py compile-check           # 统一入口，等价于 compile.py --check
python maa-alas/compile.py                     # 写 out/pipeline/alas_nav_edges.json / alas_nav_tasks.json
python maa-alas/plan.py --plan plans --check   # 最后校验计划引用
```

- `induct.py` 支持 `--episodes <dir>`（可多次传）与 `--out`；`induct_tasks.py` 支持 `--tasks`、`--episodes <dir> [<dir> ...]`、`--dry-run`。
- `graph/` 与 `tools/alas2maa/out/` 是**生成产物**，不要手改；要改语义就改 episode 采集或 proposal。
- 两者没有 `--check`，写入前先用 `--dry-run`；`compile.py --check` 已验证：`edges 123 / 编译 125 节点 / tasks 35 / 编译 31 / 未达标 4`。

## 5. Lint

```powershell
python maa-alas/task_lint.py --check
python maa-alas/cli.py lint                   # 统一入口，等价于 task_lint.py --check
```

- 只读、不连设备；退出码 `0` 全部通过，`1` 至少一个 `FAIL`。
- `BLOCKED (expected) TASK_MAIL_CLAIM_ALL` 是**故意留档的阻塞证据**，不计入失败数；仍会列出命中的禁词/非法 outcome，便于核对。
- 当前基线：`proposals 35 / 通过 34 / 失败 0 / blocked 1`。

## 6. 已编译任务（31 个）

### 导航类（24）

| 任务 id | 用途 |
| --- | --- |
| `TASK_ACADEMY_OPEN` | 宿舍菜单 → 学院 |
| `TASK_ARCHIVES_OPEN` | 出击菜单 → 作战档案 |
| `TASK_BATTLEPASS_OPEN` | 奖励页 → 战令 |
| `TASK_BUILD_OPEN` | 主界面 → 建造 |
| `TASK_CAMPAIGN_OPEN` | 主界面 → 出击菜单 → 主线地图 |
| `TASK_COMMISSION_OPEN` | 奖励页 → 委托列表 |
| `TASK_DOCK_OPEN` | 主界面 → 船坞 |
| `TASK_DORMMENU_OPEN` | 主界面 → 宿舍菜单 |
| `TASK_EVENTLIST_OPEN` | 主界面 → 活动列表 |
| `TASK_FLEET_OPEN` | 主界面 → 编队 |
| `TASK_GAMEROOM_OPEN` | 宿舍菜单 → 学院 → 游戏室 |
| `TASK_GUILD_OPEN` | 主界面 → 大舰队 |
| `TASK_ISLAND_OPEN` | 宿舍菜单 → 岛屿 |
| `TASK_MEOWFFICER_OPEN` | 宿舍菜单 → 喵喵 |
| `TASK_META_OPEN` | 科研菜单 → META |
| `TASK_MUNITIONS_OPEN` | 宿舍菜单 → 学院 → 军火 |
| `TASK_OS_OPEN` | 出击菜单 → OS |
| `TASK_PRIVATEQUARTERS_OPEN` | 宿舍菜单 → 私人宿舍 |
| `TASK_RESEARCH_OPEN` | 科研菜单 → 科研 |
| `TASK_RESHMENU_OPEN` | 主界面 → 科研菜单 |
| `TASK_REWARD_OPEN` | 主界面 → 奖励页 |
| `TASK_SHIPYARD_OPEN` | 科研菜单 → 船坞 |
| `TASK_STORAGE_OPEN` | 主界面 → 仓库 |
| `TASK_TACTICAL_OPEN` | 奖励页 → 战术 |

### 任务类（2）
| 任务 id | 用途 |
| --- | --- |
| `TASK_EXERCISE_PREPARE` | 活动 → 演习准备；可选换一批对手（自环） |
| `TASK_ISLAND_PHONE` | 岛屿 → 岛屿手机 |

### 计划引用（5）
| 任务 id | 用途 |
| --- | --- |
| `TASK_DAILY_OPEN` | `PLAN_DAILY_NAV`：活动 → 每日任务 |
| `TASK_MISSION_OPEN` | `PLAN_DAILY_NAV`：主界面 → 任务页 |
| `TASK_DORM_OPEN` | `PLAN_DAILY_NAV`：宿舍菜单 → 宿舍 |
| `TASK_SORTIE_ENTRY` | `PLAN_SORTIE_PREP`：主界面 → 出击菜单 |
| `TASK_EXERCISE_OPEN` | `PLAN_SORTIE_PREP`：出击菜单 → 演习 |

> 领取类 `TASK_COMMISSION_CLAIM`、`TASK_MISSION_CLAIM`、`TASK_WEEKLY_CLAIM` 尚未过闸门，不在 31 个已编译任务内。

## 7. 明确禁止

- 禁止项不再是硬编码，统一由 `maa-alas/config/safety.json` 配置（当前等价于禁止 `purchase` / `buy` / `mail` 出现在 task id、entry、ref、节点名或计划里，禁止 `page_mail` 与 `TASK_MAIL_CLAIM_ALL`，邮件相关节点一律不编译）。怎么改见 §12。
- 不连设备时不要跑 `maa-mcp/tests/task_check.py`（真机验收脚本，依赖设备）。
- 不要修改 `pages` / `edges` / `proposals` 的语义来绕过校验；不要手改 `graph/pages.json`、`graph/edges.json`、`out/pipeline/*.json`、`out/plans/*.json`、`ledger/.plan-ledger.json`。

## 8. 常用排查

```powershell
# mock 冒烟（无需真机；构建后执行）
cd maa-mcp
Get-Content tests/requests.jsonl -Encoding UTF8 | ./build/maa_mcp_server.exe --framework-dir tests/mock | Set-Content -Encoding utf8 tests/responses.jsonl
# 构建（MinGW 默认路径见脚本；不同则传 -Gpp）
./scripts/build.ps1
./scripts/build.ps1 -UseCmake
# 计划被拒绝：先确认任务已编译
python maa-alas/compile.py --check
python maa-alas/plan.py --plan plans/daily_nav.json --check
# watch 返回 busy：查看并停止当前 watch
# maa_watch {"op":"list"} / {"op":"stop","id":"..."}
```

- **怎么看 JIT 有没有用**：`maa_cache {"op":"stats"}` 看顶层 `jit`（`task_index` / `route` / `node_set` 各自的 `{hits,misses,evictions}`）；命中率 ≈ `hits/(hits+misses)`，`jit.node_set.hits>0` 即 JIT-3 节点缓存确实在复用；`maa_cache {"op":"clear"}` 后三项计数归零。详见 `docs/progressive-automation.md` §7.4。
- 日志/证据：`episodes/`、`maa-alas/episodes/`、`maa-mcp/episodes/` 下的 `ep_*/trace.jsonl`、`meta.json`、`shots/`；`paths.py` 定义三个默认根。
- 计划台账：`plans/ledger/.plan-ledger.json`（pending 计划在各自目录下）；冒烟 stderr 可另存 `maa-mcp/tests/stderr.log`，截图默认落 `maa_screenshots/`。
- `plan_id not found`：确认计划在 `plans/*.json` 顶层，`plans/pending/*.json` 必须传 `plan` 路径；台账损坏会拒绝执行，先备份再检查，不要自动重建。

## 9. 弹框守卫配置（M30）

- 配置示例：`"recovery": { "dismiss_nodes": ["ALAS_HANDLER_MISSION_POPUP_ACK"], "max_dismiss_per_step": 3 }`（`maa_task` 每步执行前按列表关弹框；`dismiss_nodes` 为空时守卫零开销）。
- 本机 `maa-mcp/config/mcp.local.json` 已由操作者写入 `recovery.dismiss_nodes`，**勿手改**；绝不要把「确定 / 购买 / 领取」类节点名写进列表。详见 `docs/progressive-automation.md` §6.4.2。

## 10. 高频用法速查表（JIT-6）

产物：`maa-alas/usage/frequent-tasks.json`；生成器：`maa-alas/usage.py`。只读 L0 `episodes/ep_*/trace.jsonl` 与编译产物，不连设备、不写 `episodes/`、不改 `proposals`/`pages`/`edges`。

> agent 不必再自己打开读这个文件：JIT-7 已把它加载进 MCP Server 内存，直接调 `maa_usage {top:5}` 一次调用就能拿到「平时最常跑什么、怎么调」（走 `JsonCache`，TTL 10 分钟，`maa_cache {op:stats}` 的 `loaded` 可见，`maa_cache {op:clear}` 可卸载）。详见 `docs/progressive-automation.md` §7.7。

**什么时候看它**：想快速发起最常用的任务/计划、又不想去翻 40 多个 `TASK_*` 的名字和调用格式时；新接手想知道「平时到底在跑些什么」时；agent 需要一份可直接照抄的调用清单时。它按 L0 trace 的**真实调用次数**排序，频次越高越靠前，比按字母序的 proposal 目录直观得多。

**怎么用它**：

```powershell
python maa-alas/usage.py                 # 默认 build：扫描 + 写产物 + 打印摘要
python maa-alas/usage.py --top 30         # 取前 30 条（默认 20，上限 100）
python maa-alas/usage.py --json           # 摘要打到 stdout，不写盘
python maa-alas/cli.py usage --check      # 统一入口，--check 透传
```

打开 `frequent-tasks.json`：文件头 `file_purpose`/`how_to_call`/`counting_rule`/`safety`/`source` 已经写清用途、统计口径与安全边界；`entries[].call` 就是可直接照抄的调用字符串（`maa_task {"id": "<id>"}`，计划见 `plans.items[].call` 的 `maa_plan {"plan_id": "<id>"}`），`count`/`share`/`first_seen`/`last_seen` 用于判断该调用有多常用。`share = round(count / task_calls, 4)`。产物在 `maa-alas/usage/`，**绝不**放进 `tools/alas2maa/out/pipeline/`（那里每个 JSON 都会被当节点加载）。

**`--check` 进 CI**：`python maa-alas/usage.py --check` 只校验不写盘——把「应生成的字节」与盘上产物逐字节比对，一致退出 `0`，产物缺失或被手改退出 `1`。生成器确定性（无时间戳、按 `(count 降序, id 升序)` 排序），把它挂进 CI 就能守住「速查表与 L0 证据一致」：采集到新 episode 后若忘了重建，`--check` 会失败提醒。

**`blocked` 的含义**：命中 `maa-alas/config/safety.json`（M31，唯一真相）里 disabled 条目的 id 仍会按频次列出，但 `blocked=true`、`blocked_reason` 就是配置里该条的 `why`、`call` 被替换成 `（禁止调用，仅统计）`。例如 `TASK_MAIL_CLAIM_ALL` 频次最高也照排，但**只用于统计展示，禁止调用**（邮件/购买类）。`safety` 字段明确「本文件不是授权」——速查表描述「平时怎么调」，不构成调用许可；真正的闸门仍在 `plan.py` / `compile.py`。

## 11. 资源被外部改动怎么办（JIT-9 全局 JSON 防护）

`JsonCache` 把 graph 三表 / 任务索引 / usage 速查表常驻内存，并在**首次加载时**存了原始字节
（`raw`）作为「内存权威副本」。进程退出时会自动校验磁盘现状，防止别的进程/工具动过 JSON
资源导致下次加载踩到损坏文件。

**先看、再决定是否修复**：

```json
{"name": "maa_guard", "arguments": {"op": "status"}}
```

返回里 `entries[]` 每个文件的 `kind` 是四类之一：

| `kind` | 含义 | 该怎么做 |
| --- | --- | --- |
| `ok` | 语义与内存副本一致（空白差异也算 ok） | 无需动作 |
| `missing` | 文件被删/改名了 | 可以 `{op:"save",restore:true}` 写回 |
| `corrupt` | 文件在但 JSON 解析失败 | 可以 `{op:"save",restore:true}` 写回；会先备份损坏文件 |
| `drifted` | 合法但内容不同（**可能是刚编译的新版 / 人工编辑**） | **只看不写**，绝不能被覆盖 |

确认只有 `missing` / `corrupt`、且没有 `drifted`（drifted 往往是 `compile.py` / `usage.py`
刚重写的新内容，覆盖它=回滚数据破坏）之后再修复：

```json
{"name": "maa_guard", "arguments": {"op": "save", "restore": true}}
```

`restore:false` 则只报告不写。工具**不连设备**，离线可用。

**`.corrupt.<epochms>` 备份在哪**：修 `corrupt` 时，损坏文件会先被 `std::error_code` 备份成
**同目录下**的 `<原文件名>.corrupt.<毫秒时间戳>`，例如
`maa-alas/local/nodes.json.corrupt.1730000000000`。返回的 `backups` 列出实际生成的备份路径；
备份失败计入 `backup_failed`（不中断修复），写回失败计入 `write_failed`（绝不抛异常）。
排查完手动删掉这些 `.corrupt.*` 即可，它们不参与任何加载。

**退出自动校验**：默认开启（`guard.verify_on_exit`/`guard.restore_on_exit` 均为 true，
与 `recovery` 同级的 config，缺配也生效）。EOF / stdin 关闭时 server 会跑一次
`guard_save`，把一行摘要打到 **stderr**（`[maa-mcp] guard: checked=N ok=N ...`），
stdout 只走 stdio 协议、绝不打印。要关闭自动写回就设 `restore_on_exit:false`（仍校验），
或 `verify_on_exit:false` 完全关闭退出钩子。注意：**`restore_on_exit` 只影响
missing/corrupt，drifted 永远不写**。

详见 `docs/progressive-automation.md` §7.9。

## 12. 哪些不能动 / 怎么改（M31）

`maa-alas/config/safety.json` 是「哪些不能动」的**唯一真相**：`plan.py`（计划校验）、
`task_lint.py`（提议检查）、`compile.py`（编译期硬闸门）、`usage.py`（速查表 blocked 判定）
四个模块都读它，不再有散落的硬编码常量。初始条目等价于重构前的硬编码，行为零变化。

**字段含义**（JSON 不支持 `//`，所以用字段级注释）：

| 字段 | 含义 |
| --- | --- |
| `schema` | 固定为 `1`；不等于 1 直接报错（fail-closed） |
| `_README` / `_semantics` / `_how_to_change` | 文件头注释：这是什么、disabled 的语义、怎么改 |
| 每条的 `value` | 禁止值：token 是大小写不敏感的子串；page / task 是精确值 |
| 每条的 `disabled` | `true` = 禁用（拦截）；`false` = 允许（保留条目，日后可恢复） |
| 每条的 `why` | **为什么禁**，必填非空；会带进 plan / lint / compile / usage 的报错与 blocked_reason |
| 每条的 `source` / `since` | 来源（`user` / 其他）与登记日期，便于追溯 |

`disabled=true` 的效果：不得出现在 plan 的 `id` / `entry` / `ref` 里、不得编译进
`alas_nav_tasks.json`、不得在速查表里给出可照抄的调用。

**三种改法**：

```powershell
# 1. 直接手改 maa-alas/config/safety.json（改前先读每条 why；why 不要写空）
# 2. 命令行新增/更新禁用项（同 value 只更新 why，不产生重复项）
python maa-alas/safety.py disable --task TASK_SOMETHING --why '原因写这里'
python maa-alas/safety.py disable --token purchase --why '购买不可逆'
python maa-alas/safety.py disable --page page_mail --why '邮件禁区'
# 3. 放开某项：不删条目，改成 disabled=false 并记录 why（保留历史）
python maa-alas/safety.py enable --task TASK_SOMETHING --why '用户后来允许了'
# 查看全部条目（含 disabled=false 的历史项）
python maa-alas/safety.py list
python maa-alas/safety.py list --json
```

改动即时生效：四个模块每次启动都重新加载清单，无需重编译 MCP Server。

**fail-closed（方向必须偏向拦）**：文件缺失、schema≠1、JSON 解析失败、条目缺 `value`
任一种情况都会抛 `SafetyError` 并让相关命令失败，**绝不会静默退化成「没有任何限制」**。
因此不要把清单文件随手删掉或写坏；修好后重新运行对应命令即可。

**标准流程**：用户说「不许动 X」或查到「网上一般不能动 X」→ 一条 `safety.py disable
--<kind> X --why '...'`（或手改加条目），`why` 写清动机与来源 → 跑
`python maa-alas/task_lint.py` 与 `python maa-alas/compile.py --check` 确认判定符合预期。
详见 `docs/progressive-automation.md` §7.10。
