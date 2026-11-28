# JIT 基准方法学（节点集合）

三个 JIT 均 device-free（mock MaaFramework、独立 server 进程隔离进程内缓存），计时 `tools/call` 往返，PASS 只认正确性不变式，不对提速做断言。

| JIT | 基准方法 | 缓存对象 | 失效键 | 实测 delta |
| --- | --- | --- | --- | --- |
| JIT-1 | 索引存在 vs 临时改名强制回退 | `alas_nav_tasks_index.json`（JSON 表缓存） | 文件路径 + size/mtime | -3.7%（无收益，索引反略慢） |
| JIT-2 | `no_cache=true` vs 默认命中 | (from,to) 路由结果 | 图版本号（reload / 负证据 / clear 时 ++） | -56.8% |
| JIT-3 | 默认 vs 每次 `maa_cache clear` 冷启动 | pipeline 节点名集合（48 JSON / 886300 字节 / 2231 节点） | `PipelineStamp` = files + total_bytes + max_mtime（文件戳失效，fail-safe） | -84.8%（19.09 ms → 2.90 ms） |

**共同开销（下限）**：stdio 往返 + JSON 序列化 + `ensure_graph` 是三场景共有成本；`load_pipeline_nodes` 在 JIT-1/2/3 里都是主开销之一，单点缓存只省其中一段，收益上限有限，delta 可能只有百分之几甚至被噪声淹没——三个脚本都只打印、不粉饰。

JIT-5（跨进程磁盘快照）与 JIT-3 缓存同一份节点集合，作用域不同：JIT-3 管进程内重复调用（19.09 → 2.90 ms），JIT-5 管跨进程首次调用（27.3 → 9.5 ms）；JIT-5 的验收脚本是 jit5_disk_check.py（mtime-only 失效 / 内容失效 / 还原后重新命中 / max_mtime>0）。

JIT-3 特有：`maa_cache stats` 的 `node_cache.dirs` 报 files / total_bytes / names 作为缓存证据；A/B 一致性用工具返回的**原始 JSON 文本**逐字节比对（不做键排序归一化）。失效口径由脚本探测：`maa_cache clear` 一次即可清掉节点缓存，脚本会打印实际采用的方法（`invalidation_method`）。

JIT-3 是三者里唯一量级明显的收益，原因很直接：它省掉的是「48 个文件读盘 + JSON 解析」，而不是一次很小查询里的一个子步骤。另外 `ensure_graph`（读 `graph/edges.json`、`pages.json`、`local/nodes.json`）仍走原有 TTL 缓存，不在 JIT-3 范围内。
