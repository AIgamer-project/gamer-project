"""maa_queue.exe 的端到端判定测试（纯 stdlib，无 pytest）。

运行：python3 maa-mcp/tests/queue_cli_test.py
台账按系统真实路径 <plan_dir>/ledger/.plan-ledger.json 构造，门禁按 --gate-from 包构造。
只检查 stdout 的 JSON 行；stderr 仅在明确要求的用例里断言。
"""
import datetime
import json
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
EXE = ROOT / "build" / "maa_queue.exe"
DATE = "2026-11-28"
MANIFEST_ID = "TEST"
UNIT_ID = "EXERCISE"
TASK_REF = "TASK_EXERCISE_RUN"


def ledger_key(date, manifest_id, index, ref):
    """与 plan_schema.hpp::ledger_key 完全同格式，测试侧独立构造。"""
    return f"{date}|{manifest_id}|{index}|{ref}"


def ms_of(hhmm):
    hour, minute = (int(part) for part in hhmm.split(":"))
    return int(datetime.datetime(2026, 11, 28, hour, minute).timestamp() * 1000)


def success(hhmm, outcome="reached", index=0, ref=TASK_REF, manifest_id=MANIFEST_ID):
    return ledger_key(DATE, manifest_id, index, ref), f"{outcome}@{ms_of(hhmm)}"


def failure(hhmm, index=1, ref=TASK_REF, outcome="failed"):
    return ledger_key(DATE, MANIFEST_ID, index, ref), f"{outcome}@{ms_of(hhmm)}"


def when(**overrides):
    value = {
        "window": ["06:00", "23:59"],
        "every_min": 30,
        "max_runs": 10,
        "max_attempts": 3,
        "refill_min": 120,
        "backoff_ms": [0, 60000, 300000],
        "home": "page_main_white",
        "gate": "none",
        "preserve": 5,
    }
    value.update(overrides)
    return value


def unit(when_value=None, ref=TASK_REF, snapshot=None):
    return {
        "id": UNIT_ID,
        "kind": "task",
        "ref": ref,
        "priority": 10,
        "always_last": False,
        "when": when_value if when_value is not None else when(),
        "snapshot": snapshot if snapshot is not None else {
            "proposal_sha": "", "expect_outcome": "reached", "timeout_ms": 60000},
    }


def manifest(units):
    return {
        "schema": 1,
        "id": MANIFEST_ID,
        "home": "page_main_white",
        "backoff_default_ms": 60000,
        "units": units,
    }


def ledger_text(entries):
    table = {key: {"outcome": outcome} for key, outcome in entries.items()}
    return json.dumps({"schema": 1, "entries": table}, ensure_ascii=False)


def ledger_text_ts(entries):
    """schema 2：每条带 ts（epoch ms），这是 plan_schema.hpp::ledger_save 的真实产出。"""
    table = {}
    for key, (outcome, stamp) in entries.items():
        table[key] = {"outcome": outcome, "ts": stamp}
    return json.dumps({"schema": 2, "entries": table}, ensure_ascii=False)


def run(master_doc, now, entries=None, with_ledger=True, pack_refs=None,
        legacy_ledger=False, ts_entries=None):
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        master_path = root / "master.json"
        master_path.write_text(
            json.dumps(master_doc, ensure_ascii=False), encoding="utf-8")

        args = [str(EXE), "--master", str(master_path), "--now", now, "--dry-run"]
        if with_ledger:
            args += ["--ledger", str(root)]
            ledger_dir = root / "ledger"
            ledger_dir.mkdir(exist_ok=True)
            target = ledger_dir / ".plan-ledger.json"
            if legacy_ledger:
                (root / "ledger.json").write_text(
                    ledger_text(entries or {}), encoding="utf-8")
            elif ts_entries is not None:
                target.write_text(ledger_text_ts(ts_entries), encoding="utf-8")
            else:
                target.write_text(ledger_text(entries or {}), encoding="utf-8")
        if pack_refs is not None:
            pack_path = root / "pack.json"
            pack_path.write_text(
                json.dumps({"schema": 2, "units": [
                    {"id": f"U{i}", "ref": ref} for i, ref in enumerate(pack_refs)
                ]}, ensure_ascii=False),
                encoding="utf-8",
            )
            args += ["--gate-from", str(pack_path)]

        proc = subprocess.run(
            args, capture_output=True, text=True, encoding="utf-8")
        rows = {}
        for line in proc.stdout.splitlines():
            line = line.strip()
            if line:
                obj = json.loads(line)
                rows[obj["unit"]] = obj
        return proc, rows


