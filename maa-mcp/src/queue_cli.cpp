/**
 * @file queue_cli.cpp
 * @brief `maa_queue` —— task_queue 内核的 device-free CLI（独立 main）。
 *
 * 编译（仓库根）：
 *   g++ -std=c++20 -O2 -Wall -I maa-mcp/include \
 *       maa-mcp/src/queue_cli.cpp -o maa-mcp/build/maa_queue.exe -lpthread
 *
 * 台账直接用 plan_schema.hpp 的 API 与系统路径：
 *   <--ledger 目录>/ledger/.plan-ledger.json（与 plan_runner.cpp 同口径）
 * 门禁只信 --gate-from 的包内 units[].ref，不自行推断编译状态。
 * 不连设备、不执行任务、任何模式都不写盘；stdout 只有每 unit 一行 JSON。
 */
#include "maa_mcp/json.hpp"
#include "maa_mcp/plan_schema.hpp"
#include "maa_mcp/task_queue.hpp"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace fs = std::filesystem;
namespace tq = maa::task_queue;
namespace plan = maa::plan;

namespace {

struct Options
{
    fs::path master;
    std::string now_text;
    bool dry_run = false;
    fs::path ledger_root;
    bool has_ledger = false;
    fs::path gate_pack;
    bool has_gate_pack = false;
};

bool read_text(const fs::path& path, std::string& out, std::string& err)
{
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        err = "无法读取: " + path.string();
        return false;
    }
    out.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
    return true;
}

bool parse_now(const std::string& text, std::string& date, int& hour, int& minute,
               std::string& err)
{
    if (text.size() != 16 || text[4] != '-' || text[7] != '-' || text[10] != 'T'
        || text[13] != ':') {
        err = "--now 必须是 \"YYYY-MM-DDTHH:MM\"";
        return false;
    }
    for (size_t i = 0; i < text.size(); i++) {
        if (i == 4 || i == 7 || i == 10 || i == 13) {
            continue;
        }
        if (!std::isdigit(static_cast<unsigned char>(text[i]))) {
            err = "--now 必须是 \"YYYY-MM-DDTHH:MM\"";
            return false;
        }
    }
    date = text.substr(0, 10);
    hour = (text[11] - '0') * 10 + (text[12] - '0');
    minute = (text[14] - '0') * 10 + (text[15] - '0');
    if (hour > 23 || minute > 59) {
        err = "--now 的时分非法";
        return false;
    }
    return true;
}

std::string default_now_text()
{
    const std::int64_t ms = static_cast<std::int64_t>(std::time(nullptr)) * 1000;
    const std::tm tm = tq::detail::local_tm_from_ms(ms);
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%04d-%02d-%02dT%02d:%02d",
                  tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min);
    return buf;
}

std::int64_t epoch_ms(const std::string& date, int hour, int minute)
{
    std::tm tm {};
    tm.tm_year = std::stoi(date.substr(0, 4)) - 1900;
    tm.tm_mon = std::stoi(date.substr(5, 2)) - 1;
    tm.tm_mday = std::stoi(date.substr(8, 2));
    tm.tm_hour = hour;
    tm.tm_min = minute;
    tm.tm_sec = 0;
    tm.tm_isdst = -1;
    return static_cast<std::int64_t>(std::mktime(&tm)) * 1000;
}

std::string format_ms(std::int64_t ms)
{
    const std::tm tm = tq::detail::local_tm_from_ms(ms);
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%04d-%02d-%02dT%02d:%02d",
                  tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min);
    return buf;
}

/** 包内 units[].ref 即"已编译"的唯一依据；缺 units 视为空包。 */
bool load_pack_refs(const fs::path& path, std::set<std::string>& refs, std::string& err)
{
    refs.clear();
    std::string text;
    if (!read_text(path, text, err)) {
        return false;
    }
    mjson::Value doc;
    if (!mjson::Value::parse(text, doc, err)) {
        return false;
    }
    if (!doc.is_object()) {
        err = "包顶层必须是 JSON 对象";
        return false;
    }
    const mjson::Value* units = doc.find("units");
    if (!units) {
        return true;
    }
    if (!units->is_array()) {
        err = "包内 units 必须是数组";
        return false;
    }
    for (const mjson::Value& item : units->items()) {
        const mjson::Value* ref = item.is_object() ? item.find("ref") : nullptr;
        if (ref && ref->is_string() && !ref->as_string().empty()) {
            refs.insert(ref->as_string());
        }
    }
    return true;
}

