/**
 * @file ledger_ts_test.cpp
 * @brief 台账写入时刻（schema 2）的确定性测试：save/load/last_success 三件事。
 *
 * 覆盖：
 *   1. 新台账落盘即带 ts，且 schema 升到 2；
 *   2. 同 outcome 重复写不刷新时刻（幂等，计时器才不会被反复重置）；
 *   3. outcome 变化 → 时刻推进；
 *   4. 旧 schema 1（无 ts）仍能读，rows.ts_ms == 0；
 *   5. ledger_load（outcome-only 旧入口）行为不变；
 *   6. ledger_last_success_ms 取当日该 ref 的最大时刻。
 */

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>

#include "maa_mcp/plan_schema.hpp"

namespace fs = std::filesystem;
using namespace maa;

static int g_failed = 0;

static void check(bool ok, const std::string& name)
{
    if (!ok) {
        std::fprintf(stderr, "FAIL %s\n", name.c_str());
        g_failed += 1;
    }
}

int main()
{
    const fs::path dir = fs::temp_directory_path() / "maa_ledger_ts_test";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    const fs::path path = dir / "ledger" / ".plan-ledger.json";

    const std::string date = "2026-11-28";
    const std::string key = plan::ledger_key(date, "MASTER", 0, "TASK_EXERCISE_RUN");
    const std::string key2 = plan::ledger_key(date, "MASTER", 1, "TASK_EXERCISE_RUN");
    std::string err;

    // 1) 新台账：带 ts、schema 2
    plan::LedgerEntries entries;
    entries[key] = "reached";
    check(plan::ledger_save(path, entries, err), "save new ledger: " + err);
    {
        std::ifstream f(path, std::ios::binary);
        const std::string text { std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>() };
        check(text.find("\"schema\": 2") != std::string::npos || text.find("\"schema\":2") != std::string::npos,
              "saved ledger is schema 2");
    }
    plan::LedgerRows rows;
    check(plan::ledger_load_rows(path, rows, err), "load rows: " + err);
    const auto it = rows.find(key);
    check(it != rows.end(), "row present");
    const std::int64_t ts_first = (it != rows.end()) ? it->second.ts_ms : 0;
    check(ts_first > 0, "ts stamped on first save");

    // 2) 同 outcome 重写：时刻不变（幂等）
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    check(plan::ledger_save(path, entries, err), "save again: " + err);
    check(plan::ledger_load_rows(path, rows, err), "reload rows: " + err);
    check(rows[key].ts_ms == ts_first, "same outcome keeps ts");

    // 3) outcome 变化：时刻推进
    entries[key] = "failed";
    check(plan::ledger_save(path, entries, err), "save changed outcome: " + err);
    check(plan::ledger_load_rows(path, rows, err), "reload after change: " + err);
    check(rows[key].ts_ms > ts_first, "changed outcome bumps ts");

    // 4) 旧 schema 1（无 ts）仍可读
    {
        const fs::path legacy = dir / "legacy.json";
        std::ofstream f(legacy, std::ios::binary | std::ios::trunc);
        f << "{\"schema\":1,\"entries\":{\"" << key << "\":{\"outcome\":\"reached\"}}}\n";
    }
    plan::LedgerRows legacy_rows;
    check(plan::ledger_load_rows(dir / "legacy.json", legacy_rows, err), "load legacy: " + err);
    check(legacy_rows[key].outcome == "reached", "legacy outcome parsed");
    check(legacy_rows[key].ts_ms == 0, "legacy has no ts");

    // 5) 旧入口 ledger_load 行为不变
    plan::LedgerEntries view;
    check(plan::ledger_load(path, view, err), "legacy api load: " + err);
    check(view[key] == "failed", "legacy api sees changed outcome");

    // 6) last_success_ms 取当日该 ref 最大时刻
    plan::LedgerRows mixed;
    mixed[key] = plan::LedgerRow { "reached", 1000 };
    mixed[key2] = plan::LedgerRow { "failed", 9000 };
    const std::string key_other = plan::ledger_key(date, "MASTER", 0, "OTHER_REF");
    mixed[key_other] = plan::LedgerRow { "reached", 99999 };
    const std::string key_prev = plan::ledger_key("2026-11-27", "MASTER", 0, "TASK_EXERCISE_RUN");
    mixed[key_prev] = plan::LedgerRow { "reached", 88888 };
    const std::int64_t best = plan::ledger_last_success_ms(mixed, date, "TASK_EXERCISE_RUN");
    check(best == 9000, "last_success max ts of that ref+date");

    fs::remove_all(dir, ec);
    if (g_failed == 0) {
        std::printf("ledger_ts_test: PASS\n");
        return 0;
    }
    std::printf("ledger_ts_test: %d FAILED\n", g_failed);
    return 1;
}
