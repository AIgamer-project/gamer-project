param(
    [string]$Gpp = 'F:\c++\mingw64\bin\g++.exe',
    [switch]$UseCmake
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$out = Join-Path $root 'build'
New-Item -ItemType Directory -Force -Path $out | Out-Null

if ($UseCmake) {
    cmake -S $root -B $out -DCMAKE_BUILD_TYPE=Release
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    cmake --build $out --config Release
    exit $LASTEXITCODE
}

$include = Join-Path $root 'include'
$framework = Join-Path $root 'third_party/MaaFramework/include'
$sources = @('main.cpp', 'maa_api.cpp', 'mcp_server.cpp', 'mcp_tools.cpp', 'emulator.cpp', 'asset_pipeline.cpp', 'asset_registry.cpp', 'progressive.cpp', 'plan_runner.cpp', 'watch.cpp') |
    ForEach-Object { Join-Path (Join-Path $root 'src') $_ }

& $Gpp -std=c++20 -O2 -Wall -Wextra -I $include -I $framework `
    @sources -o (Join-Path $out 'maa_mcp_server.exe') -lpthread
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

# Runtime（运行态）最小 main：同一份执行器（progressive/plan_runner/guard/safety），
# 但没有 MCP 协议、没有 Agent Loop。见 docs/ADR-001 §1。
$runnerSources = @('maa_api.cpp', 'emulator.cpp', 'asset_pipeline.cpp', 'asset_registry.cpp',
                   'progressive.cpp', 'plan_runner.cpp', 'watch.cpp', 'runner_main.cpp') |
    ForEach-Object { Join-Path (Join-Path $root 'src') $_ }
& $Gpp -std=c++20 -O2 -Wall -Wextra -I $include -I $framework `
    @runnerSources -o (Join-Path $out 'maa_runner.exe') -lpthread
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

# Deterministic, device-free test of the PAGE_UNKNOWN recovery decision.
& $Gpp -std=c++20 -O2 -Wall -Wextra -I $include `
    (Join-Path $root 'tests/recovery_decision_test.cpp') -o (Join-Path $out 'recovery_decision_test.exe')
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
& (Join-Path $out 'recovery_decision_test.exe')
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

# Deterministic, device-free test of the watch loop (done_node wait, low-HP
# confirm + retreat, HP recovery, timeout, HP fraction algorithm).
& $Gpp -std=c++20 -O2 -Wall -Wextra -I $include `
    (Join-Path $root 'tests/watcher_test.cpp') -o (Join-Path $out 'watcher_test.exe')
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
& (Join-Path $out 'watcher_test.exe')
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

# Deterministic, device-free test of the M30 maa_task step pre-guard decision
# (empty list = zero probes, one hit = 1 dismiss, continuous hits = bounded
# failure, empty visible set = unconfigured outcome). Fake probe only.
& $Gpp -std=c++20 -O2 -Wall -Wextra -I $include `
    (Join-Path $root 'tests/step_guard_test.cpp') -o (Join-Path $out 'step_guard_test.exe')
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
& (Join-Path $out 'step_guard_test.exe')
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

# Deterministic, device-free test of the JSON table cache (lazy load, TTL sweep, clear).
& $Gpp -std=c++20 -O2 -Wall -Wextra -I $include `
    (Join-Path $root 'tests/json_cache_test.cpp') -o (Join-Path $out 'json_cache_test.exe')
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
& (Join-Path $out 'json_cache_test.exe')
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

# Deterministic, device-free test of plan v1/v2 schema, forbidden tokens and ledger.
& $Gpp -std=c++20 -O2 -Wall -Wextra -I $include `
    (Join-Path $root 'tests/plan_schema_test.cpp') -o (Join-Path $out 'plan_schema_test.exe')
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
& (Join-Path $out 'plan_schema_test.exe')
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

# Ledger write-time (schema 2): save stamps ts, same outcome keeps it, change bumps it.
& $Gpp -std=c++20 -O2 -Wall -Wextra -I $include `
    (Join-Path $root 'tests/ledger_ts_test.cpp') -o (Join-Path $out 'ledger_ts_test.exe')
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
& (Join-Path $out 'ledger_ts_test.exe')
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

# Deterministic, device-free test of watch interval/deadline/stop_on policy.
& $Gpp -std=c++20 -O2 -Wall -Wextra -I $include `
    (Join-Path $root 'tests/watch_policy_test.cpp') -o (Join-Path $out 'watch_policy_test.exe')
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
& (Join-Path $out 'watch_policy_test.exe')
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

# Deterministic, device-free test of maa_task dry_run proposal/route validation.
& $Gpp -std=c++20 -O2 -Wall -Wextra -I $include `
    (Join-Path $root 'tests/task_dry_run_test.cpp') -o (Join-Path $out 'task_dry_run_test.exe')
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
& (Join-Path $out 'task_dry_run_test.exe')
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

# Deterministic, device-free test of the JIT-1 task index (SHA-256 vectors +
# validate/lookup). The main server links progressive.cpp, which uses the same
# header, so this exercises the exact helpers the index loader relies on.
& $Gpp -std=c++20 -O2 -Wall -Wextra -I $include `
    (Join-Path $root 'tests/task_index_test.cpp') -o (Join-Path $out 'task_index_test.exe')
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
& (Join-Path $out 'task_index_test.exe')
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

# Deterministic, device-free test of the JIT-2 route cache (BFS verbatim +
# hit/miss, invalidation, distinct keys, no_cache == cached).
& $Gpp -std=c++20 -O2 -Wall -Wextra -I $include `
    (Join-Path $root 'tests/route_cache_test.cpp') -o (Join-Path $out 'route_cache_test.exe')
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
& (Join-Path $out 'route_cache_test.exe')
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

# Deterministic, device-free test of the JIT-3 pipeline node-name cache
# (stamp hit/miss per component, dir isolation, clear, generation bump,
# snapshot filtering, empty-set hits).
& $Gpp -std=c++20 -O2 -Wall -Wextra -I $include `
    (Join-Path $root 'tests/node_cache_test.cpp') -o (Join-Path $out 'node_cache_test.exe')
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
& (Join-Path $out 'node_cache_test.exe')
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

# Deterministic, device-free test of the JIT-4 unified hit/miss/eviction
# counters (initial zero, independent accumulation, distinct keys, reset,
# snapshot copy isolation).
& $Gpp -std=c++20 -O2 -Wall -Wextra -I $include `
    (Join-Path $root 'tests/jit_stats_test.cpp') -o (Join-Path $out 'jit_stats_test.exe')
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
& (Join-Path $out 'jit_stats_test.exe')
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

# Deterministic, device-free test of the JIT-5 disk snapshot serialization
# (dump/parse roundtrip, tamper + invalid-schema rejection, deterministic bytes).
& $Gpp -std=c++20 -O2 -Wall -Wextra -I $include `
    (Join-Path $root 'tests/disk_cache_test.cpp') -o (Join-Path $out 'disk_cache_test.exe')
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
& (Join-Path $out 'disk_cache_test.exe')
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

# Deterministic, device-free test of the JIT-7 high-frequency usage view
# (parse_entries/parse_plans, select_top order/filters, blocked-call projection).
& $Gpp -std=c++20 -O2 -Wall -Wextra -I $include `
    (Join-Path $root 'tests/usage_view_test.cpp') -o (Join-Path $out 'usage_view_test.exe')
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
& (Join-Path $out 'usage_view_test.exe')
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

# Deterministic, device-free test of the JIT-9 guard pure logic (classify four
# combinations, backup_name shape, report_json fields + action map, digest via
# reused sha256, evaluate ok/corrupt/drifted/missing from raw bytes).
& $Gpp -std=c++20 -O2 -Wall -Wextra -I $include `
    (Join-Path $root 'tests/guard_test.cpp') -o (Join-Path $out 'guard_test.exe')
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
& (Join-Path $out 'guard_test.exe')
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

# ---------------------------------------------------------------------------
# PORT-A/B/C: 常用路径的 C++ 端口（安全清单 / 只读报告 / 状态面板）
#
# 为什么不并进主 server：这三个是「人/CI 直接调用」的 CLI，不需要起 MCP 会话，
# 单独编成独立 exe 更省内存也更好调试。主 server 不受影响。
# 端口与 Python 的一致性由 xunit 与 tests/port_parity_*.py 双重保证。
# ---------------------------------------------------------------------------

# PORT-A: 安全清单加载/查询 + task_lint 等价的 blocked 判定
& $Gpp -std=c++20 -O2 -Wall -Wextra -I $include `
    (Join-Path $root 'src/safety_cli.cpp') -o (Join-Path $out 'maa_safety.exe')
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

& $Gpp -std=c++20 -O2 -Wall -Wextra -I $include `
    (Join-Path $root 'tests/safety_policy_test.cpp') -o (Join-Path $out 'safety_policy_test.exe')
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
& (Join-Path $out 'safety_policy_test.exe')
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

# PORT-B: coverage / usage 的只读报告（写盘产物仍由 Python 生成）
& $Gpp -std=c++20 -O2 -Wall -Wextra -I $include `
    (Join-Path $root 'src/report_cli.cpp') -o (Join-Path $out 'maa_report.exe')
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

& $Gpp -std=c++20 -O2 -Wall -Wextra -I $include `
    (Join-Path $root 'tests/report_cli_test.cpp') -o (Join-Path $out 'report_cli_test.exe')
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
& (Join-Path $out 'report_cli_test.exe')
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

# PORT-C: 状态面板 + local 覆盖同步（sync-local 只写 out/image/local/，绝不写 pipeline）
& $Gpp -std=c++20 -O2 -Wall -Wextra -I $include `
    (Join-Path $root 'src/status_cli.cpp') -o (Join-Path $out 'maa_status.exe')
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

& $Gpp -std=c++20 -O2 -Wall -Wextra -I $include `
    (Join-Path $root 'tests/status_cli_test.cpp') -o (Join-Path $out 'status_cli_test.exe')
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
& (Join-Path $out 'status_cli_test.exe')
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

# ---------------------------------------------------------------------------
# P1 输入原语（手动操作）：set_option / long_press / scroll / drag
#
# 这两个测试是本轮的核心回归闸门：
#   session_set_option_test : 绑定存在 + 参数原样转发 + null/size=0/框架失败都要报错
#   input_primitives_test   : 长按必须 0 个 touch_move（否则真机上被识别成滑动）
#
# 注意顺序：这两个测试要用 mock DLL，所以必须先构建 mock，再跑测试。
# 之前 mock 构建放在文件末尾，导致全新 clone 上这两个测试必然失败。
# ---------------------------------------------------------------------------
New-Item -ItemType Directory -Force -Path (Join-Path $root 'tests/mock') | Out-Null
& $Gpp -std=c++20 -shared -O2 -I $framework `
    (Join-Path $root 'tests/mock_maa.cpp') -o (Join-Path $root 'tests/mock/MaaFramework.dll')
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

& $Gpp -std=c++20 -O2 -Wall -Wextra -I $include -I $framework `
    (Join-Path $root 'src/maa_api.cpp') `
    (Join-Path $root 'tests/session_set_option_test.cpp') `
    -o (Join-Path $out 'session_set_option_test.exe') -lpthread
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
& (Join-Path $out 'session_set_option_test.exe') (Join-Path $root 'tests/mock')
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

& $Gpp -std=c++20 -O2 -Wall -Wextra -I $include -I $framework `
    (Join-Path $root 'src/maa_api.cpp') `
    (Join-Path $root 'tests/input_primitives_test.cpp') `
    -o (Join-Path $out 'input_primitives_test.exe') -lpthread
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
& (Join-Path $out 'input_primitives_test.exe') (Join-Path $root 'tests/mock')
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

# L2 操作合并（方案 A）：复用上一帧判定 = 0 次截图。
# 断言 recognize_on_image / classify_png 不触发 screencap，而 recognize 会；
# 空图必须返回 false（调用方回退），页面链必须与生产 pipeline 同源。
& $Gpp -std=c++20 -O2 -Wall -Wextra -I $include -I $framework `
    (Join-Path $root 'src/maa_api.cpp') `
    (Join-Path $root 'src/progressive.cpp') `
    (Join-Path $root 'tests/page_reuse_test.cpp') `
    -o (Join-Path $out 'page_reuse_test.exe') -lpthread
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
& (Join-Path $out 'page_reuse_test.exe') (Join-Path $root 'tests/mock')
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

# ---------------------------------------------------------------------------
# P1：MCP 工具层端到端（python + mock，无设备）
#
# 这一层验的是「工具签名 + 参数校验」，与上面的 C++ 测试互补：
#   - maa_drag 正常 / steps=0 / ms<0 / ms>10000 / 缺 steps
#   - 四个旧工具回显落点与 elapsed_ms
# 需要 python；没有 python 时跳过（不静默吞掉，打印 warn）。
# ---------------------------------------------------------------------------
$pythonExe = (Get-Command python -ErrorAction SilentlyContinue)
if ($pythonExe) {
    & $pythonExe.Source (Join-Path $root 'tests/input_tools_check.py')
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
}
else {
    Write-Host 'warn: python not found, skipped tests/input_tools_check.py'
}

# Deterministic, device-free test of the timer-driven task queue (TimerSet /
# Queue / should_run with quota gates). No device, no DLL.
& $Gpp -std=c++20 -O2 -Wall -Wextra -I $include `
    (Join-Path $root 'tests/task_queue_test.cpp') -o (Join-Path $out 'task_queue_test.exe')
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
& (Join-Path $out 'task_queue_test.exe')
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

exit 0
