/**
 * @file task_queue_test.cpp
 * @brief Deterministic, device-free test of the timer-driven task queue kernel.
 *
 * Includes only maa_mcp/task_queue.hpp (JSON + plan ledger helpers), so it
 * builds and runs without MaaFramework, a device or any real DLL.
 *
 * Build (from repo root):
 *   g++ -std=c++20 -I maa-mcp/include maa-mcp/tests/task_queue_test.cpp \
 *       -o maa-mcp/build/task_queue_test.exe
 *   maa-mcp/build/task_queue_test.exe
 */
#include "maa_mcp/task_queue.hpp"

#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <string>
#include <vector>

namespace {

using namespace maa::task_queue;

int failures = 0;
int checks = 0;

void check(bool cond, const char* what)
{
    ++checks;
    if (cond) {
        std::printf("ok   %s\n", what);
        return;
    }
    std::printf("FAIL %s\n", what);
    ++failures;
}

std::int64_t local_ms_today(int hour, int minute)
{
    const std::time_t now = std::time(nullptr);
    std::tm tm = *std::localtime(&now);
    tm.tm_hour = hour;
    tm.tm_min = minute;
    tm.tm_sec = 0;
    return static_cast<std::int64_t>(std::mktime(&tm)) * 1000;
}

std::int64_t next_due_of(const TimerSet& timers, const std::string& unit, const char* kind)
{
    mjson::Value doc;
    timers.snapshot(doc);
    const mjson::Value* rows = doc.find("timers");
    if (!rows || !rows->is_array()) {
        return -1;
    }
    for (const mjson::Value& row : rows->items()) {
        const mjson::Value* id = row.find("unit_id");
        const mjson::Value* k = row.find("kind");
        const mjson::Value* due = row.find("next_due_ms");
        if (id && k && due && id->as_string() == unit && k->as_string() == kind) {
            return static_cast<std::int64_t>(due->as_double());
        }
    }
    return -1;
}

} // namespace

