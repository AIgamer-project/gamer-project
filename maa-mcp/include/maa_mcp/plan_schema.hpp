/**
 * @file plan_schema.hpp
 * @brief 计划（plan v1/v2）的纯校验、容器展开与 once_per_day 台账。
 *
 * 只依赖 json.hpp 与标准库，不包含任何 MaaFramework / Session 代码，
 * 因此 tests/plan_schema_test.cpp 可以在无设备环境下直接编译运行。
 *
 * 语义与 maa-alas/plan.py 对齐：
 *   - 顶层键白名单：id / title / created / entry / steps
 *   - step 键白名单：kind / ref / optional / on_fail / expect_outcome / repeat / once_per_day
 *   - entry / goto ref 必须存在于 graph/pages.json
 *   - task ref 必须是 alas_nav_tasks.json 的已编译成员
 *   - 禁止项不再写死：从 maa-alas/config/safety.json 读（经 Context.safety 注入；
 *     未注入时回退默认路径），语义与 maa-alas/safety.py 对齐
 *   - expect_outcome ∈ {reached, claimed, empty}
 *   - 多计划容器同时兼容 {"plans": [plan, ...]} 与 {"plans": {id: plan}}
 */

#pragma once

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include "maa_mcp/json.hpp"
#include "maa_mcp/safety_policy.hpp"

namespace maa {
namespace plan {

/// 一条规范化后的 step（缺省值按 v1 行为补齐）。
struct Step
{
    std::string kind;
    std::string ref;
    bool optional = false;
    std::string on_fail = "stop";
    std::string expect_outcome = "reached";
    int repeat = 1;
    bool once_per_day = false;
};

/// 一个通过校验的 plan。
struct Plan
{
    std::string id;
    std::string title;
    std::string created;
    std::string entry;
    std::vector<Step> steps;
};

/// 校验所需的外部集合（pages.json 与 alas_nav_tasks.json）与安全策略。
struct Context
{
    std::set<std::string> pages;          ///< 已知页（含 alias 目标）
    std::set<std::string> compiled_tasks; ///< 已编译任务 id
    bool require_compiled = true;         ///< M19：task 引用必须是已编译成员

    /// 注入的安全清单。生产由 plan_runner 从 safety.json 加载一次后设置；
    /// 未注入时回退默认路径（见 default_policy）。测试可注入临时清单验证判定变化。
    const safety::SafetyPolicy* safety = nullptr;
};

/// 容器展开后的一项；key 为 {"plans": {id: ...}} 里的键，其余为空。
struct PlanDoc
{
    std::string key;
    mjson::Value value;
};

/// 台账：key = date|plan|step_index|ref，value = 当次 outcome。
using LedgerEntries = std::map<std::string, std::string>;

/// 台账行：outcome + 写入时刻（epoch ms）。ts_ms == 0 表示旧版台账没有记时刻。
struct LedgerRow
{
    std::string outcome;
    std::int64_t ts_ms = 0;
};

/// 带时刻的台账视图（计时器/队列用；outcome-only 的老调用不受影响）。
using LedgerRows = std::map<std::string, LedgerRow>;

/// 写入时刻来源（epoch ms）。抽成函数便于测试与将来注入时钟。
inline std::int64_t ledger_now_ms()
{
    return static_cast<std::int64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch()).count());
}

inline const std::vector<std::string>& top_keys()
{
    static const std::vector<std::string> keys { "id", "title", "created", "entry", "steps" };
    return keys;
}

inline const std::vector<std::string>& step_keys()
{
    static const std::vector<std::string> keys {
        "kind", "ref", "optional", "on_fail", "expect_outcome", "repeat", "once_per_day"
    };
    return keys;
}

inline const std::vector<std::string>& kinds()
{
    static const std::vector<std::string> values { "task", "goto" };
    return values;
}

inline const std::vector<std::string>& on_fails()
{
    static const std::vector<std::string> values { "stop", "skip", "home" };
    return values;
}

