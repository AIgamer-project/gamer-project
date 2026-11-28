# MCP 工具层参数校验一致性审计

日期：2026-11-20　范围：只读。未改 `.cpp/.hpp`/测试/脚本，未开设备。
审计对象：`maa-mcp/src/mcp_tools.cpp:253-1223` 注册的 34 个工具，以及它们委派的
`progressive.cpp`、`plan_runner.cpp`、`watch.cpp`、`asset_pipeline.cpp`。

判定口径：

- **合理默认**：语义上「不传就该这样」，缺参不产生副作用（如 `top` 默认 10、`restore` 默认 false）。
- **危险默认**：语义上「不传说明调用方错了」，但程序替它执行了设备动作/写盘（如 `stop_emulator` 不传 id 就关默认实例）。
- 风险等级：**高** = 静默默认且会触发设备操作或不可逆写盘；**中** = 静默默认但只影响输出/可恢复；**低** = 只读或严格校验。

## 一、34 个工具的参数校验矩阵

| # | 工具 | 参数 | 校验方式 | 缺参时行为 | 风险 |
|---|---|---|---|---|---|
| 1 | maa_trace | action / intent / server / account / device / dir / text | `read_string` 默认（`progressive.cpp:3403-3420,3440`） | action 缺省=`begin`，直接开录并截一张图；text 在 note 时显式报错 | 中 |
| 2 | maa_page | 无参数 | —（`mcp_tools.cpp:295`） | 不适用 | 低 |
| 3 | maa_click_node | node / expect_page / intent / timeout_ms / settle_ms / roi_margin | node 显式空值检查（`progressive.cpp:883-887`）；其余 `read_int` 默认（`:898-909`） | node 缺失→isError，零副作用；超时/等待默认 15000/350/30 | 中 |
| 4 | maa_goto | target / intent / max_steps / timeout_ms / graph | target 显式检查（`progressive.cpp:3081-3085`）；其余 `read_int/read_string`（`:3088-3094`） | target 缺失→isError；graph 可任意路径且会改写全局 `graph_dir_` | 中 |
| 5 | maa_route | from / to / no_cache | from/to 显式检查（`progressive.cpp:2675-2681`）；no_cache `read_bool` | from/to 缺失→isError；no_cache 缺省 false | 低 |
| 6 | maa_task | id / intent / dir / timeout_ms / settle_ms / dry_run / resource_path | id 显式检查（`progressive.cpp:1816-1825`）；dry_run 先读（`:1807-1813`）；settle_ms **不在 schema**（`:1830`） | dry_run=false 缺 id→isError；dry_run=true 缺 id→`out.ok=false` 但 **isError=false** | 中 |
| 7 | maa_plan | plan / plan_id / session_note / once_per_day | 二选一显式检查（`plan_runner.cpp:170-176`） | 都缺→isError，未执行任何步骤 | 低 |
| 8 | maa_watch | op / plan / task / interval_ms / deadline_ms / stop_on / dry_run / id | start 三重复核（`watch.cpp:359-376`）；interval/deadline **无上下界**（`:384-385`） | op 缺省=`status`（只读）；start 缺 plan/task→isError | 高 |
| 9 | maa_cache | op | `arg_string` 默认 `stats`（`mcp_tools.cpp:438`） | 未知 op 静默走 stats | 低 |
| 10 | maa_guard | op / restore | `arg_string`/`arg_bool` 默认（`:465-467`） | 未知 op 静默走 status；restore 缺省 false（安全侧） | 低 |
| 11 | maa_usage | top / filter / include_blocked / refresh | `read_int` + `std::clamp`（`progressive.cpp:2733`）；filter 未知→All | top 缺省 10；filter 拼错静默当 all | 低 |
| 12 | maa_assets | action / manifest / out / resource_path / id / file / name | `arg_string` 默认（`:509-525,551`）；manifest 空时显式报错（`:552-555`） | action 缺省=`build`，带 manifest 就**写 assets.json**；lookup 全空→asset not found | 中 |
| 13 | maa_connect | controller / device / resource_path / adb_path / config / image_dir / screencap / mumu_path / mumu_index / emulator / auto_start / start_timeout_ms | 全部 `arg_*` 默认（`:612-630`）；screencap 未知静默回 0（`:120-151`） | controller 缺省 adb；screencap 拼错静默用默认；schema 里 mumu_path/index 重复两次（`:602-605`） | 中 |
| 14 | maa_status | 无参数 | —（`:655`） | 不适用 | 低 |
| 15 | maa_screenshot | save | `arg_bool` 默认 true（`:671`） | 缺省写盘保存截图 | 中 |
| 16 | maa_recognize | type / param / roi | type 显式检查（`:687-691`）；roi 用 `read_roi`，失败**不报错**（`:701`） | roi 形状错误→静默全屏搜索；type 缺失→isError | 中 |
| 17 | maa_run_task | entry / pipeline_override / timeout_ms | entry 显式检查（`:719-723`）；timeout `arg_int` 默认 0（`:733`） | entry 缺失→isError；timeout 缺省=不超时；override 非对象不校验 | 低 |
| 18 | maa_click | x / y | `require_int` 0..100000（`:750-751`） | 缺失/越界→isError，未调用 session | 低 |
| 19 | maa_long_press | x / y / long_press_ms | `require_int`（`:779-781`） | 缺失→isError，零副作用 | 低 |
| 20 | maa_scroll | dx / dy | `require_int` -100000..100000（`:807-808`） | 缺失→isError，零副作用 | 低 |
| 21 | maa_drag | x1/y1/x2/y2/steps/ms | `require_int`（`:842-847`） | 缺失→isError，零副作用 | 低 |
| 22 | maa_swipe | x1/y1/x2/y2/duration | `require_int`（`:882-886`） | 缺失→isError，不再默认 500ms | 低 |
| 23 | maa_input_text | text | `require_text`（`:912`） | 空串/缺失→isError，零副作用 | 低 |
| 24 | maa_key | keycode | `require_int` 1..100000（`:935`） | 缺失→isError，不再按 0 | 低 |
| 25 | maa_stop_task | 无参数 | —（`:953`） | 不适用 | 低 |
| 26 | maa_list_adb_devices | 无参数 | —（`:966`） | 不适用 | 低 |
| 27 | maa_list_windows | 无参数 | —（`:978`） | 不适用 | 低 |
| 28 | maa_list_emulators | 无参数 | —（`:990`） | 不适用 | 低 |
| 29 | maa_start_emulator | id / timeout_ms | `arg_string`/`arg_int` 默认（`:1018`） | id 空=启动**默认实例**（schema 已写明） | 中 |
| 30 | maa_stop_emulator | id | `arg_string` 默认空（`:1033`） | id 空=关闭**默认实例**，直接停模拟器 | **高** |
| 31 | maa_crop | rect / padding | `read_rect_key` 必填（`:1052-1055`）；padding 默认 0（`:1069`） | rect 缺失→isError，未截图；padding 缺省 0 | 低 |
| 32 | maa_create_template | name / rect / padding / threshold / roi / verify | name/rect 显式检查（`:1100-1109`）；threshold 无范围（`:1138`） | name/rect 缺失→isError；threshold 可传任意 double | 中 |
| 33 | maa_list_templates | 无参数 | —（`:1189`） | 不适用 | 低 |
| 34 | maa_delete_template | name | `arg_string` 默认空（`:1210`）；空名由 `AssetPipeline::remove` 的 `valid_name` 拒绝（`asset_pipeline.cpp:329-331`） | 空名→isError，未删文件 | 中 |

