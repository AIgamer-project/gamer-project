# maa-mcp

把 MaaFramework 封装成 MCP（Model Context Protocol）Server，供 WorkBuddy / Claude Desktop / Cursor 等 AI 客户端驱动安卓模拟器：查询实例、自启动、连接、截图、识别、跑 Pipeline、点击，把画面中的有价值区域一键制成识别模板，用完可关闭模拟器省电。

- C++20，零第三方依赖（自带 JSON、base64、PNG 编码）
- 运行时动态加载 `MaaFramework.dll` / `MaaToolkit.dll`，不需要链接框架
- stdio JSON-RPC，stdout 只输出协议数据（启动时关闭框架日志）
- 34 个 MCP 工具，含模拟器查询/自启动、渐进式采集（`maa_task` / `maa_plan` / `maa_watch` 等）、路由缓存查询（`maa_route`）、高频用法速查只读视图（`maa_usage`）、JSON 表缓存诊断（`maa_cache`）、全局 JSON 常驻表的内存权威副本防护（`maa_guard`，退出时校验/修复）与模板制作管线

## 目录结构

```text
maa-mcp/
├── CMakeLists.txt                  # 独立构建
├── include/maa_mcp/                # 公开头文件
│   ├── json.hpp / util.hpp          #   零依赖 JSON、base64/PNG
│   ├── maa_api.hpp                  #   MaaFramework 动态加载与会话
│   ├── mcp_server.hpp               #   MCP 协议分发
│   ├── emulator.hpp                 #   模拟器实例管理
│   └── asset_pipeline.hpp           #   模板制作管线
├── src/                            # 实现（含 emulator.cpp / asset_pipeline.cpp）
├── third_party/MaaFramework/include/# MaaFramework v5.16.0 公开头文件
├── config/mcp.example.json          # 配置示例（纯 JSON，不支持注释）
├── scripts/build.ps1                # 一键构建
├── tests/                           # mock 框架与冒烟请求
└── README.md
```

## 框架引用

项目通过**公开头文件编译 + 运行时动态加载动态库**引用 MaaFramework，不需要把框架源码纳入构建：

- 编译期：`third_party/MaaFramework/include` 提供官方 v5.16.0 的 C API 声明。换版本时用 `-DMAA_FRAMEWORK_INCLUDE_DIR=<官方包的 include>`（CMake）或改 `build.ps1` 的 `$framework`（MinGW），指向官方 release 包或 MaaFramework 源码仓库的 `include/`。
- 运行期：`--framework-dir` / `config.framework_dir` 指向含 `MaaFramework.dll`、`MaaToolkit.dll` 及各 ControlUnit dll 的目录。缺 `MaaToolkit.dll` 只影响设备/窗口枚举。

官方预编译包：`MAA-win-x86_64-<tag>.zip`，解压后的 `bin/` 即 `--framework-dir`。**头文件与 dll 必须来自同一版本**，否则 ABI 不匹配。

## 构建

本机 MinGW（已验证）：

```powershell
./scripts/build.ps1
```

产物：`build/maa_mcp_server.exe`，并生成 mock 库 `tests/mock/MaaFramework.dll`。

CMake：

```powershell
./scripts/build.ps1 -UseCmake
```

手动：

```bash
g++ -std=c++20 -O2 -Wall -Wextra -I include -I third_party/MaaFramework/include \
    src/*.cpp -o build/maa_mcp_server.exe -lpthread
```

## 运行

```bash
maa_mcp_server.exe --config config/mcp.local.json
```

配置示例见 `config/mcp.example.json`，命令行参数优先级高于配置文件。

| 参数 | 说明 |
| --- | --- |
| `--config <file>` | JSON 配置文件 |
| `--framework-dir <dir>` | MaaFramework dll 目录，默认可执行文件所在目录 |
| `--resource <dir>` | 资源包目录；给出后启动即自动连接 |
| `--controller <type>` | `adb`（默认）/ `win32` / `dbg` |
| `--device <value>` | adb 地址 / win32 窗口句柄 / dbg 截图目录 |
| `--adb-path <path>` | adb 可执行文件路径 |
| `--image-dir <dir>` | 截图落盘目录，默认 `maa_screenshots` |
| `--mumu-manager <path>` | `MuMuManager.exe` 路径 |
| `--mumu-adb <path>` | MuMu 自带 `adb.exe` 路径 |
| `--asset-root <dir>` | 识别库资源根目录，默认取 `maa_connect` 的 `resource_path` |
| `--emulator-index <n>` | 默认实例序号，默认 0 |
| `--auto-start` | 配合 `--resource` 时，自动连接前先拉起默认模拟器 |

模拟器工具路径解析顺序：配置文件 / 命令行 → 环境变量 `MUMU_MANAGER`、`MUMU_ADB` → 常见安装目录自动探测。探测失败时仅禁用模拟器工具，不影响其余功能。