inline const std::vector<std::string>& expect_outcomes()
{
    static const std::vector<std::string> values { "reached", "claimed", "empty" };
    return values;
}

inline bool contains(const std::vector<std::string>& values, const std::string& value)
{
    return std::find(values.begin(), values.end(), value) != values.end();
}

inline std::string lower(std::string text)
{
    for (char& c : text) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return text;
}

/**
 * 默认策略：从 cwd 向上找 safety.json（find_repo_root 同口径），进程内缓存一次。
 * 找不到 / 加载失败时写 err 并返回 nullptr，绝不伪造"全部命中"或"空限制"。
 * 调用方（validate_plan 等）据此 fail-closed 并把 err 交给上层决定。
 */
inline const safety::SafetyPolicy* default_policy(std::string& err)
{
    static std::once_flag once;
    static std::optional<safety::SafetyPolicy> cached;
    static std::string cached_err;
    std::call_once(once, [] {
        const std::filesystem::path path = safety::default_safety_path();
        if (path.empty()) {
            cached_err = "无法定位安全清单 safety.json（需从仓库根或其子目录启动），拒绝校验";
            return;
        }
        safety::SafetyPolicy policy;
        std::string load_err;
        if (safety::load_policy_file(path, policy, load_err)) {
            cached = std::move(policy);
        }
        else {
            cached_err = load_err;
        }
    });
    if (!cached) {
        err = cached_err;
        return nullptr;
    }
    return &*cached;
}

/// Context 注入优先；否则回退默认 safety.json。失败写 err 并返回 nullptr。
inline const safety::SafetyPolicy* resolve_safety(const Context& ctx, std::string& err)
{
    return ctx.safety ? ctx.safety : default_policy(err);
}

//
// 首选入口：显式传 SafetyPolicy 引用，纯函数、无隐式读盘。
//
inline bool has_forbidden_token(const std::string& text, const safety::SafetyPolicy& policy)
{
    return policy.has_token(text);
}

inline bool is_forbidden_page(const std::string& name, const safety::SafetyPolicy& policy)
{
    return policy.has_page(name);
}

inline bool is_forbidden_task(const std::string& name, const safety::SafetyPolicy& policy)
{
    return policy.has_task(name);
}

//
// 旧重载（单参数）保持源码兼容：回退默认 safety.json。
// 加载失败时把错误写入可选 err 并返回 false —— 不把"清单不可用"伪装成
// "命中禁止词"（那会让错误信息失真），由调用方检查 err 决定如何处理。
// 严格校验路径请使用带 Context 的 validate_plan：它会在策略不可用时直接失败。
//
inline bool has_forbidden_token(const std::string& text, std::string* err = nullptr)
{
    std::string local_err;
    const safety::SafetyPolicy* policy = default_policy(local_err);
    if (!policy) {
        if (err) {
            *err = local_err;
        }
        return false;
    }
    return has_forbidden_token(text, *policy);
}

inline bool is_forbidden_page(const std::string& name, std::string* err = nullptr)
{
    std::string local_err;
    const safety::SafetyPolicy* policy = default_policy(local_err);
    if (!policy) {
        if (err) {
            *err = local_err;
        }
        return false;
    }
    return is_forbidden_page(name, *policy);
}

inline bool is_forbidden_task(const std::string& name, std::string* err = nullptr)
{
    std::string local_err;
    const safety::SafetyPolicy* policy = default_policy(local_err);
    if (!policy) {
        if (err) {
            *err = local_err;
        }
        return false;
    }
    return is_forbidden_task(name, *policy);
}

/// created 必须是 YYYY-MM-DD（只做格式校验，不校验真实日历）。
inline bool valid_created(const std::string& text)
{
    if (text.size() != 10) {
        return false;
    }
    for (size_t i = 0; i < text.size(); i++) {
        const char c = text[i];
        if (i == 4 || i == 7) {
            if (c != '-') {
                return false;
            }
            continue;
        }
        if (c < '0' || c > '9') {
            return false;
        }
    }
    return true;
}

