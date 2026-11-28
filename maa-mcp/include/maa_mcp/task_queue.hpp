/**
 * @file task_queue.hpp
 * @brief 计时器驱动的任务队列最小内核（header-only，device-free）。
 *
 * 只依赖 json.hpp / plan_schema.hpp 与标准库，不包含 MaaFramework 与
 * progressive / watcher / maa_api，因此可以在无设备环境下编译运行。
 *
 * 台账 key 约定（写与读必须一致，禁止自造格式）：
 *   plan::ledger_key(local_date(), manifest_id, index, unit_id)
 *   index = 0        → 该 unit 当日「成功」记录（done_today 只认 index 0）
 *   index = N (N>=1) → 第 N 次尝试失败记录（互不覆盖，可逐次追溯）
 */

#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <deque>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <vector>

#include "maa_mcp/json.hpp"
#include "maa_mcp/plan_schema.hpp"

namespace maa {
namespace task_queue {

/// 可运行时段（本地分钟数，0..1439）。has=false 表示不限时段。
struct Window
{
    bool has = false;
    int from_min = 0;
    int to_min = 0;
    bool cross_midnight = false; ///< to_min < from_min 时 true
};

inline bool window_open(const Window& w, int now_min)
{
    if (!w.has) {
        return true;
    }
    if (now_min < 0 || now_min > 1439) {
        return false;
    }
    if (w.cross_midnight) {
        return now_min >= w.from_min || now_min <= w.to_min;
    }
    return now_min >= w.from_min && now_min <= w.to_min;
}

/// "HH:MM"（严格 5 字符）→ 自 00:00 起的分钟数。
inline bool parse_hhmm(const std::string& s, int& out_min)
{
    if (s.size() != 5 || s[2] != ':') {
        return false;
    }
    for (size_t i = 0; i < s.size(); i++) {
        if (i == 2) {
            continue;
        }
        if (s[i] < '0' || s[i] > '9') {
            return false;
        }
    }
    const int hour = (s[0] - '0') * 10 + (s[1] - '0');
    const int minute = (s[3] - '0') * 10 + (s[4] - '0');
    if (hour > 23 || minute > 59) {
        return false;
    }
    out_min = hour * 60 + minute;
    return true;
}

enum class TimerKind { Period, Refill, Backoff, At };

inline const char* timer_kind_name(TimerKind k)
{
    switch (k) {
    case TimerKind::Period: return "period";
    case TimerKind::Refill: return "refill";
    case TimerKind::Backoff: return "backoff";
    case TimerKind::At: return "at";
    }
    return "unknown";
}

struct Timer
{
    std::string unit_id;
    TimerKind kind = TimerKind::Period;
    std::int64_t next_due_ms = 0;
};

/// 一个活动单元（总纲 units[] 的一项）。
struct Unit
{
    std::string id, kind, ref;
    std::int64_t priority = 100;
    bool always_last = false;

    Window window;
    std::int64_t every_min = 30;
    std::int64_t max_runs = 1;      ///< 当天成功几次算完成（游戏内次数上限）
    std::int64_t max_attempts = 3;  ///< 单次机会最多试几次；用完即「终止这次演习」
    std::int64_t preserve = 0;      ///< 保留次数下限：游戏内 remain <= preserve 时不开跑
    std::int64_t refill_min = 0;
    std::vector<std::int64_t> backoff_ms;
    std::string home;
    bool gate_compiled = false;

