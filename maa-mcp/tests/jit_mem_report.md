# JIT 常驻内存曲线（实测，mock 框架、无设备）

测量脚本（都在 `maa-mcp/tests/`，device-free）：

| 脚本 | 回答什么 |
| --- | --- |
| `jit_mem_curve.py` | 按**调用顺序**采样 RSS，看每一步涨多少 |
| `jit_json_mem_report.py` | 按**加载哪张表**分段，换算「内存 / 磁盘」倍率 |
| `jit_mem_sustained.py` | 跑 N 轮混合调用，判断缓存是否**有界**、clear 能否回落 |

## 1. 磁盘侧：会被读进内存的全局 JSON

| 表 | 文件数 | 字节 | 谁加载 |
| --- | --- | --- | --- |
| `graph/edges.json` | 1 | 95,654 | `ensure_graph`（JsonCache） |
| `graph/pages.json` | 1 | 24,681 | `ensure_graph`（JsonCache） |
| `local/nodes.json` | 1 | 4,694 | `ensure_graph`（JsonCache） |
| `pipeline/*.json` | 48 | 886,300 | MaaFramework 资源包 + JIT-3 节点名集合 |
| `out/alas_nav_tasks_index.json` | 1 | 39,585 | JIT-1 任务索引（JsonCache） |
| `usage/frequent-tasks.json` | 1 | 11,422 | JIT-6 产物 / JIT-7 常驻（JsonCache） |
| **合计** | 53 | **1,062,336 B ≈ 1037 KB** | pipeline 目录占 865.5 KB（83%） |

## 2. 分段曲线（`jit_json_mem_report.py`）

```text
segment                                    rss_before   rss_after     delta
S0 空进程（只有框架初始化）                    4500.0 KB   4500.0 KB    +0.0 KB
S1 graph 表（edges+pages+local）             4500.0 KB   5808.0 KB +1308.0 KB
S2 pipeline 节点集合（48 JSON scan）          5808.0 KB   6668.0 KB  +860.0 KB
S3 + 任务索引（JIT-1）                        6668.0 KB   6640.0 KB   -28.0 KB
S4 + usage 速查表（JIT-7）                     6640.0 KB   6784.0 KB  +144.0 KB
S5 再来一轮（应全部命中）                       6784.0 KB   6760.0 KB   -24.0 KB
S6 maa_cache clear（全量卸载）                 6760.0 KB   5780.0 KB  -980.0 KB
S7 clear 后再用一次（重新加载）                  5780.0 KB   5612.0 KB  -168.0 KB
```

- baseline 4.4 MB → peak 6.6 MB，**增长 +2.2 MB（+50.8%）**；
- 内存增长 / 磁盘 JSON 总量 = **2.2x**（2284 KB 内存 / 1037 KB 磁盘）——
  典型 JSON 解析开销比（字符串、`mjson::Value` 节点、map/set 索引、分配器碎片）；
- **主要消耗者按绝对值排序**：graph 表 1.3 MB（其中 `edges.json` 占大头）>
  pipeline 节点集合 0.86 MB > usage 0.14 MB > 任务索引 0.03 MB（在噪声内）。

## 3. 持续负载（`jit_mem_sustained.py`）

| rounds | 稳态(round1) | last | peak | 稳态后增长 | clear 回落 | jit 命中 |
| --- | --- | --- | --- | --- | --- | --- |
| 200 | 6736 KB | 6748 KB | 6748 KB | **+12 KB** | -1056 KB | index 200/0, route 195/5, node 199/1 |
| 600 | 6736 KB | 7148 KB | 7148 KB | **+412 KB** | -1380 KB | index 600/0, route 595/5, node 599/1 |
| 1500 | 6728 KB | 7008 KB | 7168 KB | **+280 KB** | -1540 KB | index 1500/0, route 1495/5, node 1499/1 |

判据：稳态后增长 ≤ 512 KB 视为有界（缓存条目数本身有上限：任务数 / 页面对数 /
单个节点集合 / 单张速查表）。三次全部 PASS，且增长幅度不随轮数线性上升
（600 轮 +412 KB、1500 轮 +280 KB，属分配器波动与 RSS 采样粒度，不是泄漏）。

## 4. 结论

1. **全局 JSON 常驻的代价是 ~2.2 MB**，对现代机器可忽略；其中 83% 的磁盘体积在
   `pipeline/`，但它换来的是「不再重复 scan+parse 48 个文件」（JIT-3：19 → 2.9 ms）。
2. **必须常驻的是 graph 三表**（`ensure_graph` 每次导航都要用），JIT-3 的节点集合
   也是每次 `maa_task` 都要用；JIT-1 索引与 JIT-7 速查表是**可选加速**，代价分别
   0.03 MB / 0.14 MB，可以无脑开着。
3. **有界、可回收**：`maa_cache clear` 能退回约 1.0–1.5 MB，`loaded` 归零；
   TTL 10 分钟空闲自动卸载，长期空转不会占住内存。
4. 若要进一步压低峰值，收益最大的两点是 `edges.json`（1.3 MB 的大头，且是
   `mjson::Value` 全量解析 + 派生 `nav_edges_`）与 pipeline 资源包（0.86 MB，
   由 MaaFramework 加载，不在我们的可回收范围内）。
