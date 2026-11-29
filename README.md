# maaproject

基于 [MaaFramework](https://github.com/MaaAssistantArknights/MaaFramework) 的《碧蓝航线》自动化执行器。
目标不是"再写一个 ALAS"，而是把自动化变成**可验证、可调度、可维护**的一层：

- **编译路线**：ALAS 资源 → MAA pipeline（`alas2maa`），产物打成 `pack`，由零 token 的 `maa_runner.exe` 执行；
- **侧车路线**：ALAS 本体作为独立进程侧车运行（自带解释器/依赖），只通过 `device.*` RPC 拿设备，
  宿主统一管预算/安全/超时/台账，可多实例并发；
- **探索路线**：Studio（MCP + AI）负责未知页面与新玩法的证据采集，固化后交给前两条路线。

## 现在能做什么

| 能力 | 状态 |
|---|---|
| 资源转换（ALAS → MAA pipeline） | ✅ 37 个任务的控制流图（CFG）已抽取并翻译成中文 |
| 产物包 / 指纹校验 / 台账 | ✅ schema 2，逐文件 sha256，按天去重计时 |
| Runtime 单单元执行 | ✅ 真机跑通（EXERCISE_OPEN / TASK_* 单元） |
| 侧车宿主（ALAS 多开） | ✅ 清单 v2、能力白名单、沙箱禁 subprocess、双实例并发 |
| 覆盖缺口 | ⚠️ 页面图反向边不全、部分任务未编译（见 `docs/coverage.md`） |

## 快速开始

```bash
# 1) 构建执行器（Windows / MinGW）
cd maa-mcp && powershell -NoProfile -File scripts/build.ps1

# 2) 导出产物包
python maa-alas/pack.py export-pack --master maa-alas/task_queue/master.proposed.json --out-dir out/pack

# 3) 跑一个单元（需要模拟器 adb 在线）
maa-mcp/build/maa_runner.exe --pack out/pack --unit EXERCISE_OPEN \
  --framework-dir runtime/bin --resource out/pack/tools/alas2maa/out \
  --device 127.0.0.1:16384 --adb-path "<MuMu>/nx_main/adb.exe"

# 4) 侧车（ALAS 本体，自带环境）
python tools/sidecar/host.py --manifest tools/sidecar/executors/alas/manifest.json \
  --task commission --max-actions 80
```

更多设计文档在 `docs/`：`ADR-001-双发行物`、`sidecar-contract.md`、`节点图中文.md`。

## 备注（作者）

**很失败：我还没做好，就有模型替我把这个项目做了（AIgamer / gamer-project）。**
既然如此，把已经能跑的部分先放出来，后续我会一直更新。

## 许可

MIT（见 `LICENSE`）。