/** outcome 可带 "@<epoch_ms>" 后缀记录发生时刻；剥掉后缀返回纯 outcome。 */
std::string strip_stamp(const std::string& outcome, std::int64_t& stamp_ms)
{
    stamp_ms = -1;
    const size_t at = outcome.rfind('@');
    if (at == std::string::npos || at + 1 >= outcome.size()) {
        return outcome;
    }
    bool digits = true;
    for (size_t i = at + 1; i < outcome.size(); i++) {
        if (!std::isdigit(static_cast<unsigned char>(outcome[i]))) {
            digits = false;
            break;
        }
    }
    if (!digits) {
        return outcome;
    }
    try {
        stamp_ms = std::stoll(outcome.substr(at + 1));
        return outcome.substr(0, at);
    }
    catch (...) {
        return outcome;
    }
}

bool success_outcome(const std::string& outcome, const tq::Unit& unit)
{
    std::string expect;
    if (const mjson::Value* v = unit.snapshot.find("expect_outcome");
        v && v->is_string()) {
        expect = v->as_string();
    }
    return outcome == "reached" || outcome == "claimed"
        || (!expect.empty() && outcome == expect);
}

/** 真实台账的 ref 是 step.ref（即 unit.ref）；兼容 unit.id 便于人工台账。 */
bool key_belongs(const std::string& key, const std::string& date,
                 const std::string& manifest_id, const tq::Unit& unit)
{
    const std::string head = date + "|" + manifest_id + "|";
    if (key.size() <= head.size() || key.compare(0, head.size(), head) != 0) {
        return false;
    }
    const size_t sep = key.find('|', head.size());
    if (sep == std::string::npos) {
        return false;
    }
    const std::string ref = key.substr(sep + 1);
    return ref == unit.ref || ref == unit.id;
}

struct UnitLedger
{
    int successes = 0;
    int failures = 0;
    std::int64_t last_success_ms = -1;
    std::int64_t last_failure_ms = -1;
};

UnitLedger inspect(const plan::LedgerRows& rows, const std::string& date,
                   const tq::Manifest& manifest, const tq::Unit& unit)
{
    UnitLedger state;
    for (const auto& kv : rows) {
        if (!key_belongs(kv.first, date, manifest.id, unit)) {
            continue;
        }
        // 时刻优先取台账行里的 ts（schema 2）；兼容手工写的 outcome@<epoch_ms>。
        std::int64_t stamp = -1;
        const std::string outcome = strip_stamp(kv.second.outcome, stamp);
        if (stamp < 0 && kv.second.ts_ms > 0) {
            stamp = kv.second.ts_ms;
        }
        if (success_outcome(outcome, unit)) {
            state.successes++;
            if (stamp >= state.last_success_ms) {
                state.last_success_ms = stamp;
            }
        }
        else {
            state.failures++;
            if (stamp >= state.last_failure_ms) {
                state.last_failure_ms = stamp;
            }
        }
    }
    return state;
}

struct Decision
{
    bool due = false;
    std::string reason;
    std::int64_t next_due_ms = 0;
    bool has_next = false;
};

Decision decide(const tq::Unit& unit, const tq::Manifest& manifest,
                const plan::LedgerRows& rows, const std::string& date,
                const UnitLedger& state, bool gate_verified,
                const std::set<std::string>& compiled_refs,
                std::int64_t now_ms, std::int64_t window_start_ms)
{
    Decision d;
    if (!tq::window_open(unit.window, tq::now_minutes_of_day(now_ms))) {
        d.reason = "window_closed";
        return d;
    }
    if (gate_verified && unit.gate_compiled
        && compiled_refs.find(unit.ref) == compiled_refs.end()) {
        d.reason = "gate_not_compiled";
        return d;
    }
    if (state.successes >= unit.max_runs) {
        const std::string key0 = plan::ledger_key(date, manifest.id, 0, unit.ref);
        d.reason = (unit.max_runs == 1
                    && (rows.find(key0) != rows.end() || state.successes > 0))
            ? "done_today" : "max_runs";
        return d;
    }
    if (state.failures > 0) {
        std::int64_t delay = manifest.backoff_default_ms;
        if (!unit.backoff_ms.empty()) {
            const size_t k = std::min<size_t>(
                static_cast<size_t>(state.failures - 1), unit.backoff_ms.size() - 1);
            delay = unit.backoff_ms[k];
        }
        const std::int64_t base = state.last_failure_ms < 0 ? now_ms : state.last_failure_ms;
        if (base + delay > now_ms) {
            d.reason = "backoff";
            d.next_due_ms = base + delay;
            d.has_next = true;
            return d;
        }
    }
    const std::int64_t threshold = state.last_success_ms < 0
        ? window_start_ms
        : state.last_success_ms + unit.every_min * 60000;
    if (now_ms < threshold) {
        d.reason = "every_min_not_yet";
        d.next_due_ms = threshold;
        d.has_next = true;
        return d;
    }
    d.reason = "every_min";
    d.next_due_ms = now_ms + unit.every_min * 60000;
    d.has_next = true;
    d.due = true;
    return d;
}

