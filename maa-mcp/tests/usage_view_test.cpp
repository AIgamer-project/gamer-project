/**
 * @file usage_view_test.cpp
 * @brief Device-free unit test of the JIT-7 high-frequency usage view.
 *
 * Pure logic: parse_entries / parse_plans / select_top / to_json over in-memory
 * JSON fixtures. No Session, no MaaFramework, no filesystem, no clock.
 * Build (from repo root):
 *   g++ -std=c++20 -O2 -Wall -Wextra -I maa-mcp/include \
 *       maa-mcp/tests/usage_view_test.cpp -o maa-mcp/build/usage_view_test.exe
 *   maa-mcp/build/usage_view_test.exe
 */

#include "maa_mcp/usage_view.hpp"

#include <cstdio>
#include <string>
#include <vector>

// Global scope so both the helpers in the unnamed namespace AND main() see the
// usage_view names (avoids relying on using-directive transitivity).
using namespace maa::usage_view;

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

// 3 entries + 2 plans. TASK_B deliberately has NO `share` (must default to 0)
// and is `blocked=true` (to_json must replace its call).
const char* kDoc = R"({
  "schema": 1,
  "how_to_call": "maa_task {\"id\": \"<id>\"}",
  "counting_rule": "count",
  "safety": "s",
  "source": {"episodes": 414},
  "entries": [
    {"rank":1,"id":"TASK_A","kind":"task","count":100,"share":0.5,"purpose":"a","call":"maa_task {\"id\": \"TASK_A\"}","compiled":true,"blocked":false,"blocked_reason":""},
    {"rank":2,"id":"TASK_B","kind":"task","count":50,"purpose":"b","call":"maa_task {\"id\": \"TASK_B\"}","compiled":false,"blocked":true,"blocked_reason":"forbidden"},
    {"rank":3,"id":"TASK_C","kind":"task","count":10,"share":0.05,"purpose":"c","call":"maa_task {\"id\": \"TASK_C\"}","compiled":true,"blocked":false,"blocked_reason":""}
  ],
  "plans": {"note":"n","items":[
    {"id":"PLAN_X","title":"x","steps":2,"call":"maa_plan {\"plan_id\": \"PLAN_X\"}"},
    {"id":"PLAN_Y","title":"y","steps":1,"call":"maa_plan {\"plan_id\": \"PLAN_Y\"}"}
  ]}
})";

UsageEntry mk(int rank, const char* id, bool blocked)
{
    UsageEntry e;
    e.rank = rank;
    e.id = id;
    e.kind = "task";
    e.count = 100 - rank;
    e.blocked = blocked;
    return e;
}

} // namespace

