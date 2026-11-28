# 任务书：重复截图 / 重复分类点审计（Trae · 只读）

**委托方**：MAA 工程师（owner=maa-engineer）
**目标**：在 `F:\Project\maaproject` 找出「同一个事实被重复获取」的所有位置，给出「文件:行」与调用链，并判断每一处**能否安全合并**。
**产出**：`F:\Project\maaproject\docs\_审计_重复截图与重复分类.md`（新建，不要改动任何其它文件）。
**只读**：不许改代码、不改 pipeline、不跑设备、不执行 git。

## 背景（已确认的一条，供你对照口径）

`Progressive::run_proposal_step`（`maa-mcp/src/progressive.cpp:1349` 附近）原先是无条件
`classify(before)`；而它上一步的 `wait_for_page` 刚刚已经判定过页面。这条已由「操作层合并（方案 A）」
修掉（`trust_prev_page`，默认关闭）。

## 要你查的四类

### 1. 重复截图（同一帧被截多次）

一次 `classify()` 在记录器启用时会做两次截图：
- `progressive.cpp` 的 `classify()` 里 `keep_shot` 分支先 `capture_png`（一张），
- 随后 `run_task(PAGE_CLASSIFY)` 内部 `PipelineTask` 再截一张。

请列出**所有**会触发「同一逻辑步内两次以上截图」的调用点，格式：

```
路径:行  函数        触发条件                     同一帧被用了几次   能否合并   依据
```

同时给出：`Session::capture_png`、`Session::screenshot`、`Session::recognize`、`Session::run_task`、
`Session::probe_node`（若在 `progressive.cpp`）各自会截几张，以及它们的调用者清单。

### 2. 重复分类（相邻两次 classify 之间没有动作）

规则：如果两次 `classify()`（或 `wait_for_page` / `page()` / `wait_for_any_node`）之间**没有点击、按键、滑动、等待页面变化**，
第二次就是冗余。

请给出全部此类相邻对，格式：

```
前一次 路径:行 → 后一次 路径:行   中间是否有动作   可否合并（改成复用/传参）   风险
```

覆盖范围至少要包括：`task()`、`run_proposal_step()`、`click_node()`、`goto_page()`、`watch` 的探测循环、
`write_summary()`（任务结束再分类一次）、`final_page()`。

### 3. O(N) 风险点（节点数增长时线性变差）

`MaaTaskerGetTaskDetail` / `GetNodeDetail` / `GetRecognitionDetail` 在 `maa-mcp` 里的用法，
哪些是「按任务节点数遍历」、哪些是「按探针节点数遍历」，请列出路径:行与单次调用的规模因子。

### 4. 结论：排序后的合并清单

按「省下的截图次数 / 风险等级」排序，给出前 5 条建议，每条写：
地点（文件:行）、动作、预计省下几次 capture、风险点、验证方式（现有测试或需要新增哪个）。

## 硬要求

- 每条结论必须带 `文件:行`，行号要能对上（评审会逐条回读校验）。
- 不要写「建议优化」这类空话；要么给具体改法，要么写「不建议改 + 原因」。
- 不确定的地方标注「待确认」，并写清怎么确认（哪条命令/哪段代码）。
- 严禁修改仓库任何文件，只新建上面那一个 `.md`。
