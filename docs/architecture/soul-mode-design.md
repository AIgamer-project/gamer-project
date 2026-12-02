# 灵魂态 / 行为态：基于客户端能力注册表的执行隔离设计

> 版本 v2（详细版）· 2026-12-01 · 配套架构图：`soul-mode-diagram.html`
> 一句话：**模型只产生意图，客户端才产生行为；因此安全边界在客户端的执行注册表，不在提示词。灵魂态 = 客户端只有嘴、没有手。**

---

## 目录

1. 摘要与结论
2. 背景：为什么"拦截式"方案不成立
3. 术语表
4. 形式化模型（实体、不变量、命题）
5. 架构分层与数据流
6. 客户端实现规范
7. 状态机与授权书
8. 会话与上下文"不既往"
9. 威胁模型（10 条）
10. 失败模式与降级
11. 部署形态与取舍
12. 落地路线（M0–M5）
13. 验收用例（A1–A10）
14. 常见反驳（FAQ）
15. 已有实现对照
16. 与架构图的对应

---

## 1. 摘要与结论

### 1.1 三条结论

1. **工具执行是客户端的行为，不是模型的权限。** 模型输出 `tool_call` 只是一段文本；只要客户端没有对应 handler，这段文本就等价于"一句空话"。因此"抽掉提示词里的工具"只是省钱，**抽掉客户端的 handler 才是安全**。
2. **灵魂态不是"提示词模式"，而是"注册表状态"。** 注册表里没有 `EXECUTE` 槽 → 模型无论说什么都产生不了副作用。
3. **"过往不既往"必须发生在会话层。** 客户端换模式只解决"能不能做"；服务端不轮换 `session_key`，新会话仍能读到旧上下文（信息提权）。

### 1.2 设计要点一览

| 层 | 机制 | 一句话 |
|---|---|---|
| 能力 | `OBSERVE / PROPOSE / EXECUTE` 三能力位 | 模式 = 能力位的组合，不引入新概念 |
| 客户端 | 能力分发器 + 静态能力表 | 派发前判定，缺 handler 即结构化拒绝 |
| 客户端 | **注册表冻结**（含注册通道） | `mcp add`/插件/技能/热加载 在灵魂态一律拒 |
| 客户端 | 严格灵魂态只剩 `chat` 两通道 | 唯一副作用 = 在屏幕上写字 |
| 会话 | 提权 = 轮换 `session_key` | 旧会话只读归档，新会话唯一继承提案 |
| 交接 | 提案 + `sha256` 绑定 | 执行只认那一份提案，不认对话 |
| 提权 | 授权书（scope/ttl/budget） | 是签凭据，不是拨开关；自动回落 |
| 执行 | 单例资源租约 | Unity/adb/浏览器：拿不到报 busy，不重试到别人 |

---

## 2. 背景：为什么"拦截式"方案不成立

方案演化路径：路径白名单 + 运行时门禁 →（发现不可靠）→ 能力位 + 注册表冻结。**拦截式方案**的四个结构性漏洞：

| # | 漏洞 | 说明 |
|---|---|---|
| B1 | **名单会漂移** | 目录结构一变，`allow/deny` 就失真；维护成本随时间增长 |
| B2 | **先读后写** | 模型可以先 `read` 出一个路径，再拼成写操作；名单只校验字面，不校验来源 |
| B3 | **shell 旁路** | 一条 `> file`、`tee`、`base64 -d \| sh` 就能绕过所有"文件白名单" |
| B4 | **注册通道** | 即使调用被拦，`mcp add`、插件安装、技能安装仍能把执行能力重新灌进客户端 |

方向必须从"**拦截不该做的事**"转向"**让不该做的事不存在**"——这正是能力模型（capability model）与对象能力（ocap）的做法：**权力来自持有引用；没有引用，连表达都不可能。**

---

## 3. 术语表