    std::string proposal_sha;
    std::int64_t timeout_ms = 120000;
    mjson::Value snapshot = mjson::Value::object(); ///< 原样透传给执行器
};

struct Manifest
{
    int schema = 1;
    std::string id, home;
    std::int64_t backoff_default_ms = 0;
    std::vector<Unit> units;
};

namespace detail {

inline bool json_int(const mjson::Value* value, std::int64_t& out)
{
    if (!value || !value->is_number()) {
        return false;
    }
    const double raw = value->as_double();
    const std::int64_t whole = static_cast<std::int64_t>(raw);
    if (static_cast<double>(whole) != raw) {
        return false;
    }
    out = whole;
    return true;
}

/// 读 unit 的 when 段（可缺省，缺省全用默认值）。
inline bool parse_when(const mjson::Value& when, const std::string& prefix,
                       Unit& out, std::string& err)
{
    if (!when.is_object()) {
        err = prefix + ".when 必须是对象";
        return false;
    }

    if (const mjson::Value* wv = when.find("window")) {
        if (!wv->is_array() || wv->items().size() != 2
            || !wv->items()[0].is_string() || !wv->items()[1].is_string()) {
            err = prefix + ".when.window 必须是 [\"HH:MM\",\"HH:MM\"]";
            return false;
        }
        if (!parse_hhmm(wv->items()[0].as_string(), out.window.from_min)
            || !parse_hhmm(wv->items()[1].as_string(), out.window.to_min)) {
            err = prefix + ".when.window 的起止必须是 HH:MM";
            return false;
        }
        out.window.has = true;
        out.window.cross_midnight = out.window.to_min < out.window.from_min;
    }

    if (const mjson::Value* v = when.find("every_min")) {
        if (!json_int(v, out.every_min) || out.every_min < 1) {
            err = prefix + ".when.every_min 必须是正整数";
            return false;
        }
    }
    if (const mjson::Value* v = when.find("max_runs")) {
        if (!json_int(v, out.max_runs) || out.max_runs < 1) {
            err = prefix + ".when.max_runs 必须是正整数";
            return false;
        }
    }
    if (const mjson::Value* v = when.find("max_attempts")) {
        if (!json_int(v, out.max_attempts) || out.max_attempts < 1) {
            err = prefix + ".when.max_attempts 必须是正整数";
            return false;
        }
    }
    if (const mjson::Value* v = when.find("refill_min")) {
        if (!json_int(v, out.refill_min) || out.refill_min < 0) {
            err = prefix + ".when.refill_min 必须是非负整数";
            return false;
        }
    }
    if (const mjson::Value* v = when.find("backoff_ms")) {
        if (!v->is_array()) {
            err = prefix + ".when.backoff_ms 必须是数组";
            return false;
        }
        out.backoff_ms.clear();
        for (const mjson::Value& item : v->items()) {
            std::int64_t delay = 0;
            if (!json_int(&item, delay) || delay < 0) {
                err = prefix + ".when.backoff_ms 元素必须是非负整数";
                return false;
            }
            out.backoff_ms.push_back(delay);
        }
    }
    if (const mjson::Value* v = when.find("home")) {
        if (!v->is_string()) {
            err = prefix + ".when.home 必须是字符串";
            return false;
        }
        out.home = v->as_string();
    }
    if (const mjson::Value* v = when.find("preserve")) {
        if (!json_int(v, out.preserve) || out.preserve < 0) {
            err = prefix + ".when.preserve 必须是非负整数";
            return false;
        }
    }
    if (const mjson::Value* v = when.find("gate")) {
        if (!v->is_string()) {
            err = prefix + ".when.gate 必须是字符串";
            return false;
        }
        const std::string gate = v->as_string();
        if (gate == "compiled") {
            out.gate_compiled = true;
        }
        else if (gate == "none") {
            out.gate_compiled = false;
        }
        else {
            err = prefix + ".when.gate 只能是 compiled / none";
            return false;
        }
    }
    return true;
}

/// 读 unit 的 snapshot 段（可缺省）。除 proposal_sha / timeout_ms 外原样保留。
inline bool parse_snapshot(const mjson::Value& snapshot, const std::string& prefix,
                           Unit& out, std::string& err)
{
    if (!snapshot.is_object()) {
        err = prefix + ".snapshot 必须是对象";
        return false;
    }
    if (const mjson::Value* v = snapshot.find("proposal_sha")) {
        if (!v->is_string()) {
            err = prefix + ".snapshot.proposal_sha 必须是字符串";
            return false;
        }
        out.proposal_sha = v->as_string();
    }
    if (const mjson::Value* v = snapshot.find("timeout_ms")) {
        if (!json_int(v, out.timeout_ms) || out.timeout_ms < 1) {
            err = prefix + ".snapshot.timeout_ms 必须是正整数";
            return false;
        }
    }
    out.snapshot = snapshot; ///< 原样透传（expect_outcome / recorder / watch ...）
    return true;
}

inline bool parse_unit(const mjson::Value& value, size_t index, Unit& out, std::string& err)
{
    const std::string prefix = "units[" + std::to_string(index) + "]";
    if (!value.is_object()) {
        err = prefix + " 不是对象";
        return false;
    }

    const mjson::Value* id = value.find("id");
    if (!id || !id->is_string() || id->as_string().empty()) {
        err = prefix + ".id 必须是非空字符串";
        return false;
    }
    out.id = id->as_string();

    const mjson::Value* kind = value.find("kind");
    if (!kind || !kind->is_string()) {
        err = prefix + ".kind 必须是字符串";
        return false;
    }
    out.kind = kind->as_string();
    if (out.kind != "task" && out.kind != "goto" && out.kind != "plan") {
        err = prefix + ".kind 只能是 task / goto / plan";
        return false;
    }

    const mjson::Value* ref = value.find("ref");
    if (!ref || !ref->is_string() || ref->as_string().empty()) {
        err = prefix + ".ref 必须是非空字符串";
        return false;
    }
    out.ref = ref->as_string();

    if (const mjson::Value* v = value.find("priority")) {
        if (!json_int(v, out.priority)) {
            err = prefix + ".priority 必须是整数";
            return false;
        }
    }
    if (const mjson::Value* v = value.find("always_last")) {
        if (!v->is_bool()) {
            err = prefix + ".always_last 必须是布尔";
            return false;
        }
        out.always_last = v->as_bool();
    }

    if (const mjson::Value* when = value.find("when")) {
        if (!parse_when(*when, prefix, out, err)) {
            return false;
        }
    }
    if (const mjson::Value* snapshot = value.find("snapshot")) {
        if (!parse_snapshot(*snapshot, prefix, out, err)) {
            return false;
        }
    }
    return true;
}

inline std::tm local_tm_from_ms(std::int64_t now_ms)
{
    std::time_t t = static_cast<std::time_t>(now_ms / 1000);
    std::tm tm {};
#if defined(_WIN32)
    localtime_s(&tm, &t);
#else
    localtime_r(&t, &tm);
#endif
    return tm;
}

} // namespace detail

inline bool parse_manifest_text(const std::string& text, Manifest& out, std::string& err)
{
    out = Manifest {};
    mjson::Value doc;
    std::string parse_err;
    if (!mjson::Value::parse(text, doc, parse_err)) {
        err = "总纲不是合法 JSON: " + parse_err;
        return false;
    }
    if (!doc.is_object()) {
        err = "总纲顶层必须是 JSON 对象";
        return false;
    }

    std::int64_t schema = 0;
    const mjson::Value* schema_value = doc.find("schema");
    if (!schema_value || !detail::json_int(schema_value, schema) || schema != 1) {
        err = "schema 必须是 1";
        return false;
    }
    out.schema = 1;

    const mjson::Value* id = doc.find("id");
    if (!id || !id->is_string() || id->as_string().empty()) {
        err = "id 必须是非空字符串";
        return false;
    }
    out.id = id->as_string();

    if (const mjson::Value* v = doc.find("home")) {
        if (!v->is_string()) {
            err = "home 必须是字符串";
            return false;
        }
        out.home = v->as_string();
    }
    if (const mjson::Value* v = doc.find("backoff_default_ms")) {
        if (!detail::json_int(v, out.backoff_default_ms) || out.backoff_default_ms < 0) {
            err = "backoff_default_ms 必须是非负整数";
            return false;
        }
    }

    const mjson::Value* units = doc.find("units");
    if (!units || !units->is_array() || units->items().empty()) {
        err = "units 必须是非空数组";
        return false;
    }

    std::map<std::string, int> seen;
    out.units.clear();
    for (size_t index = 0; index < units->items().size(); index++) {
        Unit unit;
        if (!detail::parse_unit(units->items()[index], index, unit, err)) {
            return false;
        }
        if (!seen.emplace(unit.id, 1).second) {
            err = "unit id 重复: " + unit.id;
            return false;
        }
        out.units.push_back(std::move(unit));
    }
    return true;
}

inline bool parse_manifest(const std::filesystem::path& path, Manifest& out, std::string& err)
{
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        err = "总纲不可读: " + path.string();
        return false;
    }
    const std::string text { std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>() };
    return parse_manifest_text(text, out, err);
}

class TimerSet
{
public:
    void reload(const Manifest& m, std::int64_t now_ms)
    {
        timers_.clear();
        units_.clear();
        backoff_default_ms_ = m.backoff_default_ms;
        for (const Unit& unit : m.units) {
            units_[unit.id] = unit;
            timers_.push_back(Timer { unit.id, TimerKind::Period, now_ms });
            if (unit.refill_min > 0) {
                timers_.push_back(Timer { unit.id, TimerKind::Refill, now_ms });
            }
        }
    }

