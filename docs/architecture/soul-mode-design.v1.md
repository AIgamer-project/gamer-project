# 灵魂态 / 行为态：基于客户端能力注册表的执行隔离设计

> 版本：v1 · 2026-12-01
> 定位：把"AI 能不能动手"从一个**提示词问题**改写成一个**客户端行为问题**。

---

## 0. 一句话

模型只产生**意图**（tool_call 是一段文本），客户端才产生**行为**（执行、写入、出网）。
因此安全边界不在提示词、不在模型词表，而在**客户端的执行注册表**。

**灵魂态 = 客户端只有嘴，没有手。**

---

## 1. 术语与不变量

### 1.1 三个能力位

| 能力 | 含义 | 典型工具 |
|---|---|---|
| `OBSERVE` | 读：文件、日志、状态、事件流 | read / grep / list / 查询类 MCP |
| `PROPOSE` | 产：命令、补丁、计划，进入提案通道 | 文本输出、生成 diff |
| `EXECUTE` | 做：写盘、跑命令、调设备、发消息、出网 | write / patch / shell / MCP 变更类 |

模式只是能力位的组合，人类语言叫"灵魂/行为"，代码里只看能力位：

```
SOUL     = {OBSERVE, PROPOSE}
BEHAVIOR = {OBSERVE, PROPOSE, EXECUTE}
STRICT_SOUL = {PROPOSE}      # 连读都没有，只剩对话（见 §2.3）
```

### 1.2 四条不变量

1. **模型没有权限**，只有词汇。任何 tool_call 都是**请求**，不是动作。
2. **执行权在执行器**（客户端 / 网关 / 设备服务），由注册表决定"这件事有没有 handler"。
3. **缺能力 = 不可表达 = 不可执行**；拒绝必须是**结构化拒绝**，不能静默。
4. **模式切换只发生在请求边界**，且提权是**签凭据**，不是拨开关。

---

## 2. 客户端契约

### 2.1 能力分发器（唯一判定点）

```ts
dispatch(call) {
  const cap = TOOL_CAPABILITY[call.name]        // 静态表，构造时冻结
  if (!registry.has(cap))
    return { error: 'capability_denied', required: cap, mode: currentMode }
  return registry.get(cap).invoke(call)
}
```

- **静态能力表**：启动时冻结，运行期不可改（改表本身属 `EXECUTE`）。
- **结构化拒绝**：把 `capability_denied` 回给模型，让它把内容转成 `PROPOSE`；静默返回会导致模型重试死循环。

### 2.2 注册表冻结，而不只是调用过滤

灵魂态下要封的不止"调用"，还有**注册通道**——否则任何一个 MCP/插件/技能都能把执行表塞回来：

| 入口 | 灵魂态处置 |
|---|---|
| `mcp add` / 自动发现 | 拒绝 |
| 插件 / 技能安装（可携带脚本） | 拒绝 |
| 改工具白名单配置 | 拒绝（配置读写属 EXECUTE） |
| 热加载 / 重连后重新注册 | 必须重新过 gate，不得"上次注册过就保留" |

> 关键：**灵魂态是"注册表冻结"，不是"分发时过滤"**。后者只要注册通道还开着，就等于没封。

### 2.3 严格灵魂态：只有一个 IPC 面

把观察也砍掉之后，客户端只剩：

```
chat.send  ──▶ 模型
chat.stream ◀── 模型
```

此时模型能造成的唯一副作用是**在屏幕上写字**。随之要处理通道内部的四条残余通路：

| 通路 | 风险 | 处置 |
|---|---|---|
| 附件 / 拖拽 | 客户端拿到路径 = 获得读文件能力 | 不接附件；贴内容只收**文本**，blob 视为不透明数据，永不解析成路径 |
| 链接 / 图片 URL | 渲染时自动加载 = **出网请求** = 执行 | 渲染为不可点纯文本；图片占位 |
| 剪贴板 | 隐藏读取通道 | 只允许用户显式粘贴，程序不主动读 |
| 输出里的"请你运行…" | 人被诱导执行 | 不是漏洞，是设计：输出即**提案**，采纳发生在另一个信任域 |