## 工具清单

### 框架与设备

| 工具 | 参数 | 说明 |
| --- | --- | --- |
| `maa_connect` | `controller`、`device`、`resource_path`、`adb_path`、`config`、`image_dir`、`screencap`、`mumu_path`、`mumu_index`、`emulator`、`auto_start`、`start_timeout_ms` | 连接设备并加载资源包；`screencap` 可选 default / emulator_extras / raw_with_gzip / raw_by_netcat / encode / encode_to_file / all。`mumu_path` 留空时从 `MuMuManager.exe` 路径自动推导并启用 MuMu EmulatorExtras（截图 ~50 ms） |
| `maa_status` | 无 | 连接状态、分辨率、uuid、已加载节点列表 |
| `maa_screenshot` | `save` | 截图，返回 PNG 图片与尺寸 |
| `maa_recognize` | `type`、`param`、`roi` | 单次识别 |
| `maa_run_task` | `entry`、`pipeline_override`、`timeout_ms` | 运行 Pipeline 任务 |
| `maa_click` / `maa_swipe` / `maa_input_text` / `maa_key` | 坐标 / 文本 / 按键码 | 输入操作 |
| `maa_stop_task` | 无 | 停止当前任务 |
| `maa_list_adb_devices` | 无 | ADB 设备列表 |
| `maa_list_windows` | 无 | 桌面窗口列表 |

### 渐进式采集

| 工具 | 参数 | 说明 |
| --- | --- | --- |
| `maa_trace` | `action`（begin / end / note）、`intent`、`server`、`account`、`device`、`dir`、`text` | 录制执行轨迹到 `<dir>/ep_<时间戳>_<device>/`，返回 `episode` / `path` |
| `maa_page` | 无（传参会被忽略） | 跑 `PAGE_CLASSIFY` 分类器，返回 `page` / `node` / `score` / `box` / `source` / `need_ai` / `probes`；没有 `classify` / `candidates` 字段 |
| `maa_click_node` | `node`、`expect_page`、`intent`、`timeout_ms`（默认 15000）、`settle_ms`、`roi_margin`（默认 30） | 按节点名识别并点击，等到 `expect_page` 出现，返回含 `click_box` / `box_vs_target` 的落点记录 |
| `maa_goto` | `target`、`intent`、`max_steps`、`timeout_ms`（默认 15000）、`graph` | 读 L1 图机械导航，`declared` 与 `mechanized` 的边都可走；失败返回 `degraded` 交回 AI |
| `maa_route` | `from`、`to`、`no_cache` | 离线规划两页间机械路径（只读 graph，不连设备）：BFS 最短路按 `(canonical start,target)` 缓存，命中直接返回；`no_cache=true` 绕过缓存直接算，供基准对比。返回 `{ok, from, to, reachable, steps, route:[{button,to[]}], cached}`；图重载 / 记负证据 / `maa_cache clear` 时缓存失效。见 `docs/progressive-automation.md` §7.2 |
| `maa_task` | `id`、`intent`、`dir`、`timeout_ms`（默认 12000）、`dry_run`、`resource_path` | 按 `tasks/proposals/<id>.json` 执行线性节点链，失败可从当前页 `maa_goto` 续跑；`dry_run:true` 时只做**离线校验**（解析提议 + 校验节点/页面名 + 按导航图判断链路可达），不连/不分类/不点击，控制器离线也能用，返回 `{ok, dry_run, task, entry, steps, issues, route_ok, entry_reachable}`，`resource_path` 可指定资源包根（含 `pipeline/`）。详见 `docs/progressive-automation.md` M24 |
| `maa_plan` | `plan`（省略时按 `plan_id` 查 `plans/*.json`）、`plan_id`、`session_note`、`once_per_day` | 服务端执行计划：兼容单计划与 `{"plans": [...]}` / `{"plans": {id: ...}}` 容器，逐步调用 `maa_goto` / `maa_task`，`once_per_day` 写 `plans/ledger/.plan-ledger.json`；返回 `ok` / `steps` / `passed` / `required_total` / `ledger_skipped` / `all_skipped` / `note`（全部台账跳过时为幂等成功） |
| `maa_watch` | `op`（start/status/stop/list）、`plan` 或 `task`、`interval_ms`（默认 5 分钟）、`deadline_ms`（默认 6 小时）、`stop_on`、`dry_run`、`id` | 后台看守：按间隔重试计划/任务，命中 `stop_on` 或到截止即停；同一时刻只允许一个 watch（第二个返回 `busy`），`stop`/退出都会 join 线程；禁词在启动前拒绝 |
| `maa_assets` | `action` 等 | 资产身份表（ID 由源文件 + 变量名派生） |
| `maa_cache` | `op`（`stats` / `clear`，默认 `stats`） | JSON 表缓存诊断：`stats` 返回已加载表 `{path, age_ms}` 与 `ttl_ms`；`clear` 卸载全部并释放派生导航内存（返回 `cleared`） |
| `maa_usage` | `top`（默认 10，1..100）、`filter`（`task`/`plan`/`all`，默认 `all`）、`include_blocked`（默认 `true`）、`refresh`（默认 `false`） | 只读高频用法速查视图：运行时把 `maa-alas/usage/frequent-tasks.json` 加载进 `JsonCache` 常驻内存（TTL 10 分钟，`maa_cache clear` 卸载，`maa_cache stats.loaded` 可见），一次调用返回 `entries` / `plans` 与透传的文件头；绝对只读、不连设备、不参与执行决策。见 `docs/progressive-automation.md` §7.7 |
| `maa_guard` | `op`（`status` / `save`，默认 `status`）、`restore`（`save` 时是否写回 missing/corrupt，默认 `false`） | 全局 JSON 常驻表的「内存权威副本 + 退出校验/修复」（JIT-9）：首次加载存原始字节，退出/调用时按 `ok`/`missing`/`corrupt`/`drifted` 四类判定；**只修复 missing/corrupt，drifted（合法改写）绝不覆盖**。`status` 只读不写，`save restore:true` 写回并备份损坏文件为 `<name>.corrupt.<epochms>`；`require_connected=false`、不连设备。见 `docs/progressive-automation.md` §7.9 |