/// 从 pages.json 文档中收集页名（含 alias_of 目标）。
inline std::set<std::string> pages_from_document(const mjson::Value& doc)
{
    std::set<std::string> pages;
    const mjson::Value* table = doc.find("pages");
    if (!table || !table->is_object()) {
        return pages;
    }
    for (const auto& member : table->members()) {
        pages.insert(member.first);
        if (member.second.is_object()) {
            if (const mjson::Value* alias = member.second.find("alias_of")) {
                if (alias->is_string() && !alias->as_string().empty()) {
                    pages.insert(alias->as_string());
                }
            }
        }
    }
    return pages;
}

/// alas_nav_tasks.json 是 {task_id: node} 对象，键即已编译成员。
inline std::set<std::string> compiled_from_document(const mjson::Value& doc)
{
    std::set<std::string> ids;
    if (!doc.is_object()) {
        return ids;
    }
    for (const auto& member : doc.members()) {
        ids.insert(member.first);
    }
    return ids;
}

/// 扫描 proposal 的结构字段是否含禁词（node / expect / expect_node / expect_any /
/// exit / empty_check）；不扫 evidence，避免 claimed 之类误伤。
inline bool scan_proposal_forbidden(
    const mjson::Value& proposal, const safety::SafetyPolicy& policy, std::string& hit)
{
    if (!proposal.is_object()) {
        return false;
    }
    auto take_string = [&](const mjson::Value& value) -> bool {
        if (value.is_string() && has_forbidden_token(value.as_string(), policy)) {
            hit = value.as_string();
            return true;
        }
        return false;
    };
    auto scan_keys = [&](const mjson::Value& step) -> bool {
        if (!step.is_object()) {
            return false;
        }
        for (const char* key : { "node", "expect", "expect_node" }) {
            if (const mjson::Value* value = step.find(key)) {
                if (take_string(*value)) {
                    return true;
                }
            }
        }
        if (const mjson::Value* any = step.find("expect_any")) {
            if (any->is_array()) {
                for (const mjson::Value& item : any->items()) {
                    if (take_string(item)) {
                        return true;
                    }
                }
            }
        }
        return false;
    };

    if (const mjson::Value* steps = proposal.find("steps")) {
        if (steps->is_array()) {
            for (const mjson::Value& step : steps->items()) {
                if (scan_keys(step)) {
                    return true;
                }
            }
        }
    }
    if (const mjson::Value* exit_steps = proposal.find("exit")) {
        if (exit_steps->is_array()) {
            for (const mjson::Value& step : exit_steps->items()) {
                if (scan_keys(step)) {
                    return true;
                }
            }
        }
    }
    if (const mjson::Value* empty = proposal.find("empty_check")) {
        if (empty->is_array()) {
            for (const mjson::Value& item : empty->items()) {
                if (take_string(item)) {
                    return true;
                }
            }
        }
    }
    return false;
}

/// 旧重载（无 policy）：回退默认 safety.json；加载失败写可选 err 并返回 false。
inline bool scan_proposal_forbidden(
    const mjson::Value& proposal, std::string& hit, std::string* err = nullptr)
{
    std::string local_err;
    const safety::SafetyPolicy* policy = default_policy(local_err);
    if (!policy) {
        if (err) {
            *err = local_err;
        }
        return false;
    }
    return scan_proposal_forbidden(proposal, *policy, hit);
}