    std::vector<std::string> collect_due(std::int64_t now_ms)
    {
        std::vector<std::pair<std::int64_t, std::string>> due;
        for (const Timer& timer : timers_) {
            if (timer.next_due_ms <= now_ms) {
                due.emplace_back(timer.next_due_ms, timer.unit_id);
            }
        }
        std::sort(due.begin(), due.end());
        std::vector<std::string> out;
        for (const auto& entry : due) {
            if (std::find(out.begin(), out.end(), entry.second) == out.end()) {
                out.push_back(entry.second);
            }
        }
        return out;
    }

    void advance(const std::string& unit_id, TimerKind k, std::int64_t now_ms, int attempt)
    {
        if (k == TimerKind::At) {
            drop(unit_id);
            return;
        }
        const Unit* unit = find_unit(unit_id);
        if (!unit) {
            return;
        }
        std::int64_t delay = 0;
        if (k == TimerKind::Period) {
            delay = unit->every_min * 60000;
        }
        else if (k == TimerKind::Refill) {
            delay = unit->refill_min * 60000;
        }
        else {
            if (unit->backoff_ms.empty()) {
                delay = backoff_default_ms_;
            }
            else {
                const size_t index = attempt < 0
                    ? 0
                    : std::min<size_t>(static_cast<size_t>(attempt), unit->backoff_ms.size() - 1);
                delay = unit->backoff_ms[index];
            }
        }
        for (Timer& timer : timers_) {
            if (timer.unit_id == unit_id && timer.kind == k) {
                timer.next_due_ms = now_ms + delay;
                return;
            }
        }
        if (k == TimerKind::Backoff) {
            timers_.push_back(Timer { unit_id, TimerKind::Backoff, now_ms + delay });
        }
    }