`maa_click_node` **不接受坐标**：坐标入口只有 `maa_click`，且那类操作不写 trace——否则 AI 随手点的坐标会污染后续的边归纳。
`maa_graph` / `maa_compile` / `maa_shadow` 是设计稿，**未注册**；编译仍用命令行 `python maa-alas/compile.py`。

`maa_task` 的 `dry_run:true` 是给 CI / 离线环境用的：不需要 `maa_connect`，只读 proposal、
`pages.json`、`edges.json`、`local/nodes.json` 与 `pipeline/*.json` 校验提议与导航链，
绝不碰设备。`ok=false` 只表示校验失败，没有设备错误；坏提议会写进 `issues`。
例如 `{"name":"maa_task","arguments":{"id":"TASK_DAILY_OPEN","dry_run":true}}`。
纯逻辑在 `include/maa_mcp/task_validation.hpp`，`build.ps1` 会跑 `task_dry_run_test`。

识别时把节点 roi 向外扩 `roi_margin`（默认 30 px，对应 ALAS `appear(offset=(30,30))`）；
点击框在「命中框中心」与「节点 `action.param.target`」之间选择：命中框中心落在 target
外扩 30 px 内就用命中框中心（吃布局漂移），否则用 target（模板只是状态图标）。
`DirectHit` 节点没有识别框，直接用 target；两者都取不到就报错返回，不会点 (0,0)。

episode 结构：

```text
episodes/ep_20261112_170108_mumu0/
├── meta.json       intent / server / resolution，结束回填 steps、shots
├── trace.jsonl     一行一步：action / shot_before / before / after / ok / cost_ms / shot / box_vs_target
└── shots/000.png   截图，暂存 PNG；每步 2 张（点击前 / 到达后）
```

分类器由 `tools/alas2maa/build_classify.py` 生成，写到 `out/pipeline/alas_nav_classify.json`（当前 53 页）。
探测顺序来自 `maa-alas/graph/pages.json` 的 `priority`；trace 补出的页（`page_exercise_prepare`）的
check 模板/roi/threshold 记在 `maa-alas/local/nodes.json`，不再复用旧分类器，因此 `convert --clean`
后仍能从 `pages.json` + bundle + `local/` 独立重建。

`--clean` 默认只清转换器自己生成的 `pipeline/`、`image/`、`report.json`、`assets.src.json`，
且要求 `--out` 是项目内名为 `out` 的目录（防止 `--out .` / `..` 删到源码）；只有再加 `--force`
才整目录删除。重转后 `sync_local.py` 不能省，顺序固定：

```powershell
cd tools/alas2maa
python convert.py --alas ../../alas --out out --server cn --clean
cd ../../maa-alas
python import_pages.py
python sync_local.py
python ../tools/alas2maa/build_classify.py --out ../tools/alas2maa/out
```

`maa_page` 未命中时返回 `page: null` 与 `need_ai: true`，此时改用 `maa_screenshot` 自行看图判断——AI 的结论不写入 trace，`before` / `after` 只记录分类器的判定。

### 模拟器管理

| 工具 | 参数 | 说明 |
| --- | --- | --- |
| `maa_list_emulators` | 无 | 查询所有实例：进程/Android 状态、adb 地址与在线状态、窗口句柄、管理工具路径 |
| `maa_start_emulator` | `id`、`timeout_ms` | 启动实例，等待 Android 就绪并自动 `adb connect` |
| `maa_stop_emulator` | `id` | 关闭实例（省电） |