int main()
{
    // 1. Normal parse: 3 entries + 2 plans.
    mjson::Value root;
    check(parse(kDoc, root), "normal doc parses");
    std::vector<UsageEntry> entries;
    std::string err;
    check(parse_entries(root, entries, err), "parse_entries ok on normal doc");
    check(entries.size() == 3, "3 entries parsed");
    check(entries[0].id == "TASK_A" && entries[0].count == 100 && entries[0].share == 0.5,
          "entry A fields + share");
    check(entries[1].id == "TASK_B" && entries[1].share == 0.0 && entries[1].blocked,
          "entry B: missing share defaults to 0, blocked flag kept");
    check(entries[2].id == "TASK_C" && entries[2].count == 10,
          "entry C fields");
    std::vector<UsagePlan> plans;
    check(parse_plans(root, plans, err), "parse_plans ok on normal doc");
    check(plans.size() == 2 && plans[0].id == "PLAN_X" && plans[0].steps == 2
              && plans[1].id == "PLAN_Y" && plans[1].steps == 1,
          "2 plans parsed with steps");

    // 2. `entries` missing / wrong type -> false.
    std::vector<UsageEntry> bad;
    mjson::Value no_entries;
    check(parse(R"({"schema":1})", no_entries), "no-entries doc parses");
    check(!parse_entries(no_entries, bad, err), "missing entries -> false");
    check(!err.empty(), "err is filled on false");
    mjson::Value str_entries;
    check(parse(R"({"entries":"oops"})", str_entries), "string-entries doc parses");
    check(!parse_entries(str_entries, bad, err), "entries as string -> false");
    mjson::Value obj_entries;
    check(parse(R"({"entries":{"a":1}})", obj_entries), "object-entries doc parses");
    check(!parse_entries(obj_entries, bad, err), "entries as object -> false");
    // plans wrong type -> false too.
    std::vector<UsagePlan> bad_plans;
    check(!parse_plans(no_entries, bad_plans, err), "missing plans -> false");
    mjson::Value bad_items;
    check(parse(R"({"plans":{"items":"oops"}})", bad_items), "bad items doc parses");
    check(!parse_plans(bad_items, bad_plans, err), "plans.items not array -> false");

    // 3. A single row missing id (and one missing count) is skipped and counted;
    //    the remaining rows still parse, in order.
    mjson::Value skip_doc;
    check(parse(R"({"entries":[
        {"id":"A","count":5},
        {"count":4},
        {"id":"C"},
        {"id":"D","count":1}
      ],"plans":{"items":[]}})", skip_doc),
          "skip fixture parses");
    int skipped = -1;
    check(parse_entries(skip_doc, bad, err, &skipped), "parse_entries still true with bad rows");
    check(bad.size() == 2 && bad[0].id == "A" && bad[1].id == "D",
          "missing-id / missing-count rows skipped, others keep order");
    check(skipped == 2, "skipped rows counted");

    // 4. select_top: truncation keeps order, blocked filter keeps order,
    //    top overflow returns all.
    std::vector<UsageEntry> v = {
        mk(1, "E1", false), mk(2, "E2", true), mk(3, "E3", false), mk(4, "E4", false)
    };
    std::vector<UsageEntry> t2 = select_top(v, 2, true);
    check(t2.size() == 2 && t2[0].id == "E1" && t2[1].id == "E2",
          "select_top(2,true) truncates keeping file order");
    std::vector<UsageEntry> t3 = select_top(v, 3, false);
    check(t3.size() == 2 && t3[0].id == "E1" && t3[1].id == "E3",
          "include_blocked=false drops blocked, other rows keep order");
    std::vector<UsageEntry> tall = select_top(v, 100, true);
    check(tall.size() == 4 && tall[0].id == "E1" && tall[3].id == "E4",
          "top overflow returns all rows in order");
    std::vector<UsageEntry> tall_nb = select_top(v, 100, false);
    check(tall_nb.size() == 3 && tall_nb[0].id == "E1" && tall_nb[1].id == "E3"
              && tall_nb[2].id == "E4",
          "top overflow + blocked filter returns all non-blocked in order");
    std::vector<UsageEntry> t1 = select_top(v, 1, true);
    check(t1.size() == 1 && t1[0].id == "E1", "select_top(1,true) returns just the first");

    // 5. to_json: blocked=true entry's call is replaced (even when included).
    std::vector<UsageEntry> with_blocked = { mk(1, "E1", false), mk(2, "B", true) };
    with_blocked[0].call = "maa_task {\"id\": \"E1\"}";
    with_blocked[1].call = "maa_task {\"id\": \"B\"}"; // must be replaced
    mjson::Value arr = to_json(with_blocked);
    check(arr.is_array() && arr.items().size() == 2, "to_json(entries) is a 2-element array");
    const mjson::Value* c0 = arr.items()[0].find("call");
    const mjson::Value* c1 = arr.items()[1].find("call");
    check(c0 && c0->as_string() == "maa_task {\"id\": \"E1\"}", "non-blocked call preserved");
    check(c1 && c1->as_string() == std::string(kBlockedCallPlaceholder),
          "blocked call replaced with placeholder");
    const mjson::Value* b1 = arr.items()[1].find("blocked");
    check(b1 && b1->as_bool(), "blocked flag still true in json");
    // plans projection: {id,title,steps,call}.
    mjson::Value parr = to_json(plans);
    check(parr.is_array() && parr.items().size() == 2, "to_json(plans) is a 2-element array");
    const mjson::Value* pid = parr.items()[0].find("id");
    const mjson::Value* psteps = parr.items()[0].find("steps");
    check(pid && pid->as_string() == "PLAN_X" && psteps && psteps->as_int() == 2,
          "plan id/steps projected");

    if (failures == 0) {
        std::puts("usage_view_test: PASS");
        return 0;
    }
    std::fprintf(stderr, "usage_view_test: %d check(s) failed\n", failures);
    return 1;
}
