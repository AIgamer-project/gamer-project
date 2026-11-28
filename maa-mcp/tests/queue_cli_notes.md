# queue_cli 语义笔记（≤20 行）

复用：`task_queue.hpp` 的 Manifest/Unit/Window/TimerSet（`reload`→`drop`→`collect_due`→`advance`）、`window_open`、`now_minutes_of_day`、`parse_manifest_text`；`plan_schema.hpp` 的 `ledger_key` / `ledger_load` / `ledger_should_skip`。
台账：只读 `<--ledger 目录>/ledger/.plan-ledger.json`（兼容直接放 `.plan-ledger.json` 的目录），与 plan_runner.cpp 同路径；不再有自造的 `ledger.json` 格式。键由 `ledger_key(today, manifest.id, index, ref)` 生成；ref 匹配 `unit.ref`（兼容 `unit.id`）；outcome 为 `reached`/`claimed`/unit 的 `expect_outcome` 即成功，可带 `@<epoch_ms>` 记录时刻。
计时：`next_due = last_success + every_min`；当日无成功则取窗口起点。`due = window_open && now >= next_due && runs_today < max_runs`。`done_today` 仅 `max_runs == 1` 出现；`max_runs>1` 满额为 `max_runs`。
门禁：仅 `--gate-from <pack.json>` 的 `units[].ref` 作为已编译依据；未给时 stderr 提示 `gate 未校验（无 --gate-from）` 并按 none 处理；包不可读按空包（fail-closed）。
未实现：`preserve`（无设备 OCR remain）、`always_last`/`priority`（无跨 unit 出队顺序）、`max_attempts`（无连续失败状态）、`refill_min`（新 reason 集不含 refill）、`home`/`snapshot` 明细（expect_outcome 仅用于识别成功）、`when.at`（新 reason 集不含 at）。
简化：无时间戳的成功记录按窗口起点计算 next_due；输出 `next_due` 在 due 时为下一周期，在 `every_min_not_yet`/`backoff` 时为触发阈值。
