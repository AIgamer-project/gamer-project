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
| `alas-sidecar` | sidecar | 只是少一条"ALAS 本体"路线，其它照跑 |
| `demo-sidecar` | sidecar | 无影响（示例） |
| `web-ui` | web | 无影响（命令行/浏览器都能开） |
| `agent` | python-agent | 无影响（机械执行不需要智能体） |
| `gameragent` | python-agent | 无影响；它是 fork 的 Hermes（`gameragent/hermes-core/`），不入本仓库历史 |

```bash
python tools/providers/pctl.py list           # 看有哪些模块
python tools/providers/pctl.py health         # 5/5 可用才算"装齐"
python tools/providers/pctl.py describe maa-core
python tools/providers/pctl.py start demo-sidecar --task demo --dry
```

## 核心"可拆"要满足的四件事

1. **独立进程**（已是）：`maa_mcp_server.exe` / `maa_runner.exe` 各自可启停；
2. **协议化输出**（已是）：stdio JSON-RPC，stdout 只放协议；
3. **依赖可发现**（已是）：`--framework-dir` / `MAA_FRAMEWORK_DIR` / 自动探测 6 个候选路径，
   找不到就**明确报错**（`framework NOT FOUND; tried 6 candidates`），不是静默失败；
4. **能力自述**（已是）：`initialize` 返回 serverInfo + capabilities，`tools/list` 是能力清单。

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
