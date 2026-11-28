/**
 * @file task_dry_run_test.cpp
 * @brief Deterministic, device-free test of task_validation.hpp.
 *
 * Exercises the *same* pure helpers used by `maa_task dry_run:true`, with
 * in-memory fixtures (no Session, no MaaFramework, no filesystem, no device):
 *   - valid task (TASK_DAILY_OPEN-shaped chain) -> ok / route_ok true
 *   - unknown node -> ok=false with an "unknown node" issue
 *   - broken chain -> ok=false / route_ok=false / step not reachable
 *
 * Build (from repo root):
 *   g++ -std=c++20 -I maa-mcp/include maa-mcp/tests/task_dry_run_test.cpp \
 *       -o maa-mcp/build/task_dry_run_test.exe
 *   maa-mcp/build/task_dry_run_test.exe
 * build.ps1 compiles and runs it automatically.
 */
#include "maa_mcp/task_validation.hpp"

#include <cstdio>
#include <string>
#include <utility>
#include <vector>

namespace {

using mjson::Value;
using namespace maa::task_validation;

int failures = 0;

void check(bool cond, const std::string& what)
{
    if (!cond) {
        std::fprintf(stderr, "FAIL: %s\n", what.c_str());
        ++failures;
    }
}

bool has_issue(const Result& r, const std::string& needle)
{
    for (const std::string& issue : r.issues) {
        if (issue.find(needle) != std::string::npos) {
            return true;
        }
    }
    return false;
}

/// Nodes = pipeline (resource bundle) U local; pages = pages.json; edges = graph.
Context base_context()
{
    Context ctx;
    ctx.nodes = {
        "B_MAIN_CAMPAIGN", "B_CAMPAIGN_DAILY", "B_FLEET_DAILY",
        "PAGE_CHECK", "EXPECT_NODE_OK",
    };
    ctx.pages = {
        "page_main_white", "page_campaign_menu", "page_daily", "page_fleet",
    };
    ctx.alias = { { "page_main", "page_main_white" } };
    ctx.edges = {
        { "page_main_white", "B_MAIN_CAMPAIGN", { "page_campaign_menu" } },
        { "page_campaign_menu", "B_CAMPAIGN_DAILY", { "page_daily" } },
        { "page_fleet", "B_FLEET_DAILY", { "page_daily" } },
    };
    return ctx;
}

Value step(const char* node, const char* expect)
{
    Value s = Value::object();
    s.set("node", node);
    s.set("expect", expect);
    return s;
}

Value proposal(const char* id, const char* entry, std::vector<Value> steps)
{
    Value p = Value::object();
    p.set("id", id);
    p.set("entry", entry);
    p.set("success_outcome", "reached");
    Value arr = Value::array();
    for (Value& s : steps) {
        arr.push_back(std::move(s));
    }
    p.set("steps", std::move(arr));
    Value exit = Value::array();
    p.set("exit", std::move(exit));
    return p;
}

} // namespace