int main()
{
    using namespace maa;

    // 1. parse_hhmm.
    {
        int minutes = -1;
        check(parse_hhmm("06:00", minutes) && minutes == 360, "parse_hhmm(\"06:00\") == 360");
        check(parse_hhmm("23:59", minutes) && minutes == 1439, "parse_hhmm(\"23:59\") == 1439");
        check(!parse_hhmm("24:00", minutes), "parse_hhmm(\"24:00\") rejected");
        check(!parse_hhmm("ab", minutes), "parse_hhmm(\"ab\") rejected");
    }

    // 2. window_open.
    {
        Window w;
        w.has = true;
        w.from_min = 360;
        w.to_min = 1320;
        check(window_open(w, 720), "window 06:00-22:00 open at 12:00");
        check(window_open(w, 360), "window boundary 06:00 counts as open");
        check(!window_open(w, 300), "window 06:00-22:00 closed at 05:00");

        Window unlimited;
        check(window_open(unlimited, 300), "has=false always open (05:00)");
        check(window_open(unlimited, 1439), "has=false always open (23:59)");

        Window cross;
        cross.has = true;
        cross.from_min = 1320;
        cross.to_min = 240;
        cross.cross_midnight = true;
        check(window_open(cross, 1350), "cross-midnight 22:00-04:00 open at 22:30");
        check(!window_open(cross, 720), "cross-midnight 22:00-04:00 closed at 12:00");
    }

    // 3. parse_manifest_text.
    {
        Manifest manifest;
        std::string err;
        const std::string minimal =
            "{\"schema\":1,\"id\":\"m1\",\"units\":[{\"id\":\"u1\",\"kind\":\"task\",\"ref\":\"TASK_X\"}]}";
        check(parse_manifest_text(minimal, manifest, err) && manifest.units.size() == 1,
              "minimal manifest parses");

        err.clear();
        check(!parse_manifest_text("{\"schema\":1,\"id\":\"m1\"}", manifest, err) && !err.empty(),
              "manifest without units rejected");

        err.clear();
        const std::string bad_kind =
            "{\"schema\":1,\"id\":\"m1\",\"units\":[{\"id\":\"u1\",\"kind\":\"wat\",\"ref\":\"TASK_X\"}]}";
        check(!parse_manifest_text(bad_kind, manifest, err), "invalid kind rejected");

        err.clear();
        const std::string schema2 =
            "{\"schema\":2,\"id\":\"m1\",\"units\":[{\"id\":\"u1\",\"kind\":\"task\",\"ref\":\"TASK_X\"}]}";
        check(!parse_manifest_text(schema2, manifest, err), "schema=2 rejected");
    }

    // 4. TimerSet::collect_due.
    {
        Manifest manifest;
        manifest.id = "m1";
        Unit unit;
        unit.id = "u1";
        unit.kind = "task";
        unit.ref = "TASK_X";
        unit.every_min = 30;
        manifest.units.push_back(unit);

        TimerSet timers;
        timers.reload(manifest, 1000);
        check(timers.size() == 1, "reload registers one Period timer");
        check(timers.collect_due(999).empty(), "not yet due -> empty");
        const std::vector<std::string> due = timers.collect_due(1000);
        check(due.size() == 1 && due[0] == "u1", "now >= next_due -> u1 returned");
    }

    // 5. TimerSet::advance.
    {
        Manifest manifest;
        manifest.backoff_default_ms = 7000;
        Unit unit;
        unit.id = "u1";
        unit.kind = "task";
        unit.ref = "TASK_X";
        unit.every_min = 30;
        unit.backoff_ms = { 1000, 5000, 30000 };
        manifest.units.push_back(unit);

        TimerSet timers;
        timers.reload(manifest, 0);
        timers.advance("u1", TimerKind::Period, 1000, 0);
        check(next_due_of(timers, "u1", "period") == 1000 + 30 * 60000,
              "Period advance -> now + every_min*60000");

        timers.advance("u1", TimerKind::Backoff, 0, 0);
        check(next_due_of(timers, "u1", "backoff") == 1000, "Backoff attempt=0 -> index 0");
        timers.advance("u1", TimerKind::Backoff, 1000, 2);
        check(next_due_of(timers, "u1", "backoff") == 1000 + 30000, "Backoff attempt=2 -> index 2");
        timers.advance("u1", TimerKind::Backoff, 2000, 99);
        check(next_due_of(timers, "u1", "backoff") == 2000 + 30000,
              "Backoff attempt out of range -> last index");

        const size_t before = timers.size();
        timers.advance("u1", TimerKind::At, 3000, 0);
        check(timers.size() < before, "At advance removes the timer");

        Unit empty_backoff;
        empty_backoff.id = "u2";
        empty_backoff.kind = "task";
        empty_backoff.ref = "TASK_Y";
        empty_backoff.backoff_ms.clear();
        manifest.units.push_back(empty_backoff);
        timers.reload(manifest, 0);
        check(timers.size() == 2, "reload with empty backoff registers one Period per unit");
        timers.advance("u2", TimerKind::Backoff, 500, 0);
        check(next_due_of(timers, "u2", "backoff") == 500 + manifest.backoff_default_ms,
              "empty backoff_ms falls back to backoff_default_ms");
    }

    // 6. Queue.
    {
        Queue queue;
        queue.push(Item { "a", 100 });
        queue.push(Item { "b", 200 });
        queue.push(Item { "c", 300 });
        Item item;
        check(queue.pop(item) && item.unit_id == "a" && item.due_ms == 100, "pop returns FIFO head");
        check(queue.pop(item) && item.unit_id == "b", "second pop returns b");
        check(queue.size() == 1, "size after two pops == 1");
        check(queue.peek(item) && item.unit_id == "c", "peek returns remaining head");

        queue.push(Item { "b2", 200 });
        check(queue.remove("b2") && queue.size() == 1, "remove deletes the middle item");

        const std::filesystem::path path =
            std::filesystem::temp_directory_path() / "tq_queue_roundtrip.json";
        std::string err;
        check(queue.save(path, err), "save queue to disk");
        Queue loaded;
        check(loaded.load(path, err), "load queue from disk");
        check(loaded.size() == queue.size(), "loaded size matches saved size");
        Item first;
        check(loaded.pop(first) && first.unit_id == "c" && first.due_ms == 300,
              "loaded queue keeps order");

        Queue missing;
        check(missing.load(std::filesystem::temp_directory_path() / "tq_absent.json", err),
              "missing file loads as empty queue");

        {
            mjson::Value bad = mjson::Value::object();
            bad.set("schema", 2);
            bad.set("items", mjson::Value::array());
            std::filesystem::path bad_path =
                std::filesystem::temp_directory_path() / "tq_bad_schema.json";
            std::FILE* fp = std::fopen(bad_path.string().c_str(), "wb");
            if (fp) {
                std::fputs(bad.dump().c_str(), fp);
                std::fclose(fp);
            }
            Queue rejected;
            std::string bad_err;
            check(!rejected.load(bad_path, bad_err) && !bad_err.empty(),
                  "invalid schema rejected with error");
        }
    }

    // 7. should_run: each gate fails once.
    {
        const std::int64_t noon = local_ms_today(12, 0);
        const std::int64_t six = local_ms_today(6, 30);

        Unit unit;
        unit.id = "u1";
        unit.kind = "task";
        unit.ref = "TASK_X";
        unit.max_attempts = 3;
        unit.preserve = 5;

        plan::LedgerEntries ledger;
        Stats stats;
        Quota quota;
        quota.remain = 10; ///< 默认「读到了且高于 preserve」

        unit.window.has = true;
        unit.window.from_min = 360;
        unit.window.to_min = 420;
        Verdict v = should_run(unit, ledger, stats, quota, noon, true, "");
        check(!v.run && v.reason == "outside_window", "outside_window blocks");

        unit.window.has = false;
        quota.remain = 5; ///< 等于 preserve（游戏次数只剩 5，留着冲军衔）
        v = should_run(unit, ledger, stats, quota, six, true, "");
        check(!v.run && v.reason == "quota_preserved", "quota_preserved blocks");

        quota.remain = 0; ///< 游戏次数真用光了
        v = should_run(unit, ledger, stats, quota, six, true, "");
        check(!v.run && v.reason == "quota_exhausted", "quota_exhausted blocks");

        quota.remain = 10;
        stats.consecutive_failures = 3;
        v = should_run(unit, ledger, stats, quota, six, true, "");
        check(!v.run && v.reason == "abandoned", "abandoned blocks");

        stats.consecutive_failures = 0;
        unit.gate_compiled = true;
        v = should_run(unit, ledger, stats, quota, six, false, "");
        check(!v.run && v.reason == "not_compiled", "not_compiled blocks");

        unit.gate_compiled = false;
        v = should_run(unit, ledger, stats, quota, six, true, "");
        check(v.run && v.reason.empty(), "all gates pass -> run");

        quota.remain = -1; ///< OCR 未读到：两道 quota 门都跳过
        v = should_run(unit, ledger, stats, quota, six, true, "");
        check(v.run && v.reason.empty(), "quota unknown (-1) does not block");
    }

    // 8. should_run: stale snapshot sha.
    {
        Unit unit;
        unit.id = "u1";
        unit.kind = "task";
        unit.ref = "TASK_X";
        unit.max_attempts = 3;
        unit.proposal_sha = "aaa";
        plan::LedgerEntries ledger;
        Stats stats;
        Quota quota;
        quota.remain = 10;
        Verdict v = should_run(unit, ledger, stats, quota, local_ms_today(9, 0), true, "bbb");
        check(!v.run && v.reason == "stale", "mismatched proposal_sha -> stale");
        v = should_run(unit, ledger, stats, quota, local_ms_today(9, 0), true, "aaa");
        check(v.run && v.reason.empty(), "matching proposal_sha -> run");
    }

    if (failures == 0) {
        std::puts("task_queue_test: PASS");
        return 0;
    }
    std::fprintf(stderr, "task_queue_test: %d of %d check(s) failed\n", failures, checks);
    return 1;
}