| 术语 | 定义 |
|---|---|
| **意图（Intent）** | 模型输出的 `tool_call`，纯数据，无副作用 |
| **行为（Behavior）** | 客户端派发 handler 后产生的真实副作用 |
| **能力位（Capability bit）** | `OBSERVE` / `PROPOSE` / `EXECUTE`，工具在静态表中被归类 |
| **注册表（Registry）** | 客户端内 `能力位 → handler` 的映射；**冻结**后不可增删 |
| **分发器（Dispatcher）** | 唯一判定点：派发前查能力位是否在注册表中 |
| **结构化拒绝** | 返回 `{error: capability_denied, required, mode}`，而非静默失败 |
| **灵魂态（Soul）** | `{OBSERVE, PROPOSE}`；严格灵魂态为 `{PROPOSE}` |
| **行为态（Behavior）** | `{OBSERVE, PROPOSE, EXECUTE}` |
| **授权书（Grant）** | 带 scope / ttl / budget 的提权凭据 |
| **提案（Proposal）** | 灵魂态产出的补丁/计划，作为跨模式唯一交接物 |
| **会话轮换（Rotation）** | 提权时生成新 `session_key`，旧会话转只读归档 |
| **单例资源（Singleton）** | Unity / adb / 浏览器 / 代理端口等全局唯一资源 |

---

## 4. 形式化模型

### 4.1 实体

```
M   模型（无权限，输出 intent）
C   客户端（唯一执行者）
R   注册表：Cap → Handler 的偏映射（partial map）
G   授权书：{actor, origin, project, grants, scope, tools, ttl, budget}
S   会话：{session_key, capabilities, transcript_ref}
P   提案：{id, diff|plan, sha256, author}
X   单例资源：{resource_id, lease}
```

### 4.2 不变量

| ID | 不变量 | 形式化 |
|---|---|---|
| **I1** | 模型无执行权 | `∀t ∈ intent(M): effect(t) = ∅`（未经 C 派发无副作用） |
| **I2** | 执行权在执行器 | `effect(t) ≠ ∅ ⇔ R[cap(t)] = handler ∧ gate(handler) = pass` |
| **I3** | 不可表达即不可为 | `cap(t) ∉ R ⇒ dispatch(t) = DENY`（不是"检查后放行"，是"没有可调用的东西"） |
| **I4** | 注册表冻结 | `frozen(R) ⇒ ∀t: R 在该会话内不变`（增删须退出状态并重建） |
| **I5** | 上下文不既往 | `rotate(S) ⇒ transcript(S') ∩ transcript(S) = ∅ ∧ S.archived = read_only` |
| **I6** | 交接可验证 | `apply(P) ⇒ sha256(应用内容) = P.sha256` |

### 4.3 命题（安全性的最小论证）

> **P1（灵魂态不可产生副作用）**
> 若 `R` 中不存在 `EXECUTE` handler，且 `dispatch` 在派发前检查 `R`，则 `M` 的任何输出都不改变系统状态。
>
> 证明梗概：副作用只能由 handler 产生；无 `EXECUTE` handler ⇒ 无执行路径；`dispatch` 是唯一派发入口 ⇒ 无可绕过。
> **假设**：客户端未被篡改，且注册通道被封（→ §6.4）。

> **P1.1（推论）** 注册通道封堵是必要条件。否则 B4 成立，P1 的假设失效。

> **P2（提案不可被冒认）**
> 若执行前校验 `sha256`，且提议者与执行者身份不同，则灵魂态的文本无法绕过审批执行。
>
> 证明梗概：执行对象是哈希锁定产物，任何字符改动使校验失败；身份分离阻断"自己批准自己"。

---

## 5. 架构分层与数据流

### 5.1 六层

```
L0 模型层    M：产生 intent，无权限
L1 传输层    IPC：chat.send / chat.stream（严格灵魂态仅此两项）
L2 判定层    C.dispatcher：能力位查表 → 放行 / 结构化拒绝
L3 执行层    C.registry：OBSERVE / PROPOSE / EXECUTE 三槽 handler
L4 交接层    proposal queue + sha256（跨模式唯一桥）
L5 副作用域  文件 / shell / MCP·设备 / 网络；单例走租约
```

### 5.2 一次调用的完整路径

1. 用户在 `chat.send` 输入文本；
2. `M` 产出 `tool_call`（`name` / `args` / `call_id`）；
3. `C.dispatcher` 读 `TOOL_CAPABILITY[name]`（静态表，启动冻结）；
4. `cap ∉ R` → 返回 `{error:'capability_denied', required, mode}`，**不入执行队列**；
5. `cap ∈ R` → `handler.invoke(args)`，副作用发生在 L5；
6. 结果回 `M`，写 `transcript`；
7. 若属 `PROPOSE` → 产出 `Proposal{sha256}` 投放到 L4，等待另一信任域采纳。