## 二、arg_int / arg_string / arg_bool 的 37 / 7 / 5 处逐个定性

说明：任务书的 7/25/5 与文件内出现次数一致，其中各含 **1 处函数定义**；`arg_string` 另含 `arg_screencap` 内部 1 处。真正的工具调用点共 33 处。

### arg_int（7 处）

| # | 文件:行 | 参数 | 默认值 | 判断 |
|---|---|---|---|---|
| 1 | `mcp_tools.cpp:62` | 函数定义 | — | 定义，不适用 |
| 2 | `mcp_tools.cpp:623` | mumu_index | 配置的 default_index | 合理：模拟器默认实例 |
| 3 | `mcp_tools.cpp:630` | start_timeout_ms | 120000 | 合理 |
| 4 | `mcp_tools.cpp:733` | timeout_ms | 0（不超时） | 合理：schema 已写明 |
| 5 | `mcp_tools.cpp:1018` | timeout_ms | 120000 | 合理 |
| 6 | `mcp_tools.cpp:1069` | padding | 0 | 合理 |
| 7 | `mcp_tools.cpp:1126` | padding | 0 | 合理 |

### arg_string（25 处）

| # | 文件:行 | 参数 | 默认值 | 判断 |
|---|---|---|---|---|
| 1 | `mcp_tools.cpp:29` | 函数定义 | — | 定义，不适用 |
| 2 | `mcp_tools.cpp:122` | screencap 名（arg_screencap 内） | 0（default） | **危险**：拼错静默回默认截图方式 |
| 3 | `mcp_tools.cpp:438` | op（cache） | stats | 中：未知 op 静默 stats |
| 4 | `mcp_tools.cpp:465` | op（guard） | status | 中：未知 op 静默 status |
| 5 | `mcp_tools.cpp:509` | action（assets） | build | **危险**：漏传 action 会写表 |
| 6 | `mcp_tools.cpp:511` | resource_path（assets） | 由 bundle 推导 | 合理 |
| 7 | `mcp_tools.cpp:512` | out（assets） | 由 bundle 推导 | 合理 |
| 8 | `mcp_tools.cpp:519` | id（lookup） | 空 | 合理：与 file+name 二选一 |
| 9 | `mcp_tools.cpp:525` | file（lookup） | 空 | 合理 |
| 10 | `mcp_tools.cpp:525` | name（lookup） | 空 | 合理（全空会 asset not found） |
| 11 | `mcp_tools.cpp:551` | manifest | 空 | 合理：build 时空值显式报错 |
| 12 | `mcp_tools.cpp:612` | controller | adb | 合理：主控制器 |
| 13 | `mcp_tools.cpp:613` | device | 空 | 合理：缺失时连接失败会报错 |
| 14 | `mcp_tools.cpp:614` | resource_path | 空 | 合理 |
| 15 | `mcp_tools.cpp:615` | adb_path | 空 | 合理 |
| 16 | `mcp_tools.cpp:616` | config | 空 | 合理 |
| 17 | `mcp_tools.cpp:617` | image_dir | 空 | 合理 |
| 18 | `mcp_tools.cpp:619` | mumu_path | 空→自动推导 | 合理 |
| 19 | `mcp_tools.cpp:625` | emulator | 空→不自动启动 | 合理 |
| 20 | `mcp_tools.cpp:687` | type | 空 | 安全：空值后显式 isError |
| 21 | `mcp_tools.cpp:719` | entry | 空 | 安全：空值后显式 isError |
| 22 | `mcp_tools.cpp:1018` | id（start_emulator） | 空→默认实例 | 中：有启动副作用，schema 已注明 |
| 23 | `mcp_tools.cpp:1033` | id（stop_emulator） | 空→默认实例 | **危险**：会关闭默认模拟器 |
| 24 | `mcp_tools.cpp:1100` | name（create_template） | 空 | 安全：后续 valid_name 报错 |
| 25 | `mcp_tools.cpp:1210` | name（delete_template） | 空 | 安全：valid_name 在删文件前拒绝 |