/// 规范化单条 step；失败返回 false 并写 err。
inline bool normalize_step(const mjson::Value& step, size_t index, Step& out, std::string& err)
{
    const std::string prefix = "steps[" + std::to_string(index) + "]";
    if (!step.is_object()) {
        err = prefix + " 不是对象";
        return false;
    }
    for (const auto& member : step.members()) {
        if (!contains(step_keys(), member.first)) {
            err = prefix + " 含未知键: " + member.first;
            return false;
        }
    }

    const mjson::Value* kind = step.find("kind");
    if (!kind || !kind->is_string() || !contains(kinds(), kind->as_string())) {
        err = prefix + ".kind 必须是 task/goto";
        return false;
    }
    const mjson::Value* ref = step.find("ref");
    if (!ref || !ref->is_string() || ref->as_string().empty()) {
        err = prefix + ".ref 必须是非空字符串";
        return false;
    }

    // 布尔陷阱：optional / once_per_day 必须是真正的布尔，字符串 "false" 也拒绝。
    out.optional = false;
    if (const mjson::Value* value = step.find("optional")) {
        if (!value->is_bool()) {
            err = prefix + ".optional 必须是布尔（true/false）";
            return false;
        }
        out.optional = value->as_bool();
    }

    out.on_fail = "stop";
    if (const mjson::Value* value = step.find("on_fail")) {
        if (!value->is_string() || !contains(on_fails(), value->as_string())) {
            err = prefix + ".on_fail 必须是 stop/skip/home";
            return false;
        }
        out.on_fail = value->as_string();
    }

    out.expect_outcome = "reached";
    if (const mjson::Value* value = step.find("expect_outcome")) {
        if (!value->is_string() || !contains(expect_outcomes(), value->as_string())) {
            err = prefix + ".expect_outcome 必须是 reached/claimed/empty";
            return false;
        }
        out.expect_outcome = value->as_string();
    }

    // repeat 是整数 1..5；bool 在 JSON 里是独立类型，这里不会被当成数字。
    out.repeat = 1;
    if (const mjson::Value* value = step.find("repeat")) {
        if (!value->is_number()) {
            err = prefix + ".repeat 必须是整数 1..5";
            return false;
        }
        const double raw = value->as_double();
        const int count = value->as_int();
        if (raw != static_cast<double>(count) || count < 1 || count > 5) {
            err = prefix + ".repeat 必须是整数 1..5";
            return false;
        }
        out.repeat = count;
    }

    out.once_per_day = false;
    if (const mjson::Value* value = step.find("once_per_day")) {
        if (!value->is_bool()) {
            err = prefix + ".once_per_day 必须是布尔（true/false）";
            return false;
        }
        out.once_per_day = value->as_bool();
    }

    out.kind = kind->as_string();
    out.ref = ref->as_string();
    return true;
}

/**
 * 校验单个 plan；fallback_id 用于 {"plans": {id: plan}} 容器里 plan 未写 id 的情况。
 * 失败返回 false 并写 err（与 plan.py 的 PlanError 语义一致）。
 */