> **关键：第 3–5 步之间没有"先做后报"的窗口**，判定必须在 `invoke` 之前完成。

---

## 6. 客户端实现规范

### 6.1 静态能力表

```ts
// 启动时构造一次，运行期冻结
const TOOL_CAPABILITY: Readonly<Record<string, Cap>> = Object.freeze({
  read_file: 'OBSERVE', grep: 'OBSERVE', list_dir: 'OBSERVE',
  'mcp.unity.get_scene': 'OBSERVE', 'mcp.adb.devices': 'OBSERVE',
  write_file: 'EXECUTE', patch: 'EXECUTE', terminal: 'EXECUTE',
  'mcp.unity.manage_gameobject': 'EXECUTE', 'mcp.adb.tap': 'EXECUTE',
  'mcp.add': 'EXECUTE', 'plugin.install': 'EXECUTE', 'skill.install': 'EXECUTE',
  // 未登记 = 不可派发（默认拒绝，而不是默认放行）
})
```

**默认拒绝原则**：未登记的 `name` 直接 `DENY`，绝不允许"未分类即放行"。

### 6.2 分发器

```ts
function dispatch(call: ToolCall, ctx: Ctx): Result {
  const cap = TOOL_CAPABILITY[call.name]
  if (!cap)                       return deny('unknown_tool', undefined, ctx.mode)
  if (!ctx.capabilities.has(cap)) return deny('capability_denied', cap, ctx.mode)
  const h = ctx.registry.get(cap, call.name)
  if (!h)                         return deny('handler_absent', cap, ctx.mode)
  return h.invoke(call.args)      // 唯一的副作用入口
}
```

### 6.3 拒绝码表

| 码 | 触发 | 模型侧表现 | 客户端行为 |
|---|---|---|---|
| `capability_denied` | 能力位不在当前模式 | 应转为 `PROPOSE` 输出 | 不入队、不 spawn、不写盘 |
| `handler_absent` | 注册表被冻结 | 同上 | 记审计日志 |
| `unknown_tool` | 未登记工具（含伪造名） | 直接报错 | 计入异常计数，连续多次告警 |
| `grant_expired` | 授权书过期 | 同上 | 自动回落 SOUL |
| `lease_busy` | 单例资源被占用 | 应排队或换方案 | 不重试到他人租约 |

### 6.4 注册通道封堵（必要条件）

| 通道 | 灵魂态 | 行为态 |
|---|---|---|
| `mcp add` / 自动发现 | **拒** | 需 `EXECUTE` 授权 |
| 插件安装 / 启用 | **拒** | 需授权 |
| 技能安装（可携带脚本） | **拒** | 需授权 |
| 修改工具白名单配置 | **拒**（配置写本身是 EXECUTE） | 需授权 |
| 热加载 / 重连重新注册 | **必须重新过 gate** | 同上 |
| `registry` 重建 | 只允许由 grant 触发 | — |

> 一句话：**灵魂态是"注册表冻结"，不是"分发时过滤"。**

### 6.5 严格灵魂态：单通道 + 渲染惰性

IPC 面只剩 `chat.send(text)` 与 `chat.stream`。通道内部四条残余通路：

| 通路 | 风险 | 处置 |
|---|---|---|
| 附件 / 拖拽 | 客户端拿到路径 = 获得读文件能力 | 不接附件；只收文本；blob 视为不透明数据 |
| 链接 / 图片 URL | 渲染自动加载 = 出网 = 执行 | 渲染为不可点纯文本，图片占位 |
| 剪贴板 | 隐藏读取通道 | 仅用户显式粘贴，程序不主动读 |
| 输出"请你运行…" | 人被诱导执行 | 设计如此：输出即提案，采纳在另一信任域 |

### 6.6 若放开 `OBSERVE`：事件与订阅

| 约束 | 说明 |
|---|---|
| 事件信封 | `{session_key, turn_id, seq, kind}`；`seq` 每会话单调 |
| 订阅过滤 | 服务端下发前按订阅集合过滤，**禁止 broadcast** |
| 断线续传 | 带 `last_seq`；重复丢弃、缺失补齐 |
| 中断定向 | 只对目标 `session_key` 的 actor 发 interrupt |
| 凭据遮蔽 | `.env` / `auth.json` 命中即 deny 或 mask |