    void drop(const std::string& unit_id)
    {
        timers_.erase(
            std::remove_if(timers_.begin(), timers_.end(),
                [&](const Timer& timer) { return timer.unit_id == unit_id; }),
            timers_.end());
        units_.erase(unit_id);
    }

    size_t size() const { return timers_.size(); }

    void snapshot(mjson::Value& out) const
    {
        mjson::Value timers = mjson::Value::array();
        for (const Timer& timer : timers_) {
            mjson::Value row = mjson::Value::object();
            row.set("unit_id", timer.unit_id);
            row.set("kind", timer_kind_name(timer.kind));
            row.set("next_due_ms", timer.next_due_ms);
            timers.push_back(std::move(row));
        }
        out = mjson::Value::object();
        out.set("schema", 1);
        out.set("timers", std::move(timers));
    }

private:
    const Unit* find_unit(const std::string& unit_id) const
    {
        auto it = units_.find(unit_id);
        return it == units_.end() ? nullptr : &it->second;
    }

    std::vector<Timer> timers_;
    std::map<std::string, Unit> units_;
    std::int64_t backoff_default_ms_ = 0;
};

struct Item
{
    std::string unit_id;
    std::int64_t due_ms = 0;
};

class Queue
{
public:
    void push(Item it) { items_.push_back(std::move(it)); }