---

## 3. 状态机与授权书

```
SOUL ──approve(scope, ttl, budget)──▶ ARMED ──首次执行──▶ BEHAVIOR
 ▲                                      │                   │
 └──── ttl 到期 / 预算耗尽 / 撤销 ◀──────┴───────────────────┘
```

`ARMED`（已授权未执行）与 `BEHAVIOR`（正在执行）分开：授权书可撤销、可审计、可统计"批了没用"的浪费。

### 3.1 授权书（不是布尔）

```json
{
  "actor": "frostnova",
  "origin": "10.0.0.5",
  "project": "maaproject",
  "grants": ["EXECUTE"],
  "scope": { "write": ["apps/desktop/electron/", "scripts/ai4tools/"] },
  "tools": ["write_file", "patch", "terminal:git", "terminal:tsc"],
  "ttl": "30m",
  "budget": "1 task | 20 writes",
  "auto_demote": true
}
```

- 判定顺序：`deny` → 拒；不在 `write`/`tools` → 拒；预算耗尽或超时 → **自动降回 SOUL**。
- **身份 = token，不是 IP**。IP 只是风险信号（NAT/CGNAT/代理会让"IP 即身份"双向失效）。
- 提权 = 签发凭据 + **重建注册表**（不是布尔翻转）。

---

## 4. 上下文"不既往"

模式切换必须是**会话轮换**，而不是客户端清空聊天记录：

```
提权 = 新会话
  session_key' = rotate(session_key, capabilities=[OBSERVE,PROPOSE,EXECUTE])
  旧 session → 归档（只读，新会话不可读）
  新会话唯一继承物 = 提案产物（patch/plan + sha256）
```

三个理由：

1. **客户端清空 ≠ 服务端忘记**：服务端 transcript 仍在，新会话查历史就把灵魂态读到的数据带进"有手"的世界（信息提权）。
2. **删除 = 不可审计**：归档只读，既"不既往"又可回放。
3. **完全断开会让提权后退化**：人被迫重述，模型重新发挥。**哈希绑定的提案**是唯一桥梁——执行只认那份提案，不认对话。

---

## 5. 威胁模型与对策

| # | 威胁 | 对策 |
|---|---|---|
| T1 | 提示注入让模型改做他事 | 模型无权限；注入最多生成"坏文本"（无害），无法生成动作 |
| T2 | 串会话（A 的 token 流/审批落到 B） | session_key 由服务端签发 + 事件按订阅过滤 + 审批绑定 (session, tool_call_id, actor) |
| T3 | 越权（低权限上下文进入高权限执行） | 会话轮换 + 提案哈希；旧上下文不可被新会话读取 |
| T4 | 数据外泄（读敏感文件后出网） | 灵魂态无 EXECUTE；严格灵魂连 OBSERVE 都没有 |
| T5 | 通过注册通道重灌工具 | 注册表冻结 + 封 mcp add/插件/技能安装 |
| T6 | 设备争用（Unity/adb/浏览器被两地抢） | 单例资源租约：`lock(resource, session, ttl)`，拿不到报 busy，不重试到别人的操作 |
| T7 | 人成为最后一公里（被诱导执行提案） | 提案以惰性文本 + diff 展示；采纳是独立身份的动作；审计记录"谁批了谁执行" |
| T8 | 存储型注入（灵魂态写下的文本后来被当可信输入） | 会话轮换天然切断；文本携带 untrusted 标记（参考 DualView） |

---

## 6. 残余风险（诚实清单）

