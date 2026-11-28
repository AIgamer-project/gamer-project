/**
 * @file safety_cli.cpp
 * @brief maa_safety：安全清单的查看 / 校验 / proposal 安全检查（不连设备）。
 *
 * 命令行（与 maa-alas/safety.py 对齐）：
 *   maa_safety list [--json] [--path P]
 *   maa_safety check [--path P]
 *   maa_safety lint <tasks_dir> [--path P]
 *
 * 退出码：
 *   list/check：0 成功 / 1 加载或校验失败
 *   lint：0 无 blocked / 1 有 blocked / 2 清单加载失败（或参数错误）
 *
 * 输出一律走 std::printf（UTF-8 原文透传），诊断写 stderr；不使用日志框架。
 */
#include "maa_mcp/safety_policy.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <utility>
#include <vector>

namespace fs = std::filesystem;

using maa::safety::SafetyEntry;
using maa::safety::SafetyPolicy;
using maa::safety::Scope;

namespace {

/// 加载失败时把明确错误写 stderr，返回非 0；绝不把"文件缺失"当成"无限制"。
int load_policy(const fs::path& path, SafetyPolicy& out, std::string& err)
{
    if (!maa::safety::load_policy_file(path, out, err)) {
        std::fprintf(stderr, "error: %s\n", err.c_str());
        return 1;
    }
    return 0;
}

void print_entry(const char* kind, const SafetyEntry& entry)
{
    std::printf("%-7s %-24s disabled=%-5s why=%s | source=%s since=%s\n",
                kind, entry.value.c_str(), entry.disabled ? "true" : "false",
                entry.why.c_str(), entry.source.c_str(), entry.since.c_str());
}

void append_entries(
    mjson::Value& array, const char* kind, const std::vector<SafetyEntry>& items)
{
    for (const auto& entry : items) {
        mjson::Value row = mjson::Value::object();
        row.set("value", entry.value);
        row.set("disabled", entry.disabled);
        row.set("why", entry.why);
        row.set("source", entry.source);
        row.set("since", entry.since);
        // 与 python safety.py 的 all_entries() 对齐：每条附 'kind'。
        row.set("kind", kind);
        array.push_back(std::move(row));
    }
}

int cmd_list(const fs::path& path, bool as_json)
{
    SafetyPolicy policy;
    std::string err;
    if (load_policy(path, policy, err)) {
        return 1;
    }
    if (as_json) {
        mjson::Value array = mjson::Value::array();
        append_entries(array, "tokens", policy.tokens);
        append_entries(array, "pages", policy.pages);
        append_entries(array, "tasks", policy.tasks);
        std::printf("%s\n", array.dump().c_str());
        return 0;
    }
    for (const auto& entry : policy.tokens) {
        print_entry("tokens", entry);
    }
    for (const auto& entry : policy.pages) {
        print_entry("pages", entry);
    }
    for (const auto& entry : policy.tasks) {
        print_entry("tasks", entry);
    }
    return 0;
}

int cmd_check(const fs::path& path)
{
    SafetyPolicy policy;
    std::string err;
    if (load_policy(path, policy, err)) {
        return 1;
    }
    const size_t entries =
        policy.tokens.size() + policy.pages.size() + policy.tasks.size();
    std::printf("ok\n");
    std::printf("entries: %zu\n", entries);
    std::printf("warnings: %zu\n", policy.warnings.size());
    for (const auto& warning : policy.warnings) {
        std::printf("warning: %s\n", warning.c_str());
    }
    return 0;
}

/// 按 scopes 顺序找首个 disabled 命中；tokens 大小写不敏感子串，pages/tasks 精确。
/// 与 python maa-alas/safety.py::Safety.hit 同口径（kinds 顺序即优先级）。
bool hit_in(
    const SafetyPolicy& policy, const std::vector<Scope>& scopes,
    const std::string& text, Scope& hit_scope, SafetyEntry& hit_entry)
{
    if (text.empty()) {
        return false;
    }
    for (Scope scope : scopes) {
        const std::vector<SafetyEntry>* list = &policy.tokens;
        switch (scope) {
        case Scope::Tokens: list = &policy.tokens; break;
        case Scope::Pages: list = &policy.pages; break;
        case Scope::Tasks: list = &policy.tasks; break;
        }
        for (const auto& entry : *list) {
            if (!entry.disabled) {
                continue;
            }
            bool matched = false;
            if (scope == Scope::Tokens) {
                std::string haystack = text;
                std::string needle = entry.value;
                for (char& c : haystack) {
                    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                }
                for (char& c : needle) {
                    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                }
                matched = haystack.find(needle) != std::string::npos;
            }
            else {
                matched = (text == entry.value);
            }
            if (matched) {
                hit_scope = scope;
                hit_entry = entry;
                return true;
            }
        }
    }
    return false;
}

/// 收集一个 step 中需要安全检查的字段（node / expect / expect_node / expect_any）。
void collect_step(
    const mjson::Value& step, std::vector<std::pair<std::string, std::string>>& fields)
{
    if (!step.is_object()) {
        return;
    }
    for (const char* key : { "node", "expect", "expect_node" }) {
        const mjson::Value* value = step.find(key);
        if (value && value->is_string()) {
            fields.emplace_back(key, value->as_string());
        }
    }
    if (const mjson::Value* any = step.find("expect_any")) {
        if (any->is_array()) {
            for (const mjson::Value& item : any->items()) {
                if (item.is_string()) {
                    fields.emplace_back("expect_any", item.as_string());
                }
            }
        }
    }
}

/**
 * proposal 安全检查（只做安全部分，不做链路/节点存在性检查）。
 * 字段：id / entry / steps(node,expect,expect_node,expect_any) / exit / empty_check。
 * 命中禁用项即 blocked 并输出 why。
 */
int cmd_lint(const fs::path& tasks_dir, const fs::path& policy_path)
{
    SafetyPolicy policy;
    std::string err;
    if (load_policy(policy_path, policy, err)) {
        return 2;
    }

    std::error_code ec;
    if (!fs::is_directory(tasks_dir, ec)) {
        std::fprintf(stderr, "error: tasks_dir 不是目录: %s\n", tasks_dir.string().c_str());
        return 2;
    }
    std::vector<fs::path> files;
    for (const auto& entry : fs::directory_iterator(tasks_dir, ec)) {
        if (entry.is_regular_file() && entry.path().extension() == ".json") {
            files.push_back(entry.path());
        }
    }
    std::sort(files.begin(), files.end());

    size_t blocked = 0;
    for (const fs::path& file : files) {
        const std::string stem = file.stem().string();
        std::ifstream in(file, std::ios::binary);
        std::string text;
        if (in) {
            text.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        }
        mjson::Value doc;
        std::string parse_err;
        if (!in || !mjson::Value::parse(text, doc, parse_err) || !doc.is_object()) {
            std::printf("BLOCKED %s: JSON 解析失败（%s）\n", stem.c_str(), parse_err.c_str());
            ++blocked;
            continue;
        }

        std::vector<std::pair<std::string, std::string>> fields;
        if (const mjson::Value* value = doc.find("id")) {
            if (value->is_string()) {
                fields.emplace_back("id", value->as_string());
            }
        }
        if (const mjson::Value* value = doc.find("entry")) {
            if (value->is_string()) {
                fields.emplace_back("entry", value->as_string());
            }
        }
        if (const mjson::Value* steps = doc.find("steps")) {
            if (steps->is_array()) {
                for (const mjson::Value& step : steps->items()) {
                    collect_step(step, fields);
                }
            }
        }
        if (const mjson::Value* exit_steps = doc.find("exit")) {
            if (exit_steps->is_array()) {
                for (const mjson::Value& step : exit_steps->items()) {
                    collect_step(step, fields);
                }
            }
        }
        if (const mjson::Value* empty = doc.find("empty_check")) {
            if (empty->is_array()) {
                for (const mjson::Value& item : empty->items()) {
                    if (item.is_string()) {
                        fields.emplace_back("empty_check", item.as_string());
                    }
                }
            }
        }

        bool is_blocked = false;
        for (const auto& field : fields) {
            // id 与 python task_lint 一致：先 tasks 精确、再 tokens 子串；
            // 其余字段按 tokens -> pages -> tasks 全面检查。
            const std::vector<Scope> scopes = field.first == "id"
                ? std::vector<Scope> { Scope::Tasks, Scope::Tokens }
                : std::vector<Scope> { Scope::Tokens, Scope::Pages, Scope::Tasks };
            Scope hit_scope = Scope::Tokens;
            SafetyEntry hit;
            if (hit_in(policy, scopes, field.second, hit_scope, hit)) {
                std::printf("BLOCKED %s: %s=%s 命中 %s（原因：%s）\n",
                            stem.c_str(), field.first.c_str(), field.second.c_str(),
                            hit.value.c_str(), hit.why.c_str());
                is_blocked = true;
                break;
            }
        }
        if (is_blocked) {
            ++blocked;
        }
        else {
            std::printf("OK %s\n", stem.c_str());
        }
    }
    std::printf("lint: proposals %zu / blocked %zu / passed %zu\n",
                files.size(), blocked, files.size() - blocked);
    return blocked ? 1 : 0;
}

} // namespace

