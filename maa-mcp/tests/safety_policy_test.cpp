/**
 * @file safety_policy_test.cpp
 * @brief Device-free tests of safety_policy.hpp (parse / fail-closed / queries).
 *
 * Build (from repo root):
 *   g++ -std=c++20 -O2 -I maa-mcp/include maa-mcp/tests/safety_policy_test.cpp \
 *       -o maa-mcp/build/safety_policy_test.exe
 *   maa-mcp/build/safety_policy_test.exe
 */
#include "maa_mcp/safety_policy.hpp"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

namespace {

using maa::safety::SafetyEntry;
using maa::safety::SafetyPolicy;
using maa::safety::Scope;

int failures = 0;

void check(bool cond, const char* what)
{
    if (!cond) {
        std::fprintf(stderr, "FAIL: %s\n", what);
        ++failures;
    }
}

/// 带动态消息的重载：调用点常写 "msg: " + err，避免每次手工 .c_str()。
void check(bool cond, const std::string& what)
{
    check(cond, what.c_str());
}

bool parse_text(const std::string& text, SafetyPolicy& out, std::string& err)
{
    mjson::Value root;
    if (!mjson::Value::parse(text, root, err)) {
        return false;
    }
    return maa::safety::parse_policy(root, out, err);
}

/// 一条 disabled=true 但 why 为空的坏条目（用于失败用例）。
const char* kBadWhy = R"({
  "schema": 1,
  "tokens": [{"value":"x","disabled":true,"why":""}],
  "pages": [],
  "tasks": []
})";

/// 正常清单：覆盖 disabled=false、未知顶层键、字段级注释键。
const char* kGood = R"({
  "schema": 1,
  "_README": "doc comment",
  "tokens": [
    {"value":"purchase","disabled":true,"why":"no purchase","source":"user","since":"2026-11-13"},
    {"value":"gift","disabled":false,"why":"","source":"user","since":"2026-11-13"}
  ],
  "pages": [
    {"value":"page_mail","disabled":true,"why":"mail page","source":"user","since":"2026-11-13"},
    {"value":"page_vip","disabled":true,"why":"vip page","source":"user","since":"2026-11-13"}
  ],
  "tasks": [
    {"value":"TASK_MAIL_CLAIM_ALL","disabled":true,"why":"mail task","source":"user","since":"2026-11-13"}
  ],
  "future_key": 42
})";

} // namespace

