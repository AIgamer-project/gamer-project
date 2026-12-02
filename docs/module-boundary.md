# 模块边界：agent 独立，核心可拆

## 目标

- **智能体**是独立模块（自己的代码、自己的依赖、自己的进程），不依赖 C++ 核心存在；
- **MAA C++ 核心**是可拆卸的扩展：有它则走机械执行，没有则降级；
- 二者只通过 **MCP** 说话；换核心实现不需要改 agent，换 agent 不需要重编核心。

## 三条硬规则

1. **无编译期依赖**：agent 不链接 `MaaFramework.dll`、不 `#include` 核心头文件、不 import 核心源码。
   核心不可用 → agent 必须降级（实测退出码 3 + `degraded:true`），而不是崩溃或乱点。
2. **能力协商而非硬编码**：核心通过 MCP `tools/list` 报出 34 个原语；agent 按"我需要 page/goto/route"
   去匹配，不写死 `maa_mcp_server.exe` 这个路径（路径由 provider 注册表给）。
3. **状态单一真相**：台账、页面图、episodes 归核心；agent 只写自己的 trace，不复制设备状态。

## 提供者注册表

`tools/providers/providers.json` 描述所有可拆模块：

| id | kind | 缺了会怎样 |
|---|---|---|
| `maa-core` | mcp-stdio | agent 降级为静态分析；编译路线（pack→runner）照跑（runner 是独立二进制） |
| `alas-module` | module | 只是少一条"ALAS 本体"路线，其它照跑 |
| `demo-module` | module | 无影响（示例） |
| `web-ui` | web | 无影响（命令行/浏览器都能开） |
| `agent` | python-agent | 无影响（机械执行不需要智能体） |
| `gameragent` | python-agent | 无影响；它是 fork 的 Hermes（`gameragent/hermes-core/`），不入本仓库历史 |

```bash
python tools/providers/pctl.py list           # 看有哪些模块
python tools/providers/pctl.py health         # 5/5 可用才算"装齐"
python tools/providers/pctl.py describe maa-core
python tools/providers/pctl.py start demo-module --task demo --dry
```

## 核心"可拆"要满足的四件事

1. **独立进程**（已是）：`maa_mcp_server.exe` / `maa_runner.exe` 各自可启停；
2. **协议化输出**（已是）：stdio JSON-RPC，stdout 只放协议；
3. **依赖可发现**（已是）：`--framework-dir` / `MAA_FRAMEWORK_DIR` / 自动探测 6 个候选路径，
   找不到就**明确报错**（`framework NOT FOUND; tried 6 candidates`），不是静默失败；
4. **能力自述**（已是）：`initialize` 返回 serverInfo + capabilities，`tools/list` 是能力清单。

## 热插拔（core-hub）

agent 连的不是核心本身，而是一个**常驻枢纽** `tools/agent/core_hub.py`：

| 工具 | 作用 |
|---|---|
| `core_status` | 当前挂的核心、pid、工具数 |
| `core_attach` | 挂载（`{"provider":"maa-core"}` 或 `{"exe":..., "args":[...]}`，内部会完成 MCP 握手） |
| `core_detach` | 卸载（关子进程；`maa_*` 工具随即从 `tools/list` 消失） |

- **hub 自身从不重启**：挂/卸只影响子进程，agent 会话与上下文不变；
- **能力集随挂载变化**：`tools/list` = 3 个管理工具 + （已挂载时的）34 个 `maa_*`；
- **未挂载时调用 `maa_*`** 明确报 `核心未挂载：先 core_attach`，不会静默失败；
- 可挂多个核心实现（`--provider maa-core`、或直接给 exe）→ 换实现不动 agent。

验证：`python tools/agent/test_hotplug.py` → 9/9 PASS
（初始 3 工具 / 挂载后 37 / status 有 pid / 卸载后回落 3 / 卸载后调用被拒 / 再挂成功 / **hub pid 不变**）。

## 框架级（DLL）热插拔

比 provider 级更彻底：**同一个 server 进程内**加载/卸载 `MaaFramework.dll`，进程不重启。

| 原语 | 行为 |
|---|---|
| `maa_attach_framework {"framework_dir": ...}` | 先卸载旧的，再 `LoadLibrary`；失败回滚，状态保持"未挂载" |
| `maa_detach_framework` | 销毁 controller/resource/tasker → `FreeLibrary` → 指针表清零 |

- 未挂载时**不退出**（原先缺 DLL 直接 `return 1`，已改为降级运行）；
- 未挂载时 `tools/list` 只剩 6 个工具（attach/detach + 设备发现 + status），
  挂载后变成 **36**（6 + 30 个依赖框架的原语）——这就是"agent 后知后觉"的实现方式：
  它不需要知道框架在不在，重拉一次 `tools/list` 就行；
- 给了 `framework_dir` 却找不到 DLL 时**明确失败**，不再回退到"上一个 attach 设过的目录"
  （否则热插拔失去边界）。

验证：
```
python maa-mcp/tests/framework_hotplug_test.py    → 14/14 PASS（mock DLL，无设备）
真机（远端 runtime/bin 的真 MaaFramework.dll）：
  未挂载 6 工具 → attach → 36 → detach → 6，同一进程 pid 不变
```

## 降级矩阵

| 场景 | agent | 机械执行（runner） | UI |
|---|---|---|---|
| 全装齐 | 决策 + 观察 | ✅ | ✅ |
| 核心缺（无 DLL） | 只做静态分析/规划，不碰设备 | ❌（提示缺 framework） | ✅ |
| agent 缺 | — | ✅ | ✅ |
| 模拟器掉线 | 观察到 classify 失败即停 | 任务以 `not at entry page` 拒绝 | ✅ |

## 验证（device-free，可复现）

```
python tools/agent/test_agent.py     # 6/6 PASS：核心在线的 34 工具 / 核心离线降级退出 3
python tools/providers/pctl.py health # 5/5 可用
```

核心在线测试用 `maa-mcp/tests/mock/MaaFramework.dll`（mock 加载器），不需要模拟器和真框架。