`id` 形如 `mumu:0`，留空使用默认实例。

**自启动的两种方式：**

```json
{"name": "maa_connect", "arguments": {"resource_path": "C:/res", "emulator": "mumu:0"}}
```

```json
{"name": "maa_connect", "arguments": {"resource_path": "C:/res", "auto_start": true}}
```

`maa_connect` 会先调用 `ensure_online`（已在线则跳过启动），再用返回的 adb 地址与 adb 路径填充连接参数，响应中带 `auto_started:true`。

## 素材制作管线

AI 在画面中发现有价值的目标后，可一条龙把该区域做成可复用识别模板：

| 工具 | 参数 | 说明 |
| --- | --- | --- |
| `maa_crop` | `rect`、`padding` | 裁剪当前截图，返回 PNG 图片与实际裁剪矩形 |
| `maa_create_template` | `name`、`rect`、`padding`、`threshold`、`roi`、`verify` | 裁剪 → 写入 `image/` → 生成 TemplateMatch 节点 → 重载资源 → 自检命中 |
| `maa_list_templates` | 无 | 列出模板与已注册节点 |
| `maa_delete_template` | `name` | 删除模板与对应节点 |

`rect` 支持 `[x, y, w, h]` 或 `{x, y, w, h}`，`padding` 向四周扩边，越界自动裁剪。典型调用：

```json
{
  "name": "maa_create_template",
  "arguments": {
    "name": "start_button",
    "rect": [100, 100, 220, 160],
    "padding": 8,
    "threshold": 0.7
  }
}
```

响应包含裁剪图、模板/节点路径、实际矩形、`resource_reloaded` 与 `verification`（`status` / `hit` / `box`）。之后可直接 `maa_run_task` 以 `Tpl_start_button` 为 entry，或 `maa_recognize` 传 `{"template":"start_button.png"}`。

生成的文件放在独立 bundle 中，不改动用户原有 pipeline：

```text
<resource>/
├── image/start_button.png
└── pipeline/maa_mcp_generated.json
```

节点默认为 `TemplateMatch` + `method:5` + `DoNothing` + `timeout:5000`，可用 `roi` 限定搜索区域。模板取自框架缩放后的无损截图（本项目 `maa_screenshot` 即 720p 短边），与点击坐标系一致，符合官方"无损原图缩放到 720p 后再裁剪"的素材规范。

> 模板需有足够纹理、建议不小于 64×64；纯色或渐变区域容易误匹配。

实测（MuMu 12）：裁剪 `[92,92,236,176]` 生成模板后，自检与 `maa_run_task` 均返回 `TemplateMatch hit:true, score:1`，box 与裁剪矩形完全一致。

## 坐标约定

`MaaControllerPostClick` 使用**缩放后截图空间**，`MaaControllerGetResolution` 返回设备原始分辨率。点击坐标一律以 `maa_screenshot` 的图片尺寸为准。部分控制器（实测 MuMu）不提供 `raw_resolution`，以 `screenshot_size` 为准。

## MCP 客户端配置

```json
{
  "mcpServers": {
    "maa": {
      "command": "F:/Project/maaproject/maa-mcp/build/maa_mcp_server.exe",
      "args": ["--config", "F:/Project/maaproject/maa-mcp/config/mcp.local.json"]
    }
  }
}
```

不给 `--resource` 时也可启动，由模型自行调用 `maa_list_emulators` → `maa_start_emulator` → `maa_connect`。

## 测试

mock 冒烟（无需真机）：

```powershell
Get-Content tests/requests.jsonl |
  ./build/maa_mcp_server.exe --framework-dir tests/mock |
  Set-Content -Encoding utf8 tests/responses.jsonl
```

真实联调：配置好 `framework_dir` 与 `resource` 后，依次调用 `maa_list_emulators`、`maa_start_emulator`、`maa_connect`、`maa_screenshot`、`maa_recognize`、`maa_run_task`、`maa_stop_emulator`。实测 MuMu 12 原始分辨率 2150×4096，缩放后截图 1372×720。

## 已知限制

- 仅实现 MCP 的 `tools` 能力
- 任务过程靠轮询状态等待完成，无实时节点推送
- `maa_recognize` 单次超时固定 30 秒
- 模拟器管理目前支持 MuMu；其它模拟器需新增 provider
- 任务超时后后台任务可能仍在运行，退出前建议先调用 `maa_stop_task`
- `maa_delete_template` 删除磁盘文件与生成节点，但框架内已加载的节点不会同步移除，需重新 `maa_connect` 才完全生效
- `dbg` 控制器依赖 `MaaDbgControlUnit.dll`，官方预编译包未附带，离线静态图联调不可用