int main()
{
    // 1. 正常解析：条目数、字段、disabled=false 保留、未知键 warning。
    {
        SafetyPolicy policy;
        std::string err;
        check(parse_text(kGood, policy, err), "good policy parses: " + err);
        check(policy.tokens.size() == 2 && policy.pages.size() == 2 && policy.tasks.size() == 1,
              "good policy counts");
        check(policy.tokens[0].value == "purchase" && policy.tokens[0].disabled
                  && policy.tokens[0].why == "no purchase" && policy.tokens[0].source == "user"
                  && policy.tokens[0].since == "2026-11-13",
              "good policy fields");
        check(!policy.tokens[1].disabled, "disabled=false entry kept but not forbidden");
        check(policy.warnings.size() == 1
                  && policy.warnings[0].find("future_key") != std::string::npos,
              "unknown top-level key recorded as warning");
    }

    // 2. schema != 1 -> 失败。
    {
        SafetyPolicy policy;
        std::string err;
        check(!parse_text(R"({"schema":2,"tokens":[],"pages":[],"tasks":[]})", policy, err),
              "schema != 1 rejected");
        check(err.find("schema") != std::string::npos, "schema error message");
    }
    {
        SafetyPolicy policy;
        std::string err;
        check(!parse_text(R"({"tokens":[],"pages":[],"tasks":[]})", policy, err),
              "missing schema rejected");
    }

    // 3. 坏 JSON -> load_policy_file 失败并给出明确 err（不返回空限制）。
    {
        const std::filesystem::path dir =
            std::filesystem::temp_directory_path() / "maa_safety_policy_test";
        std::filesystem::remove_all(dir);
        std::filesystem::create_directories(dir);
        const std::filesystem::path path = dir / "broken.json";
        {
            std::ofstream out(path, std::ios::binary | std::ios::trunc);
            out << "{not json";
        }
        SafetyPolicy policy;
        std::string err;
        check(!maa::safety::load_policy_file(path, policy, err), "broken JSON rejected");
        check(err.find("解析失败") != std::string::npos, "broken JSON error message");
        check(policy.tokens.empty() && policy.pages.empty() && policy.tasks.empty(),
              "broken JSON leaves no policy");

        // 4. 条目缺 value -> 失败。
        const std::filesystem::path no_value = dir / "no_value.json";
        {
            std::ofstream out(no_value, std::ios::binary | std::ios::trunc);
            out << R"({"schema":1,"tokens":[{"disabled":true,"why":"x"}],"pages":[],"tasks":[]})";
        }
        err.clear();
        check(!maa::safety::load_policy_file(no_value, policy, err), "entry without value rejected");
        check(err.find("value") != std::string::npos, "missing value error message");

        // 5. disabled=true 但 why 为空 -> 失败（含 load 路径）。
        const std::filesystem::path no_why = dir / "no_why.json";
        {
            std::ofstream out(no_why, std::ios::binary | std::ios::trunc);
            out << kBadWhy;
        }
        err.clear();
        check(!maa::safety::load_policy_file(no_why, policy, err), "disabled without why rejected");
        check(err.find("why") != std::string::npos, "missing why error message");

        // 6. 文件缺失 -> 失败（fail-closed）。
        err.clear();
        check(!maa::safety::load_policy_file(dir / "missing.json", policy, err),
              "missing file rejected");
        check(err.find("不存在") != std::string::npos, "missing file error message");

        std::filesystem::remove_all(dir);
    }

    // 7. 查询：token 大小写不敏感子串；page/task 精确且大小写敏感；disabled=false 不命中。
    {
        SafetyPolicy policy;
        std::string err;
        check(parse_text(kGood, policy, err), "query policy parses");
        check(policy.has_token("I want to PURCHASE this"), "token case-insensitive substring");
        check(policy.has_token("repurchase"), "token substring inside a word");
        check(!policy.has_token("gift for you"), "disabled=false token not forbidden");
        check(policy.has_page("page_mail") && policy.has_page("page_vip"), "page exact hit");
        check(!policy.has_page("PAGE_MAIL"), "page is case-sensitive");
        check(policy.has_task("TASK_MAIL_CLAIM_ALL"), "task exact hit");
        check(!policy.has_task("task_mail_claim_all"), "task is case-sensitive");
        const SafetyEntry* found = policy.find(Scope::Pages, "page_vip");
        check(found && found->why == "vip page", "find returns entry with why");
        check(!policy.find(Scope::Pages, "page_missing"), "find miss returns nullptr");
    }

    // 8. first_hit：按 texts 顺序取首个命中，并回传 scope 与 why。
    {
        SafetyPolicy policy;
        std::string err;
        check(parse_text(kGood, policy, err), "first_hit policy parses");
        Scope scope = Scope::Tasks;
        SafetyEntry entry;
        check(policy.first_hit({ "clean text", "page_vip", "page_mail" }, scope, entry),
              "first_hit finds a match");
        check(scope == Scope::Pages, "first_hit reports scope");
        check(entry.value == "page_vip" && entry.why == "vip page",
              "first_hit returns first hit with why");
        scope = Scope::Tasks;
        entry = SafetyEntry {};
        check(!policy.first_hit({ "nothing forbidden here" }, scope, entry),
              "first_hit misses clean text");
    }

    // 9. defaults_for_tests：仅供单测的快照，须与生产初始条目一致（3/1/1）。
    {
        const SafetyPolicy policy = maa::safety::defaults_for_tests();
        check(policy.tokens.size() == 3 && policy.pages.size() == 1 && policy.tasks.size() == 1,
              "defaults_for_tests shape");
        check(policy.has_token("PURCHASE") && policy.has_page("page_mail")
                  && policy.has_task("TASK_MAIL_CLAIM_ALL"),
              "defaults_for_tests semantics");
    }

    if (failures == 0) {
        std::puts("safety_policy_test: PASS");
        return 0;
    }
    std::fprintf(stderr, "safety_policy_test: %d check(s) failed\n", failures);
    return 1;
}