bool usage_error(const std::string& message)
{
    std::fprintf(stderr, "ERROR: %s\n", message.c_str());
    std::fprintf(stderr,
        "usage: maa_queue --master <path> [--now \"YYYY-MM-DDTHH:MM\"] [--dry-run]\n"
        "                 [--ledger <plan_dir>] [--gate-from <pack.json>]\n");
    return false;
}

} // namespace

int main(int argc, char** argv)
{
    Options opt;
    for (int i = 1; i < argc; i++) {
        const std::string arg = argv[i];
        if (arg == "--master" && i + 1 < argc) {
            opt.master = argv[++i];
        }
        else if (arg == "--now" && i + 1 < argc) {
            opt.now_text = argv[++i];
        }
        else if (arg == "--dry-run") {
            opt.dry_run = true;
        }
        else if (arg == "--ledger" && i + 1 < argc) {
            opt.ledger_root = argv[++i];
            opt.has_ledger = true;
        }
        else if (arg == "--gate-from" && i + 1 < argc) {
            opt.gate_pack = argv[++i];
            opt.has_gate_pack = true;
        }
        else {
            usage_error("未知参数或缺少参数值: " + arg);
            return 2;
        }
    }
    if (opt.master.empty()) {
        usage_error("--master 必填");
        return 2;
    }

    std::string err;
    if (opt.now_text.empty()) {
        opt.now_text = default_now_text();
    }
    std::string date;
    int hour = 0;
    int minute = 0;
    if (!parse_now(opt.now_text, date, hour, minute, err)) {
        usage_error(err);
        return 2;
    }
    const std::int64_t now_ms = epoch_ms(date, hour, minute);

    std::string text;
    if (!read_text(opt.master, text, err)) {
        std::fprintf(stderr, "ERROR: %s\n", err.c_str());
        return 2;
    }
    mjson::Value doc;
    if (!mjson::Value::parse(text, doc, err)) {
        std::fprintf(stderr, "ERROR: 总纲不是合法 JSON: %s\n", err.c_str());
        return 2;
    }
    tq::Manifest manifest;
    if (!tq::parse_manifest_text(text, manifest, err)) {
        std::fprintf(stderr, "ERROR: %s\n", err.c_str());
        return 2;
    }

    plan::LedgerRows ledger;
    if (opt.has_ledger) {
        fs::path ledger_path = opt.ledger_root / "ledger" / ".plan-ledger.json";
        std::error_code ec;
        if (!fs::exists(ledger_path, ec)) {
            const fs::path alt = opt.ledger_root / ".plan-ledger.json";
            if (fs::exists(alt, ec)) {
                ledger_path = alt;
            }
        }
        if (!plan::ledger_load_rows(ledger_path, ledger, err)) {
            std::fprintf(stderr, "ERROR: %s\n", err.c_str());
            return 2;
        }
    }

    std::set<std::string> compiled_refs;
    if (opt.has_gate_pack) {
        if (!load_pack_refs(opt.gate_pack, compiled_refs, err)) {
            std::fprintf(stderr, "WARN: --gate-from 不可用: %s（按空包处理，gate 判定失败）\n",
                         err.c_str());
            compiled_refs.clear();
        }
    }
    else {
        std::fprintf(stderr, "gate 未校验（无 --gate-from）\n");
    }

    if (opt.dry_run) {
        std::fprintf(stderr, "dry-run: 不写台账 / 不执行 / 不连设备\n");
    }

    // 计时器表仍复用内核：reload 把每个 unit 置为当前到期，被守卫拦下的用 drop 移除。
    tq::TimerSet timers;
    timers.reload(manifest, now_ms);
    std::map<std::string, Decision> decisions;
    for (const tq::Unit& unit : manifest.units) {
        const int start_min = unit.window.has ? unit.window.from_min : 0;
        const std::int64_t window_start_ms = epoch_ms(date, start_min / 60, start_min % 60);
        Decision d = decide(unit, manifest, ledger, date,
                            inspect(ledger, date, manifest, unit),
                            opt.has_gate_pack, compiled_refs, now_ms, window_start_ms);
        decisions[unit.id] = d;
        if (!d.due) {
            timers.drop(unit.id);
        }
    }
    const std::vector<std::string> due_ids = timers.collect_due(now_ms);

    for (const tq::Unit& unit : manifest.units) {
        const Decision& d = decisions[unit.id];
        const bool due = std::find(due_ids.begin(), due_ids.end(), unit.id) != due_ids.end();
        mjson::Value row = mjson::Value::object();
        row.set("due", due);
        row.set("unit", unit.id);
        row.set("reason", d.reason);
        if (d.has_next) {
            row.set("next_due", format_ms(d.next_due_ms));
        }
        std::cout << row.dump() << "\n";
        if (due && d.reason == "every_min") {
            timers.advance(unit.id, tq::TimerKind::Period, now_ms, 0);
        }
    }
    return 0;
}
