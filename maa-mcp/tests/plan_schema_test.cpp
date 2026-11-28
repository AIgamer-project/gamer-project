/**
 * @file plan_schema_test.cpp
 * @brief Deterministic, device-free test of plan_schema.hpp.
 *
 * Build (from repo root):
 *   g++ -std=c++20 -I maa-mcp/include maa-mcp/tests/plan_schema_test.cpp \
 *       -o maa-mcp/build/plan_schema_test.exe
 *   maa-mcp/build/plan_schema_test.exe
 */
#include "maa_mcp/plan_schema.hpp"
#include "maa_mcp/safety_policy.hpp"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>

namespace {

using mjson::Value;

int failures = 0;

void check(bool cond, const std::string& what)
{
    if (!cond) {
        std::fprintf(stderr, "FAIL: %s\n", what.c_str());
        ++failures;
    }
}

Value make_step(const char* kind, const char* ref, Value extra = Value::object())
{
    Value step = extra.is_object() ? std::move(extra) : Value::object();
    step.set("kind", kind);
    step.set("ref", ref);
    return step;
}

Value make_plan(const char* id, const char* entry, Value steps)
{
    Value plan = Value::object();
    plan.set("id", id);
    plan.set("title", "test plan");
    plan.set("created", "2026-11-14");
    plan.set("entry", entry);
    plan.set("steps", std::move(steps));
    return plan;
}

maa::plan::Context make_context()
{
    maa::plan::Context ctx;
    // page_mail 故意放进已知页，确保它先撞“点名禁止”而不是“未知页”。
    ctx.pages = { "page_main_white", "page_dock", "page_mail" };
    ctx.compiled_tasks = { "TASK_DAILY_OPEN" };
    ctx.require_compiled = true;
    return ctx;
}

bool rejects(const std::string& label, const Value& plan, const std::string& expected)
{
    maa::plan::Plan out;
    std::string err;
    const bool ok = maa::plan::validate_plan(plan, make_context(), out, err);
    const bool matched = !ok && (expected.empty() || err.find(expected) != std::string::npos);
    if (!matched) {
        std::fprintf(stderr, "FAIL: %s（ok=%d err=%s）\n", label.c_str(), ok ? 1 : 0, err.c_str());
        ++failures;
    }
    return matched;
}

bool read_text_file(const std::filesystem::path& path, std::string& out)
{
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        return false;
    }
    out.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
    return true;
}

/// 从当前目录起向上最多 4 层，找同时含 pages.json 与已编译任务的目录（即仓库根）。
std::filesystem::path find_repo_root()
{
    std::error_code ec;
    std::filesystem::path dir = std::filesystem::current_path(ec);
    if (ec) {
        return {};
    }
    for (int level = 0; level < 4; level++) {
        const bool has_pages =
            std::filesystem::exists(dir / "maa-alas" / "graph" / "pages.json", ec);
        const bool has_tasks =
            std::filesystem::exists(dir / "tools" / "alas2maa" / "out" / "pipeline" / "alas_nav_tasks.json", ec);
        if (has_pages && has_tasks) {
            return dir;
        }
        if (!dir.has_parent_path()) {
            break;
        }
        dir = dir.parent_path();
    }
    return {};
}