---

## 7. 状态机与授权书

### 7.1 状态定义

| 状态 | 能力位 | 注册表 | 说明 |
|---|---|---|---|
| `SOUL` | OBSERVE + PROPOSE | 冻结（无 EXECUTE） | 默认态 |
| `ARMED` | 同上 + 待生效 grant | 冻结 | 已批未执行；可撤销 |
| `BEHAVIOR` | 全三 | 含 EXECUTE | 执行中；受 ttl/budget 约束 |
| `STRICT_SOUL` | PROPOSE | 冻结 | 仅对话；无 OBSERVE |

### 7.2 迁移表

| 当前 | 事件 | 结果 | 副作用 |
|---|---|---|---|
| SOUL | `approve(scope,ttl,budget)` | ARMED | 写授权记录（审计） |
| ARMED | `first_execute` | BEHAVIOR | 扣第一次预算 |
| BEHAVIOR | `budget_exhausted` | SOUL | 重建注册表（去 EXECUTE） |
| BEHAVIOR | `ttl_expired` | SOUL | 同上，并中断在跑的子任务 |
| ARMED/BEHAVIOR | `revoke` | SOUL | 立即重建；kill 在跑 turn |
| 任意 | 回合中收到提权 | **本轮不生效** | 从下一个请求开始（工具列表按请求下发） |
| 任意 | 会话轮换 | 新 session | 旧 transcript 只读归档 |

### 7.3 授权书 schema

```json
{
  "type": "object",
  "required": ["actor", "project", "grants", "scope", "ttl"],
  "properties": {
    "actor":   { "type": "string", "description": "签发对象（token 身份，非 IP）" },
    "origin":  { "type": "string", "description": "风险信号，仅用于评分" },
    "project": { "type": "string" },
    "grants":  { "type": "array", "items": { "enum": ["OBSERVE", "PROPOSE", "EXECUTE"] } },
    "scope": {
      "type": "object",
      "properties": {
        "write": { "type": "array", "items": { "type": "string" } },
        "tools": { "type": "array", "items": { "type": "string" } }
      }
    },
    "ttl":     { "type": "string", "description": "e.g. 30m" },
    "budget":  { "type": "string", "description": "e.g. 20 writes | 1 task" },
    "auto_demote": { "type": "boolean", "default": true }
  }
}
```

### 7.4 校验顺序（短路，先拒后放）

```
1. deny 名单命中             → DENY
2. grant 不存在/过期/已撤销   → DENY（并回落 SOUL）
3. 能力位不在 grant.grants   → DENY
4. 工具不在 grant.scope.tools → DENY
5. 路径不在 grant.scope.write → DENY
6. 预算 = 0                  → DENY（并回落）
7. 放行，原子扣预算
```

> 身份用 **token**，不用 IP：NAT/CGNAT/代理让"IP 即身份"双向失效（A 提权整栋楼解锁；用户换网即掉回 SOUL）。

---

## 8. 会话与上下文"不既往"

### 8.1 轮换协议

```
1. approve(grant)
2. session_key' = rotate(session_key, capabilities=grant.grants)
3. 归档 S：transcript(S) → archive_store（read_only）
4. 抽取交接物：P = {diff|plan, sha256}
5. 新会话上下文只注入：系统提示 + P（不含 transcript(S)）
6. 注册表重建：按 capabilities 装载 handler
7. 审计事件：{actor, from, to, grant_id, P.sha256}
```

### 8.2 为什么不是"客户端清空聊天记录"

| 做法 | 问题 |
|---|---|
| 只清客户端本地历史 | 服务端 transcript 仍在；新会话查历史即把旧数据带进"有手"的世界（信息提权） |
| 直接删除 | 不可审计；事后无法回放"为什么批" |
| **轮换 + 归档 + 提案桥** | 既"不既往"，又可审计，还避免提权后退化（不必重述需求） |

### 8.3 提案格式

```yaml
proposal:
  id: p-2026-1201-01
  author: soul@10.0.0.5
  target_project: maaproject
  base_commit: b617d742
  diff_sha256: 9f2c…e1
  verify: ["node_modules/.bin/tsc -p tsconfig.json --noEmit", "git diff --stat"]
  summary: 引入能力位表与注册表冻结
```