def check(name, ok, detail):
    if not ok:
        print(f"FAIL {name}: {detail}")
    return ok


def row_of(proc, rows, name):
    return rows.get(UNIT_ID, {})


def case_a_no_ledger():
    proc, rows = run(manifest([unit()]), "2026-11-28T08:31")
    row = row_of(proc, rows, "a")
    return check(
        "a every_min",
        proc.returncode == 0 and row.get("due") is True
        and row.get("reason") == "every_min"
        and row.get("next_due") == "2026-11-28T09:01",
        f"rc={proc.returncode} row={row} stderr={proc.stderr!r}",
    )


def case_b_window_closed():
    proc, rows = run(manifest([unit()]), "2026-11-28T05:00")
    row = row_of(proc, rows, "b")
    return check(
        "b window_closed",
        row.get("due") is False and row.get("reason") == "window_closed",
        f"row={row} stderr={proc.stderr!r}",
    )


def case_c_done_today():
    key, value = success("08:00")
    proc, rows = run(
        manifest([unit(when_value=when(max_runs=1))]),
        "2026-11-28T08:31", {key: value})
    row = row_of(proc, rows, "c")
    return check(
        "c done_today",
        row.get("due") is False and row.get("reason") == "done_today",
        f"row={row} stderr={proc.stderr!r}",
    )


def case_d_gate_not_verified():
    proc, rows = run(
        manifest([unit(when_value=when(gate="compiled"))]), "2026-11-28T08:31")
    row = row_of(proc, rows, "d")
    return check(
        "d gate not verified",
        row.get("due") is True
        and "gate 未校验（无 --gate-from）" in proc.stderr,
        f"row={row} stderr={proc.stderr!r}",
    )


def case_e_gate_verified_ok():
    proc, rows = run(
        manifest([unit(when_value=when(gate="compiled"))]),
        "2026-11-28T08:31", pack_refs=[TASK_REF, "TASK_MISSION_CLAIM"])
    row = row_of(proc, rows, "e")
    return check(
        "e gate verified",
        row.get("due") is True and row.get("reason") == "every_min",
        f"row={row} stderr={proc.stderr!r}",
    )


def case_f_every_min_not_yet():
    key, value = success("08:00")
    proc, rows = run(manifest([unit()]), "2026-11-28T08:15", {key: value})
    row = row_of(proc, rows, "f")
    return check(
        "f every_min_not_yet",
        row.get("due") is False
        and row.get("reason") == "every_min_not_yet"
        and row.get("next_due") == "2026-11-28T08:30",
        f"row={row} stderr={proc.stderr!r}",
    )


def case_f2_every_min_due():
    key, value = success("08:00")
    proc, rows = run(manifest([unit()]), "2026-11-28T08:31", {key: value})
    row = row_of(proc, rows, "f2")
    return check(
        "f2 every_min",
        row.get("due") is True
        and row.get("reason") == "every_min"
        and row.get("next_due") == "2026-11-28T09:01",
        f"row={row} stderr={proc.stderr!r}",
    )


def case_g_max_runs():
    entries = dict(success("08:00", index=i) for i in range(10))
    proc, rows = run(manifest([unit()]), "2026-11-28T08:31", entries)
    row = row_of(proc, rows, "g")
    return check(
        "g max_runs",
        row.get("due") is False and row.get("reason") == "max_runs",
        f"row={row} stderr={proc.stderr!r}",
    )


def case_h_gate_not_compiled():
    proc, rows = run(
        manifest([unit(when_value=when(gate="compiled"))]),
        "2026-11-28T08:31", pack_refs=["TASK_MISSION_CLAIM"])
    row = row_of(proc, rows, "h")
    return check(
        "h gate_not_compiled",
        row.get("due") is False and row.get("reason") == "gate_not_compiled",
        f"row={row} stderr={proc.stderr!r}",
    )


