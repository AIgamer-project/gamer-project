/**
 * @file report_cli_test.cpp
 * @brief Device-free unit tests for the pure logic of PORT-B report CLI.
 *
 * Includes report_cli.cpp with MAA_REPORT_NO_MAIN so the same translation unit
 * is tested without spawning a process. No filesystem, no device, no clock.
 *
 * Build (from repo root):
 *   g++ -std=c++20 -O2 -I maa-mcp/include maa-mcp/tests/report_cli_test.cpp \
 *       -o maa-mcp/build/report_cli_test.exe
 *   maa-mcp/build/report_cli_test.exe
 */
#define MAA_REPORT_NO_MAIN
#include "../src/report_cli.cpp"

#include <cstdio>
#include <string>
#include <vector>

using namespace maa::report;

namespace {

int failures = 0;

void check(bool cond, const char* what)
{
    if (!cond) {
        std::fprintf(stderr, "FAIL: %s\n", what);
        ++failures;
    }
}

bool parse(const char* text, mjson::Value& out)
{
    std::string err;
    return mjson::Value::parse(text, out, err);
}

bool has_reason(const std::vector<std::string>& reasons, const std::string& needle)
{
    for (const std::string& reason : reasons) {
        if (reason.find(needle) != std::string::npos) {
            return true;
        }
    }
    return false;
}

} // namespace

