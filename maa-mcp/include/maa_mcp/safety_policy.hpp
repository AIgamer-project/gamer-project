/**
 * @file safety_policy.hpp
 * @brief 全局安全清单（『哪些不能动』）的 C++ 视图：纯逻辑 + 可注入，无全局状态。
 *
 * 唯一真相是 maa-alas/config/safety.json（与 maa-alas/safety.py 同源）。
 * 本头文件只负责：把 mjson::Value 解析成强类型策略、fail-closed 读盘、以及查询。
 * 它不缓存、不读环境变量、不写文件；调用方通过 SafetyPolicy 引用注入，
 * 因此同一进程内可以让不同校验使用不同版本的清单（测试据此验证"改清单即改判定"）。
 *
 * 语义与 python maa-alas/safety.py::Safety 对齐：
 *   - 只有 disabled=true 的条目是"禁止项"；disabled=false 的条目保留但不生效。
 *   - tokens：大小写不敏感子串；pages/tasks：大小写敏感精确值。
 *   - 文件缺失 / 坏 JSON / schema≠1 / 条目缺 value / disabled 缺 why 一律失败，
 *     绝不静默退化为"没有限制"（fail-closed）。
 */

#pragma once

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <utility>
#include <vector>

#include "maa_mcp/json.hpp"

namespace maa {
namespace safety {

/// 清单的三个类别；顺序即 hit 的检查优先级（tokens -> pages -> tasks）。
enum class Scope { Tokens, Pages, Tasks };

inline const char* scope_name(Scope scope)
{
    switch (scope) {
    case Scope::Tokens: return "tokens";
    case Scope::Pages: return "pages";
    case Scope::Tasks: return "tasks";
    }
    return "unknown";
}

struct SafetyEntry
{
    std::string value;
    bool disabled = false;
    std::string why;
    std::string source;
    std::string since;
};

struct SafetyPolicy
{
    std::vector<SafetyEntry> tokens;
    std::vector<SafetyEntry> pages;
    std::vector<SafetyEntry> tasks;

    /// 未知顶层键忽略但记录在此，供 `maa_safety check` 汇报。
    /// 下划线开头的键（_README / _semantics / ...）是字段级文档注释，不算未知。
    std::vector<std::string> warnings;

    /// 按精确 value 查找（含 disabled=false 的条目）；未找到返回 nullptr。
    const SafetyEntry* find(Scope scope, const std::string& value) const
    {
        const std::vector<SafetyEntry>* list = list_for(scope);
        if (!list) {
            return nullptr;
        }
        for (const auto& entry : *list) {
            if (entry.value == value) {
                return &entry;
            }
        }
        return nullptr;
    }

    /// 禁用 token 的大小写不敏感子串命中。
    bool has_token(const std::string& text) const
    {
        return match(Scope::Tokens, text) != nullptr;
    }

    /// 禁用 page 的精确命中（大小写敏感）。
    bool has_page(const std::string& name) const
    {
        return match(Scope::Pages, name) != nullptr;
    }

    /// 禁用 task 的精确命中（大小写敏感）。
    bool has_task(const std::string& name) const
    {
        return match(Scope::Tasks, name) != nullptr;
    }

    /**
     * 按 texts 顺序取首个命中；每个 text 内按 tokens -> pages -> tasks 的优先级。
     * 命中时写出 scope 与条目（含 why），全不命中返回 false。
     */
    bool first_hit(
        const std::vector<std::string>& texts, Scope& scope, SafetyEntry& entry) const
    {
        for (const auto& text : texts) {
            for (Scope candidate : { Scope::Tokens, Scope::Pages, Scope::Tasks }) {
                if (const SafetyEntry* hit = match(candidate, text)) {
                    scope = candidate;
                    entry = *hit;
                    return true;
                }
            }
        }
        return false;
    }

private:
    const std::vector<SafetyEntry>* list_for(Scope scope) const
    {
        switch (scope) {
        case Scope::Tokens: return &tokens;
        case Scope::Pages: return &pages;
        case Scope::Tasks: return &tasks;
        }
        return nullptr;
    }

    const SafetyEntry* match(Scope scope, const std::string& text) const
    {
        if (text.empty()) {
            return nullptr;
        }
        const std::vector<SafetyEntry>* list = list_for(scope);
        if (!list) {
            return nullptr;
        }
        if (scope == Scope::Tokens) {
            const std::string lowered = lower(text);
            for (const auto& entry : *list) {
                if (!entry.disabled) {
                    continue;
                }
                if (lowered.find(lower(entry.value)) != std::string::npos) {
                    return &entry;
                }
            }
        }
        else {
            for (const auto& entry : *list) {
                if (entry.disabled && entry.value == text) {
                    return &entry;
                }
            }
        }
        return nullptr;
    }