def case_i_backoff():
    key, value = failure("08:30")
    proc, rows = run(
        manifest([unit(when_value=when(backoff_ms=[600000]))]),
        "2026-11-28T08:31", {key: value})
    row = row_of(proc, rows, "i")
    return check(
        "i backoff",
        row.get("due") is False and row.get("reason") == "backoff"
        and row.get("next_due") == "2026-11-28T08:40",
        f"row={row} stderr={proc.stderr!r}",
    )


def case_j_backoff_elapsed():
    key, value = failure("07:00")
    proc, rows = run(
        manifest([unit(when_value=when(backoff_ms=[600000]))]),
        "2026-11-28T08:31", {key: value})
    row = row_of(proc, rows, "j")
    return check(
        "j backoff elapsed",
        row.get("due") is True and row.get("reason") == "every_min",
        f"row={row} stderr={proc.stderr!r}",
    )


def case_k_claimed_expect_outcome():
    key, value = success("08:00", outcome="claimed")
    proc, rows = run(
        manifest([unit(snapshot={
            "proposal_sha": "", "expect_outcome": "claimed", "timeout_ms": 60000
        })]),
        "2026-11-28T08:15", {key: value})
    row = row_of(proc, rows, "k")
    return check(
        "k claimed success",
        row.get("reason") == "every_min_not_yet",
        f"row={row} stderr={proc.stderr!r}",
    )


def case_l_legacy_ledger_ignored():
    key, value = success("08:00")
    proc, rows = run(
        manifest([unit()]), "2026-11-28T08:31", {key: value}, legacy_ledger=True)
    row = row_of(proc, rows, "l")
    return check(
        "l legacy ledger ignored",
        row.get("due") is True and row.get("reason") == "every_min",
        f"row={row} stderr={proc.stderr!r}",
    )


def case_m_alternate_ref():
    key, value = success("08:00", ref=UNIT_ID)
    proc, rows = run(manifest([unit()]), "2026-11-28T08:15", {key: value})
    row = row_of(proc, rows, "m")
    return check(
        "m alternate ref",
        row.get("reason") == "every_min_not_yet",
        f"row={row} stderr={proc.stderr!r}",
    )


def case_n_other_manifest_ignored():
    key, value = success("08:00", manifest_id="OTHER")
    proc, rows = run(manifest([unit()]), "2026-11-28T08:31", {key: value})
    row = row_of(proc, rows, "n")
    return check(
        "n other manifest ignored",
        row.get("due") is True and row.get("reason") == "every_min",
        f"row={row} stderr={proc.stderr!r}",
    )


def case_o_ts_not_yet():
    """schema 2：08:00 成功、every_min=30 → 08:15 未到期。"""
    key, _ = success("08:00")
    proc, rows = run(manifest([unit()]), "2026-11-28T08:15",
                     ts_entries={key: ("reached", ms_of("08:00"))})
    row = row_of(proc, rows, "o")
    return check(
        "o schema2 ts -> every_min_not_yet",
        row.get("due") is False and row.get("reason") == "every_min_not_yet",
        f"row={row} stderr={proc.stderr!r}",
    )


def case_p_ts_due():
    """schema 2：08:00 成功、every_min=30 → 08:31 到期。"""
    key, _ = success("08:00")
    proc, rows = run(manifest([unit()]), "2026-11-28T08:31",
                     ts_entries={key: ("reached", ms_of("08:00"))})
    row = row_of(proc, rows, "p")
    return check(
        "p schema2 ts -> every_min",
        row.get("due") is True and row.get("reason") == "every_min",
        f"row={row} stderr={proc.stderr!r}",
    )


CASES = [
    case_a_no_ledger,
    case_b_window_closed,
    case_c_done_today,
    case_d_gate_not_verified,
    case_e_gate_verified_ok,
    case_f_every_min_not_yet,
    case_f2_every_min_due,
    case_g_max_runs,
    case_h_gate_not_compiled,
    case_i_backoff,
    case_j_backoff_elapsed,
    case_k_claimed_expect_outcome,
    case_l_legacy_ledger_ignored,
    case_m_alternate_ref,
    case_n_other_manifest_ignored,
    case_o_ts_not_yet,
    case_p_ts_due,
]


def main():
    if not EXE.exists():
        print(f"FAIL: 找不到 {EXE}，请先编译")
        return 1
    passed = sum(1 for case in CASES if case())
    if passed != len(CASES):
        print(f"FAILED {len(CASES) - passed}/{len(CASES)}")
        return 1
    print(f"PASSED {passed}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