int main(int argc, char** argv)
{
    if (argc < 2) {
        std::fprintf(stderr,
                     "usage: maa_safety list [--json] [--path P] | check [--path P]"
                     " | lint <tasks_dir> [--path P]\n");
        return 2;
    }
    const std::string command = argv[1];
    fs::path path = maa::safety::default_safety_path();
    bool as_json = false;
    std::string tasks_dir;
    for (int i = 2; i < argc; i++) {
        const std::string arg = argv[i];
        if (arg == "--json") {
            as_json = true;
        }
        else if (arg == "--path" && i + 1 < argc) {
            path = argv[++i];
        }
        else if (command == "lint" && tasks_dir.empty()) {
            tasks_dir = arg;
        }
        else {
            std::fprintf(stderr, "error: 未知参数: %s\n", arg.c_str());
            return 2;
        }
    }
    if (path.empty()) {
        std::fprintf(stderr, "error: 无法定位 safety.json，请用 --path 指定\n");
        return command == "lint" ? 2 : 1;
    }
    if (command == "list") {
        return cmd_list(path, as_json);
    }
    if (command == "check") {
        return cmd_check(path);
    }
    if (command == "lint") {
        if (tasks_dir.empty()) {
            std::fprintf(stderr, "error: lint 需要 <tasks_dir>\n");
            return 2;
        }
        return cmd_lint(tasks_dir, path);
    }
    std::fprintf(stderr, "error: 未知命令: %s\n", command.c_str());
    return 2;
}