### arg_bool（5 处）

| # | 文件:行 | 参数 | 默认值 | 判断 |
|---|---|---|---|---|
| 1 | `mcp_tools.cpp:44` | 函数定义 | — | 定义，不适用 |
| 2 | `mcp_tools.cpp:467` | restore（guard） | false | 合理：安全侧（不写盘） |
| 3 | `mcp_tools.cpp:626` | auto_start | false | 合理：安全侧 |
| 4 | `mcp_tools.cpp:671` | save（screenshot） | true | 中：默认写盘，schema 已写明 |
| 5 | `mcp_tools.cpp:1154` | verify（create_template） | true | 合理：只做识别自检 |

## 三、15 个设备操作工具的缺参行为

| 工具 | 必填参数 | 缺失时 isError? | 是否可能发出部分事件 | 依据（文件:行） |
|---|---|---|---|---|
| maa_click | x, y | 是 | 否（校验在 session.click 前） | `mcp_tools.cpp:750-755` |
| maa_long_press | x, y, long_press_ms | 是 | 否 | `mcp_tools.cpp:779-785` |
| maa_scroll | dx, dy | 是 | 否 | `mcp_tools.cpp:807-812` |
| maa_drag | x1,y1,x2,y2,steps,ms | 是 | 否 | `mcp_tools.cpp:842-851` |
| maa_swipe | x1,y1,x2,y2,duration | 是 | 否 | `mcp_tools.cpp:882-890` |
| maa_input_text | text（非空） | 是 | 否 | `mcp_tools.cpp:912-916` |
| maa_key | keycode | 是 | 否（不再按 0） | `mcp_tools.cpp:935-939` |
| maa_click_node | node | 是 | 否（未 classify/未点击） | `progressive.cpp:883-887` |
| maa_goto | target | 是 | 否（ensure_graph 之前返回） | `progressive.cpp:3081-3085` |
| maa_run_task | entry | 是 | 否 | `mcp_tools.cpp:719-723` |
| maa_task | id | **分情况**：dry_run=false 是；dry_run=true 否（`out.ok=false`，isError=false） | 否（dry 分支不碰设备） | `progressive.cpp:1807-1818`，`1710-1714` |
| maa_plan | plan 或 plan_id | 是 | 否（校验在加载/执行前） | `plan_runner.cpp:170-176` |
| maa_watch | start 时 plan XOR task | 是（start 分支） | 否（校验在启动前） | `watch.cpp:359-376` |
| maa_start_emulator | 无（id 可空=默认实例） | 不适用 | **会启动模拟器**（默认实例） | `mcp_tools.cpp:1018` |
| maa_stop_emulator | 无（id 可空=默认实例） | 不适用 | **会关闭模拟器**（默认实例） | `mcp_tools.cpp:1033-1034` |