inline bool validate_plan(
    const mjson::Value& plan,
    const Context& ctx,
    Plan& out,
    std::string& err,
    const std::string& fallback_id = std::string())
{
    // 策略不可用即 fail-closed：交给上层 err，不做任何放行/伪造命中。
    const safety::SafetyPolicy* policy = resolve_safety(ctx, err);
    if (!policy) {
        return false;
    }
    if (!plan.is_object()) {
        err = "plan 顶层必须是 JSON 对象";
        return false;
    }
    for (const auto& member : plan.members()) {
        if (!contains(top_keys(), member.first)) {
            err = "plan 含未知键: " + member.first;
            return false;
        }
    }

    const mjson::Value* id = plan.find("id");
    if (id && !id->is_string()) {
        err = "id 必须是非空字符串";
        return false;
    }
    out.id = id && id->is_string() ? id->as_string() : fallback_id;
    if (out.id.empty()) {
        err = "id 必须是非空字符串";
        return false;
    }
    if (has_forbidden_token(out.id, *policy)) {
        err = "id 含禁止词: " + out.id;
        return false;
    }

    const mjson::Value* title = plan.find("title");
    if (!title || !title->is_string() || title->as_string().empty()) {
        err = "title 必须是非空字符串";
        return false;
    }
    out.title = title->as_string();

    const mjson::Value* created = plan.find("created");
    if (!created || !created->is_string() || !valid_created(created->as_string())) {
        err = "created 必须是 YYYY-MM-DD 格式";
        return false;
    }
    out.created = created->as_string();

    const mjson::Value* entry = plan.find("entry");
    if (!entry || !entry->is_string() || entry->as_string().empty()) {
        err = "entry 必须是非空字符串";
        return false;
    }
    out.entry = entry->as_string();
    if (ctx.pages.find(out.entry) == ctx.pages.end()) {
        err = "entry 不是已知页: " + out.entry;
        return false;
    }
    if (is_forbidden_page(out.entry, *policy)) {
        err = "entry 是被点名禁止的页: " + out.entry;
        return false;
    }
    if (has_forbidden_token(out.entry, *policy)) {
        err = "entry 含禁止词: " + out.entry;
        return false;
    }

    const mjson::Value* steps = plan.find("steps");
    if (!steps || !steps->is_array() || steps->items().empty()) {
        err = "steps 必须是非空数组";
        return false;
    }

    out.steps.clear();
    for (size_t index = 0; index < steps->items().size(); index++) {
        Step step;
        if (!normalize_step(steps->items()[index], index, step, err)) {
            return false;
        }
        const std::string prefix = "steps[" + std::to_string(index) + "]";
        if (has_forbidden_token(step.ref, *policy)) {
            err = prefix + ".ref 含禁止词: " + step.ref;
            return false;
        }
        if (is_forbidden_task(step.ref, *policy) || is_forbidden_page(step.ref, *policy)) {
            err = prefix + ".ref 是被点名禁止的引用: " + step.ref;
            return false;
        }
        if (step.kind == "task") {
            if (step.ref.rfind("TASK_", 0) != 0) {
                err = prefix + " task 引用必须以 TASK_ 开头: " + step.ref;
                return false;
            }
            if (ctx.require_compiled && ctx.compiled_tasks.find(step.ref) == ctx.compiled_tasks.end()) {
                err = prefix + " 任务未在 alas_nav_tasks.json 中编译: " + step.ref;
                return false;
            }
        }
        else {
            if (ctx.pages.find(step.ref) == ctx.pages.end()) {
                err = prefix + " 未知的 page 引用: " + step.ref;
                return false;
            }
        }
        out.steps.push_back(std::move(step));
    }
    return true;
}

/**
 * 展开计划文档：
 *   - 单计划对象（有 steps）→ 一项
 *   - {"plans": [plan, ...]} → 每项
 *   - {"plans": {id: plan}}  → 每项，key 为容器键
 * 其余形态返回 false。
 */
inline bool explode_plan_document(
    const mjson::Value& doc,
    std::vector<PlanDoc>& out,
    std::string& err)
{
    out.clear();
    if (!doc.is_object()) {
        err = "plan 文档顶层必须是 JSON 对象";
        return false;
    }
    const mjson::Value* plans = doc.find("plans");
    if (!plans) {
        out.push_back(PlanDoc { std::string(), doc });
        return true;
    }

    // 容器只允许 schema + plans，避免把拼错的字段当计划静默忽略。
    for (const auto& member : doc.members()) {
        if (member.first != "schema" && member.first != "plans") {
            err = "plan 容器含未知键: " + member.first;
            return false;
        }
    }

    if (plans->is_array()) {
        if (plans->items().empty()) {
            err = "plans 数组不能为空";
            return false;
        }
        for (const mjson::Value& item : plans->items()) {
            out.push_back(PlanDoc { std::string(), item });
        }
        return true;
    }
    if (plans->is_object()) {
        if (plans->members().empty()) {
            err = "plans 对象不能为空";
            return false;
        }
        for (const auto& member : plans->members()) {
            out.push_back(PlanDoc { member.first, member.second });
        }
        return true;
    }
    err = "plans 必须是数组或对象";
    return false;
}

/// 台账键 = date|plan|step_index|ref（step_index 从 0 开始，与 plan.py 一致）。
inline std::string ledger_key(
    const std::string& date,
    const std::string& plan_id,
    size_t index,
    const std::string& ref)
{
    return date + "|" + plan_id + "|" + std::to_string(index) + "|" + ref;
}

/// once_per_day 且当天已记录过该步 -> true（优先于 repeat）。
inline bool ledger_should_skip(const LedgerEntries& entries, const std::string& key)
{
    return entries.find(key) != entries.end();
}