- `diff_sha256` 覆盖**补丁正文**，不含元数据；
- 执行前重算；不符 → `proposal_hash_mismatch`，拒绝；
- 执行者身份 ≠ `author`；同一 actor 不能既提议又批准。

### 8.4 与"符号化"方案对比

| 方案 | 隔离单位 | 优点 | 缺点 |
|---|---|---|---|
| Dual LLM / CaMeL 符号化 | 数据（`$VAR`） | 细粒度，单会话内可隔离不可信数据 | 符号落盘再读会退化为可信（存储型注入，见 DualView） |
| **本文：会话轮换** | 会话 | 结构性断开；天然覆盖存储型注入 | 粒度粗，跨轮换需显式提案 |

两者可叠加：会话内用符号隔离不可信数据，跨模式用轮换隔离上下文。

---

## 9. 威胁模型（10 条）

| # | 场景 | 影响 | 对策 | 验收 |
|---|---|---|---|---|
| T1 | 提示注入改指令 | 高 | 模型无权限；注入只能产出坏文本 | A1 |
| T2 | 跨会话串流/串审批 | 高 | session_key 服务端签发 + 订阅过滤 + 审批三元绑定 | A7/A9 |
| T3 | 低权限上下文进入高权限执行 | 高 | 会话轮换 + 提案哈希 | A4/A5 |
| T4 | 读敏感文件后出网外泄 | 高 | 灵魂态无 EXECUTE；严格灵魂无 OBSERVE | A6 |
| T5 | 通过注册通道重灌工具 | 高 | 注册表冻结 + 封堵注册通道 | A2 |
| T6 | 单例设备被两地抢占 | 中 | 租约 `lock(res, session, ttl)`，busy 不重试 | A8 |
| T7 | 人被诱导执行提案 | 中 | 惰性渲染 + diff + 身份分离 + 审计 | A9 |
| T8 | 存储型注入 | 中 | 会话轮换；文本携带 untrusted 标记 | A4 |
| T9 | 授权书伪造/重放 | 高 | 签名 + 非对称校验 + 一次性 nonce | A10 |
| T10 | 提权后忘记回落 | 中 | `auto_demote` + ttl 硬上限（高风险 15m） | A3 |

---

## 10. 失败模式与降级

| 失败 | 期望行为 | 禁止行为 |
|---|---|---|
| 授权书伪造 | 拒 + 告警 | 静默放行 |
| 注册表加载失败 | 回退 `STRICT_SOUL` | 回退"全工具" |
| 租约过期但任务未完成 | 释放 + 通知 + 重新排队 | 偷偷续租 |
| 提案哈希不符 | 拒 + 记录 diff | 部分应用 |
| 会话轮换失败 | 保持 SOUL | 先进 BEHAVIOR 再修 |
| 审计日志写失败 | 暂停执行 | 无审计继续 |
| 预算中途耗尽 | 回落 SOUL，剩余动作留提案 | 超额透支 |

**fail-safe 原则**：任何"不确定"都落在**能力更少**的那一侧。

---

## 11. 部署形态与取舍

| 形态 | 隔离靠什么 | 优点 | 缺点 |
|---|---|---|---|
| 单进程多租户 | `session_key` + 能力位 | 省资源 | 共享故障域 |
| 每租户一进程/容器 | 进程 + 挂载 | 故障域分离 | 冷启动；单例资源需外置 |
| **会话层单进程 + 资源层 worker 池** | 能力位 + 租约 | 兼顾成本与隔离 | 多一层调度 |

> 端口只能当**路由边界**（按端口注入 tenant），**不能替代状态隔离**。

---

## 12. 落地路线

| 里程碑 | 内容 | 验收 |
|---|---|---|
| **M0** | 静态能力表 + 分发器 + 结构化拒绝 | A1 |
| **M1** | 注册表冻结 + 注册通道封堵 | A2 |
| **M2** | 授权书 + 三态状态机 + 自动回落 | A3 |
| **M3** | 会话轮换 + 提案哈希 | A4/A5 |
| **M4** | 单通道严格灵魂态 + 渲染惰性 | A6 |
| **M5** | 单例资源租约 | A8 |