int main()
{
    // ---- 1. BFS over a fake adjacency list (cycles + isolated node) ----
    Adjacency adjacency;
    adjacency["page_main_white"] = { "page_a", "page_b" };
    adjacency["page_a"] = { "page_c" };
    adjacency["page_c"] = { "page_main_white" }; // cycle back to start
    // page_b has no outgoing; page_orphan is never referenced.

    const std::set<std::string> seen = bfs_reachable(adjacency, "page_main_white");
    check(seen.size() == 4, "BFS visits exactly 4 pages (start + a + b + c)");
    check(seen.count("page_main_white") && seen.count("page_a") && seen.count("page_b")
          && seen.count("page_c"), "BFS reaches all connected pages");
    check(seen.count("page_orphan") == 0, "BFS does not invent unreachable pages");
    check(bfs_reachable(adjacency, "page_orphan").size() == 1,
          "BFS from an isolated page yields just itself");

    // ---- 2. Edge filter matches coverage.py (ambiguous=false + single landing) ----
    const char* kEdges = R"([
      {"from":"page_main_white","to":["page_a"],"ambiguous":false},
      {"from":"page_a","to":["page_b"],"ambiguous":false},
      {"from":"page_b","to":["page_c","page_d"],"ambiguous":false},
      {"from":"page_c","to":["page_e"],"ambiguous":true},
      {"from":"page_c","to":["page_f"]},
      {"from":"not_a_page","to":["page_g"],"ambiguous":false}
    ])";
    mjson::Value edges;
    check(parse(kEdges, edges), "fake edges parse");
    const Adjacency built = build_adjacency(edges);
    check(built.size() == 2, "only two unambiguous single-landing edges survive");
    check(built.count("page_main_white") && built.count("page_a"),
          "surviving edges keyed by source page");
    const std::set<std::string> reached = bfs_reachable(built, "page_main_white");
    check(reached.size() == 3 && reached.count("page_b"),
          "multi-landing/ambiguous/missing-ambiguous edges are not walkable");
    check(reachable_pages(edges).count("page_b") == 1,
          "reachable_pages composes filter + BFS");

    // ---- 3. Gate judgement over fake proposals ----
    const char* kGoodProposal = R"({
      "entry":"page_main_white",
      "evidence":{"support":3,"contradict":0},
      "success_outcome":"reached"
    })";
    mjson::Value good;
    check(parse(kGoodProposal, good), "good proposal parses");
    check(gate_pass(good), "support>=3 && contradict<=0 passes the gate");
    // An otherwise qualified but uncompiled proposal gets only the nav reason.
    check(has_reason(gate_reasons("TASK_OK", good, false), "未出现在 alas_nav_tasks.json"),
          "uncompiled qualified proposal gets the missing-from-nav reason");
    // gate_reasons for a qualified proposal that IS compiled has no reasons at all.
    check(gate_reasons("TASK_OK", good, true).empty(),
          "qualified compiled proposal has no gate reasons");

    const char* kBadProposal = R"({
      "entry":"page_mail",
      "evidence":{"support":2,"contradict":1},
      "success_outcome":null,
      "steps":[{"node":"ALAS_UI_MAIL_CLAIM","expect":"page_mail"}]
    })";
    mjson::Value bad;
    check(parse(kBadProposal, bad), "bad proposal parses");
    check(!gate_pass(bad), "support<3 or contradict>0 fails the gate");
    const std::vector<std::string> reasons = gate_reasons("TASK_MAIL_CLAIM", bad, false);
    check(has_reason(reasons, "contradict=1 > 0"), "gate reason: contradict");
    check(has_reason(reasons, "support=2 < 3"), "gate reason: support");
    check(has_reason(reasons, "success_outcome 缺失或非法: None"),
          "gate reason: invalid outcome (Python repr None)");
    check(has_reason(reasons, "禁词/邮件阻塞:"), "gate reason: forbidden token");
    check(!has_reason(gate_reasons("TASK_MAIL_CLAIM", bad, true), "未出现在 alas_nav_tasks.json"),
          "compiled proposal does not get the missing-from-nav reason");

    // ---- 4. task_pages extracts entry/expect/expect_page/expect_any ----
    const char* kProposalWithPages = R"({
      "entry":"page_main_white",
      "steps":[{"expect":"page_a","expect_page":"page_b",
                "expect_any":["page_c","not_a_page"]}],
      "exit":[{"expect":"page_d"}]
    })";
    mjson::Value with_pages;
    check(parse(kProposalWithPages, with_pages), "proposal with pages parses");
    const std::set<std::string> pages = task_pages(with_pages);
    check(pages.size() == 5, "task_pages collects 5 page_ values");
    check(pages.count("page_main_white") && pages.count("page_a") && pages.count("page_b")
          && pages.count("page_c") && pages.count("page_d"), "task_pages has all page refs");
    check(pages.count("not_a_page") == 0, "task_pages ignores non-page values");

    // ---- 5. trace line counting over fake lines ----
    const std::vector<std::string> lines {
        R"({"action":{"op":"task","task":"TASK_A"}})",
        R"({"action":{"op":"click","task":"TASK_B"}})",
        R"({"action":{"op":"task","task":""}})",
        "not json at all",
        R"({"action":{"op":"task","task":"TASK_A"}})",
        R"({"action":{"op":"task","task":123}})",
        R"({})"
    };
    Counts counts;
    for (const std::string& line : lines) {
        count_trace_line(line, counts);
    }
    check(counts.size() == 1, "only one distinct task counted");
    check(counts["TASK_A"] == 2, "two task lines counted once each");
    check(counts.find("TASK_B") == counts.end(), "click op is not a task call");
    check(counts.find("") == counts.end(), "empty task id is ignored");

    // ---- 6. safety minimal loader's hit priority (tasks exact, then token substring) ----
    SafetyPolicy policy;
    policy.tasks.push_back({ "TASK_MAIL_CLAIM_ALL", "mail forbidden" });
    policy.tasks.push_back({ "TASK_PURCHASE", "exact task reason" });
    policy.tokens.push_back({ "purchase", "token reason" });
    std::string why;
    check(policy.hit("TASK_MAIL_CLAIM_ALL", why) && why == "mail forbidden",
          "task exact match wins");
    check(policy.hit("TASK_PURCHASE_STUFF", why) && why == "token reason",
          "token substring is case-insensitive");
    check(policy.hit("TASK_PURCHASE", why) && why == "exact task reason",
          "tasks are checked before tokens");
    check(!policy.hit("TASK_SAFE", why), "safe task is not blocked");

    if (failures) {
        std::fprintf(stderr, "report_cli_test: %d failure(s)\n", failures);
        return 1;
    }
    std::printf("report_cli_test: all passed\n");
    return 0;
}