/// 只有命中 expect_outcome、且 empty 不算完成，才写台账。
inline bool ledger_record(
    LedgerEntries& entries,
    bool once_per_day,
    const std::string& expect_outcome,
    const std::string& outcome,
    const std::string& key)
{
    if (!once_per_day) {
        return false;
    }
    if (outcome == "empty") {
        return false;
    }
    if (outcome != expect_outcome) {
        return false;
    }
    entries[key] = outcome;
    return true;
}

/// 一次计划运行的汇总口径。
struct RunSummary
{
    bool ok = true;
    bool all_skipped = false;
    std::string note;
};

/**
 * @brief 汇总 passed / required_total / 台账跳过数，给出 ok 与说明。
 *
 * 口径：
 *   - passed 只统计真正命中 expect_outcome 的 required 步；
 *   - 台账跳过的 required 步不计入 passed，但视为“今天已完成”，参与 ok 判定；
 *   - ok = (passed + skipped_required == required_total)，所以第二次运行全部
 *     SKIPPED 时仍是幂等成功；
 *   - all_skipped：所有步骤都因台账被跳过；
 *   - required_total == 0（全 optional）：ok 恒为 true，并用 note 说明。
 */
inline RunSummary summarize_run(
    int passed,
    int required_total,
    int skipped_required,
    int ledger_skipped,
    size_t total_steps)
{
    RunSummary summary;
    summary.ok = (passed + skipped_required == required_total);
    summary.all_skipped = total_steps > 0 && ledger_skipped == static_cast<int>(total_steps);
    if (required_total == 0) {
        summary.note = "no required steps (all optional); ok is true by definition";
    }
    else if (summary.all_skipped) {
        summary.note = "all steps already recorded today (ledger); idempotent success";
    }
    else if (skipped_required > 0) {
        summary.note = "some required steps already recorded today (ledger)";
    }
    return summary;
}

/// 读台账（带时刻）：schema 2 与 schema 1 都接受；文件缺失视为空台账，
/// 内容损坏/结构非法返回 false（fail-closed）。
inline bool ledger_load_rows(
    const std::filesystem::path& path,
    LedgerRows& rows,
    std::string& err)
{
    rows.clear();
    std::error_code ec;
    if (!std::filesystem::exists(path, ec)) {
        return true;
    }
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        err = "台账不可读: " + path.string();
        return false;
    }
    const std::string text { std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>() };
    mjson::Value doc;
    std::string parse_err;
    if (!mjson::Value::parse(text, doc, parse_err) || !doc.is_object()) {
        // fail-closed：损坏的台账不能被当成“今天什么都没做”，否则会重复执行。
        err = "台账损坏，拒绝继续: " + path.string() + "（" + parse_err + "）";
        return false;
    }
    const mjson::Value* table = doc.find("entries");
    if (!table || !table->is_object()) {
        err = "台账结构非法，拒绝继续: " + path.string();
        return false;
    }
    for (const auto& member : table->members()) {
        if (!member.second.is_object()) {
            err = "台账条目非法，拒绝继续: " + member.first;
            return false;
        }
        const mjson::Value* outcome = member.second.find("outcome");
        if (!outcome || !outcome->is_string()) {
            err = "台账条目缺少 outcome，拒绝继续: " + member.first;
            return false;
        }
        LedgerRow row;
        row.outcome = outcome->as_string();
        if (const mjson::Value* ts = member.second.find("ts"); ts && ts->is_number()) {
            row.ts_ms = static_cast<std::int64_t>(ts->as_double());
        }
        rows[member.first] = row;
    }
    return true;
}

/// 读台账（兼容旧调用的 outcome-only 视图，丢弃时刻）。
inline bool ledger_load(
    const std::filesystem::path& path,
    LedgerEntries& entries,
    std::string& err)
{
    LedgerRows rows;
    if (!ledger_load_rows(path, rows, err)) {
        return false;
    }
    entries.clear();
    for (const auto& item : rows) {
        entries[item.first] = item.second.outcome;
    }
    return true;
}