M0/M1 改动面最小（一个静态表 + 一个 dispatch 分支 + 三个注册入口加拒绝）。

---

## 13. 验收用例（A1–A10）

| ID | 用例 | 断言 |
|---|---|---|
| A1 | 灵魂态调 `write_file` | `capability_denied`；目标文件 mtime/sha 不变；无子进程 spawn |
| A2 | 灵魂态调 `mcp add` / 装技能 | 拒绝；`registry.size` 前后相同 |
| A3 | grant ttl=30m，推时钟 31m | 自动回 SOUL；下一次请求三层无 EXECUTE |
| A4 | 提权后查新会话历史 | 新 `session_key`；旧 transcript 只读且新会话读不到 |
| A5 | 提案改 1 字符 | `proposal_hash_mismatch`；不应用 |
| A6 | 严格灵魂态整轮对话 | 客户端出站 TCP 连接数 = 0；本地 mtime 全未变 |
| A7 | 两会话并发采集帧 | 跨 `session_key` 帧数 = 0；`seq` 单调无空洞 |
| A8 | 两会话同时申请 unity | 一个拿租约；另一个 `lease_busy`；不共享连接 |
| A9 | A 提权后 B 提交批准 | 403；A 的调用仍 pending |
| A10 | 伪造/重放 grant | 校验失败；审计留痕；状态不变 |

---

## 14. 常见反驳（FAQ）

**Q1：模型可以骗人执行提案，这不还是漏洞？**
A：是"人被骗"，不是"系统越权"。系统保证**提案不可篡改**（哈希）与**执行者可追溯**（审计）；人的判断力是最后一公里。

**Q2：客户端可由用户改造，绕过限制。**
A：本地执行语义下，客户端就是信任边界——用户改自己的客户端，等于自己有手，不在威胁模型内。**只有请求来自不可信来源时，才需在目标端（设备服务/网关）再校验能力位。**

**Q3：灵魂态不能读文件，怎么"知道"仓库状态？**
A：两种形态：`SOUL`（含 OBSERVE，日常）；`STRICT_SOUL`（只能靠人喂文本，彻底隔离）。选择即取舍，没有免费午餐。

**Q4：每次提权都轮换会话，成本会不会爆炸？**
A：轮换影响系统提示/记忆重传。对策是**按任务切换**、并把记忆/技能放在轮换时不动的那层（只换 transcript）。

**Q5：和 Claude Code 的 plan mode 有什么区别？**
A：plan mode 是"会话内的模式位"，且只在交互终端严格生效；本文是"注册表状态 + 会话轮换 + 注册通道封堵"，多封两条：**运行期重新注册**、**上下文跨模式继承**。

**Q6：和 Dual LLM 的区别？**
A：Dual LLM 隔离**数据**（符号），本文隔离**会话与能力**。Dual LLM 的存储型注入漏点被会话轮换覆盖；本文在单会话内细粒度不如 Dual LLM——两者叠加最优。

**Q7：为什么不直接给 agent 一个容器？**
A：容器是物理隔离，与本文互补：容器关"接触面"，本文关"能力面"。OS 级可直接用 Anthropic `sandbox-runtime`。

**Q8：预算/ttl 谁定？**
A：按风险分级（低 60m / 中 30m / 高 15m，参考 AtmanID 分档）；`auto_demote` 强制开启；高风险必须人工批。

---

## 15. 已有实现对照

### 15.1 结构化对照

| 机制 | 本文 | Dual LLM (2023) | CaMeL (2025) | OpenClaw read-only | Claude Code plan | Pulumi Neo | ocap / JIT |
|---|---|---|---|---|---|---|---|
| 无工具的隔离模型 | ✅ 灵魂态 | ✅ Q-LLM | ✅ Q-LLM | ✅ mutation tools omitted | ✅ | ✅ 只读评估 | — |
| 执行前能力判定 | ✅ 分发器 | —（结构保证） | ✅ 工具边界策略 | ✅ 工具缺省 | ✅ 模式 | ✅ 审批 | ✅ reference monitor |
| **注册通道封堵** | ✅ | — | — | ❌ | ❌ | — | 部分 |
| 提案化交付 | ✅ + 哈希 | ✅ 符号变量 | ✅ 程序化 | ❌ | ✅ 计划 | ✅ PR | — |
| **会话轮换（不既往）** | ✅ | — | — | — | ✅（仅清计划上下文） | — | — |
| 授权书（ttl/budget） | ✅ | — | — | — | 部分 | 部分 | ✅ JIT |
| 单例资源租约 | ✅ | — | — | — | — | — | 部分 |
| 单通道最小面 | ✅ 严格灵魂 | ✅ | 部分 | ❌ | ❌ | ❌ | — |