1. **人性面**：consent fatigue 会让人机械批准。对策是风险分级（低风险自动、高风险人工），而不是每次都要点。
2. **提案即责任**：提案写得好不好仍是人的判断，系统只能保证"没被篡改"（哈希）。
3. **本地执行无兜底**：若副作用只发生在本地，且客户端本身可信，则不存在"绕过"；反之若请求可来自任意客户端，必须在**目标端**（设备服务/网关）再校验一次能力位。
4. **观察面漏数据**：严格灵魂态还好；一旦放出 `OBSERVE`，就必须配会话订阅过滤 + 凭据遮蔽（`.env`/`auth.json`）。

---

## 7. 验收清单

| # | 断言 | 验证方式 |
|---|---|---|
| A1 | 灵魂态派发执行类工具 → `capability_denied`，且**无副作用** | 文件 mtime/sha 不变；无子进程 spawn |
| A2 | 灵魂态 `mcp add` / 装技能 → 拒绝，且 `registry.size` 前后相同 | 单元测试断言表大小 |
| A3 | 提权 → 注册表**重建**（非布尔），grant 过期后再次冻结 | 状态机测试 + 推时钟 |
| A4 | 提权后新 `session_key`，旧 transcript 只读、新会话读不到 | 两次查询对比 |
| A5 | 提案被改一个字符 → 执行拒绝（哈希不符） | 篡改测试 |
| A6 | 严格灵魂态整轮对话：客户端**出站连接数 = 0** | 网络监控 |
| A7 | 两会话并发：跨会话事件帧数 = 0 | 采集出站帧统计 |

---

## 8. 已有实现对照（重点）

### 8.1 直接同构：Dual LLM / 隔离式 LLM

**Simon Willison, 2023-04**：*The Dual LLM pattern* — 把模型拆成 **Privileged LLM（有工具）** 与 **Quarantined LLM（无工具，只处理不可信内容）**，且 Q-LLM 的输出**绝不允许原样回流**给 P-LLM。
→ 你的"灵魂态"在结构上就是 **Quarantined LLM**：无工具、只文本。**重合度：极高。**

- https://simonwillison.net/2023/Apr/25/dual-llm-pattern/

**arXiv 2506.08837（2025）**：*Design Patterns for Securing LLM Agents against Prompt Injections* — 提出六种模式，原则是"一旦摄入不可信输入，就必须让它**不可能**触发任何后果性动作"。
→ 与你"灵魂态不持有执行能力"的原则同源。**重合度：高。**

- https://arxiv.org/html/2506.08837v1

**CaMeL（Google DeepMind, arXiv 2503.18813）**：*Defeating Prompt Injections by Design* — P-LLM 生成代码（受控 DSL），Q-LLM 处理不可信数据，执行层在**工具调用边界**做策略检查。
→ 你的"能力位 + 派发前判定"对应它的"执行层策略检查"。**重合度：中高。**

- https://simonwillison.net/2025/Apr/11/camel/

**DualView（arXiv 2607.03821）**：指出 Dual LLM 的漏点"**存储型注入**"——灵魂态写下的文本被再次读取时会被当可信数据。
→ 这正是你"**过往上下文不既往 + 会话轮换**"要解决的问题；你的方案在结构上比符号替换更彻底（换会话，不换符号）。**这是你的加分项。**

- https://arxiv.org/html/2607.03821

### 8.2 产品化最接近：OpenClaw 的网关权限模式

**OpenClaw gateway permission modes** 四档：`read-only` / `guarded` / `workspace` / `full`，其中 `read-only` 明确写着"**managed mutation tools omitted**"（变更类工具直接不挂载），且 exec 一律拒绝。
→ 这几乎就是你的"灵魂态"（少了"注册通道封堵"和"会话轮换"）。

- https://docs.openclaw.ai/gateway/permission-modes

### 8.3 主流 Agent 的"计划模式"

**Claude Code permission modes**：`plan`（只读探索 + 产出计划，不改源码）、`dontAsk`（该弹窗的一律拒）、`bypassPermissions`（全开，仅限容器/VM）。
特别值得注意：`showClearContextOnPlanAccept` —— **批准计划时清空计划上下文**，这是"不既往"的产品级近似实现。

