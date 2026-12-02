# gameragent — 未来的游戏智能体

这里是 **agent 侧**，与执行核心（`maa-mcp/`、`tools/sidecar/`）完全解耦：
agent 只通过 **MCP** 说话，核心不在线就降级（见 `docs/module-boundary.md`）。

## 层级

```
gameragent/
├── hermes-core/        # fork 自我的 Hermes 改进版（完整 git 历史；不入 maaproject 历史）
├── profile/            # 我们自己的 Hermes profile：skills / plugins / config
│   ├── config.yaml     # 合并进全局 config.yaml 的片段（只含 mcp_servers 等）
│   └── skills/         # gamer 专属技能（怎么用 maa_* 原语干活）
├── bridge/             # 与执行核心的接线：mcp.json（stdio 服务器定义）
└── README.md
```

- `hermes-core/` 是可升级的上游，**只改插件/技能/配置**，不改核心源码；
- 需要改核心时先 `git -C hermes-core checkout -b our-fix`，把改动留在 fork 里；
- `hermes-core/` 已被 maaproject 的 `.gitignore` 排除（不进 maaproject 的提交历史）。

## 接线（核心 = 可拆扩展）

`bridge/mcp.json` 指向**热插拔枢纽**（不是核心本身）：

```json
{"mcpServers": {"corehub": {"command": "python",
                            "args": ["tools/agent/core_hub.py", "--serve"]}}}
```

agent 通过 hub 的 `core_attach` / `core_detach` / `core_status` 在运行时挂载或卸载
MAA 核心；hub 进程不重启，`maa_*` 工具随挂载出现、随卸载消失。

核心不在线（缺 `MaaFramework.dll` / 没接模拟器）时 agent 仍能启动，
只是 `maa_*` 工具不可用 —— 这就是"可拆卸"的含义。

## 启动

```bash
# 1) 起核心（需要 MaaFramework.dll；没有就跑不了真机）
maa-mcp/build/maa_mcp_server.exe --framework-dir runtime/bin

# 2) 起 agent（fork 版 Hermes，profile 指向本目录）
#    具体命令取决于 hermes-core 的入口，见其 README / cli.py
```

## 版本

- fork 起点：`hermes-core` 的 `b6218b1`（Merge upstream/main）
- 升级：`git -C gameragent/hermes-core fetch upstream && git -C ... merge upstream/main`
- 我们的改动建议集中：`profile/`（配置与技能）、`bridge/`、以及 `hermes-core` 上的 `our-fix` 分支