int main()
{
    const Context ctx = base_context();

    // 1. Valid task: mirrors TASK_DAILY_OPEN. entry -> campaign_menu -> daily.
    {
        std::vector<Value> steps;
        steps.push_back(step("B_MAIN_CAMPAIGN", "page_campaign_menu"));
        steps.push_back(step("B_CAMPAIGN_DAILY", "page_daily"));
        const Value p = proposal("TASK_DAILY_OPEN", "page_main_white", std::move(steps));

        const Result r = validate(p, ctx);
        check(r.ok, "valid task: ok=true");
        check(r.issues.empty(), "valid task: no issues");
        check(r.entry_reachable, "valid task: entry reachable");
        check(r.route_ok, "valid task: route_ok=true");
        check(r.task == "TASK_DAILY_OPEN" && r.entry == "page_main_white",
              "valid task: id/entry parsed");
        check(r.steps.size() == 2, "valid task: two step rows");
        check(r.steps.size() == 2 && r.steps[0].reachable_from_previous,
              "valid task: step 1 reachable from entry");
        check(r.steps.size() == 2 && r.steps[1].reachable_from_previous,
              "valid task: step 2 reachable from step 1 expect");
        check(r.steps.size() == 2 && r.steps[0].index == 1 && r.steps[1].index == 2,
              "valid task: 1-based indices");

        // The exact JSON shape returned to CI.
        const Value j = to_json(r);
        check(j.find("dry_run") && j.find("dry_run")->is_bool() && j.find("dry_run")->as_bool(),
              "valid task: json dry_run:true");
        check(j.find("ok") && j.find("ok")->as_bool(), "valid task: json ok:true");
        check(j.find("route_ok") && j.find("route_ok")->as_bool(), "valid task: json route_ok:true");
        check(j.find("steps") && j.find("steps")->is_array(), "valid task: json steps array");
        check(j.find("issues") && j.find("issues")->is_array(), "valid task: json issues array");
        check(j.find("task") && j.find("task")->as_string() == "TASK_DAILY_OPEN",
              "valid task: json task id");
    }

    // 2. Unknown node: not in resource bundle metadata nor local nodes.
    {
        std::vector<Value> steps;
        steps.push_back(step("GHOST_NODE", "page_campaign_menu"));
        const Value p = proposal("TASK_BAD_NODE", "page_main_white", std::move(steps));

        const Result r = validate(p, ctx);
        check(!r.ok, "unknown node: ok=false");
        check(has_issue(r, "unknown node 'GHOST_NODE'"),
              "unknown node: reports unknown node");
        check(has_issue(r, "resource bundle metadata or local nodes"),
              "unknown node: issue names the node source");
        const Value j = to_json(r);
        check(j.find("ok") && !j.find("ok")->as_bool(), "unknown node: json ok=false");
    }

    // 3. Broken chain: step 2's button lives on page_fleet, but step 1 lands on
    //    page_campaign_menu -> step 2 cannot be reached from the previous page.
    {
        std::vector<Value> steps;
        steps.push_back(step("B_MAIN_CAMPAIGN", "page_campaign_menu"));
        steps.push_back(step("B_FLEET_DAILY", "page_daily"));
        const Value p = proposal("TASK_BROKEN", "page_main_white", std::move(steps));

        const Result r = validate(p, ctx);
        check(!r.ok, "broken chain: ok=false");
        check(!r.route_ok, "broken chain: route_ok=false");
        check(r.steps.size() == 2 && r.steps[0].reachable_from_previous,
              "broken chain: step 1 still reachable");
        check(r.steps.size() == 2 && !r.steps[1].reachable_from_previous,
              "broken chain: step 2 not reachable_from_previous");
        check(has_issue(r, "has no edge from 'page_campaign_menu'"),
              "broken chain: reports missing from-page edge");
    }

    // 4. Wrong expect page (TASK_EXERCISE_BAD-shaped): the button exists on the
    //    previous page but does not land on the declared expect page.
    {
        std::vector<Value> steps;
        steps.push_back(step("B_MAIN_CAMPAIGN", "page_fleet")); // valid page, wrong landing
        const Value p = proposal("TASK_EXERCISE_BAD", "page_main_white", std::move(steps));

        const Result r = validate(p, ctx);
        check(!r.ok, "wrong expect: ok=false");
        check(!r.route_ok, "wrong expect: route_ok=false");
        check(has_issue(r, "not a landing page"), "wrong expect: reports landing mismatch");
        // page_fleet is a known page, so it must NOT be reported as an unknown page.
        check(!has_issue(r, "unknown expect page"), "wrong expect: known page not flagged unknown");
    }

    // 5. exit[] is parsed and its node names validated too.
    {
        std::vector<Value> steps;
        steps.push_back(step("B_MAIN_CAMPAIGN", "page_campaign_menu"));
        Value p = proposal("TASK_BAD_EXIT", "page_main_white", std::move(steps));
        Value bad_exit = Value::array();
        bad_exit.push_back(step("MISSING_EXIT_NODE", ""));
        p.set("exit", std::move(bad_exit));

        const Result r = validate(p, ctx);
        check(!r.ok, "bad exit: ok=false");
        check(has_issue(r, "unknown node 'MISSING_EXIT_NODE'"), "bad exit: parsed and validated");
    }

    // 6. error_json keeps the dry-run shape for source-level failures.
    {
        const Value j = error_json("TASK_X", "proposal not found");
        check(j.find("ok") && !j.find("ok")->as_bool(), "error_json: ok=false");
        check(j.find("dry_run") && j.find("dry_run")->as_bool(), "error_json: dry_run:true");
        check(j.find("issues") && j.find("issues")->is_array(), "error_json: issues array");
        check(j.find("route_ok") && !j.find("route_ok")->as_bool(), "error_json: route_ok=false");
    }

    if (failures == 0) {
        std::puts("task_dry_run_test: PASS");
        return 0;
    }
    std::fprintf(stderr, "task_dry_run_test: %d check(s) failed\n", failures);
    return 1;
}