- https://code.claude.com/docs/en/permission-modes
- https://code.claude.com/docs/en/permissions

### 8.4 "只提提案，绝不落盘"的实现

- **Pulumi Neo**：评估阶段全程只读，修复**只以 PR 形式产出**；部署仍在既有评审流程里。
  https://matthewswong.com/en/blog/pulumi-neo-security-read-only-assessment-proposed-diff
- **duplocloud Armor**：read-only by default，任何基础设施变更需人工批准。
  https://github.com/duplocloud/docs/blob/main/armor/access-control/ai-guardrails.md
- **agent-fridays self-improvement kit**：读自由、写必须在 `ApprovalHandler` 放行后；`readOnly` 处理器永远返回 false。
  https://github.com/FutureSpeakAI/self-improving-agent

→ 与你的"提案 = 数据、执行 = 另一个信任域"完全一致。**重合度：高。**

### 8.5 权限模型的理论底座

**Capability-based security / object capabilities**（Dennis & Van Horn 1966；KeyKOS、EROS、seL4、FreeBSD Capsicum）：

> 权力来自**持有引用**，不是来自身份；没有引用就不能操作该对象。

→ 你的"客户端注册表里没有 handler = 做不到"是 ocap 思想的直接翻版（"不可表达即不可为"）。**理论重合度：极高。**

- https://jumpcloud.com/it-index/what-is-capability-based-security-for-ai-agents
- https://edera.dev/stories/ocap-bounded-authority
- https://secagentlabs.com/blog/capability-based-security-agent-tools-least-privilege
- 语言级实现（Scala 3 capture checking 的安全 harness）：https://arxiv.org/pdf/2603.00991.pdf

### 8.6 提权（JIT / step-up）已是成熟产业做法

- **P0 Security**：AI Gateway 暴露 `access` / `check` 元工具，Agent 申请 JIT 访问，策略可自动批准/人工批准/拒绝。
  https://p0.dev/ai-agent-authorization/policy/just-in-time-access/
- **AtmanID**：按风险分级给 TTL（Low 60min / Medium 30min / High 15min），高风险先 pending + 人工批准，撤销立即生效。
  https://atmanid.com/learn/just-in-time-privileged-access-for-ai-agents
- **Microsoft Entra Agent ID**：Agent 作为一等身份，权限通过 JIT 授权（临时角色/短时令牌/审批）。
  https://learn.microsoft.com/en-us/security/zero-trust/sfi/least-privilege-for-ai-agents
- **ThreatLocker**：明确"批准必须绑定参数"，防止 Agent 改参数重放。
  https://www.threatlocker.com/blog/why-ai-agents-need-just-in-time-access

→ 你的"授权书 = scope + ttl + budget + 自动回落"就是这套 JIT 思路的精简版。**重合度：高。**

### 8.7 物理隔离（比能力位更硬的一层）

**Anthropic sandbox-runtime (`srt`)**：OS 级文件系统 + 网络限制（macOS Seatbelt / Linux bubblewrap / Windows WFP + ACL），**写默认全禁**，网络默认全禁，只放行白名单域名。
→ 这是"让禁区不存在"的实现，可作为你设计里"单例资源 + 网络"那一层的补充。

- https://github.com/anthropics/sandbox-runtime
- https://docs.anthropic.com/en/docs/claude-code/sandbox-environments

---

## 9. 与现有实现的差异：你的原创点在哪儿

重合的部分（约占 80%）：双 LLM 隔离、只读/计划模式、能力安全、JIT 提权、提案式交付。

**真正少见于公开实现的组合（约占 20%，也是这份文档的价值）：**

1. **把"注册通道"当执行面来封**
   公开实现多在"调用时过滤"或"启动时不挂载"，很少明确处理 *运行期重新注册*（`mcp add`、插件/技能安装、热加载）。而这一条不封，前一条就是纸糊的。

