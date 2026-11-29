# ALAS 加装 API（不改 ALAS 原文件）

ALAS 的 WebUI 是 **pywebio → Starlette**（不是 FastAPI），没有 REST 接口，只能点页面。
这里用"加装"方式给它挂上 `/api/*`：**新增文件，不改任何原有文件**，因此 `git pull` 不会冲突。

## 部署（远端 ALAS 根目录）

```
AzurLaneAutoScript/
├── api_addon.py     # 新增：把 /api/* 路由插到 Starlette router 最前面
└── api_serve.py     # 新增：启动器，等价 gui.py，但 app 换成 api_addon:app
```

启动（替代 `gui.py`，端口不变）：

```
toolkit\python.exe api_serve.py --port 22267
```

要点：
- 必须**在同一个进程**里，才能共享 GUI 的 `ProcessManager`（调度器句柄）和配置状态 → 改配置界面立刻同步。
- ALAS 的 Starlette 根路径是 `Mount("/")` 兜底挂载，路由必须 `router.routes[0:0] = routes` 插到最前，否则 `/api/*` 会被吞。
- `ProcessManager` 必须用 `ProcessManager.get_manager(config)`（带缓存的类方法），直接 `ProcessManager(config)` 会导致 `alive` 恒为 False。

## 接口

| 方法 | 路径 | 说明 |
|---|---|---|
| GET | `/api/ping` | 存活检查 |
| GET | `/api/alas/{config}/state` | `{alive, tasks:[{task,enable,next_run}]}` |
| POST | `/api/alas/{config}/scheduler` | `{"action":"start"\|"stop"}` |
| POST | `/api/alas/{config}/config` | `{"items":{"Coalition.Scheduler.Enable":true}}` 点号路径批量写 |
| POST | `/api/alas/{config}/task/{task}` | `{"enable":true,"next_run":null,"items":{...}}` |
| GET | `/api/alas/{config}/log?lines=40` | 当天日志尾部 |

`api_cli.py` 是命令行客户端：`state` / `start` / `stop` / `on` / `off` / `log`。

## 实测（2026-11-29）

```
POST /api/alas/alas/task/Main        {"enable": false}          -> applied
POST /api/alas/alas/config           {"items": {"Coalition.Coalition.Mode": "easy",
                                                "Coalition.Coalition.Fleet": "single",
                                                "Coalition.Scheduler.NextRun": "2020-01-01 00:00:00"}}
                                                                 -> applied
POST /api/alas/alas/scheduler        {"action": "start"}         -> {"ok":true,"alive":true}
GET  /api/alas/alas/state                                        -> alive=True, Coalition enable=True
日志                                                              -> BATTLE_0 / Auto Search combat execute
```

界面同时显示：队列中 `真理学院的转校生`、调度器运行中。

## 坑

1. **不要在 ALAS 运行时直接改 `config/*.json`**：GUI 进程内存里的副本不会重载，界面看到的还是旧值，而且它下一次保存会把你的修改覆盖掉。改配置请走 API（同进程）。
2. `app_stop/app_start` 之类的设备操作仍由 ALAS 自己完成，API 不碰设备。
3. PS1 脚本别写中文注释并用无 BOM UTF-8 保存：PowerShell 5.1 按 GBK 解析会吃掉换行，导致下一行被并进注释（表现为 `$var` 莫名是 null）。
