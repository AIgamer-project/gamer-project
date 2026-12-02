# 云端改造路线：由浅入深（S0 → S7）

> 依据：`soul-mode-design.md`（能力模型）、`soul-mode-cloud-topology.md`（部署拓扑）
> 原则：**每一步都独立可上线、可回滚、可验收**；不要先做"上云"，先做"边界"。

| 序 | 改动 | 文件/行数 | 风险 | 解锁什么 |
|---|---|---|---|---|
| **S0** | 观测先行：`turn_id` + `session_key` 进日志 | 1–2 文件 / ~30 行 | 极低 | 事后能回放"谁下的命令、结果如何" |
| **S1** | 能力位表 + `dispatch` 前置判定 | 2 文件 / ~80 行 | 低 | `EXECUTE` 可以被"没权限"拒绝（结构化） |
| **S2** | 注册表冻结：封 `mcp add` / 插件 / 技能安装 | 3–5 文件 | 中 | 灵魂态真的"没有手"，而不是"暂时不用手" |
| **S3** | 会话键加 `region/device`，事件按订阅过滤 | 2–4 文件 | 中 | 两地不串流、不串审批 |
| **S4** | Grant（scope/ttl/budget）+ 自动回落 | 2–3 文件（复用 `tools/approval.py`） | 中 | 提权是"签凭据"，不是开关 |
| **S5** | 会话轮换 + 提案哈希 | 3–4 文件 | 中 | "过往不既往"，跨模式只传提案 |
| **S6** | 设备代理（只出站）+ 单例资源租约 | 新模块 | 高 | Unity/adb 可被远端安全调用 |
| **S7** | 云端拆分 control/exec + 容器化执行域 | 重构 | 高 | 真正的多租户上云 |

---

## S0：观测先行（半天内，零行为变化）

**做什么**
- `agent/tool_executor.py` 与 `tools/registry.py:dispatch()` 的日志里，把 `turn_id` 与 `session_key` 带上；
- 审计落盘：`{ts, actor, session_key, turn_id, tool, args_hash, result_code}`。

**为什么先做**：后面每一步出问题，都靠这条链路定位"是谁、哪一轮、干了什么"。不改任何行为，随时可回滚。

**验收**：跑一轮对话，`grep turn_id` 能拼出完整因果链；`args_hash` 相同但 `turn_id` 不同的两次调用可区分。

---

## S1：能力位 + dispatch 判定（最小的一刀）

**做什么**
1. `tools/registry.py` 的 `ToolEntry` 加 `capability: Cap = 'EXECUTE'`（默认值保证旧行为不变）；
2. 新建静态表 `tools/capability_map.py`：`read_file/grep/list → OBSERVE`，`write/patch/terminal → EXECUTE`，`mcp.*/plugin.*/skill.* → EXECUTE`；未登记 = 拒绝；
3. `ToolRegistry.dispatch(name, args, *, scope, **kwargs)` 开头：
   ```python
   cap = CAPABILITY_MAP.get(name)          # 未登记 → None
   if cap is None or cap not in current_caps():  return capability_denied(cap)
   ```
4. `current_caps()` 从 contextvar 读（复用现有 `session_tool_scope`），默认 `{OBSERVE, PROPOSE, EXECUTE}`。

**改动面**：2 文件、~80 行，纯加法；`get_definitions()` 只在需要省钱时再过滤。

**验收（可复现）**
- 设 `caps={OBSERVE,PROPOSE}` 后调 `terminal` → 返回 `{error: capability_denied, required: EXECUTE}`，**无子进程**、目标文件 mtime 不变；
- 同一请求在默认 caps 下正常执行；
- `pytest tests/tools` 通过率与改动前一致（先存基线）。

---

## S2：注册表冻结（必要条件）

**做什么**
- 在"灵魂态"标记下，拒绝 `mcp add` / 插件启用 / 技能安装 / 白名单配置写入；
- 热加载、重连重新注册必须重新过 gate。

**为什么必须**：S1 只是"分发时过滤"；只要注册通道还开着，一个 MCP 就能把执行能力重新灌回来（设计文档 §6.4 的 P1 假设）。

**验收**：灵魂态下 `mcp add` 被拒且 `registry.size` 前后相同。

---

## S3：两地不串（会话键 + 事件过滤）

- `session_key` 加 `tenant/region/device` 前缀，`region` 由监听端口注入（不信客户端自报）；
- 出站事件信封 `{session_key, turn_id, seq}`，**删除所有 broadcast**，按订阅过滤；
- 审批绑定 `(session_key, tool_call_id, actor)`。

**验收**：两会话并发，跨 `session_key` 帧数 = 0；A 提权后 B 提交批准 → 403。

---

## S4：Grant（提权凭据）

- `{actor, project, grants, scope, ttl, budget, auto_demote}`；校验顺序见设计文档 §7.4；
- 复用 `tools/approval.py` 的人工确认作为高风险分支；
- 到期/预算耗尽 → 自动回落到 SOUL（含 kill 在跑 turn）。

**验收**：推时钟越 ttl → 下一次请求自动无 EXECUTE；预算 20 次写，第 21 次被拒并降级。

---

## S5：会话轮换 + 提案哈希

- 提权 = 新 `session_key`，旧 transcript 只读归档；
- 新会话唯一继承物 = 提案（patch + sha256）；执行前重算哈希。

**验收**：改提案 1 个字符 → `proposal_hash_mismatch`；新会话读不到旧 transcript。

---

## S6：设备代理 + 租约

- 设备侧只出站（反向隧道），云端不开入站端口；
- `lock(device_id, session_key, ttl)`；拿不到返回 `lease_busy`，不重试到别人的操作。

**验收**：两会话抢同一 device → 一个成功、一个 busy；设备离线 → 立即 `device_offline`，不排到超时。

---

## S7：云端拆分

- 控制面（gateway/路由/审计）不碰文件；执行面（容器）每会话独立 workspace；
- 无状态网关 + 会话存储外置；执行域按 region 部署。

**验收**：控制面零写盘；会话间目录不共享；任一执行域崩溃可重放 `seq`。

---

## 建议的起手式

**先 S0 + S1，一起做，合计约 1 天**：
- S0 给你观测能力（后面所有验收都靠它）；
- S1 是唯一能"证明灵魂态真的拒绝"的最小实现。

这两步都不改默认行为（默认 caps 全开），所以**不会影响现有使用**，回滚只需删 80 行。