    bool pop(Item& out)
    {
        if (items_.empty()) {
            return false;
        }
        out = std::move(items_.front());
        items_.pop_front();
        return true;
    }

    bool peek(Item& out) const
    {
        if (items_.empty()) {
            return false;
        }
        out = items_.front();
        return true;
    }

    size_t size() const { return items_.size(); }

    bool remove(const std::string& unit_id)
    {
        for (auto it = items_.begin(); it != items_.end(); ++it) {
            if (it->unit_id == unit_id) {
                items_.erase(it);
                return true;
            }
        }
        return false;
    }

    void clear() { items_.clear(); }

    void snapshot(mjson::Value& out) const
    {
        mjson::Value rows = mjson::Value::array();
        for (const Item& item : items_) {
            mjson::Value row = mjson::Value::object();
            row.set("unit_id", item.unit_id);
            row.set("due_ms", item.due_ms);
            rows.push_back(std::move(row));
        }
        out = mjson::Value::object();
        out.set("schema", 1);
        out.set("items", std::move(rows));
    }

    bool save(const std::filesystem::path& path, std::string& err) const
    {
        mjson::Value doc;
        snapshot(doc);
        std::error_code ec;
        if (path.has_parent_path()) {
            std::filesystem::create_directories(path.parent_path(), ec);
            if (ec) {
                err = "无法创建队列目录: " + path.parent_path().string();
                return false;
            }
        }
        std::ofstream file(path, std::ios::binary | std::ios::trunc);
        if (!file) {
            err = "无法写入队列: " + path.string();
            return false;
        }
        file << doc.dump() << "\n";
        file.flush();
        if (!file) {
            err = "写队列失败: " + path.string();
            return false;
        }
        return true;
    }