/// --validate <plan.json>：用真实 pages/已编译任务做校验，供 Python 侧对齐判定。
int run_validate(const std::filesystem::path& plan_path)
{
    const std::filesystem::path root = find_repo_root();
    if (root.empty()) {
        std::fprintf(stderr, "error: 无法定位仓库根（需含 maa-alas/graph/pages.json 与 tools/alas2maa/out/pipeline/alas_nav_tasks.json）\n");
        return 2;
    }

    std::string plan_text;
    if (!read_text_file(plan_path, plan_text)) {
        std::fprintf(stderr, "error: 无法读取计划文件: %s\n", plan_path.string().c_str());
        return 2;
    }
    std::string err;
    Value doc;
    if (!Value::parse(plan_text, doc, err)) {
        std::fprintf(stderr, "error: 计划 JSON 解析失败: %s\n", err.c_str());
        return 2;
    }

    std::string pages_text;
    if (!read_text_file(root / "maa-alas" / "graph" / "pages.json", pages_text)) {
        std::fprintf(stderr, "error: 无法读取 pages.json\n");
        return 2;
    }
    Value pages_doc;
    if (!Value::parse(pages_text, pages_doc, err)) {
        std::fprintf(stderr, "error: pages.json 解析失败: %s\n", err.c_str());
        return 2;
    }

    std::string tasks_text;
    if (!read_text_file(root / "tools" / "alas2maa" / "out" / "pipeline" / "alas_nav_tasks.json", tasks_text)) {
        std::fprintf(stderr, "error: 无法读取 alas_nav_tasks.json\n");
        return 2;
    }
    Value tasks_doc;
    if (!Value::parse(tasks_text, tasks_doc, err)) {
        std::fprintf(stderr, "error: alas_nav_tasks.json 解析失败: %s\n", err.c_str());
        return 2;
    }

    maa::plan::Context ctx;
    ctx.pages = maa::plan::pages_from_document(pages_doc);
    ctx.compiled_tasks = maa::plan::compiled_from_document(tasks_doc);
    ctx.require_compiled = true;

    std::vector<maa::plan::PlanDoc> docs;
    if (!maa::plan::explode_plan_document(doc, docs, err)) {
        std::printf("rejected: %s\n", err.c_str());
        return 1;
    }

    // 先全部校验再输出，确保拒绝时 stdout 只有一行 rejected:。
    std::vector<std::string> accepted_ids;
    for (const auto& item : docs) {
        maa::plan::Plan plan;
        std::string reason;
        if (!maa::plan::validate_plan(item.value, ctx, plan, reason, item.key)) {
            std::printf("rejected: %s\n", reason.c_str());
            return 1;
        }
        accepted_ids.push_back(plan.id);
    }
    for (const auto& id : accepted_ids) {
        std::printf("accepted %s\n", id.c_str());
    }
    return 0;
}

} // namespace

