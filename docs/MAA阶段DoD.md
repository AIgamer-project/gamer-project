# MAA 阶段 DoD（P0–P7，可执行命令版）

> 口径来源：`docs/AGENTS.md`「MAA 二改版默认方向 P0–P7」。
> 本文只做一件事：把每阶段的「退出判据」翻成**能直接粘贴执行的命令**，避免验收靠印象。
> 命名：阶段 = P0–P7；缓存分层 = C1（graph）/ C2（pipeline）/ C3（运行期缓存）。

## 0. 通用门禁（每个阶段都要过）

```powershell
# 编译 + 全部 C++ 单测 + MCP 端到端（一条命令）
powershell -ExecutionPolicy Bypass -File maa-mcp\scripts\build.ps1        # 期望 exit 0

# 全任务离线 dry-run
python maa-mcp\tests\dry_run_check.py                                     # 期望 total=N passed=N failed=0

# 资源包完整性（抓“产物放错目录把 bundle 弄坏”这类问题）
.\tools\alas2maa\validate_maa.exe "C:\Users\frostnova\AppData\Local\Temp\maa-runtime\bin\MaaFramework.dll" tools\alas2maa\out
                                                                          # 期望 status=3000 loaded=1

# 安全清单与本地覆盖一致性
python maa-alas\safety.py list                                            # 期望列出全部条目且不报错
python maa-alas\hotcold.py --check                                        # 期望 fresh
```

## P0 口径冻结

```powershell
python maa-alas\hotcold.py                    # 产出 hot/cold 表，含来源与样本量
python maa-alas\hotcold.py --check            # 期望 fresh（0）
python maa-alas\usage.py --check              # 期望 fresh（0）
python maa-mcp\tests\bench_trust_ab.py --task TASK_EXERCISE_PREPARE        # 干跑，不用设备
```

判据：`maa-alas/usage/hot-cold.json` 存在且 `provenance` 里 `episodes / task_calls / source_sha256` 齐全；
全仓 `docs/` + 代码注释不再用 L1/L2/L3 指代缓存（`Select-String` 只剩本文件与 AGENTS.md 的映射表）。

## P1 O(N) 止血 + 长跑基线

```powershell
python maa-mcp\tests\phase_stats.py                 # 四段 p50/p90 + 样本数
python maa-mcp\tests\d_layer_bench.py -n 300        # D 层宿主开销 p50/p90/p99
python maa-mcp\tests\recognize_cost_probe.py        # 真框架下单页/全量识别成本
python maa-mcp\tests\jia_bench.py                   # （若有 AgentServer 复现）O(N) 曲线
```

判据：四段指标**样本数非 0**才允许写进结论；D 层 p50 与 `recognize_cost_probe` 的
全量扫描值都留档；二者之和不得超过 E2E 的 30%（超出说明还有别的大头没定位）。

## P2 决策路由下沉

```powershell
python maa-mcp\tests\port_parity_report.py          # 期望 usage: PASS (exit=0)
.\maa-mcp\build\maa_report.exe coverage --compare   # 期望 match=true
.\maa-mcp\build\maa_status.exe panel --compare      # 期望 match=true
```

判据：D 层 p50 相对 P1 基线不退化（>20% 视为回退）；`port_parity` 100%；
**E2E 不许回退**（抽样 3 步 `cost_ms` 与 P1 基线差 ≤3%，否则回滚）。

## P3 固化可复现 + 失效回滚

```powershell
python maa-alas\compile.py                    # 期望 exit 0，任务数不减少
python maa-alas\induct_tasks.py               # 期望只在证据变化时改产物
python maa-mcp\tests\task_index_bundle_test.py   # 期望 PASS（索引不能进 pipeline）
```

判据：同输入两次编译字节一致；任意任务被撤回时，`compile.py` 输出里能定位到
`support / contradict / evidence_since` 三项原因。

## P4a 失败面统计

```powershell
python maa-mcp\tests\phase_stats.py --json
python maa-alas\coverage.py
```

判据：`missing_task / unreachable / compiled 缺口` 三类数字与上次相比只减不增。

## P4b 隔离 worker / P4c RAG / P5 知识固化 / P6 跨游戏 / P7 GAIA

- 当前**未进入**，禁止提前写代码。
- 进入前必须先有一条 P4a 的失败面统计证明缺口在该层（否则不做）。P7 需 kill criterion。