    static std::string lower(std::string text)
    {
        for (char& c : text) {
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        }
        return text;
    }
};

/**
 * 解析并校验策略。任何不可信输入都返回 false + 明确 err，out 保持未填充。
 * - schema 必须为 1
 * - tokens / pages / tasks 必须是数组，每条必须是带非空 value 字符串的对象
 * - disabled=true 但 why 为空 -> 失败（与 python 侧测试对齐）
 * - 未知顶层键忽略，记入 out.warnings
 */
inline bool parse_policy(const mjson::Value& root, SafetyPolicy& out, std::string& err)
{
    if (!root.is_object()) {
        err = "安全清单顶层必须是对象";
        return false;
    }
    const mjson::Value* schema = root.find("schema");
    if (!schema || !schema->is_number() || schema->as_int() != 1) {
        err = "安全清单 schema 必须为 1";
        return false;
    }

    SafetyPolicy parsed;
    for (const auto& member : root.members()) {
        const std::string& key = member.first;
        if (key == "schema" || key == "tokens" || key == "pages" || key == "tasks") {
            continue;
        }
        if (!key.empty() && key.front() == '_') {
            continue; // 字段级文档注释
        }
        parsed.warnings.push_back("忽略未知顶层键: " + key);
    }

    const auto parse_list = [&](const char* key, std::vector<SafetyEntry>& target) -> bool {
        const mjson::Value* list = root.find(key);
        if (!list || !list->is_array()) {
            err = std::string("安全清单 ") + key + " 必须是数组";
            return false;
        }
        for (const mjson::Value& item : list->items()) {
            if (!item.is_object()) {
                err = std::string("安全清单 ") + key + " 条目必须是对象";
                return false;
            }
            const mjson::Value* value = item.find("value");
            if (!value || !value->is_string() || value->as_string().empty()) {
                err = std::string("安全清单 ") + key + " 条目缺 value";
                return false;
            }
            SafetyEntry entry;
            entry.value = value->as_string();
            if (const mjson::Value* field = item.find("disabled")) {
                entry.disabled = field->is_bool() && field->as_bool();
            }
            if (const mjson::Value* field = item.find("why")) {
                if (field->is_string()) {
                    entry.why = field->as_string();
                }
            }
            if (const mjson::Value* field = item.find("source")) {
                if (field->is_string()) {
                    entry.source = field->as_string();
                }
            }
            if (const mjson::Value* field = item.find("since")) {
                if (field->is_string()) {
                    entry.since = field->as_string();
                }
            }
            if (entry.disabled && entry.why.empty()) {
                err = std::string("安全清单 ") + key
                    + " 条目 disabled=true 但 why 为空: " + entry.value;
                return false;
            }
            target.push_back(std::move(entry));
        }
        return true;
    };

    if (!parse_list("tokens", parsed.tokens) || !parse_list("pages", parsed.pages)
        || !parse_list("tasks", parsed.tasks)) {
        return false;
    }
    out = std::move(parsed);
    return true;
}

/**
 * 从文件加载并校验；fail-closed：文件缺失 / 不可读 / 坏 JSON 一律 false + 明确 err。
 * 绝不把"文件不存在"当成"空限制"返回成功。
 */
inline bool load_policy_file(
    const std::filesystem::path& path, SafetyPolicy& out, std::string& err)
{
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec)) {
        err = "安全清单不可读（文件不存在）: " + path.string();
        return false;
    }
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        err = "安全清单不可读: " + path.string();
        return false;
    }
    const std::string text { std::istreambuf_iterator<char>(file),
                             std::istreambuf_iterator<char>() };
    mjson::Value root;
    std::string parse_err;
    if (!mjson::Value::parse(text, root, parse_err)) {
        err = "安全清单 JSON 解析失败: " + path.string() + "（" + parse_err + "）";
        return false;
    }
    return parse_policy(root, out, err);
}

/**
 * 从 cwd 起向上最多 4 层找 maa-alas/config/safety.json（find_repo_root 同口径）。
 * 找不到返回空路径；调用方必须据此 fail-closed，不得自行补一份默认限制。
 */
inline std::filesystem::path default_safety_path()
{
    std::error_code ec;
    std::filesystem::path dir = std::filesystem::current_path(ec);
    if (ec) {
        return {};
    }
    for (int level = 0; level < 4; level++) {
        const std::filesystem::path candidate =
            dir / "maa-alas" / "config" / "safety.json";
        if (std::filesystem::is_regular_file(candidate, ec)) {
            return candidate;
        }
        if (!dir.has_parent_path() || dir == dir.parent_path()) {
            break;
        }
        dir = dir.parent_path();
    }
    return {};
}

/**
 * 仅供单测使用：内容与生产清单 maa-alas/config/safety.json 的初始版本一致
 * （3 tokens / 1 page / 1 task）。生产路径必须调用 load_policy_file() 读真实文件，
 * 禁止把本函数当作生产默认策略——那等于把清单重新硬编码进二进制。
 */
inline SafetyPolicy defaults_for_tests()
{
    SafetyPolicy policy;
    policy.tokens.push_back({ "purchase", true, "购买会消耗玩家货币，不可逆",
                              "user", "2026-11-13" });
    policy.tokens.push_back({ "buy", true, "购买会消耗玩家货币，不可逆",
                              "user", "2026-11-13" });
    policy.tokens.push_back({ "mail", true,
                              "邮件领取会批量删除/确认邮件（船坞 389/390），用户要求邮件不要碰",
                              "user", "2026-11-13" });
    policy.pages.push_back({ "page_mail", true, "邮件页是禁区的落点，显式再挡一次",
                             "user", "2026-11-13" });
    policy.tasks.push_back({ "TASK_MAIL_CLAIM_ALL", true,
                             "邮件领取会批量删除/确认邮件（船坞 389/390），用户要求邮件不要碰",
                             "user", "2026-11-13" });
    return policy;
}

} // namespace safety
} // namespace maa