int run_self_test()
{
    using namespace maa::plan;

    // 1. v1 计划：不写任何 v2 字段也能通过，缺省值等于 v1 行为。
    {
        Value steps = Value::array();
        steps.push_back(make_step("task", "TASK_DAILY_OPEN"));
        Value plan = make_plan("PLAN_V1", "page_main_white", steps);

        Plan out;
        std::string err;
        check(validate_plan(plan, make_context(), out, err), "v1 plan accepted: " + err);
        check(out.steps.size() == 1, "v1 step count");
        check(!out.steps[0].optional, "optional defaults false");
        check(out.steps[0].on_fail == "stop", "on_fail defaults stop");
        check(out.steps[0].expect_outcome == "reached", "expect_outcome defaults reached");
        check(out.steps[0].repeat == 1, "repeat defaults 1");
        check(!out.steps[0].once_per_day, "once_per_day defaults false");
    }

    // 2. v2 计划：显式字段被原样保留，goto 引用走 pages 集合。
    {
        Value first = Value::object();
        first.set("kind", "task");
        first.set("ref", "TASK_DAILY_OPEN");
        first.set("optional", true);
        first.set("on_fail", "skip");
        first.set("expect_outcome", "claimed");
        first.set("repeat", 3);
        first.set("once_per_day", true);
        Value second = make_step("goto", "page_dock");
        Value steps = Value::array();
        steps.push_back(first);
        steps.push_back(second);
        Value plan = make_plan("PLAN_V2", "page_main_white", steps);

        Plan out;
        std::string err;
        check(validate_plan(plan, make_context(), out, err), "v2 plan accepted: " + err);
        check(out.steps[0].optional && out.steps[0].once_per_day, "v2 booleans kept");
        check(out.steps[0].on_fail == "skip", "v2 on_fail kept");
        check(out.steps[0].expect_outcome == "claimed", "v2 expect_outcome kept");
        check(out.steps[0].repeat == 3, "v2 repeat kept");
        check(out.steps[1].kind == "goto" && out.steps[1].ref == "page_dock", "goto ref kept");
    }

    // 3. 非法计划：入口页、成员校验、禁词、字段白名单、成功 outcome 取值。
    {
        Value steps = Value::array();
        steps.push_back(make_step("task", "TASK_DAILY_OPEN"));

        rejects("unknown entry", make_plan("PLAN_X", "page_not_exists", steps), "entry 不是已知页");

        Value mail_entry = make_plan("PLAN_X", "page_mail", steps);
        rejects("mail entry", mail_entry, "禁止");

        Value unknown_task = Value::array();
        unknown_task.push_back(make_step("task", "TASK_NOT_COMPILED"));
        rejects("task not compiled", make_plan("PLAN_X", "page_main_white", unknown_task),
                "未在 alas_nav_tasks.json");

        Value no_prefix = Value::array();
        no_prefix.push_back(make_step("task", "DAILY_OPEN"));
        rejects("task prefix", make_plan("PLAN_X", "page_main_white", no_prefix), "TASK_");

        Value mail_task = Value::array();
        mail_task.push_back(make_step("task", "TASK_MAIL_CLAIM_ALL"));
        rejects("forbidden task name", make_plan("PLAN_X", "page_main_white", mail_task), "禁止");

        Value buy_task = Value::array();
        buy_task.push_back(make_step("task", "TASK_BUY_THING"));
        rejects("forbidden token in ref", make_plan("PLAN_X", "page_main_white", buy_task), "禁止词");

        Value purchase_plan = make_plan("PLAN_PURCHASE", "page_main_white", steps);
        rejects("forbidden token in id", purchase_plan, "禁止词");

        Value goto_mail = Value::array();
        goto_mail.push_back(make_step("goto", "page_mail"));
        rejects("forbidden goto page", make_plan("PLAN_X", "page_main_white", goto_mail), "禁止");

        Value unknown_goto = Value::array();
        unknown_goto.push_back(make_step("goto", "page_not_exists"));
        rejects("unknown goto page", make_plan("PLAN_X", "page_main_white", unknown_goto), "未知的 page");

        Value extra_top = make_plan("PLAN_X", "page_main_white", steps);
        extra_top.set("notes", "nope");
        rejects("unknown top key", extra_top, "未知键");

        Value bad_step = make_step("task", "TASK_DAILY_OPEN");
        bad_step.set("extra", 1);
        Value bad_steps = Value::array();
        bad_steps.push_back(bad_step);
        rejects("unknown step key", make_plan("PLAN_X", "page_main_white", bad_steps), "未知键");

        Value bad_kind = Value::array();
        bad_kind.push_back(make_step("click", "TASK_DAILY_OPEN"));
        rejects("bad kind", make_plan("PLAN_X", "page_main_white", bad_kind), "kind");

        Value bad_optional = Value::array();
        Value opt_step = make_step("task", "TASK_DAILY_OPEN");
        opt_step.set("optional", "false");
        bad_optional.push_back(opt_step);
        rejects("string optional", make_plan("PLAN_X", "page_main_white", bad_optional), "optional");

        Value bad_once = Value::array();
        Value once_step = make_step("task", "TASK_DAILY_OPEN");
        once_step.set("once_per_day", "false");
        bad_once.push_back(once_step);
        rejects("string once_per_day", make_plan("PLAN_X", "page_main_white", bad_once), "once_per_day");

        Value bad_repeat = Value::array();
        Value repeat_step = make_step("task", "TASK_DAILY_OPEN");
        repeat_step.set("repeat", 6);
        bad_repeat.push_back(repeat_step);
        rejects("repeat out of range", make_plan("PLAN_X", "page_main_white", bad_repeat), "repeat");

        Value float_repeat = Value::array();
        Value float_step = make_step("task", "TASK_DAILY_OPEN");
        float_step.set("repeat", 1.5);
        float_repeat.push_back(float_step);
        rejects("repeat not integer", make_plan("PLAN_X", "page_main_white", float_repeat), "repeat");

        Value bad_outcome = Value::array();
        Value outcome_step = make_step("task", "TASK_DAILY_OPEN");
        outcome_step.set("expect_outcome", "done");
        bad_outcome.push_back(outcome_step);
        rejects("bad expect_outcome", make_plan("PLAN_X", "page_main_white", bad_outcome),
                "expect_outcome");

        Value bad_on_fail = Value::array();
        Value on_fail_step = make_step("task", "TASK_DAILY_OPEN");
        on_fail_step.set("on_fail", "retry");
        bad_on_fail.push_back(on_fail_step);
        rejects("bad on_fail", make_plan("PLAN_X", "page_main_white", bad_on_fail), "on_fail");

        Value bad_created = make_plan("PLAN_X", "page_main_white", steps);
        bad_created.set("created", "2026/11/14");
        rejects("bad created", bad_created, "created");

        Value empty_title = make_plan("PLAN_X", "page_main_white", steps);
        empty_title.set("title", "");
        rejects("empty title", empty_title, "title");

        Value empty_steps = make_plan("PLAN_X", "page_main_white", Value::array());
        rejects("empty steps", empty_steps, "steps");
    }

    // 4. 容器展开：数组 / 对象 / 单计划三种形态。
    {
        Value step = make_step("task", "TASK_DAILY_OPEN");
        Value steps = Value::array();
        steps.push_back(step);
        Value a = make_plan("PLAN_A", "page_main_white", steps);
        Value b = make_plan("PLAN_B", "page_main_white", steps);

        Value array_doc = Value::object();
        Value list = Value::array();
        list.push_back(a);
        list.push_back(b);
        array_doc.set("schema", 2);
        array_doc.set("plans", list);
        std::vector<PlanDoc> docs;
        std::string err;
        check(explode_plan_document(array_doc, docs, err), "array container explodes: " + err);
        check(docs.size() == 2, "array container count");

        Value object_doc = Value::object();
        Value table = Value::object();
        table.set("PLAN_A", a);
        table.set("PLAN_B", b);
        object_doc.set("schema", 2);
        object_doc.set("plans", table);
        check(explode_plan_document(object_doc, docs, err), "object container explodes: " + err);
        check(docs.size() == 2, "object container count");
        check(!docs[0].key.empty(), "object container keeps key");

        check(explode_plan_document(a, docs, err), "single plan explodes: " + err);
        check(docs.size() == 1 && docs[0].key.empty(), "single plan count");

        Value bad_doc = Value::object();
        bad_doc.set("schema", 2);
        bad_doc.set("plans", Value::object());
        check(!explode_plan_document(bad_doc, docs, err), "empty plans object rejected");

        // 对象容器的键可作为缺失 id 的兜底。
        Value no_id = Value::object();
        no_id.set("title", "from key");
        no_id.set("created", "2026-11-14");
        no_id.set("entry", "page_main_white");
        no_id.set("steps", steps);
        Plan out;
        check(validate_plan(no_id, make_context(), out, err, "PLAN_FROM_KEY"), "fallback id used");
        check(out.id == "PLAN_FROM_KEY", "fallback id value");
    }

    // 5. proposal 节点扫描：purchase / buy / mail 都命中，正常节点不命中。
    {
        Value proposal = Value::object();
        Value steps = Value::array();
        Value step = Value::object();
        step.set("node", "ALAS_UI_FAKE_PURCHASE");
        steps.push_back(step);
        proposal.set("steps", steps);
        std::string hit;
        check(scan_proposal_forbidden(proposal, hit) && hit == "ALAS_UI_FAKE_PURCHASE",
              "proposal purchase node detected");

        Value clean = Value::object();
        Value clean_steps = Value::array();
        Value clean_step = Value::object();
        clean_step.set("node", "ALAS_UI_MAIN_GOTO_CAMPAIGN");
        clean_steps.push_back(clean_step);
        clean.set("steps", clean_steps);
        hit.clear();
        check(!scan_proposal_forbidden(clean, hit), "clean proposal passes");

        Value empty_check = Value::object();
        Value names = Value::array();
        names.push_back("ALAS_MAIL_EMPTY");
        empty_check.set("empty_check", names);
        hit.clear();
        check(scan_proposal_forbidden(empty_check, hit), "proposal empty_check mail detected");
    }

    // 6. 台账：键格式、写入/读取、损坏 fail-closed、记分规则。
    {
        check(ledger_key("2026-11-14", "PLAN_A", 2, "TASK_DAILY_OPEN")
                  == "2026-11-14|PLAN_A|2|TASK_DAILY_OPEN",
              "ledger key format");

        LedgerEntries entries;
        const std::string key = ledger_key("2026-11-14", "PLAN_A", 0, "TASK_DAILY_OPEN");
        check(!ledger_should_skip(entries, key), "empty ledger does not skip");
        check(!ledger_record(entries, false, "reached", "reached", key), "not once_per_day -> no record");
        check(!ledger_record(entries, true, "reached", "empty", key), "empty -> no record");
        check(!ledger_record(entries, true, "claimed", "reached", key), "outcome mismatch -> no record");
        check(ledger_record(entries, true, "reached", "reached", key), "match -> record");
        check(ledger_should_skip(entries, key), "recorded key skips");

        const std::filesystem::path dir =
            std::filesystem::temp_directory_path() / "maa_plan_schema_test";
        std::filesystem::remove_all(dir);
        const std::filesystem::path path = dir / "ledger" / ".plan-ledger.json";

        LedgerEntries loaded;
        std::string err;
        check(ledger_load(path, loaded, err), "missing ledger loads empty: " + err);
        check(loaded.empty(), "missing ledger is empty");

        check(ledger_save(path, entries, err), "ledger save: " + err);
        check(ledger_load(path, loaded, err), "ledger reload: " + err);
        check(loaded.size() == 1 && loaded[key] == "reached", "ledger roundtrip");

        {
            std::ofstream broken(path, std::ios::binary | std::ios::trunc);
            broken << "{not json";
        }
        loaded.clear();
        check(!ledger_load(path, loaded, err), "corrupted ledger rejected");
        check(err.find("台账损坏") != std::string::npos, "corrupted ledger message");

        std::filesystem::remove_all(dir);
    }

    // 7. 同一计划连续跑两次：第一次记录台账，第二次全部 SKIPPED 且幂等成功。
    {
        LedgerEntries entries;
        const std::string key = ledger_key("2026-11-14", "PLAN_ONCE", 0, "TASK_DAILY_OPEN");
        const bool once = true;
        const std::string expect = "reached";

        // 第一次：尚未记录，执行成功并写台账。
        check(!ledger_should_skip(entries, key), "run1 not skipped");
        check(ledger_record(entries, once, expect, "reached", key), "run1 records ledger");
        const RunSummary first = summarize_run(1, 1, 0, 0, 1);
        std::printf("two-run: run1 ok=%d all_skipped=%d passed=1/1 ledger_skipped=0\n",
                    first.ok ? 1 : 0, first.all_skipped ? 1 : 0);
        check(first.ok && !first.all_skipped, "run1 ok and not all_skipped");

        // 第二次：台账命中，全部步骤 SKIPPED；passed 仍为 0，但必须判成功。
        check(ledger_should_skip(entries, key), "run2 skipped");
        const RunSummary second = summarize_run(0, 1, 1, 1, 1);
        std::printf("two-run: run2 ok=%d all_skipped=%d passed=0/1 ledger_skipped=1 note=%s\n",
                    second.ok ? 1 : 0, second.all_skipped ? 1 : 0, second.note.c_str());
        check(second.ok, "run2 idempotent ok");
        check(second.all_skipped, "run2 all_skipped");
        check(!second.note.empty(), "run2 explains why");

        // required_total=0（全 optional）：ok 恒为 true，并给出明确口径。
        const RunSummary optional_only = summarize_run(0, 0, 0, 0, 3);
        std::printf("optional-only: ok=%d all_skipped=%d note=%s\n",
                    optional_only.ok ? 1 : 0, optional_only.all_skipped ? 1 : 0,
                    optional_only.note.c_str());
        check(optional_only.ok && !optional_only.note.empty(), "required_total=0 -> ok + note");

        // required 步被跳过但另有 required 步失败：仍应判失败。
        const RunSummary mixed = summarize_run(0, 2, 1, 2, 3);
        check(!mixed.ok, "skipped + failed required -> not ok");
    }

    // 8. 安全清单可注入：换一份 safety.json（临时文件），plan 校验结果随之变化。
    //    真实配置只读不写；这里显式证明"禁词/禁页/禁任务全部来自清单"。
    {
        const std::filesystem::path dir =
            std::filesystem::temp_directory_path() / "maa_plan_safety_test";
        std::filesystem::remove_all(dir);
        std::filesystem::create_directories(dir);
        const std::filesystem::path path = dir / "safety.json";
        {
            std::ofstream out(path, std::ios::binary | std::ios::trunc);
            out << R"({
              "schema": 1,
              "tokens": [
                {"value":"purchase","disabled":true,"why":"x","source":"test","since":"2026-11-19"},
                {"value":"buy","disabled":true,"why":"x","source":"test","since":"2026-11-19"},
                {"value":"mail","disabled":false,"why":"","source":"test","since":"2026-11-19"},
                {"value":"gift","disabled":true,"why":"test gift","source":"test","since":"2026-11-19"}
              ],
              "pages": [
                {"value":"page_mail","disabled":false,"why":"","source":"test","since":"2026-11-19"}
              ],
              "tasks": [
                {"value":"TASK_MAIL_CLAIM_ALL","disabled":false,"why":"","source":"test","since":"2026-11-19"}
              ]
            })";
        }

        maa::safety::SafetyPolicy changed_policy;
        std::string err;
        check(maa::safety::load_policy_file(path, changed_policy, err),
              "temp safety loads: " + err);

        Context changed = make_context();
        changed.safety = &changed_policy;
        changed.compiled_tasks.insert("TASK_MAIL_CLAIM_ALL");

        Value steps = Value::array();
        steps.push_back(make_step("task", "TASK_DAILY_OPEN"));

        // 默认清单禁 mail；临时清单放行 -> 由拒绝变通过。
        const Value mail_id = make_plan("PLAN_MAIL", "page_main_white", steps);
        Plan out;
        check(!validate_plan(mail_id, make_context(), out, err),
              "mail id rejected by default policy");
        check(validate_plan(mail_id, changed, out, err),
              "mail id accepted after policy change: " + err);

        // 临时清单新禁 gift -> 由通过变拒绝。
        const Value gift_id = make_plan("PLAN_GIFT", "page_main_white", steps);
        check(validate_plan(gift_id, make_context(), out, err),
              "gift id accepted by default policy");
        err.clear();
        check(!validate_plan(gift_id, changed, out, err), "gift id rejected after policy change");
        check(err.find("禁止词") != std::string::npos, "gift rejection reason from policy");

        // page / task 同样从清单读：临时清单放行 page_mail 与 TASK_MAIL_CLAIM_ALL。
        Value mail_steps = Value::array();
        mail_steps.push_back(make_step("task", "TASK_MAIL_CLAIM_ALL"));
        const Value relaxed_plan = make_plan("PLAN_RELAXED", "page_mail", mail_steps);
        check(!validate_plan(relaxed_plan, make_context(), out, err),
              "mail page/task rejected by default policy");
        err.clear();
        check(validate_plan(relaxed_plan, changed, out, err),
              "mail page/task accepted after policy change: " + err);

        std::filesystem::remove_all(dir);
    }

    if (failures == 0) {
        std::puts("plan_schema_test: PASS");
        return 0;
    }
    std::fprintf(stderr, "plan_schema_test: %d check(s) failed\n", failures);
    return 1;
}

int main(int argc, char** argv)
{
    // 无参数：保持既有单测行为与输出完全不变。
    if (argc == 1) {
        return run_self_test();
    }
    // --validate <plan.json>：与 maa-alas/plan.py --check 做判定一致性比对。
    if (argc == 3 && std::string_view(argv[1]) == "--validate") {
        return run_validate(argv[2]);
    }
    std::fprintf(stderr, "usage: plan_schema_test.exe [--validate <plan.json>]\n");
    return 2;
}
