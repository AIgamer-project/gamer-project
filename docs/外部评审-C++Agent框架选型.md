# DeepSeek

> Saved from [https://chat.deepseek.com/a/chat/s/ec8cb92f-90c9-48c8-a419-0a145204951e](https://chat.deepseek.com/a/chat/s/ec8cb92f-90c9-48c8-a419-0a145204951e) on 2026-11-20

# DeepSeek

已思考（用时 4 秒）

用户想知道是否有C++实现的Agent框架，以替代之前讨论的Python/Rust方案。我需要搜索C++的Agent框架、库和运行时。为了全面覆盖，我将同时进行多项搜索，以获取不同角度的信息。

搜索到 16 个网页

![](https://cdn.deepseek.com/site-icons/aliyun.com)

![](https://cdn.deepseek.com/site-icons/tencent.cn)

![](https://cdn.deepseek.com/site-icons/nvidia.com)

搜索结果中出现了不少相关的C++项目。为了全面了解这些项目，我们需要同时打开所有相关的链接。

浏览 1 个页面

搜索结果中出现了多个C++ Agent框架：GAIA、agents.cpp、agent.cpp（mozilla-ai）、mini-agent、InSoulForge、AgentCore等。用户想要的是C++实现，以替代Python/Rust方案，追求高性能和低延迟。我的回答将首先确认存在多个C++实现，然后对比介绍几个主要的框架，最后给出针对模拟器自动化场景的选型建议。

有的，而且不止一个。在追求极致性能和低延迟的模拟器自动化场景里，C++ 实现不仅存在，在某些方面甚至比 Rust 方案更直接，因为它可以彻底摆脱解释器或运行时，**编译成无依赖的单一原生二进制文件**。

### 🎯 C++ Agent 框架概览

目前可用的 C++ Agent 框架大致可以分为两类：一类是为边缘计算设计的**通用 Agent 框架**，另一类是为追求极致控制而**从零构建的最小化框架**。

#### 专为高性能与边缘设计：Agents-SDK (`agents.cpp`)

这是目前与你的“高性能”需求最匹配的选项之一。它自我定位为 **“边缘侧的 LangChain”**，专为在设备本地运行、不依赖云端的 Agent 而构建。

-   **核心特性**：支持 ReAct、Plan-and-Execute 等多种推理策略，内置了工具注册系统，并且可以无缝接入 OpenAI、Anthropic 以及本地的 `llama.cpp` 模型。
    
-   **性能导向**：它的设计目标就是 **“Optimized for Speed and Memory”**，用 C++ 构建以追求性能。对于一个需要高频决策的模拟器 Agent 来说，这种从底层就为性能设计的选择，比在 Python 框架上做优化要直接得多。
    
-   **工程基础**：需要 **C++20** 编译器，使用 Bazel 构建，依赖项很少，核心就是 `nlohmann/json` 和 `spdlog`，工程结构比较清晰。
    

#### 来自 AMD 的原生实现：GAIA C++ Framework

GAIA 是 AMD 开源的一个 Agent 框架，它的 C++ 版本是一个**原生实现**，直接编译为**无解释器开销或运行时依赖的独立二进制文件**。这一点对于追求确定性的高性能场景非常关键。

-   **完整的核心循环**：它实现了完整的 Agent 执行循环，包括规划、工具执行、错误恢复和完成状态，通过状态机进行管理。
    
-   **原生 MCP 支持**：内置了 **MCP 客户端**，支持跨平台的 stdio 传输，这意味着你可以直接用它连接模拟器的 MCP 控制层（如 `agentic-emulator`），而无需额外的桥接逻辑。
    
-   **VLM 支持**：值得留意的是，它明确提到了对**视觉语言模型（VLM）的内联图像支持**，这对于需要“看屏幕”的模拟器 Agent 来说是一个潜在的加分项。
    
-   **构建轻量**：使用 **C++17** 和 CMake，依赖项（如 `nlohmann/json`, `cpp-httplib`）会自动拉取，集成门槛相对较低。
    

#### 极致的透明与控制：`mini-agent` (C++20)

如果你倾向于“手写 Loop”的掌控感，但又希望有一个可参考的完整实现，`mini-agent` 是一个绝佳的样本。它的目标是**从 0 实现、可编译可运行**，把核心层用公开头文件当规格说明逐层复刻出来。

-   **纯正的 C++20 异步**：它使用**协程（Coroutine）** `Task`/`AsyncGenerator` 来构建异步运行时，这是 C++ 中处理高并发 I/O（比如同时等待多个模拟器实例响应）的现代且高效的方式。
    
-   **双模型后端**：原生支持 **Ollama 本地模型**和 **OpenAI 兼容的云端 API**，你可以很容易地让“快系统”跑在本地小模型上，而“慢系统”调用云端大模型。
    
-   **代码即文档**：整个框架没有任何一行来自闭源 SDK，协议细节都是基于真实网络交互归纳出来的。对于想要彻底理解并掌控 Agent 循环每一个字节的开发者来说，它的学习价值极高。
    

#### 其他值得关注的方向

-   **`agent.cpp` (mozilla-ai)**：基于强大的 `llama.cpp` 生态构建，提供极简、高性能的构建块，如果你计划重度依赖本地 `llama.cpp` 推理，这是一个非常自然的起点。
    
-   **InSoulForge (C++23)**：展示了更复杂的架构模式，比如将**决策与文本生成拆开**，使用专用的小模型（Jev）做高频结构化判断，并利用 **C++ 协程优化 I/O 等待**。如果你的 Agent 需要处理大量并发的模拟器事件流，它的异步设计思路很有参考意义。[\-1][1]
    

### 💎 针对模拟器场景的选型建议

结合你“高性能、自动化操作模拟器”的需求，C++ 路线可以这样切入：

1.  **若追求“开箱即用”的性能与 MCP 集成**：**GAIA C++ Framework** 是首选。它提供了完整的 Agent 循环、原生 MCP 客户端和独立的原生二进制文件，能让你快速将之前讨论的专用 MCP 控制层（如 `agentic-emulator`）用 C++ 高效地驱动起来，并且其对 VLM 的支持也贴合“看屏幕”的感知需求。
    
2.  **若追求“边缘优先”的极致性能与模块化**：**Agents-SDK (`agents.cpp`)** 是直接对标你需求的框架。它从设计之初就为资源受限的边缘环境和低延迟推理服务，模块化的架构也便于你替换或定制“快系统”的反射逻辑。
    
3.  **若你希望彻底掌控每一个循环，享受“无框架”的纯粹**：可以基于 **`mini-agent`** 的代码作为起点。它用现代 C++20 协程展示了如何干净地组织异步 Agent 循环。你可以直接使用它，或者以它为参考，花几百行代码写出一个完全贴合自己模拟器时序需求的、零依赖的 Loop。
    

选择 C++ 意味着你愿意用更高的前期工程投入（编译、构建、内存管理）来换取运行时**确定性的低延迟和完全的资源控制**。在上述框架中，**GAIA** 和 **Agents-SDK** 是你开启这段旅程最成熟的两个起点。

![](https://cdn.deepseek.com/site-icons/aliyun.com)

![](https://cdn.deepseek.com/site-icons/tencent.cn)

![](https://cdn.deepseek.com/site-icons/nvidia.com)

16 个网页

我intel用amd的gaia也没什么问题吧

已思考（用时 6 秒）

用户想知道在Intel硬件上使用AMD的GAIA C++框架是否有问题。我需要从硬件兼容性、软件依赖和框架设计等方面来评估。为了全面获取信息，我将同时进行多项搜索，以覆盖用户的核心关切。

搜索到 16 个网页

![](https://cdn.deepseek.com/site-icons/sohu.com)

搜索结果显示了一些关键信息。结果0（Setup - GAIA SDK）提到“CPU: Supported: Any x86\_64 processor”，这暗示了在Intel CPU上的兼容性。结果1显示“No desktop build for macOS (Intel)”，但用户可能是在Windows或Linux上使用。结果3提到“Hybrid mode only supports AMD Ryzen AI HX 300 series or newer processors. For older AMD processors or non-AMD systems, please use the Generic installer.”，这表明在非AMD系统上可以使用Generic安装器。结果6提到“if your CPU is an Intel chip... GAIA can still install and run—the framework itself, its RAG pipelines, and voice/vision agents aren't hardware-locked at the code level—but you won't get NPU acceleration”。结果4提到“Intel Macs are not currently supported”，但用户可能使用的是Intel PC（Windows/Linux）。为了全面了解情况，我们需要同时打开这些相关的链接。

浏览 2 个页面

根据已打开页面的信息，可以确认GAIA C++框架在Intel x86\_64 CPU上是受支持的。官方C++设置页面明确指出“CPU: Any x86\_64 processor”。此外，非AMD系统可以使用“Generic installer”或“Generic mode”。不过，NPU加速功能仅限于AMD Ryzen AI硬件。用户需要意识到，在Intel平台上将无法获得NPU加速，性能可能主要依赖CPU或独立GPU。我的回答将首先给出明确结论，然后解释可行性与代价，接着说明在Intel平台上如何运行，最后给出针对模拟器场景的务实建议。

没问题，你的判断是准确的。**AMD 的 GAIA C++ 框架在 Intel x86\_64 平台上完全可以编译和运行**，官方对 C++ 框架的 CPU 要求明确写着 **“Any x86\_64 processor”**，并没有限定必须是 AMD 芯片。

不过，“能跑”和“能获得你想要的性能”之间有一个关键的区别需要厘清。

### ✅ 可行性：框架本身是硬件中立的

GAIA 的 **C++ 框架层**在设计上并没有和 AMD 硬件绑定。它的核心价值在于那个用 C++ 实现的、开销极低的 Agent 执行循环，以及原生的 MCP 客户端支持。这些能力在 Intel CPU 上编译后完全可以正常使用。如果出于任何原因需要回退，官方也提供了**通用安装器（Generic installer）**，专门用于非 AMD 系统或旧款 AMD 芯片。

### ⚠️ 代价：你将失去它最核心的“加速”卖点

GAIA 项目的**主要设计目标**，就是利用 AMD Ryzen AI 处理器内置的 **NPU（神经网络处理单元）** 和 iGPU 来加速本地 AI 推理。这个 NPU 加速是 **AMD 硬件独占的**，在 Intel 平台上无法使用。有多篇评测明确指出，在 Intel 机器上 GAIA 仍然可以安装运行，但你“**将无法获得 NPU 加速，而这正是选择这款特定工具而非通用运行时的根本原因**”。[\-5][2]

换句话说，在 Intel 上，GAIA 的 C++ 框架会退化为一个**纯 CPU 驱动的高效 Agent 编排器**。如果你本地推理也走 CPU（例如配合 `llama.cpp` 或 `Ollama`），那么性能瓶颈将完全取决于你的 Intel CPU 的算力，而非 GAIA 本身。

### 🔧 在 Intel 上运行需要注意的实操点

1.  **LLM 后端选择**：官方推荐的 **Lemonade Server 是“针对 AMD 硬件优化”的**。在 Intel 平台上，更务实的选择是直接使用 **`llama.cpp`、Ollama 或 vLLM** 这类通用后端，通过 OpenAI 兼容 API 接入 GAIA。这样可以避免引入一个为异构硬件设计的中间层，减少不必要的兼容性摩擦。
    
2.  **桌面应用 vs. C++ 框架**：需要区分清楚。GAIA 的 **C++ Agent 框架**对 Intel CPU 是开放的；但它的**桌面一体化应用**在部分平台（如 Intel Mac）上明确不受支持。如果你是在 Windows 或 Ubuntu 上通过 CMake 编译 C++ 框架，则不受此限制。[\-15][3]
    
3.  **RAM 要求**：C++ 框架本身要求 **最低 8GB，推荐 16GB+** 内存。但如果你计划在本地通过 CPU 运行一个规模稍大的模型，16GB 会是更现实的起点。
    

### 💎 针对你模拟器场景的务实建议

结合你“高性能自动化操作模拟器”的目标，在 Intel 上使用 GAIA C++ 的合理定位应该是：**把它当作一个纯粹的、低开销的 C++ Agent 编排内核来用，而不是一个 AI 加速平台**。

-   **如果接受纯 CPU 推理**：完全可行。你可以用 GAIA C++ 驱动 MCP 工具层（如 `agentic-emulator`），而快系统的反射策略如果足够轻量（规则或极小模型），Intel CPU 的延迟仍在可接受范围内。
    
-   **如果你期望的是 NPU 级别的加速**：那么在 Intel 平台上，GAIA 无法提供你想要的差异化优势。此时，回到上一轮讨论的 **Agno（Python）** 或**手写 C++ Loop**可能是更诚实的选择——既然 NPU 红利不可得，就不必为了一个用不上的特性而承担框架的额外概念负担。
    

![](https://cdn.deepseek.com/site-icons/sohu.com)

16 个网页

你给这两个打个分吧，我要做基于mumu模拟器的游戏操作agent

已思考（用时 4 秒）

用户要求对GAIA C++ Framework和Agno两个框架进行打分，用于基于MuMu模拟器的游戏操作Agent。我需要收集关于MuMu模拟器自动化接口、GAIA C++ Framework、Agno框架的相关信息。为了全面获取信息，我将同时进行多项搜索。

搜索到 32 个网页

![](https://cdn.deepseek.com/site-icons/pypi.org)

![](https://cdn.deepseek.com/site-icons/pypi.org)

![](https://cdn.deepseek.com/site-icons/pypi.org)

![](https://cdn.deepseek.com/site-icons/npmjs.com)

搜索结果显示了一些相关条目。为了全面评估GAIA C++ Framework和Agno框架在MuMu模拟器游戏自动化场景中的适用性，我们需要同时打开这些相关的链接。

浏览 2 个页面

搜索到 13 个网页

这些搜索结果提供了关键信息。对于MuMu模拟器，有mcp-mumu（一个MCP服务器）和ai\_coc（一个基于Python的解决方案）等选项。GAIA C++框架被描述为原生性能、无解释器开销，并支持MCP。Agno的性能数据则显示出较高的延迟（平均41.6毫秒，P95为61.8毫秒），但其Agent实例化速度很快（约3.2微秒）。用户要求对GAIA C++ Framework和Agno两个框架进行打分，用于基于MuMu模拟器的游戏操作Agent。我的回答将首先给出一个总体评分对比，然后分别对Agno和GAIA C++进行详细分析，最后给出综合建议。

针对“基于 MuMu 模拟器的游戏操作 Agent”这个具体场景，结合性能数据和生态适配度，我的评分如下：

框架

综合评分

核心优势

致命短板

**Agno** (Python)

**7.5 / 10**

**生态极其适配**，MuMu 的 MCP 工具链开箱即用，开发效率极高

运行时开销在**高频循环**中会成为瓶颈

**GAIA C++**

**6.5 / 10**

**理论延迟最低**，无解释器开销，原生 MCP 支持

**生态断层**，连接 MuMu 需要额外桥接，工程成本高

### 🐍 Agno：7.5/10 —— 生态的“顺风局”，性能的“阵地战”

**为什么能拿高分：MuMu 的自动化生态几乎是为 Python 量身定做的。**

MuMu 模拟器对 Agent 的支撑已经形成了现成的 MCP 层。**mcp-mumu** 提供了一个拥有 **59 个工具**的 MCP Server，覆盖了从模拟器生命周期、应用管理、UI 自动化（点击、滑动、文本输入）、截图到 Shell 命令的完整控制面。这意味着使用 Agno 时，你的 Agent 几乎**不需要编写底层的 ADB 或控制代码**，直接接入 `mcp-mumu` 就能获得对 MuMu 的完整操控能力。社区中也有现成的参考实现，例如 `ai_coc` 展示了“截图 → Gemini 推理 → ADB 操作 → 再次截图验证”的完整闭环，其架构清晰地将 MuMu 适配、ADB 控制和 AI 推理分层。Agno 本身也支持异步工具并发执行，对于“截图”和“日志抓取”这类可以并行的操作有一定的优化空间。[\-1][4]

**为什么扣分：Python 运行时在高频循环中会还债。**

你之前对 LangChain 性能的顾虑，在 Agno 上依然部分存在，只是程度减轻了。一项使用本地 Stub 的严格基准显示，Agno 的**平均运行时开销为 41.6 ms，P95 延迟达到 61.9 ms**，峰值内存占用 **204.5 MB**，在并发度 1 时测得 RPS 仅为 24.01。对于一个游戏操作循环——假设每一步都需要“截图→推理→动作”——**每步 40 ms 以上的纯框架开销**会在长时间挂机或高频战斗中累积成可观的延迟。当然，Agno 的**Agent 构建开销极低**（约 3.2 微秒，5.2 KiB），这意味着你可以廉价地创建大量轻量 Agent 实例来分担不同子任务（如一个专门处理弹窗，一个处理主循环），通过**架构层面的并发**来掩盖单次循环的延迟。但这需要额外的设计投入，而不是“免费”获得的性能。[\-25][5]

### ⚡ GAIA C++：6.5/10 —— 理论性能的“天花板”，生态的“无人区”

**为什么值得高分：它是唯一能真正逼近“零框架开销”的选项。**

GAIA C++ 框架的核心承诺是**编译后的原生二进制，无解释器开销**，并且通过了 CMake 构建，依赖自动拉取，工程上并不复杂。它原生支持 **MCP over stdio**，这意味着**理论上**你可以让它直接连接 `mcp-mumu` 这个 MCP Server，从而同时获得 C++ 的运行时效率和 MuMu 的完整工具生态。如果这个连接成功建立，你的 Agent 循环在框架层面的额外开销将趋近于零，剩下的瓶颈完全取决于模型推理和模拟器本身。对于追求**确定性低延迟**的游戏操作场景，这是最理想的状态。[\-15][6]

**为什么扣分严重：那个“理论上”的背后，是实实在在的工程断层。**

问题在于，**`mcp-mumu` 本身是一个 Python 包**（要求 Python >= 3.10）。GAIA C++ 的 MCP 支持通过 stdio 与 MCP **服务器进程**通信，这意味着你仍然需要**启动一个 Python 进程来运行 `mcp-mumu`**，C++ Agent 只是这个进程的客户端。这并没有消除 Python 层，只是把 Python 从“Agent 编排层”推到了“工具服务层”。你获得了 C++ 的 Agent 循环效率，但**每一次工具调用（截图、点击）仍然要经过 Python MCP Server 的序列化和 stdio 往返**。要真正实现端到端的 C++ 效率，你需要**用 C++ 重写一个 MuMu 控制层**，直接通过 ADB 或 MuMu 的原生接口进行操作——这无疑是一项重大的工程投入，完全抵消了“开箱即用”的优势。此外，GAIA C++ 框架明确只覆盖**基础 Agent**，更高级的特化 Agent、REST API 等功能是 Python 独有的。[\-15][7]

### 💎 综合建议：先上 Agno 打生态，视瓶颈再决定是否 C++

**直接选 Agno，用 `mcp-mumu` 快速把 Agent 跑起来。** 7.5 分对 6.5 分的差距，**绝大部分来自生态适配的便利性，而非运行时性能的绝对优劣**。在游戏 Agent 的开发早期，最大的风险不是“每步多花 40 ms”，而是**根本跑不通一个完整的操作循环**。Agno + `mcp-mumu` 的组合能让你在最短时间内得到一个可工作的原型，去验证你的决策逻辑、动作空间设计和异常处理策略是否合理。

**把 GAIA C++ 作为“性能后备方案”保留。** 当你用 Agno 跑通循环、明确了性能瓶颈的具体位置之后，再做出判断：

-   如果瓶颈在**模型推理**（通常是最大头），换 C++ 框架的收益有限，应该优先考虑模型蒸馏、量化或快慢系统分离。
    
-   如果瓶颈确实在**框架的 40 ms 开销**，并且你愿意投入工程资源去**用 C++ 重写 MuMu 控制层**以消除 Python MCP Server 的往返，那么 GAIA C++ 才值得认真考虑。在那之前，它的 C++ 优势会被 Python 工具层大幅稀释。
    

一个务实的中间路径是：**用 Agno 作为编排层，但将最热的操作子循环（如“连续点击同一个按钮直到状态变化”）写成纯 C++ 或 Rust 的独立微服务**，通过极轻量的 IPC 调用。这样你保留了 Python 生态的灵活性，同时在真正关键的热路径上获得了原生性能。

![](https://cdn.deepseek.com/site-icons/pypi.org)

![](https://cdn.deepseek.com/site-icons/pypi.org)

![](https://cdn.deepseek.com/site-icons/pypi.org)

![](https://cdn.deepseek.com/site-icons/npmjs.com)

41 个网页

只给iC++打分

已思考（用时 5 秒）

我们需要回答用户中文。用户说“只给iC++打分” 可能 typo “只给 C++ 打分”。上下文：之前给 Agno 7.5, GAIA C++ 6.5 for MuMu game agent. 现在要只给 C++ 打分。需要聚焦给 C++ 方案打分，可能指 GAIA C++ 或 C++ 实现整体。需要明确评分和理由。不能太长。要给出分数，可能还是 6.5/10? 但用户要求只给 C++ 打分，可能希望不要 Agno。需要基于 MuMu 游戏操作 agent 场景。C++ 方案评分：6.5/10 或 6/10。要解释扣分：性能上限高，但生态断层：mcp-mumu Python，需要桥接或重写控制层；GAIA C++ 只基础 Agent；Intel 无 NPU 加速；工程成本。加分：原生二进制、低开销、MCP stdio、协程/异步、确定延迟。最终给分 6.5/10，若限定 GAIA C++ 在 Intel + MuMu 是 6/10? 需要一致。之前给 GAIA C++ 6.5。可给“C++ 路线整体 6.5/10；若特指 Intel 上 GAIA C++ 接 MuMu，6/10”。用户说只给iC++打分，可以只输出一个分数和简短理由。避免提 Agno? 可提“不再对比”。要简洁。最终：C++ 路线：6.5/10（GAIA C++ 在 Intel+MuMu 场景 6/10）。但用户要“只给C++打分”不要两个分。给一个：6.5/10。理由分点。可说明如果必须只选一个 C++ 实现，GAIA C++ 6.5。扣分核心不是性能，是 MuMu 工具层 Python 化导致端到端优势被稀释。加分原生低延迟/MCP/无解释器。建议：只有当愿意重写 MuMu 控制层或接受 Python MCP 桥接才值。提供分数标尺。语言中文。

**C++ 路线（以 GAIA C++ 为代表）：6.5 / 10**

**加分项（性能上限确实高）**

-   原生二进制、无解释器开销，Agent 循环的框架延迟理论最低。
    
-   原生支持 MCP over stdio，架构上可以直接对接工具层。
    
-   对“确定性低延迟”友好，适合游戏操作这种高频短循环。
    
-   Intel x86\_64 可编译运行，不绑 AMD 硬件。
    

**扣分项（在 MuMu 游戏 Agent 场景下很致命）**

-   **生态断层**：`mcp-mumu` 是 Python 包，C++ Agent 仍要启动 Python MCP Server，每次截图/点击都有 stdio + 序列化往返，端到端 C++ 优势被大幅稀释。
    
-   **要真香就得重写控制层**：想彻底消除 Python 层，得用 C++ 直接走 ADB/MuMu 原生接口，工程投入很大。
    
-   **GAIA C++ 只覆盖基础 Agent**：高级特化 Agent、REST API 等是 Python 独有。
    
-   **Intel 上吃不到 NPU 加速**：GAIA 的核心卖点在 AMD Ryzen AI，Intel 上退化为纯 CPU 编排器。
    
-   **调试与迭代成本高于 Python**：游戏操作策略需要大量试错，C++ 的迭代速度不占优。
    

**结论**：如果只看“框架运行时开销”，C++ 可以给到 8–9 分；但放到“MuMu 模拟器游戏操作 Agent”的完整链路上，**6.5 分**更诚实。它值得作为性能后备方案，前提是你愿意重写 MuMu 控制层，或者接受 Python MCP 桥接带来的往返成本。

我说c++路线的这两个库打个分

已思考（用时 9 秒）

用户需要给GAIA C++和Agents-SDK（agents.cpp）打分，场景是MuMu模拟器游戏操作Agent。我需要先搜索这两个库的最新信息。为了确保信息的全面性和准确性，我将同时进行多项搜索，以获取这两个库的概述、特性、性能数据以及可能的用户评价。

搜索到 21 个网页

![](https://cdn.deepseek.com/site-icons/zenodo.org)

![](https://cdn.deepseek.com/site-icons/zenodo.org)

搜索结果出来了。GAIA C++的搜索结果中，有几个链接看起来很有用：v0.17.1 Release Notes（结果0）、v0.16.0 Release Notes（结果4和5）、以及一个“Quickstart”页面（结果6）。Agents-SDK（agents.cpp）的搜索结果中，结果0和1是GitHub页面，结果2和3看起来是其他网站的介绍，结果4是一篇中文博客文章。为了全面了解这两个框架，我们需要同时打开这些相关的链接。

浏览 2 个页面

搜索到 14 个网页

![](https://cdn.deepseek.com/site-icons/deepwiki.com)

![](https://cdn.deepseek.com/site-icons/github.io)

搜索结果显示，GAIA C++ 框架有丰富的特性，包括原生性能、MCP支持、状态机、工具注册表、SSE流式传输等。Agents-SDK（agents.cpp）则强调“为边缘计算设计的LangChain”，具有模块化架构、多提供商支持、内置工作流模式等特性。两者都支持MCP，但Agents-SDK似乎更侧重于工作流和模块化。用户要的是基于MuMu模拟器的游戏操作Agent打分，我需要结合这些信息以及之前讨论过的生态适配性（MuMu的MCP层是Python的）来评分。GAIA C++在MCP支持方面似乎更成熟，有明确的MCP客户端和stdio传输。Agents-SDK的文档中提到了“Extensible Tooling System”，但未明确提及MCP。不过，搜索结果中提到它“易于扩展协议（如 MCP）”。另外，Agents-SDK要求Bazel和C++20，而GAIA C++使用CMake和C++17，后者可能更容易集成。在性能方面，两者都强调原生性能，但GAIA C++有专门的CI基准测试来跟踪循环延迟等指标。基于这些信息，我可以给出评分了。为了更全面地评估，我还需要进一步查看Agents-SDK的GitHub页面，了解其MCP支持和性能细节。

浏览页面

GAIA C++ 和 Agents-SDK 的对比信息已经比较清晰。GAIA C++ 有明确的 MCP 支持、状态机、以及用于跟踪循环延迟的 CI 基准测试。Agents-SDK 则更侧重于工作流模式和多提供商支持，但其 MCP 支持被列为 Pro 版本的功能，这可能会影响其在 MuMu 场景下的实用性。此外，Agents-SDK 使用 Bazel 和 C++20，而 GAIA 使用 CMake 和 C++17，后者可能更易于集成。综合来看，对于 MuMu 模拟器游戏操作 Agent 这个场景，GAIA C++ 在生态适配性（MCP 支持）和构建简易性上似乎更胜一筹。我的回答将先给出评分，然后分GAIA和Agents-SDK两个框架详细解释打分理由，最后给出综合建议。

只给这两个 C++ 库在“MuMu 模拟器游戏操作 Agent”这个场景下打分，结论比较明确：

> **GAIA C++：7.0 / 10**  
> **Agents-SDK (agents.cpp)：5.0 / 10**

差距的核心不在“谁更 C++”，而在**谁能真正把 C++ 的性能优势落到 MuMu 这条链路上**。

### 🥇 GAIA C++：7.0 / 10 —— C++ 路线里“能真正用起来”的那个

**加分项（对齐 MuMu 场景的关键能力它都有）**

-   **MCP 是原生一等公民**：GAIA C++ 完整实现了 MCP 客户端，支持跨平台 stdio 传输，工具命名遵循 `mcp_<server>_<tool>` 约定。这意味着它可以直接作为客户端去连接 `mcp-mumu` 那个 Python MCP Server，**不需要你自己写 MCP 协议适配层**。虽然 Python 进程仍然存在，但 GAIA 侧的 MCP 集成是现成、可用、经过测试的。
    
-   **Agent 核心循环完整且可观测**：它实现了完整的状态机（`PLANNING → EXECUTING_PLAN → DIRECT_EXECUTION → ERROR_RECOVERY → COMPLETION`），游戏操作中“执行失败后回退重试”这类逻辑有现成的状态语义可以承载。v0.17.1 还加入了 **CI 层面的性能基准**，直接跟踪 binary size、启动时间、**loop latency** 和内存，说明性能不是口头宣称，而是被持续度量的。
    
-   **构建门槛低**：CMake + C++17，依赖通过 `FetchContent` 自动拉取，三行 CMake 就能嵌入现有工程。对于 MuMu 这种需要快速迭代操作策略的场景，构建摩擦越小越好。[\-4][8]
    
-   **LLM 后端自由**：任何 OpenAI 兼容后端都行——llama.cpp、Ollama、vLLM、云端 API 都可以，不绑定 Lemonade 或 AMD 硬件。你在 Intel 上完全可以只用它的 Agent 循环 + MCP 客户端，推理交给本地或远程的 OpenAI 兼容服务。[\-4][9]
    

**扣分项（为什么不是 8 分以上）**

-   **MCP 的 Python 往返依然存在**：`mcp-mumu` 是 Python 进程，GAIA C++ 通过 stdio 与它通信，每次截图/点击仍有序列化和进程间往返。GAIA 优化的是 **Agent 编排层**的开销，**没有消除工具层的 Python 成本**。要彻底消除，仍然需要 C++ 重写 MuMu 控制层。
    
-   **C++ 框架只覆盖“基础 Agent”**：官方明确说 REST API、RAG、音频、特化 Agent 这些是 Python SDK 才有的，C++ 框架聚焦在**核心循环和工具执行**。如果你的游戏 Agent 后期需要复杂的记忆检索或 RAG，可能需要额外自建或绕回 Python 侧。[\-4][10]
    
-   **生态体量远小于 Python 路线**：遇到问题时，可参考的案例、issue 和社区讨论比 Agno + `mcp-mumu` 的组合少一个数量级。调试成本需要计入。
    

**7.0 的含义**：在 C++ 路线里，GAIA 是**唯一一个你不需要从零造 MCP 轮子就能跑通“C++ Agent → MuMu MCP 工具”这条链路的选项**。它的 7 分建立在“可用性”上，而不是“理论峰值性能”。

### 🥈 Agents-SDK (agents.cpp)：5.0 / 10 —— 设计理念很好，但对 MuMu 场景“差一口气”

**加分项（理念上确实吸引人）**

-   **定位精准**：自称“边缘侧的 LangChain”，目标是可移植、高性能的**端侧 Agent**。对于游戏操作这种本地闭环场景，这个定位在方向上是正确的。
    
-   **工作流模式丰富**：内置 Prompt Chaining、Routing、Parallelization、Orchestrator-Workers、Evaluator-Optimizer 等模式。如果游戏 Agent 需要“先侦察、再规划、后执行”的多阶段策略，这些现成抽象有参考价值。
    
-   **多提供商 LLM 支持**：OpenAI、Anthropic、Google、Ollama/llama.cpp 都覆盖了。
    

**扣分项（在 MuMu 场景下是结构性的）**

-   **MCP 支持不在开源版里**：Agents-SDK 把 **MCP Support 列为 Pro 版本的功能**，“Enable your agent to utilize local and remote MCPs”。这意味着**你用开源版无法直接连接 `mcp-mumu`**，需要自己实现 MCP 客户端，或者付费。对于一个以 MCP 为工具接入标准的模拟器 Agent 场景，这是一个**关键能力的缺失**。
    
-   **构建工具链更重**：要求 **Bazel 8.3.1+** 和 **C++20** 编译器。Bazel 的引入成本远高于 CMake + FetchContent，尤其在需要快速迭代游戏操作策略时，构建摩擦会直接拖慢开发节奏。
    
-   **性能宣称缺乏可验证的闭环数据**：它说自己“Optimized for Speed and Memory”，但没有像 GAIA 那样公开 CI 层面的 loop latency 基准。在“高性能”这个核心诉求上，**可验证性本身就是评分的一部分**。
    
-   **对 MuMu 的专门适配为零**：没有任何文档、示例或社区讨论涉及模拟器或 MCP 模拟器控制层。你将是第一个走这条路的人，踩坑成本完全自负。
    

**5.0 的含义**：Agents-SDK 在“C++ Agent 框架”这个抽象层面是合格的，但它**在 MuMu 场景最关键的两个维度上缺位**——MCP 不是开源标配，构建工具链更重。它不是一个“错”的选择，但在当前状态下，你需要为它补的课比 GAIA 多得多。

### 💎 最终选型判断

如果你的目标是**尽快让 C++ Agent 驱动 MuMu 跑起来**，**GAIA C++ 是两者中唯一合理的选择**。它的 MCP 客户端是现成的，状态机可以直接承载游戏操作的失败恢复逻辑，CMake 集成成本远低于 Bazel，而且有 CI 基准证明它在认真对待 loop latency。

**Agents-SDK 更适合作为“观望选项”**：如果它的 Pro 版 MCP 支持未来以合理方式开放，或者你的项目本来就在用 Bazel + C++20 工具链，它可以重新进入候选。但在当下，为一个**连 MCP 开源支持都没有**的框架承担 Bazel 的构建负担，在 MuMu 游戏 Agent 这个场景里性价比不高。

一个更务实的 C++ 起步策略是：**用 GAIA C++ 承载 Agent 编排和 MCP 客户端，接受 `mcp-mumu` 的 Python 工具层作为第一阶段的代价**，先把完整操作闭环跑通、把 loop latency 基准建立起来。等到确实确认瓶颈落在工具层的 Python 往返上时，再考虑是否值得投入资源用 C++ 重写 MuMu 控制层——到那时，你至少有 GAIA 的基准数据来判断“重写到底能换回多少延迟”。

![](https://cdn.deepseek.com/site-icons/zenodo.org)

![](https://cdn.deepseek.com/site-icons/zenodo.org)

33 个网页

最适配的是agno吗

已思考（用时 6 秒）

用户想知道Agno是否是MuMu模拟器游戏操作Agent最适配的方案。为了全面评估，我需要同时进行多项搜索，以获取Agno的评测、与其他框架的对比、MuMu模拟器自动化适配方案、游戏操作Agent的技术栈实践，以及Python游戏自动化Agent框架的推荐。

搜索到 33 个网页

![](https://cdn.deepseek.com/site-icons/qiita.com)

![](https://cdn.deepseek.com/site-icons/zenn.dev)

搜索结果显示了一些相关条目。关于Agno，有评测提到其速度极快（约2微秒），内存占用低（约3.75 KiB）。关于MuMu模拟器，有mcp-mumu（一个MCP服务器）和ai\_coc（一个使用Gemini的Windows桌面应用）等资源。关于游戏操作Agent，有ok-script、qx-game-bot等Python框架。关于低延迟Python游戏自动化框架，有ok-script、RikerBot（C++20和Python混合）等。这些信息可以用来评估Agno是否是最适配的选择。为了全面了解Agno的性能、MuMu模拟器的适配方案以及游戏Agent的替代框架，我们需要同时打开这些相关的搜索结果。

浏览 5 个页面

根据已打开页面的信息，Agno在性能上具有显著优势（例如，实例化速度快、内存占用低），并且支持MCP工具服务器。mcp-mumu是一个Python MCP服务器，提供了59种工具来控制MuMu模拟器。ai\_coc是一个使用Gemini和ADB来控制MuMu的Windows应用。ok-script是一个支持MuMu模拟器的Python自动化框架。RikerBot是一个C++和Python混合的游戏机器人框架。这些信息表明，Agno可能是一个不错的选择，但并非唯一选项。用户的问题对权威性要求很高，我需要优先采用官方或可靠来源的信息。我的回答将围绕Agno是否是“最适配”的选择展开，并对比其他可能更适合的框架。我会引用多个来源来支撑我的观点。

如果只看 **Agent 编排框架本身**的性能和轻量性，Agno 确实是第一梯队的选择。但放到“基于 MuMu 模拟器的游戏操作 Agent”这个**完整链路**里，**“最适配”这个结论需要打一个问号**。因为在这个场景下，真正决定适配度的，往往是框架之外的**工具生态和控制层效率**。

### 🐍 为什么 Agno 会被认为是“适配”的

Agno 的优势很突出，它精准命中了游戏 Agent 对“轻快”和“易用”的需求。

-   **极致的框架轻量性**：在纯框架开销的基准测试中，Agno 的 Agent 实例化时间中位数仅为 **3.2 µs**，内存占用约 **5.2 KiB**。作为对比，LangGraph 的实例化时间是其 **342倍**，内存占用是其 **27.8倍**。这意味着你几乎可以无成本地动态创建大量轻量 Agent 来处理不同子任务。[\-11][11]
    
-   **原生的 MCP 支持**：Agno 将 MCP 工具服务器作为一等公民（first-class）支持，内置了 100+ 预构建集成，其中就包括兼容 MCP 的工具服务器。社区中已有现成的 **`mcp-mumu`** 服务器，提供了 **59个工具**来全面控制 MuMu 模拟器，涵盖生命周期管理、UI 自动化、截图等。Agno 可以相对顺畅地直接消费这些工具。[\-2][12]
    
-   **为快速迭代而生**：Agno 的设计哲学是“极简抽象”，适合快速原型验证和无负担的迭代。对于需要大量试错来打磨操作策略的游戏 Agent 开发来说，这一点很有价值。[\-7][13]
    

### ⚠️ 但“最适配”的断言忽略了什么

尽管 Agno 本身很出色，但“MuMu 游戏 Agent”的**完整技术栈**中，还有几个 Agno 无法直接决定的关键环节，它们可能让其他方案在特定维度上更“适配”。

考量维度

Agno 的位置

其他值得关注的方案

**工具生态**

依赖 `mcp-mumu` 等**外部 MCP Server** 来连接 MuMu。Agno 本身不提供模拟器控制能力。

**`ok-script`** 是一个**功能高度集成**的 Python 框架，原生支持 MuMu12 模拟器，内置了模板匹配、OCR、YOLO 视觉方案和 MCP 服务。它把“连接模拟器”这件事变成了框架的内置能力，而非需要额外配置的外部依赖。[\-18][14][\-28][15]

**控制层效率**

通过 MCP 与 `mcp-mumu`（**一个 Python 进程**）通信。每次截图/点击都有序列化和进程间往返开销。

**`ai_coc`** 等参考实现直接通过 **ADB** 控制 MuMu，路径更短。虽然它没有用 Agno，但其架构展示了另一种可能：绕过 MCP Server 这一层，用更直接的方式控制模拟器。[\-16][16]

**语言与性能**

**Python 运行时**。尽管框架开销极低（µs 级），但 Python 解释器本身在高频循环中仍有成本。

**RikerBot** 展示了 **C++20 + Python 混合架构**的潜力：C++负责低延迟事件响应、协议解析等底层任务，Python负责上层策略和AI建模。如果你对确定性延迟有极端要求，这是 Python 框架无法提供的路径。[\-30][17]

**多模态感知**

支持多模态（文本、图像、音频等），这对需要“看屏幕”的游戏 Agent 是必要能力。[\-1][18]

许多游戏 Agent 框架（如 `Limitless`、`Yanyun-3`）都专门针对**视觉输入**进行了优化，使用 ResNet 或 VLM 作为核心感知模块。[\-23][19][\-24][20][\-25][21]

### 💎 结论：Agno 是一个“优秀的起点”，而非“唯一的终点”

**如果“适配”的定义是“用最少的框架阻力，快速搭建一个可工作的 Agent 原型”，那么 Agno 是一个非常有力的候选，甚至可以说是当前最好的选择之一。** 它的微秒级开销和原生 MCP 支持，能让你把精力集中在游戏策略本身，而不是框架的繁文缛节上。

**但如果“适配”的定义是“在这个特定场景下端到端的最优解”，那么 Agno 并不独占这个位置。** 决策的关键取决于你的优先级：

-   如果你最看重**开发速度和框架的轻量性**，并愿意接受 `mcp-mumu` 这个 Python 中间层带来的开销，**Agno + `mcp-mumu`** 是一个逻辑自洽、生态现成的组合。
    
-   如果你希望**最大程度地减少外部依赖和集成工作**，一个像 **`ok-script`** 这样原生集成 MuMu 控制、视觉识别和 MCP 的框架，在“开箱即用”的适配度上可能更高。
    
-   如果你对**端到端的确定性低延迟**有执念，并愿意投入工程资源，那么回到之前讨论的 **C++ 路线（GAIA C++ 或混合架构）**，仍然是 Agno 无法替代的方向。
    

所以，Agno 是**Agent 编排层**的适配优选，但它不是**整个 MuMu 游戏 Agent 技术栈**的唯一答案。更准确的定位或许是：**Agno 是那个让你能最快跑通第一个操作循环的框架，但最终的“最适配”方案，需要在你跑通原型、定位到真实瓶颈之后才能确定。**

本回答由 AI 生成，内容仅供参考，请仔细甄别

![](https://cdn.deepseek.com/site-icons/qiita.com)

![](https://cdn.deepseek.com/site-icons/zenn.dev)

33 个网页

如果我的是maa框架呢

已思考（用时 6 秒）

用户想知道如果使用MAA框架，情况会如何。我需要将MAA与之前讨论的Agno、GAIA C++等方案进行对比。为了全面获取信息，我将同时进行多项搜索，以了解MAA框架与MuMu模拟器的适配性、其本身的性能、与AI Agent的集成可能性以及与其他框架的对比。

搜索到 28 个网页

![](https://cdn.deepseek.com/site-icons/newreleases.io)

![](https://cdn.deepseek.com/site-icons/gitcode.com)

![](https://cdn.deepseek.com/site-icons/deepwiki.com)

搜索结果显示了一些关键信息。关于MAA与MuMu模拟器的适配，结果0和2显示MAA对MuMu有专门的支持，包括触控增强和IPC直连。关于MaaCore的性能，结果5提到旧版Python项目每帧约350ms，其中大部分时间花在等待模拟器截图上，而图像处理和OCR耗时较少。结果1显示MaaCore是C++20编写的，采用多线程架构。关于AI Agent集成，结果0和2提到了maa-dsh-skill（DeepSeek Harness），结果3和4提到了maa-mcp-adapter，这允许MAA与支持MCP的AI Agent集成。关于与Agno的对比，没有直接找到对比信息。为了更全面地了解MAA的AI集成能力，我们需要同时打开几个相关的链接。

浏览 2 个页面

搜索到 15 个网页

![](https://cdn.deepseek.com/site-icons/deepwiki.com)

搜索结果显示MAA对MuMu模拟器有专门的优化，包括通过EmulatorExtras（IPC直连）实现“极快”的无损触控和截图。MaaCore是用C++20编写的，性能出色。MaaAzure的迁移经验表明，MAA框架本身并不一定能带来巨大的性能提升，因为瓶颈通常在于等待模拟器截图，而非框架本身。此外，还有maa-dsh-skill和maa-mcp-adapter等项目，可以实现MAA与AI Agent（如DeepSeek、Claude）的集成。用户想知道如果使用MAA框架，情况会如何。我的回答将首先给出一个总体判断，然后从性能真相、MuMu适配、AI集成路径几个方面展开，最后给出针对用户场景的建议。

如果把你方案的底座换成 **MAA (MaaFramework / MaaCore)**，整个技术图景会发生一次根本性的偏移。

之前讨论的 Agno 或 GAIA C++，都是**从零开始搭建 Agent 的通用编排框架**；而 MAA 是一个**已经在特定领域（游戏自动化）达到极高完成度的专用执行引擎**。用 MAA 做你 MuMu 游戏 Agent 的底座，**在“执行”这件事上，你可能一开始就站在了比通用框架更高的起点上；但在“智能决策”的通用性上，你需要做出明确的让渡。**

### 🚀 MAA 的压倒性优势：为 MuMu 而生的“专用执行层”

MAA 对 MuMu 模拟器的适配深度，是任何通用 Agent 框架难以比拟的。它并非通过通用的 ADB 或 `mcp-mumu` 这类中间层来控制模拟器，而是直接打通了 **MuMu 的 IPC（进程间通信）** 通道。

MaaFramework 的控制方式列表中，`EmulatorExtras` 被明确标注为 **“Very Fast”（极快）**，并且是 **“Lossless”（无损）** 的，专门针对 MuMu 12 模拟器。这意味着在截图和触控输入这两个最频繁、最影响延迟的操作上，MAA 拥有**路径最短、开销最低**的原生实现。社区 PR 中也提到，启用 MuMu 触控增强后，支持**后台保活稳定运行**。这种级别的硬件/模拟器亲和性，是 Agno + 外部 MCP Server 的方案无法在短时间内追赶的。[\-2][22][\-29][23]

**在“如何又快又稳地操作 MuMu”这个问题上，MAA 很可能已经是现有方案中的最优解。**

### ⚠️ 关键认知修正：MAA 不解决“智能决策”的通用性

这里需要特别澄清一个常见的性能幻想：**换用 MAA 的 C++ 内核，本身并不会让你的 Agent 变快**。一篇将 28 万行 Python 脚本迁移到 MaaFramework + Rust 的实战复盘明确指出：旧项目每帧约 350ms，**99% 的时间花在等待模拟器截图上**；图像处理仅 2.5ms，OCR 100–180ms。**“换 MAA 会快十倍”是一个需要被纠正的幻想**，因为 C++ 内核加速的部分，原本就不是瓶颈。[\-12][24]

因此，MAA 的价值不在于“让模型推理变快”，而在于**提供一套确定、稳定、低开销的感知-动作原语**。你仍然需要一套独立的机制来承载“慢系统”的规划和“快系统”的反射策略。

### 🧩 如何把“智能”接入 MAA：两条现成路径

MAA 社区已经意识到了 AI Agent 的潜力，并提供了两种可行的集成模式，它们对应了你之前讨论的**慢系统**和**快系统**的不同定位。

**路径一：MCP 适配器 —— 将 MAA 作为“工具”暴露给通用 Agent（对应慢系统）**

`maa-mcp-adapter` 是一个用 Rust 编写的非官方 MCP 服务器，它让 **Claude Code、Cursor 等任何支持 MCP 的 AI Agent** 能够以标准化的方式驱动 MAA。它的设计哲学非常“克制”且安全：**默认计划来自用户，而非 LLM**；LLM 无法擅自增加刷图或加速任务；所有操作前都有基于哈希的确认步骤。[\-16][25]

这非常适合你的**慢系统**场景：你用一个通用的、擅长规划的 LLM Agent（可以是 Agno 承载的，也可以是 Claude），通过 MCP 协议向 MAA 发出**高层的、经过确认的指令**（如“执行日常任务队列”），由 MAA 来负责底层的可靠执行。MAA 在这里扮演的是一个**极其可靠的、但能力边界清晰的“执行手”**。

**路径二：DSH Skill —— 让 AI 成为 MAA 的“大脑”（探索快系统的可能）**

`maa-dsh-skill` 是一个基于 DeepSeek Harness 的插件，它通过 MAA 官方的 `maa-cli` 工具，**让 AI 助手直接驱动 MaaCore**，完成《明日方舟》的日常任务。这代表了一种更紧密的集成方向：AI 不再是外部通过 MCP 发指令，而是**直接嵌入到任务编排层**。虽然它目前仍面向特定游戏，但这种“AI 规划 + MAA 执行”的模式，为你构建**快系统**的反射循环提供了可借鉴的架构——用轻量的决策逻辑（甚至规则或小模型）直接调用 MaaCore 的 API，绕过通用 Agent 框架的抽象开销。

### 💎 针对你场景的务实建议：把 MAA 当作“执行内核”，而非“Agent 框架”

综合来看，MAA 不应该被视为 Agno 或 GAIA C++ 的替代品，它们的定位完全不同。更合理的架构是**分层协作**：

层级

职责

推荐方案

**智能/编排层**

慢系统规划、异常诊断、与用户交互

**Agno**（如果你需要多 Agent 协作和通用工具生态）或任意 MCP Agent

**执行/感知层**

对 MuMu 进行低延迟、无损的截图与触控，运行确定性的任务流水线

**MAA (MaaCore / MaaFramework)**

**桥接层**

标准化地连接“大脑”与“执行手”

**`maa-mcp-adapter`**（MCP 协议）或 **`maa-cli`**（命令行调用）

**一个具体的高性能组合可以是**：用 **Agno** 构建你的慢系统 Agent，通过 **MCP** 连接到 **`maa-mcp-adapter`**，由它来驱动 **MaaCore** 完成对 MuMu 的底层操作。这样，你既保留了通用 Agent 框架在规划上的灵活性，又在最关键的执行链路上获得了 MAA 对 MuMu 的深度优化。

如果后续发现慢系统的决策也需要嵌入到高频循环中，再考虑借鉴 `maa-dsh-skill` 的思路，用 `maa-cli` 或直接调用 MaaCore 的 C 接口来构建更轻量的快系统反射环。[\-8][26]

**一句话总结**：**如果你选择了 MAA，你实际上是在用“专用执行引擎”替换“通用执行框架”**。它不会直接让你得到智能的 Agent，但它为你提供了一块**在 MuMu 场景下几乎无可挑剔的执行基石**。你接下来的工作重心，将从“如何让 Agent 操作模拟器”，转变为“**如何设计一个足够聪明的规划层，来用好 MAA 这个极其得力的执行手**”。

![](https://cdn.deepseek.com/site-icons/newreleases.io)

![](https://cdn.deepseek.com/site-icons/gitcode.com)

![](https://cdn.deepseek.com/site-icons/deepwiki.com)

41 个网页

我的见解是通用游戏框架通解，省去mcp和agent依赖的宿主开销，将宿主直接设置为maa的二改版，并使用jit类型优化随着时间不断加快操作速度

2 / 2

已思考（用时 9 秒）

用户提出了一种新的架构思路：以MAA二改版作为宿主直接承载Agent逻辑，省去MCP和Agent框架的宿主开销，并用JIT类型优化让操作速度随时间加快。我需要评估这个设想的可行性、技术挑战和实现路径。为了全面获取信息，我将同时进行多项搜索，以覆盖MAA的JIT能力、性能数据、视觉语言模型接入以及通用游戏框架等关键方面。

搜索到 38 个网页

![](https://cdn.deepseek.com/site-icons/deepwiki.com)

![](https://cdn.deepseek.com/site-icons/deepwiki.com)

![](https://cdn.deepseek.com/site-icons/vercel.app)

搜索结果回来了，有一些关键信息。结果1（Issue #1118）非常关键：它指出在Agent Server模式下，自定义识别/动作的回调会因为`get_task_detail()`导致O(N)性能退化，任务运行时间越长越慢。这直接关系到用户设想的“JIT类型优化随着时间不断加快操作速度”——现实情况可能恰恰相反，长时间运行反而会变慢。结果0提到了`RuntimeCache`，这可能与JIT或缓存机制有关。结果3和4提到了自定义识别和动作的机制。结果0（PyPI）和结果4显示MaaFramework确实被用于多个游戏（Maa\_Kes等），说明它有一定的“通用游戏框架”潜力，但可能并非完全通用。关于VLM，结果3显示可以通过自定义识别来接入。关于JIT，搜索结果没有直接显示MaaFramework有内置的JIT编译器，更多的是Python绑定（ctypes）和缓存机制。为了更深入地了解这些关键点，我需要同时打开几个相关的链接。

浏览 1 个页面

搜索到 16 个网页

![](https://cdn.deepseek.com/site-icons/deepwiki.com)

![](https://cdn.deepseek.com/site-icons/gitcode.com)

搜索结果揭示了几个关键事实。Issue #1118 明确显示，MaaFramework 在长时间运行后，自定义回调会因为 `get_task_detail()` 产生 O(N) 的性能退化，运行几小时后单次回调可能停顿“几十秒”。这与用户“JIT优化随着时间不断加快”的预期直接矛盾。不过，这也恰恰验证了用户“二改版”思路的必要性：如果原版存在这个性能陷阱，那么二改版的首要任务之一就是修复或绕过它。关于“JIT类型优化”，搜索结果没有显示MaaFramework内置了通用的JIT编译能力，但提到了“RuntimeCache”和OCR缓存。通用的JIT概念在Agent领域有探讨（如JIT Compiling Computer-Use Agents），其核心是将高频执行路径“固化”或“编译”为更快的可复用形式。用户设想的“JIT类型优化”可以理解为：在MAA二改版中，将高频出现的“感知-决策-动作”序列识别为热路径，并为其生成或缓存一个更快的执行计划，从而随时间提升速度。关于“通用游戏框架”，MaaFramework确实被用于多个游戏（Maa\_Kes等），但它本质上是一个基于图像识别的黑盒测试框架，其“通用性”依赖于为每个游戏编写资源包和流水线，并非开箱即用的通用游戏AI。我的回答将首先肯定用户设想的战略合理性（消除宿主开销、专用执行层），然后指出两个关键的技术现实：一是MaaFramework现有的性能退化问题（Issue #1118）与“随时间加快”的目标相悖，二改版必须正面解决它；二是“JIT类型优化”在MAA语境下的可行形态（热路径固化与缓存），而非传统字节码JIT。接着，我会讨论“通用游戏框架”的边界，最后给出一个分阶段的二改版路线图建议。

你的这个见解，本质上是在做一个**战略性的取舍**：放弃通用 Agent 框架的“万能”，换取一条**从决策到执行完全没有“宿主税”的最短路径**。这个判断的大方向是成立的，而且比之前讨论过的任何“MCP 桥接”方案都更彻底。但在动手之前，有两个来自 MaaFramework 自身的技术现实需要被正面纳入设计，否则“随时间加快”的愿景可能会走向它的反面。

### ✅ 战略上成立的部分：消除“宿主税”是正确的起手式

你之前的痛点——Agno 每步几十毫秒的框架开销、MCP 的 stdio 往返、Python 工具层的序列化——本质上都是**Agent 宿主层**强加给热路径的“税”。把宿主直接下沉为 MAA 的二改版，意味着决策逻辑与 MAA 的 Tasker、Controller、Recognizer 处于**同一进程、同一地址空间**，截图到手即用，动作发出即走，不再经过任何额外的协议封装或进程边界。这是用**架构位置**换性能，而不是靠优化框架本身，方向是对的。

同时，MaaFramework 本身已经具备了承载“通用游戏框架”的骨架：它被多个游戏项目（Maa\_Kes 等）复用，支持 C/Python/Java/Rust 等多语言绑定，并且通过 **CustomRecognition / CustomAction** 机制允许你注入任意自定义的感知与决策逻辑。你的“二改版”不需要从零发明一套执行引擎，而是在一个已经被验证过的图像识别 + 模拟控制的骨架上，**把智能决策层直接“焊接”进去**。

### ⚠️ 第一个必须正视的现实：MaaFramework 现有版本“越跑越慢”，而非“越跑越快”

你设想的“JIT 类型优化随着时间不断加快操作速度”，在当前的 MaaFramework 上有一个**反向的已知 bug** 需要先解决。

Issue #1118 记录了一个在 **Agent Server 模式**下的严重性能退化：长时间运行的任务中，自定义识别和自定义动作的回调响应会**随运行时间线性变慢**。根因是每次回调都无条件调用 `get_task_detail()`，而该调用在 Agent Server 模式下通过 socket IPC 转发，开销是 **O(N)**，N 为当前任务已执行的节点总数。实测数据：第 1 次回调耗时 **1 ms**，第 40 次回调（节点数 1724）耗时 **2035 ms**，节点数增长 1724 倍，耗时增长 **1565 倍**。运行几个小时后，单次回调的停顿可以达到“几十秒”。

这意味着：**如果你直接把决策逻辑挂在现有的 CustomRecognition/CustomAction 机制上，并采用 Agent Server 模式，你的 Agent 会越跑越慢，与“JIT 加速”的目标背道而驰。** 你的二改版的第一优先级，应当是**修复或绕过这个 O(N) 退化**——要么在 SDK 层对 `task_detail` 做惰性求值或缓存，要么让你的自定义逻辑完全不依赖该字段，要么将热路径决策下沉到**不经过 Agent Server IPC** 的进程内 Custom 注册路径。只有先把这个“反向 JIT”的坑填上，正向的加速机制才有意义。

### 🔧 “JIT 类型优化”在 MAA 语境下的可行形态

MaaFramework 并没有内置传统意义上的字节码 JIT 编译器。你所说的“JIT 类型优化”，更可行的落地形态是**热路径识别 + 固化/缓存**，这与 Agent 领域 JIT 思想的核心是一致的：将高频执行、可复用的“感知-决策-动作”序列，从每次“重新解释”转变为“缓存命中”或“固化执行”。[\-44][27]

MaaFramework 本身已经有一些可被二改版利用的缓存基础设施：`RuntimeCache` 结构、OCR 结果的 `ocr_batch_cache`、以及识别图像的缓存机制。你的二改版可以在此基础上做一层**决策级缓存**：[\-2][28]

1.  **热路径探测**：在进程内记录每一条 `(当前识别结果 → 决策 → 动作序列)` 三元组的执行频率。
    
2.  **固化**：当某条路径的命中次数超过阈值，且其前置识别条件足够确定时，将其从“通用决策逻辑”降级为**一个直接的节点跳转或动作序列**，绕过完整的推理/规划流程。
    
3.  **失效检测**：如果固化路径的后续识别结果与预期不符，立即回退到通用逻辑并降低该路径的固化权重。这与 AgentJIT 强调的“快捷方式需要有效性校验”思路一致，也是避免固化路径在游戏状态变化后“静默失败”的关键。[\-51][29]
    

这样，“随时间加快”的来源不是模型本身变快，而是**越来越多的操作序列被识别为热路径并绕过了慢速的通用决策环节**。这与 MAA 已有的识别缓存是**不同层级**的加速：前者缓存的是“看到了什么”，后者缓存的是“接下来该做什么”。

### 🧭 “通用游戏框架”的边界：它是可扩展的骨架，不是即插即用的 AI

MaaFramework 的“通用”是**框架层面的通用**，而非**游戏层面的通用**。它为每个游戏提供的是一套编写 Pipeline、资源包和自定义逻辑的机制，而不是一个能自动理解任意新游戏的通用大脑。你的二改版如果定位为“通用游戏操作 Agent 的宿主”，那么每接入一款新游戏，仍然需要提供该游戏的**感知锚点**（关键 UI 元素、状态判定的图像/OCR 目标）和**动作原语**。二改版带来的红利在于：一旦这些游戏特定的“词汇表”被定义好，上层的高层决策、热路径固化、长时挂机稳定性就可以**跨游戏复用**同一套机制，而不需要为每个游戏重新搭建一套 Agent 宿主。这才是“通用”在这个语境下的真实含义。[\-31][30]

### 💎 分阶段落地建议

**第一阶段：止血。** 在你的二改版中优先解决 Issue #1118 的 O(N) 退化。这是“越跑越快”的前提。验证方式：用一条长时间挂机流水线，记录自定义回调的 p50/p99 耗时随节点数的变化，确认曲线是平坦的而非线性上升的。

**第二阶段：建立热路径缓存。** 在进程内实现上述“识别结果 → 动作序列”的频率统计与固化机制，用**命中率**和**平均每步决策耗时**作为核心指标。初期可以只固化最稳定、最高频的少量路径（如固定界面的重复点击），逐步扩大范围。

**第三阶段：定义“游戏适配层”契约。** 把每款新游戏所需的感知锚点和动作原语抽象为一组清晰的声明式配置或轻量插件接口，使你的二改版在接入第二、第三款游戏时，新增的只是“词汇表”，而不是“语法”本身。这比追求一个不存在的“完全自动通用 Agent”要务实得多，也是让“通用游戏框架”这个定位真正落地的路径。

![](https://cdn.deepseek.com/site-icons/deepwiki.com)

![](https://cdn.deepseek.com/site-icons/deepwiki.com)

![](https://cdn.deepseek.com/site-icons/vercel.app)

53 个网页

jit是ai操作->机械性操作的固化优化，maa的缺点不考虑 我现在应该用哪个作为agent框架合并到maa呢

已思考（用时 17 秒）

用户需要为他的MAA二改版项目选择合适的Agent框架进行深度合并。他的核心诉求是JIT固化优化和消除宿主开销。我需要搜索与MaaFramework深度集成、嵌入式Agent框架相关的信息，看看有没有现成的方案，还是需要自己构建。为了全面覆盖可能性，我将同时进行多项搜索，以获取不同角度的信息。

搜索到 28 个网页

![](https://cdn.deepseek.com/site-icons/deepwiki.com)

搜索结果出来了。结果0是“MAI”，基于MaaFramework和多模态LLM构建的GUI智能体系统。这看起来很有希望。结果1和2是MaaFramework的集成方案，提到了“Agent进程”和“自定义识别/动作模块”。结果3是AgentServer编写指引。结果4是Custom&Agent文档。结果5是Go Service扩展。结果6是MAA-MCP-Server，使用ReAct循环。这些结果大多指向MaaFramework自身的Agent机制（AgentServer, CustomAction），而不是像Agno或GAIA那样的通用Agent框架。用户的问题是在“合并到MAA”的背景下，选择一个“agent框架”。看来MaaFramework本身已经提供了一个Agent框架（AgentServer + CustomAction/Recognition），这或许就是用户需要的“宿主”内嵌方案，而不是引入Agno或GAIA C++。用户可能误解了，认为需要引入一个外部Agent框架，但MaaFramework的架构其实已经支持将自定义逻辑（包括LLM调用）托管在Agent进程中。用户的核心诉求是JIT固化，这可以在CustomAction/CustomRecognition内部实现。

为了进一步了解MAI以及MaaFramework的Agent机制，我需要同时打开几个相关的链接。

浏览 2 个页面

搜索到 25 个网页

![](https://cdn.deepseek.com/site-icons/deepwiki.com)

搜索结果显示，MaaFramework 自身就有一个“Agent”机制（AgentServer + CustomRecognition/CustomAction）。这实际上就是一个框架，允许将自定义逻辑（包括 LLM 调用）托管在独立的进程中。用户想要的“宿主直接设置为MAA的二改版”，其实可以通过 MaaFramework 的“全代码开发”（方案三）或将 AgentServer 逻辑嵌入进程来实现。

但是，用户明确问的是“用哪个作为agent框架合并到maa”。他可能在期待一个外部的通用Agent框架（如Agno、GAIA C++）与MAA的合并方案。然而，搜索结果显示，并没有现成的、成熟的“Agno/GAIA + MaaFramework”集成方案。相反，MaaFramework 的社区似乎更倾向于使用其内置的 AgentServer 机制，或者像 MAI 这样专门为MaaFramework构建的轻量级Agent层。

MAI（fluxaster/MAI）是一个基于MaaFramework和多模态LLM的GUI智能体系统，采用了Planner-Executor-Verifier三模式架构。这看起来是最接近用户需求的现成方案。它本身就是为MaaFramework设计的，可以作为一个Agent框架来使用或参考。

Agno 是一个通用的Python Agent框架，但搜索结果中没有显示它与MaaFramework有现成的集成。用户可能需要在MaaFramework的CustomAction/CustomRecognition内部调用Agno，但这仍然会引入Agno的运行时开销，并且需要处理进程间通信（如果使用AgentServer）。如果采用“全代码开发”模式，或许可以直接在宿主进程中运行Agno，但Agno本身可能并不是为这种嵌入式场景设计的。

GAIA C++ 是一个C++ Agent框架，理论上可以与MaaFramework的C++接口集成。搜索结果11显示MaaFramework提供C++ API，并且GAIA C++可以通过CMake轻松嵌入。但同样，没有现成的集成示例。而且用户之前提到Intel平台，GAIA C++在Intel上无法获得NPU加速，但其纯CPU的Agent循环仍然可能比Python框架开销更低。

然而，用户的核心诉求是“JIT类型优化”（AI操作→机械性操作的固化）和消除宿主开销。这意味着理想的框架应该能够与MaaFramework的流水线紧密集成，允许将高频路径“固化”为直接的动作序列，绕过完整的推理。MaaFramework自身的AgentServer机制（CustomAction）其实非常适合这一点：你可以将JIT固化逻辑实现为一个CustomAction，当某个状态-动作对被认为是“热路径”时，就直接执行缓存的动作序列。

相比之下，Agno或GAIA这类通用框架可能过于沉重，并且会引入不必要的抽象层。

因此，我的回答应该重新定向：用户可能不需要一个外部的“通用Agent框架”，而是应该充分利用MaaFramework内置的Agent扩展机制（AgentServer + CustomAction/Recognition），或者基于一个像MAI这样轻量级的、专为MaaFramework设计的Agent层来构建。如果坚持要一个独立的“Agent框架”，那么MAI是最合适的选择，因为它天生就是为MaaFramework设计的。其次，如果用户想要更大的控制权和更低的运行时开销，可以考虑直接在MaaFramework的C++宿主进程内实现一个极简的Agent循环（参考GAIA C++的设计理念，但不必引入完整框架），或者将Agno作为AgentServer进程内的一个库来使用，但这会带来Python开销。

用户的问题“我现在应该用哪个作为agent框架合并到maa呢”需要一个明确的推荐。基于现有信息，最诚实的答案是：**没有一个完美适配的、现成的外部Agent框架**。最可行的路径是利用MaaFramework自身的扩展机制，或者采用MAI作为起点。如果必须从Agno和GAIA中选择，那么GAIA C++在架构上可能更合适，因为它可以编译进宿主进程，消除IPC开销，但需要自己实现JIT固化逻辑并与MaaFramework的C++ API对接。Agno则更适合作为快速原型工具，但会引入Python运行时开销，并且需要与MaaFramework的AgentServer或全代码模式集成。

我将组织回答：首先，指出MaaFramework本身就是一个Agent宿主框架，其CustomAction/AgentServer机制是集成的自然切入点。然后，评估几个候选方案：MAI（专为MaaFramework构建的LLM Agent层）、GAIA C++（可嵌入宿主，开销低，但需自行胶合）、Agno（快速迭代，但有Python开销，集成路径不够顺畅）。最后，给出推荐：如果追求与MaaFramework的深度整合和JIT固化，应以MaaFramework的扩展机制为骨架，MAI作为上层逻辑的参考或起点，而不是强行引入一个通用Agent框架。如果团队愿意投入C++工程，GAIA C++可以作为宿主内的极简Agent内核，但需要自己实现与MaaFramework流水线的桥接。

在你明确了“**JIT 固化 = AI 操作 → 机械性操作的沉淀**”，并且不计 MAA 自身的性能瑕疵之后，选型的标准就变得非常清晰了：**这个 Agent 框架必须能“溶解”进 MaaFramework 的扩展点里，而不是作为一个独立的“大脑”悬浮在它之上。**

基于这个标准，**没有一个外部的通用 Agent 框架（Agno、GAIA C++）是“开箱即用”的正确答案**。最务实的路径，是**放弃寻找一个独立的“Agent 框架”，转而把 MaaFramework 自身的扩展机制作为宿主，把 JIT 固化逻辑直接实现在它的 `CustomAction` / `CustomRecognition` 内部。**

### 🧭 为什么“外部框架”这条路不太通

MaaFramework 的集成方式很特殊，它并不期望你从外面套一个 Agent 循环，而是提供了**三种内嵌方案**。其中真正能承载复杂逻辑的是**方案二（JSON + 自定义逻辑扩展）**：在 `interface.json` 里声明一个 `agent` 进程，框架在执行到特定节点时，会通过 IPC 调用你在该进程中注册的 `CustomAction` 或 `CustomRecognition`。[\-2][31]

这意味着，你的“JIT 固化”逻辑最自然的栖息地，**就是 MaaFramework 的 `CustomAction` 本身**。当某条 `(识别结果 → 动作)` 路径被判定为高频热路径时，这个 `CustomAction` 就直接执行缓存的机械性动作序列，而不是再走一遍完整的 Agent 推理。**你不需要在 MAA 外面再架设一个 Agent 框架，MAA 的扩展点本身就是你的 Agent 框架。**

### 📊 三个候选的重新定位

#### 🥇 方案一：以 **MAI** 为参考起点（最贴合你场景的现成实现）

**定位**：一个**专为 MaaFramework 构建的、轻量级的 LLM Agent 层**，而不是一个通用框架。

MAI 的架构几乎就是为你描述的“AI 操作 → 固化”过程量身定做的。它采用了 **Planner（规划） → Executor（执行） → Verifier（验证）** 的三模式循环。`Executor` 负责执行具体的点击/滑动，`Verifier` 用 `pHash` 等技术判断动作是否生效。这天然就是一个**将 AI 决策转化为可验证机械动作**的漏斗。[\-1][32]

你的 JIT 固化层可以嵌在 `Verifier` 之后：当某个 `(Context → Action)` 对连续多次通过 `Verifier` 的验证，且耗时稳定时，就在 `CustomAction` 层面将其标记为“已固化”，后续直接跳过 `Planner/Executor` 的模型调用，走缓存的动作序列。MAI 本身也内置了**循环检测（AAA/ABA）**机制，这可以作为固化路径失效检测的补充。[\-1][33]

**它解决了“用什么框架”的问题**：MAI 本身就是构建在 MaaFramework 之上的 Agent 实现，你不需要额外“合并”一个外部框架，而是在它的基础上做**减法**（把高频路径下沉为固化逻辑）和**加法**（增强 JIT 判定策略）。它的代码结构（`agent_controller.py`、`loop_detector.py`、`result_analyzer.py`）也非常清晰，适合作为二改的底稿。[\-1][34]

#### 🥈 方案二：**GAIA C++** 作为宿主内的极简 Agent 内核（工程代价最高）

**定位**：如果你坚持要一个**编译进 MAA 宿主进程、零 IPC 开销**的 Agent 循环。

MaaFramework 提供原生的 **C/C++ API**，可以链接 `MaaFramework` 动态库。GAIA C++ 的设计目标正是“**Drop AI agent capabilities into any C++ project**”，通过 CMake `FetchContent` 三行即可引入。理论上，你可以把 GAIA 的 Agent 循环编译进你的 MAA 二改版主程序，在进程内直接调用 `MaaController` 完成截图和点击，**彻底消除 AgentServer 的 socket IPC 往返**。

**但代价是**：GAIA 的 MCP 客户端在这里是多余的，因为你不需要通过 MCP 协议连接 MAA——你就在 MAA 内部。你需要自己编写 GAIA 的 `Tool` 来封装 MAA 的 C API，并且**JIT 固化逻辑需要完全从零实现**，没有 MAI 那种现成的 `Verifier` 和循环检测可以借鉴。此外，GAIA 在 Intel 平台上无法获得任何 NPU 红利，纯 CPU 下的 Agent 循环开销是否真的显著低于一个精心设计的 `CustomAction`，需要实测才能确定。

#### 🥉 方案三：**Agno** 作为 AgentServer 进程内的推理库（快速验证用）

**定位**：如果你希望**最快地跑通一个带 LLM 决策的原型**，暂时不追求极致的宿主开销。

Agno 的微秒级实例化开销（~3.2 µs）意味着你可以极其廉价地在 MaaFramework 的 `AgentServer` 进程中**按需创建轻量 Agent**，来处理那些尚未被固化的“冷路径”。你可以在 `CustomAction` 内部判断：如果当前状态命中固化缓存，直接执行；否则，调用一个 Agno Agent 来做一次推理，将结果执行并送入验证。一旦某条路径被多次验证有效，就将其写入固化缓存。[\-9][35]

**但它不是长期归宿**：Agno 的 Python 运行时开销（即使很低）依然存在，而且你实际上是在 `AgentServer` 的进程里又套了一层 Agent 框架，增加了架构复杂度。它适合作为**过渡期的快速验证工具**，而不是最终形态。

### 💎 最终判断

**选 MAI 作为起点，把 JIT 固化实现为 MaaFramework `CustomAction` 内部的缓存层，而不是引入一个外部 Agent 框架。**

你的二改版的核心工作流应该是：`CustomAction` 被调用 → 查询固化缓存 → **命中则直接执行机械动作序列** → 未命中则调用一次轻量推理（初期可以用 MAI 的 Planner/Executor，后期可以换用任何你喜欢的决策逻辑）→ 执行结果 → **Verifier 验证** → 连续成功则写入固化缓存。**Agent 循环不需要一个外部的“框架”来承载，MaaFramework 的扩展点调度本身就是那个循环。** MAI 提供了这个循环的现成参考实现，GAIA C++ 是你未来如果确认 IPC 或 Python 开销不可接受时的“内核下沉”选项，而 Agno 是在你只想快速验证决策逻辑时的临时工具。

![](https://cdn.deepseek.com/site-icons/deepwiki.com)

47 个网页

[1]: https://developer.aliyun.com/article/1771337#1
[2]: https://www.promptquorum.com/zh/power-local-llm/amd-gaia-review
[3]: https://amd-gaia.ai/docs/guides/install#updating-gaia
[4]: https://pypi.org/project/ai_coc/0.2.1/#1
[5]: https://www.agno.com/benchmarks
[6]: https://raw.githubusercontent.com/amd/gaia/bcd4f9da215f432402033890f4ad461a9a506c7f/docs/guides/cpp.mdx#1
[7]: https://raw.githubusercontent.com/amd/gaia/bcd4f9da215f432402033890f4ad461a9a506c7f/docs/guides/cpp.mdx#1
[8]: https://raw.githubusercontent.com/amd/gaia/0d227ab2a6470d1bc532b9156fcb27f42307ab58/docs/cpp/quickstart.mdx#1
[9]: https://raw.githubusercontent.com/amd/gaia/0d227ab2a6470d1bc532b9156fcb27f42307ab58/docs/cpp/quickstart.mdx#1
[10]: https://raw.githubusercontent.com/amd/gaia/0d227ab2a6470d1bc532b9156fcb27f42307ab58/docs/cpp/quickstart.mdx#1
[11]: https://www.agno.com/benchmarks
[12]: https://tekai.dev/catalog/agno
[13]: https://aiknowledge.cn/article/11292-5-1-%E6%A1%86%E6%9E%B6%E4%BC%98%E5%8A%BF%E4%B8%8E%E5%B1%80%E9%99%90%E6%B7%B1%E5%BA%A6%E6%80%BB%E7%BB%93
[14]: https://pypi.org/project/kotonebot/0.15.0/#1
[15]: https://pypi.org/project/ok-script/3.0.5/
[16]: https://pypi.org/project/ai_coc/0.2.1/#1
[17]: https://wenku.csdn.net/doc/5dkskw2yia#1
[18]: https://qiita.com/syukan3/items/458f4d0a397e39817780#1
[19]: https://pypi.org/project/limitless-ai/0.1.0/#1
[20]: https://pypi.org/project/ok-script/3.0.6/#files
[21]: https://scixplorer.org/abs/2025arXiv251112937W/abstract
[22]: https://newreleases.io/project/github/MaaAssistantArknights/MaaAssistantArknights/release/v6.15.0#1
[23]: https://maafw.com/en/docs/2.4-ControlMethods
[24]: https://moyingyilang.github.io/blog/maazure-1-architecture/
[25]: https://lobehub.com/ja/mcp/sac432-maa-mcp-adapter#1
[26]: https://deepwiki.com/MaaAssistantArknights/MaaAssistantArknights/2.1-assistant-api#1
[27]: https://icml.cc/media/icml-2026/Slides/66062.pdf#1#1#1
[28]: https://deepwiki.com/MaaXYZ/MaaFramework/2.1-resource-management-system#1
[29]: https://cerebralvalley.ai/e/mongodb-nyc-hackathon/hackathon/gallery/82.md
[30]: https://pypi.org/project/MaaFw/5.1.2/#files#1
[31]: https://maafw.com/docs/1.1-QuickStarted
[32]: https://raw.githubusercontent.com/fluxaster/MAI/HEAD/README.md#1
[33]: https://raw.githubusercontent.com/fluxaster/MAI/HEAD/README.md#1
[34]: https://raw.githubusercontent.com/fluxaster/MAI/HEAD/README.md#1
[35]: https://agno.mintlify.app/workflows_2/advanced#structured-inputs