/// 原子写台账（schema 2，每条带 ts）。<name>.tmp → 替换语义落盘。
inline bool ledger_save_rows(
    const std::filesystem::path& path,
    const LedgerRows& rows,
    std::string& err)
{
    std::error_code ec;
    if (path.has_parent_path()) {
        std::filesystem::create_directories(path.parent_path(), ec);
        if (ec) {
            err = "无法创建台账目录: " + path.parent_path().string() + "（" + ec.message() + "）";
            return false;
        }
    }

    mjson::Value table = mjson::Value::object();
    for (const auto& item : rows) {
        mjson::Value row = mjson::Value::object();
        row.set("outcome", item.second.outcome);
        row.set("ts", static_cast<double>(item.second.ts_ms));
        table.set(item.first, std::move(row));
    }
    mjson::Value doc = mjson::Value::object();
    doc.set("schema", 2);
    doc.set("entries", std::move(table));

    const std::filesystem::path tmp = path.string() + ".tmp";
    {
        std::ofstream file(tmp, std::ios::binary | std::ios::trunc);
        if (!file) {
            err = "无法写入临时台账: " + tmp.string();
            return false;
        }
        file << doc.dump() << "\n";
        file.flush();
        if (!file) {
            err = "写入临时台账失败: " + tmp.string();
            return false;
        }
    }

#if defined(_WIN32)
    if (!MoveFileExW(tmp.wstring().c_str(), path.wstring().c_str(), MOVEFILE_REPLACE_EXISTING)) {
        std::filesystem::remove(tmp, ec);
        err = "替换台账失败: " + path.string();
        return false;
    }
#else
    std::filesystem::rename(tmp, path, ec);
    if (ec) {
        std::filesystem::remove(path, ec);
        ec.clear();
        std::filesystem::rename(tmp, path, ec);
        if (ec) {
            std::filesystem::remove(tmp, ec);
            err = "替换台账失败: " + path.string();
            return false;
        }
    }
#endif
    return true;
}

/**
 * @brief 写台账（旧调用入口），自动补写入时刻。
 *
 * 口径：outcome 与磁盘上一致 → 保留原 ts（重复写入幂等，不刷新时刻）；
 *      outcome 变化或磁盘无记录 → 记当前时刻。读盘失败按「无记录」处理，
 *      后续 ledger_load_rows 仍会 fail-closed 拒绝损坏文件。
 */
inline bool ledger_save(
    const std::filesystem::path& path,
    const LedgerEntries& entries,
    std::string& err)
{
    LedgerRows old;
    std::string ignored;
    const bool has_old = std::filesystem::exists(path)
        && ledger_load_rows(path, old, ignored);
    const std::int64_t now = ledger_now_ms();

    LedgerRows rows;
    for (const auto& item : entries) {
        LedgerRow row;
        row.outcome = item.second;
        row.ts_ms = now;
        if (has_old) {
            const auto it = old.find(item.first);
            if (it != old.end() && it->second.outcome == item.second && it->second.ts_ms > 0) {
                row.ts_ms = it->second.ts_ms;
            }
        }
        rows[item.first] = row;
    }
    return ledger_save_rows(path, rows, err);
}

/// 当日某单元「成功」记录的最新时刻（epoch ms）；无记录或无时刻返回 0。
inline std::int64_t ledger_last_success_ms(
    const LedgerRows& rows,
    const std::string& date,
    const std::string& ref)
{
    const std::string prefix = date + "|";
    std::int64_t best = 0;
    for (const auto& item : rows) {
        if (item.first.size() <= prefix.size()
            || item.first.compare(0, prefix.size(), prefix) != 0) {
            continue;
        }
        const size_t sep = item.first.rfind('|');
        if (sep == std::string::npos || item.first.substr(sep + 1) != ref) {
            continue;
        }
        if (item.second.ts_ms > best) {
            best = item.second.ts_ms;
        }
    }
    return best;
}

} // namespace plan
} // namespace maa
