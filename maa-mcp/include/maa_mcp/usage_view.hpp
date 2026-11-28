/**
 * @file usage_view.hpp
 * @brief Pure, device-free view over the JIT-6 high-frequency usage table
 *        (maa-alas/usage/frequent-tasks.json).
 *
 * Only depends on json.hpp and the standard library: no Session, no MaaFramework,
 * no filesystem, no clock. The MCP tool `maa_usage` does the disk I/O (through
 * JsonCache) and then calls the helpers here; tests/usage_view_test.cpp calls the
 * *same* helpers with in-memory fixtures. Keeping the projection logic here (and
 * not inline in progressive.cpp) is what makes the view reproducible in CI with
 * the emulator offline.
 *
 * Design notes:
 *   - The on-disk file is already sorted by (count desc, id asc). `select_top`
 *     NEVER reorders: it only truncates to the first `top` rows and optionally
 *     drops `blocked` rows.
 *   - `to_json` is the safety boundary: a `blocked` entry's `call` is ALWAYS
 *     replaced with kBlockedCallPlaceholder, so the tool never emits a callable
 *     command for a forbidden (mail/purchase) item even if the file was edited.
 */
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "maa_mcp/json.hpp"

namespace maa {
namespace usage_view {

/// Replaces a blocked entry's `call`. Kept here (not only in the data file) so
/// the read-only view is defence-in-depth: a hand-edited table still cannot
/// turn a forbidden item into a copy-pasteable invocation.
inline constexpr const char* kBlockedCallPlaceholder = "（禁止调用，仅统计）";

/// Which section of the table the caller wants to see.
enum class UsageFilter
{
    All,   ///< both entries and plans
    Tasks, ///< entries only
    Plans  ///< plans only
};

/// One row of `entries[]` (a high-frequency task call).
struct UsageEntry
{
    int rank = 0;
    std::string id;
    std::string kind;
    int64_t count = 0;
    double share = 0.0;
    std::string purpose;
    std::string call;
    bool compiled = false;
    bool blocked = false;
    std::string blocked_reason;
};

/// One row of `plans.items[]` (plans have no trace frequency, listed by dir).
struct UsagePlan
{
    std::string id;
    std::string title;
    int steps = 0;
    std::string call;
};

namespace detail {

inline std::string get_string(const mjson::Value& obj, const char* key)
{
    const mjson::Value* v = obj.find(key);
    return v ? v->as_string() : std::string();
}

inline int get_int(const mjson::Value& obj, const char* key)
{
    const mjson::Value* v = obj.find(key);
    return v ? v->as_int() : 0;
}

inline double get_double(const mjson::Value& obj, const char* key)
{
    const mjson::Value* v = obj.find(key);
    return v ? v->as_double() : 0.0;
}

inline bool get_bool(const mjson::Value& obj, const char* key)
{
    const mjson::Value* v = obj.find(key);
    return v ? v->as_bool() : false;
}

} // namespace detail

/**
 * Parse `root.entries` into `out`.
 *  - returns false (and fills `err`) when `entries` is missing / not an array;
 *  - a single row missing `id` or `count` is skipped and counted in `*skipped`
 *    (when the optional out-param is supplied); the remaining rows still parse;
 *  - `share` is optional (defaults to 0).
 */
inline bool parse_entries(const mjson::Value& root, std::vector<UsageEntry>& out,
                          std::string& err, int* skipped = nullptr)
{
    out.clear();
    if (skipped) {
        *skipped = 0;
    }
    const mjson::Value* entries = root.find("entries");
    if (!entries || !entries->is_array()) {
        err = "entries missing or not an array";
        return false;
    }
    for (const mjson::Value& item : entries->items()) {
        const mjson::Value* idv = item.find("id");
        const mjson::Value* cnt = item.find("count");
        if (!idv || !idv->is_string() || idv->as_string().empty()
            || !cnt || !cnt->is_number()) {
            if (skipped) {
                ++*skipped; // 跳过并计数
            }
            continue;
        }
        UsageEntry e;
        e.rank = detail::get_int(item, "rank");
        e.id = idv->as_string();
        e.kind = detail::get_string(item, "kind");
        e.count = static_cast<int64_t>(cnt->as_double());
        e.share = detail::get_double(item, "share"); // 缺省 -> 0
        e.purpose = detail::get_string(item, "purpose");
        e.call = detail::get_string(item, "call");
        e.compiled = detail::get_bool(item, "compiled");
        e.blocked = detail::get_bool(item, "blocked");
        e.blocked_reason = detail::get_string(item, "blocked_reason");
        out.push_back(std::move(e));
    }
    err.clear();
    return true;
}

/**
 * Parse `root.plans.items` into `out`.
 *  - returns false (and fills `err`) when `plans` / `plans.items` is missing or
 *    has the wrong type;
 *  - a row missing `id` is skipped and counted in `*skipped` (optional).
 */
inline bool parse_plans(const mjson::Value& root, std::vector<UsagePlan>& out,
                        std::string& err, int* skipped = nullptr)
{
    out.clear();
    if (skipped) {
        *skipped = 0;
    }
    const mjson::Value* plans = root.find("plans");
    if (!plans || !plans->is_object()) {
        err = "plans missing or not an object";
        return false;
    }
    const mjson::Value* items = plans->find("items");
    if (!items || !items->is_array()) {
        err = "plans.items missing or not an array";
        return false;
    }
    for (const mjson::Value& item : items->items()) {
        const mjson::Value* idv = item.find("id");
        if (!idv || !idv->is_string() || idv->as_string().empty()) {
            if (skipped) {
                ++*skipped;
            }
            continue;
        }
        UsagePlan p;
        p.id = idv->as_string();
        p.title = detail::get_string(item, "title");
        p.steps = detail::get_int(item, "steps");
        p.call = detail::get_string(item, "call");
        out.push_back(std::move(p));
    }
    err.clear();
    return true;
}

/**
 * Keep the file's order (already sorted by count desc / id asc): only truncate
 * to the first `top` rows and optionally drop `blocked` rows. NEVER re-sort.
 * `include_blocked=false` removes blocked rows without disturbing the relative
 * order of every other row. When `top` exceeds the row count, all (passing)
 * rows are returned.
 */
inline std::vector<UsageEntry> select_top(const std::vector<UsageEntry>& all, int top,
                                          bool include_blocked)
{
    std::vector<UsageEntry> out;
    if (top <= 0) {
        return out;
    }
    out.reserve(std::min(static_cast<std::size_t>(top), all.size()));
    int considered = 0;
    for (const UsageEntry& e : all) {
        if (considered >= top) {
            break; // 截断：只看文件里前 top 条
        }
        ++considered;
        if (!include_blocked && e.blocked) {
            continue; // blocked 过滤，不重排
        }
        out.push_back(e);
    }
    return out;
}

/// Project selected entries into the output array. `blocked=true` rows have
/// their `call` replaced with kBlockedCallPlaceholder (safety boundary).
inline mjson::Value to_json(const std::vector<UsageEntry>& entries)
{
    mjson::Value arr = mjson::Value::array();
    for (const UsageEntry& e : entries) {
        mjson::Value row = mjson::Value::object();
        row.set("rank", e.rank);
        row.set("id", e.id);
        row.set("kind", e.kind);
        row.set("count", e.count);
        row.set("share", e.share);
        row.set("purpose", e.purpose);
        row.set("call", e.blocked ? std::string(kBlockedCallPlaceholder) : e.call);
        row.set("compiled", e.compiled);
        row.set("blocked", e.blocked);
        row.set("blocked_reason", e.blocked_reason);
        arr.push_back(std::move(row));
    }
    return arr;
}

/// Project plans into the output array: {id, title, steps, call}.
inline mjson::Value to_json(const std::vector<UsagePlan>& plans)
{
    mjson::Value arr = mjson::Value::array();
    for (const UsagePlan& p : plans) {
        mjson::Value row = mjson::Value::object();
        row.set("id", p.id);
        row.set("title", p.title);
        row.set("steps", p.steps);
        row.set("call", p.call);
        arr.push_back(std::move(row));
    }
    return arr;
}

} // namespace usage_view
} // namespace maa