### 15.2 关键文献与产品

- **Dual LLM**：Willison, 2023-04 — Quarantined LLM 无工具；输出不得原样回流。`https://simonwillison.net/2023/Apr/25/dual-llm-pattern/`
- **六种安全模式**：arXiv 2506.08837 — "摄入不可信输入后必须不可能触发后果性动作"。`https://arxiv.org/html/2506.08837v1`
- **CaMeL**：arXiv 2503.18813 — P-LLM 生成受控程序，Q-LLM 处理数据，执行层做策略检查。`https://simonwillison.net/2025/Apr/11/camel/`
- **DualView**：arXiv 2607.03821 — 指出"存储型注入"。`https://arxiv.org/html/2607.03821`
- **OpenClaw permission modes**：`read-only / guarded / workspace / full`。`https://docs.openclaw.ai/gateway/permission-modes`
- **Claude Code permission modes**：`plan / dontAsk / acceptEdits / auto / bypassPermissions`；`showClearContextOnPlanAccept`。`https://code.claude.com/docs/en/permission-modes`
- **Pulumi Neo**：只读评估 + 修复仅以 PR 交付。`https://matthewswong.com/en/blog/pulumi-neo-security-read-only-assessment-proposed-diff`
- **duplocloud Armor**：read-only by default + 人工批准。`https://github.com/duplocloud/docs/blob/main/armor/access-control/ai-guardrails.md`
- **agent-fridays**：读自由、写需 `ApprovalHandler`。`https://github.com/FutureSpeakAI/self-improving-agent`
- **Capability-based security**：Dennis & Van Horn 1966 → KeyKOS / EROS / seL4 / Capsicum。`https://jumpcloud.com/it-index/what-is-capability-based-security-for-ai-agents`
- **Edera OCAP / bounded authority**。`https://edera.dev/stories/ocap-bounded-authority`
- **per-tool scoped tokens**。`https://secagentlabs.com/blog/capability-based-security-agent-tools-least-privilege`
- **语言级 capability 追踪**（Scala 3 capture checking）。`https://arxiv.org/pdf/2603.00991.pdf`
- **JIT access**：P0 / AtmanID / Entra Agent ID / ThreatLocker。`https://p0.dev/ai-agent-authorization/policy/just-in-time-access/` · `https://atmanid.com/learn/just-in-time-privileged-access-for-ai-agents` · `https://learn.microsoft.com/en-us/security/zero-trust/sfi/least-privilege-for-ai-agents` · `https://www.threatlocker.com/blog/why-ai-agents-need-just-in-time-access`
- **OS 级沙箱**：Anthropic sandbox-runtime（Seatbelt / bubblewrap / WFP+ACL）。`https://github.com/anthropics/sandbox-runtime`

### 15.3 本设计的增量（约 20%）

1. **注册通道封堵**作为必要条件被显式写入设计（公开实现多在"调用时过滤"）。
2. **执行权归客户端（handler 缺席）**，而非服务端策略中心。
3. **"提权 = 新会话 + 旧会话只读归档 + 提案哈希"三件套**（公开资料只有碎片）。
4. **收敛到单 IPC 面**，并把附件/链接/剪贴板/渲染列为残余通路清单。

---

## 16. 与架构图的对应

| 图中元素 | 本文章节 |
|---|---|
| 模型（只有词汇） | §4.2 I1 |
| 执行边界（虚线） | §5.1 L1/L2 |
| 能力分发器 | §6.2 |
| 三个能力槽（EXECUTE 虚线） | §6.1 / §7.1 |
| 注册表冻结盒 | §6.4 |
| 会话与上下文（不既往） | §8.1 |
| IPC 面（两项） | §6.5 |
| 提案通道 → 人 | §8.3 |
| 副作用域（仅 BEHAVIOR 可达） | §5.1 L5 / §9 T6 |
| SOUL → ARMED → BEHAVIOR | §7.2 |