结论：前 12 个工具的必填参数缺失都能在发出设备事件之前返回 isError；两个 emulator 工具没有必填参数，缺省即操作默认实例；`maa_task` 的 dry_run 路径是唯一「缺必填但非 isError」的例外。

## 四、结论

1. **34 个工具里还有 15 个存在「静默默认」风险**（缺参不报错、程序替调用方取值）：
   `maa_trace`、`maa_click_node`、`maa_goto`、`maa_task`、`maa_watch`、`maa_cache`、`maa_guard`、
   `maa_usage`、`maa_assets`、`maa_connect`、`maa_screenshot`、`maa_recognize`、
   `maa_start_emulator`、`maa_stop_emulator`、`maa_create_template`。
   其中 7 个工具已统一走 `require_*`：`maa_click`、`maa_long_press`、`maa_scroll`、`maa_drag`、`maa_swipe`、`maa_input_text`、`maa_key`。
2. **高风险清单（2 个）**：
   - `maa_stop_emulator`：不传 id 会直接关闭默认模拟器（`mcp_tools.cpp:1033-1034`），属不可逆设备操作。
   - `maa_watch`：`interval_ms` / `deadline_ms` 无上下界（`watch.cpp:384-385`），传 0/负数可能造成忙轮询或立即结束。
   中高风险（建议同批修）：`maa_connect`（screencap 拼错静默回默认，schema 重复键）、`maa_assets`（action 缺省即 build 写盘）、
   `maa_task`（settle_ms 未进 schema，dry_run 缺 id 非 isError）、`maa_recognize`（非法 roi 静默全屏）。
3. 若要统一成 `require_*`，**需要改 15 处**（不含纯安全侧默认）：
   - 必填化：`stop_emulator.id`（1）
   - 枚举校验：`connect.screencap`、`connect.controller`、`assets.action`、`cache.op`、`guard.op`、`usage.filter`（6）
   - 范围校验：`watch.interval_ms`、`watch.deadline_ms`、`task.settle_ms`、`click_node.timeout_ms`、`click_node.settle_ms`、`create_template.threshold`（6）
   - 结构/路径校验：`recognize.roi`（非法即报错）、`goto.graph`（必须存在）（2）
   合计 **1+6+6+2 = 15 处**。`arg_int`/`arg_string`/`arg_bool` 本身可保留给合理默认，不必全量替换。