    bool load(const std::filesystem::path& path, std::string& err)
    {
        items_.clear();
        std::error_code ec;
        if (!std::filesystem::exists(path, ec)) {
            return true; ///< 文件不存在视为空队列
        }
        std::ifstream file(path, std::ios::binary);
        if (!file) {
            err = "队列不可读: " + path.string();
            return false;
        }
        const std::string text { std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>() };
        if (text.empty()) {
            return true;
        }
        mjson::Value doc;
        std::string parse_err;
        if (!mjson::Value::parse(text, doc, parse_err) || !doc.is_object()) {
            err = "队列损坏: " + path.string() + " (" + parse_err + ")";
            return false;
        }
        std::int64_t schema = 0;
        const mjson::Value* schema_value = doc.find("schema");
        if (!schema_value || !detail::json_int(schema_value, schema) || schema != 1) {
            err = "队列 schema 必须是 1: " + path.string();
            return false;
        }
        const mjson::Value* rows = doc.find("items");
        if (!rows || !rows->is_array()) {
            err = "队列结构非法: " + path.string();
            return false;
        }
        for (const mjson::Value& row : rows->items()) {
            if (!row.is_object()) {
                err = "队列条目不是对象: " + path.string();
                items_.clear();
                return false;
            }
            const mjson::Value* unit_id = row.find("unit_id");
            if (!unit_id || !unit_id->is_string() || unit_id->as_string().empty()) {
                err = "队列条目缺 unit_id: " + path.string();
                items_.clear();
                return false;
            }
            Item item;
            item.unit_id = unit_id->as_string();
            if (const mjson::Value* due = row.find("due_ms")) {
                detail::json_int(due, item.due_ms);
            }
            items_.push_back(std::move(item));
        }
        return true;
    }

private:
    std::deque<Item> items_;
};

/// 当天该 unit 的运行统计（由执行器维护，跨 tick 持久化到 queue-state）。
struct Stats
{
    int successes = 0;            ///< 当天成功次数
    int attempts = 0;             ///< 当天总尝试次数
    int consecutive_failures = 0; ///< 连续失败次数（成功即清零）
};

/// 游戏内剩余次数（执行器每 tick 用 OCR 读，-1 表示未读到）。
struct Quota
{
    int remain = -1; ///< 演习次数分子（分母恒 10，ALAS 也只读分子）
    int cap = 10;    ///< 分母；仅用于诊断
};

struct Verdict
{
    bool run = false;
    std::string reason; ///< outside_window / quota_preserved / abandoned /
                        ///< not_compiled / stale
};

/// 本地时刻自 00:00 起的分钟数（0..1439）。
inline int now_minutes_of_day(std::int64_t now_ms)
{
    const std::tm tm = detail::local_tm_from_ms(now_ms);
    return tm.tm_hour * 60 + tm.tm_min;
}

/// 本地日期 YYYY-MM-DD（台账按本地自然日滚动）。
inline std::string local_date()
{
    const std::tm tm = detail::local_tm_from_ms(static_cast<std::int64_t>(std::time(nullptr)) * 1000);
    char buf[16];
    std::snprintf(buf, sizeof(buf), "%04d-%02d-%02d", tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday);
    return std::string(buf);
}

/// 当日该 unit 是否有「成功」记录（只认 index 0）。
inline bool done_today(
    const plan::LedgerEntries& ledger,
    const std::string& manifest_id,
    const std::string& unit_id)
{
    const std::string key = plan::ledger_key(local_date(), manifest_id, 0, unit_id);
    return ledger.find(key) != ledger.end();
}

/// 跨 manifest 查「成功」记录：date 前缀 + "|0|<unit_id>" 后缀。
inline bool ledger_done_any_manifest(
    const plan::LedgerEntries& ledger,
    const std::string& unit_id,
    size_t index = 0)
{
    const std::string prefix = local_date() + "|";
    const std::string suffix = "|" + std::to_string(index) + "|" + unit_id;
    for (const auto& entry : ledger) {
        const std::string& key = entry.first;
        if (key.size() >= prefix.size() + suffix.size()
            && key.compare(0, prefix.size(), prefix) == 0
            && key.compare(key.size() - suffix.size(), suffix.size(), suffix) == 0) {
            return true;
        }
    }
    return false;
}

/**
 * 出队守卫（纯函数）。求值顺序，先命中先返回：
 *   1 outside_window     窗口外
 *   2 quota_preserved    游戏内剩余次数 <= preserve（照 ALAS 语义，留次数冲军衔）
 *   3 quota_exhausted    游戏内剩余次数 <= 0（读到了，且真没了）
 *   4 abandoned          连续脚本失败 >= max_attempts → 本次演习终止
 *   5 not_compiled       gate=compiled 但任务未编译
 *   6 stale              快照 sha 与本机 proposal 不符
 *   7 run=true
 *
 * 注意：这里没有「尝试次数减法」。ALAS 的做法是每轮重新 OCR 读 remain，
 * 不做额度推算（次数会随时间恢复，减法必然错）。quota 读不到（-1）时
 * 两道 quota 门都跳过，交给调用方决定是否 fail-closed。
 */
inline Verdict should_run(
    const Unit& u,
    const plan::LedgerEntries& ledger,  ///< 保留形参：台账仍由执行器写入/读取，
                                        ///< 当前判定不依赖它（次数以游戏 OCR 为准）
    const Stats& stats,
    const Quota& quota,
    std::int64_t now_ms,
    bool compiled,
    const std::string& current_sha)
{
    Verdict verdict;
    (void)ledger; ///< 判定不查台账（见上方注释）
    if (!window_open(u.window, now_minutes_of_day(now_ms))) {
        verdict.reason = "outside_window";
        return verdict;
    }
    if (quota.remain >= 0) {
        if (quota.remain <= 0) {
            verdict.reason = "quota_exhausted";
            return verdict;
        }
        if (static_cast<std::int64_t>(quota.remain) <= u.preserve) {
            verdict.reason = "quota_preserved";
            return verdict;
        }
    }
    if (stats.consecutive_failures >= u.max_attempts) {
        verdict.reason = "abandoned";
        return verdict;
    }
    if (u.gate_compiled && !compiled) {
        verdict.reason = "not_compiled";
        return verdict;
    }
    if (!u.proposal_sha.empty() && current_sha != u.proposal_sha) {
        verdict.reason = "stale";
        return verdict;
    }
    verdict.run = true;
    return verdict;
}

} // namespace task_queue
} // namespace maa