2. **能力位由客户端持有，而非服务端策略**
   ocap 与 JIT 方案多以服务端策略为中心；你的模型是"**客户端根本没有 handler**"，即把执行权当作客户端的本地属性——这更接近操作系统里的 fd 语义。

3. **会话轮换作为"不既往"的实现**
   Claude Code 有 `showClearContextOnPlanAccept`，Dual LLM 有符号化，但"**提权 = 新会话 + 旧会话只读归档 + 提案哈希当唯一桥**"这一套三件套，公开资料里没有看到完整形态。它同时解决了 T3（信息提权）与 T8（存储型注入）。

4. **严格收敛到"只剩对话一个 IPC 面"**
   把观察也砍掉、只留 `chat`，并把附件/链接/剪贴板/渲染都纳入"残余通路"清单——这是产品级的最小攻击面定义，Dual LLM 论文给了原则，没给这份清单。

---

## 10. 结论

- **方向已被验证**：双 LLM / 只读计划模式 / 能力安全 / JIT 提权，四块基石都有成熟先例，你不需要重新发明。
- **你的增量**：注册表冻结（含注册通道）、执行权归客户端、会话轮换 + 提案哈希、单通道收敛。这四点组合起来，比现有产品更接近"结构性不可为"，而不是"策略性不许为"。
- **下一步**（若要落地）：先做 §7 的 A1–A4（能力位 + 注册表 + 轮换），再做 A5/A6（哈希与出网），最后才谈 UI。

---

## 参考资料

1. Willison, *The Dual LLM pattern*, 2023 — https://simonwillison.net/2023/Apr/25/dual-llm-pattern/
2. *Design Patterns for Securing LLM Agents against Prompt Injections*, arXiv 2506.08837 — https://arxiv.org/html/2506.08837v1
3. *CaMeL / Defeating Prompt Injections by Design*, arXiv 2503.18813 — https://simonwillison.net/2025/Apr/11/camel/
4. *DualView: Preventing Indirect Prompt Injection in Personal AI Agents*, arXiv 2607.03821 — https://arxiv.org/html/2607.03821
5. OpenClaw gateway permission modes — https://docs.openclaw.ai/gateway/permission-modes
6. Claude Code permission modes — https://code.claude.com/docs/en/permission-modes
7. Pulumi Neo security（read-only 评估 + PR 交付）— https://matthewswong.com/en/blog/pulumi-neo-security-read-only-assessment-proposed-diff
8. duplocloud Armor AI guardrails — https://github.com/duplocloud/docs/blob/main/armor/access-control/ai-guardrails.md
9. agent-fridays self-improvement kit（提案 + 人工批准）— https://github.com/FutureSpeakAI/self-improving-agent
10. Capability-based security 综述 — https://jumpcloud.com/it-index/what-is-capability-based-security-for-ai-agents
11. Edera OCAP / bounded authority — https://edera.dev/stories/ocap-bounded-authority
12. per-tool scoped tokens — https://secagentlabs.com/blog/capability-based-security-agent-tools-least-privilege
13. *Tracking Capabilities for Safer Agents*, arXiv 2603.00991 — https://arxiv.org/pdf/2603.00991.pdf
14. P0 Security JIT access — https://p0.dev/ai-agent-authorization/policy/just-in-time-access/
15. AtmanID JIT PAM for agents — https://atmanid.com/learn/just-in-time-privileged-access-for-ai-agents
16. Microsoft Entra Agent ID least privilege — https://learn.microsoft.com/en-us/security/zero-trust/sfi/least-privilege-for-ai-agents
17. ThreatLocker JIT for agents — https://www.threatlocker.com/blog/why-ai-agents-need-just-in-time-access
18. Anthropic sandbox-runtime — https://github.com/anthropics/sandbox-runtime
19. Claude Code sandbox environments — https://docs.anthropic.com/en/docs/claude-code/sandbox-environments
