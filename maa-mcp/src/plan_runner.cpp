/**
 * @file plan_runner.cpp
 * @brief `maa_plan`：在服务端执行 plans 目录下的计划文件，复用 maa_task / maa_goto 的内部实现。
 *
 * 不调用 Python；校验、台账、on_fail 再锚定都在 C++ 内完成。
 * outcome 语义与 tests/plan_run.py 对齐：缺 outcome 记 unknown，ok 不参与判定；
 * 唯一差异是 maa_goto 本身不产出业务 outcome，这里按 ok 映射为 reached / failed。
 */

#include "maa_mcp/plan_runner.hpp"

#include "maa_mcp/plan_schema.hpp"
#include "maa_mcp/progressive.hpp"
#include "maa_mcp/safety_policy.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace maa {
namespace plan_runner {
namespace {

namespace fs = std::filesystem;

constexpr const char* kGraphDir = "maa-alas/graph";
constexpr const char* kCompiledTasks = "tools/alas2maa/out/pipeline/alas_nav_tasks.json";
constexpr const char* kProposalsDir = "maa-alas/tasks/proposals";
constexpr const char* kSafety = "maa-alas/config/safety.json";
constexpr const char* kHomePage = "page_main_white";

std::string read_string(const mjson::Value& args, const char* key, const std::string& def = {})
{
    const mjson::Value* value = args.find(key);
    if (!value || value->is_null()) {
        return def;
    }
    if (value->is_string()) {
        return value->as_string();
    }
    if (value->is_number() || value->is_bool()) {
        return value->dump();
    }
    return def;
}

bool read_bool(const mjson::Value& args, const char* key, bool def)
{
    const mjson::Value* value = args.find(key);
    if (!value || !value->is_bool()) {
        return def;
    }
    return value->as_bool();
}

/// 相对仓库根解析路径；服务端从 build/ 或仓库根启动都能找到同一份文件。
fs::path resolve_existing(const std::string& configured, bool want_dir)
{
    std::error_code ec;
    auto hit = [&](const fs::path& path) {
        return want_dir ? fs::is_directory(path, ec) : fs::is_regular_file(path, ec);
    };
    const fs::path direct(configured);
    if (hit(direct)) {
        return fs::absolute(direct, ec);
    }
    for (const char* prefix : { "../", "../../", "../../../" }) {
        const fs::path alt = std::string(prefix) + configured;
        if (hit(alt)) {
            return fs::absolute(alt, ec);
        }
    }
    return fs::absolute(direct, ec);
}

bool load_json_file(const fs::path& path, mjson::Value& out, std::string& err)
{
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        err = "cannot read " + path.string();
        return false;
    }
    const std::string text { std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>() };
    std::string parse_err;
    if (!mjson::Value::parse(text, out, parse_err)) {
        err = path.string() + ": " + parse_err;
        return false;
    }
    return true;
}

/**
 * 安全清单进程内只加载一次（从仓库根，resolve_existing 同 find_repo_root 口径）。
 * 加载失败必须 fail-closed：返回 nullptr + err，由 run() 拒绝执行并上报。
 */
const safety::SafetyPolicy* safety_policy(std::string& err)
{
    static std::once_flag once;
    static std::optional<safety::SafetyPolicy> cached;
    static std::string cached_err;
    std::call_once(once, [] {
        const fs::path path = resolve_existing(kSafety, false);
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

std::string local_date_iso()
{
    const auto now = std::chrono::system_clock::now();
    const std::time_t seconds = std::chrono::system_clock::to_time_t(now);
    std::tm local {};
#ifdef _WIN32
    localtime_s(&local, &seconds);
#else
    localtime_r(&seconds, &local);
#endif
    char text[16] = {};
    std::strftime(text, sizeof(text), "%Y-%m-%d", &local);
    return text;
}

std::string string_field(const mjson::Value& value, const char* key)
{
    const mjson::Value* field = value.find(key);
    return field && field->is_string() ? field->as_string() : std::string();
}

/// 容器里 plan 没写 id 时用容器键兜底（与 validate_plan 的 fallback 一致）。
std::string doc_id(const plan::PlanDoc& doc)
{
    const std::string explicit_id = string_field(doc.value, "id");
    return explicit_id.empty() ? doc.key : explicit_id;
}

/// 读 proposal 的 entry，用于 on_fail=skip/home 后把下一步带回其入口页。
std::string task_entry(const fs::path& proposals_dir, const std::string& task_id)
{
    mjson::Value proposal;
    std::string err;
    const fs::path path = proposals_dir / (task_id + ".json");
    if (!fs::is_regular_file(path) || !load_json_file(path, proposal, err)) {
        return std::string();
    }
    return string_field(proposal, "entry");
}

} // namespace

bool run(Progressive& progressive, const mjson::Value& args, mjson::Value& out, std::string& err)
{
    const std::string requested_plan = read_string(args, "plan");
    const std::string requested_id = read_string(args, "plan_id");
    const std::string note = read_string(args, "session_note");
    const bool force_once = read_bool(args, "once_per_day", false);

    if (requested_plan.empty() && requested_id.empty()) {
        err = "plan or plan_id is required";
        return false;
    }

    // 1. 读计划文档并展开（单计划 / {"plans": [...]} / {"plans": {id: ...}}）。
    std::string reason;
    plan::PlanDoc chosen;
    bool found = false;
    fs::path plan_path;

    if (!requested_plan.empty()) {
        plan_path = resolve_existing(requested_plan, false);
        if (!fs::is_regular_file(plan_path)) {
            err = "plan file not found: " + requested_plan;
            return false;
        }
        mjson::Value document;
        if (!load_json_file(plan_path, document, err)) {
            return false;
        }
        std::vector<plan::PlanDoc> docs;
        if (!plan::explode_plan_document(document, docs, reason)) {
            err = plan_path.string() + ": " + reason;
            return false;
        }
        if (!requested_id.empty()) {
            for (const plan::PlanDoc& doc : docs) {
                if (doc_id(doc) == requested_id) {
                    chosen = doc;
                    found = true;
                    break;
                }
            }
            if (!found) {
                err = "plan_id not found in " + plan_path.string() + ": " + requested_id;
                return false;
            }
        }
        else if (docs.size() == 1) {
            chosen = docs[0];
            found = true;
        }
        else {
            err = "plan file contains " + std::to_string(docs.size())
                + " plans; pass plan_id (e.g. PLAN_DAILY_NAV)";
            return false;
        }
    }
    else {
        // 只给 plan_id：在 plans 目录的单计划/容器文件里查找（仓库当前按计划拆分）。
        const fs::path plans_dir = resolve_existing("plans", true);
        if (!fs::is_directory(plans_dir)) {
            err = "plans directory not found";
            return false;
        }
        std::vector<fs::path> files;
        std::error_code ec;
        for (const auto& entry : fs::directory_iterator(plans_dir, ec)) {
            if (!entry.is_regular_file() || entry.path().extension() != ".json") {
                continue;
            }
            files.push_back(entry.path());
        }
        std::sort(files.begin(), files.end());
        for (const fs::path& file : files) {
            mjson::Value document;
            std::string local_err;
            if (!load_json_file(file, document, local_err)) {
                continue; // 查找阶段跳过坏文件；执行时由选中的计划自己报错
            }
            std::vector<plan::PlanDoc> docs;
            if (!plan::explode_plan_document(document, docs, local_err)) {
                continue;
            }
            for (const plan::PlanDoc& doc : docs) {
                if (doc_id(doc) != requested_id) {
                    continue;
                }
                if (found) {
                    err = "duplicate plan_id across plans/*.json: " + requested_id;
                    return false;
                }
                chosen = doc;
                found = true;
                plan_path = file;
            }
        }
        if (!found) {
            err = "plan_id not found in plans/*.json: " + requested_id;
            return false;
        }
    }

    // 2. 读 pages.json / alas_nav_tasks.json，做与 plan.py 同口径的校验。
    const fs::path graph_dir = resolve_existing(kGraphDir, true);
    mjson::Value pages_doc;
    if (!load_json_file(graph_dir / "pages.json", pages_doc, err)) {
        return false;
    }
    mjson::Value compiled_doc;
    if (!load_json_file(resolve_existing(kCompiledTasks, false), compiled_doc, err)) {
        err += "（task 引用必须来自已编译任务表，拒绝执行）";
        return false;
    }

    const safety::SafetyPolicy* policy = safety_policy(err);
    if (!policy) {
        return false;
    }

    plan::Context context;
    context.pages = plan::pages_from_document(pages_doc);
    context.compiled_tasks = plan::compiled_from_document(compiled_doc);
    context.require_compiled = true;
    context.safety = policy;

    plan::Plan plan;
    if (!plan::validate_plan(chosen.value, context, plan, reason, chosen.key)) {
        err = plan_path.string() + ": " + reason;
        return false;
    }

    // 3. 已编译任务仍要扫 proposal 节点名，挡住“改名后的 purchase-like 任务”。
    const fs::path proposals_dir = resolve_existing(kProposalsDir, true);
    for (const plan::Step& step : plan.steps) {
        if (step.kind != "task") {
            continue;
        }
        const fs::path proposal_path = proposals_dir / (step.ref + ".json");
        if (!fs::is_regular_file(proposal_path)) {
            continue; // 成员校验已由 compiled_tasks 完成
        }
        mjson::Value proposal;
        if (!load_json_file(proposal_path, proposal, err)) {
            return false;
        }
        std::string hit;
        if (plan::scan_proposal_forbidden(proposal, *policy, hit)) {
            err = "任务 " + step.ref + " 的提案含禁止节点/页: " + hit;
            return false;
        }
    }

    // 4. 台账：设备动作之前读取并 fail-closed，损坏就不执行任何步骤。
    const fs::path ledger_path = plan_path.parent_path() / "ledger" / ".plan-ledger.json";
    plan::LedgerEntries entries;
    if (!plan::ledger_load(ledger_path, entries, err)) {
        return false;
    }
    const std::string today = local_date_iso();

    // 5. 顺序执行。home 锚点与 plan_run.py 相同：每次尝试前先回主界面。
    auto go_home = [&]() -> std::string {
        mjson::Value home_args = mjson::Value::object();
        home_args.set("target", kHomePage);
        home_args.set("intent", "plan re-anchor");
        mjson::Value result;
        std::string local_err;
        if (!progressive.goto_page(home_args, result, local_err)) {
            // 原来这里静默返回空串，上层只能看到"任务没在入口页"。
            // 把真实的导航失败原因打到 stderr（stdout 仍是 JSON-RPC/JSON 行）。
            std::fprintf(stderr, "[plan] go_home(%s) failed: %s\n", kHomePage, local_err.c_str());
            return std::string();
        }
        return string_field(result, "page");
    };

    // 返回 true 表示“回不到锚点，计划中断”。
    auto reanchor = [&](size_t index) -> bool {
        const std::string landed = go_home();
        if (landed != kHomePage) {
            return true;
        }
        if (index + 1 < plan.steps.size() && plan.steps[index + 1].kind == "task") {
            const std::string entry = task_entry(proposals_dir, plan.steps[index + 1].ref);
            if (!entry.empty() && entry != kHomePage) {
                mjson::Value entry_args = mjson::Value::object();
                entry_args.set("target", entry);
                entry_args.set("intent", "plan re-anchor to next entry");
                mjson::Value ignored;
                std::string local_err;
                progressive.goto_page(entry_args, ignored, local_err);
            }
        }
        return false;
    };

    auto call_step = [&](const plan::Step& step, const std::string& intent,
                         mjson::Value& result, std::string& call_err) -> bool {
        mjson::Value step_args = mjson::Value::object();
        step_args.set("intent", intent);
        if (step.kind == "task") {
            step_args.set("id", step.ref);
            return progressive.task(step_args, result, call_err);
        }
        step_args.set("target", step.ref);
        return progressive.goto_page(step_args, result, call_err);
    };

    int required_total = 0;
    for (const plan::Step& step : plan.steps) {
        if (!step.optional) {
            required_total += 1;
        }
    }

    mjson::Value rows = mjson::Value::array();
    int passed = 0;
    int ledger_skipped = 0;
    int skipped_required = 0;
    bool stopped = false;

    for (size_t index = 0; index < plan.steps.size(); index++) {
        const plan::Step& step = plan.steps[index];
        mjson::Value row = mjson::Value::object();
        row.set("ref", step.ref);

        if (stopped) {
            row.set("outcome", "not_run");
            row.set("page", std::string());
            rows.push_back(std::move(row));
            continue;
        }

        const bool once = force_once || step.once_per_day;
        const std::string key = plan::ledger_key(today, plan.id, index, step.ref);
        if (once && plan::ledger_should_skip(entries, key)) {
            // 已记录步骤按 SKIPPED 记：不计入 passed，但 required 步视为“今天已完成”，
            // 由 summarize_run 参与 ok 判定，保证同一天第二次运行是幂等成功。
            row.set("outcome", "skipped");
            row.set("page", std::string());
            rows.push_back(std::move(row));
            ledger_skipped += 1;
            if (!step.optional) {
                skipped_required += 1;
            }
            continue;
        }

        const std::string intent = "plan " + plan.id + ":" + step.ref
            + (note.empty() ? std::string() : (" (" + note + ")"));
        std::string outcome = "unknown";
        std::string page;
        bool matched = false;

        for (int attempt = 0; attempt < step.repeat; attempt++) {
            // 只有"入口就是主界面"时才先锚定回家。入口是别的页面（例如演习页）时，
            // 无条件 go_home 会让执行器每次白绕一圈（用户：为什么每次都退回主界面再回来）。
            const std::string& plan_entry = plan.entry;
            if (plan_entry.empty() || plan_entry == kHomePage) {
                go_home();
            }
            mjson::Value result;
            std::string call_err;
            if (!call_step(step, intent, result, call_err)) {
                err = "steps[" + std::to_string(index) + "] " + step.ref + ": " + call_err;
                return false;
            }

            const std::string reported = string_field(result, "outcome");
            if (!reported.empty()) {
                outcome = reported;
            }
            else if (step.kind == "goto") {
                // maa_goto 不产出业务 outcome：导航成功即视为 reached，否则 failed。
                const mjson::Value* ok = result.find("ok");
                outcome = (ok && ok->as_bool()) ? "reached" : "failed";
            }
            else {
                outcome = "unknown";
            }
            page = string_field(result, "page");
            if (const mjson::Value* why = result.find("reason"); why && why->is_string()
                && !why->as_string().empty()) {
                row.set("reason", why->as_string());
            }

            if (outcome == step.expect_outcome && outcome != "empty") {
                matched = true;
                break;
            }
            if (outcome == "empty") {
                break; // 空分支提前停，不算完成、不写台账
            }
            if (outcome == "failed" || outcome == "blocked" || outcome == "unknown"
                || !plan::contains(plan::expect_outcomes(), outcome)) {
                break; // 硬失败提前停
            }
        }

        if (matched) {
            if (!step.optional) {
                passed += 1;
            }
            if (plan::ledger_record(entries, once, step.expect_outcome, outcome, key)) {
                if (!plan::ledger_save(ledger_path, entries, err)) {
                    return false;
                }
            }
        }
        else {
            const std::string on_fail = step.optional ? "skip" : step.on_fail;
            if (on_fail == "stop") {
                stopped = true;
            }
            else if (reanchor(index)) {
                stopped = true; // 回不到主界面，计划中断
            }
        }

        row.set("outcome", outcome);
        row.set("page", page);
        rows.push_back(std::move(row));
    }

    const plan::RunSummary summary = plan::summarize_run(
        passed, required_total, skipped_required, ledger_skipped, plan.steps.size());

    out = mjson::Value::object();
    out.set("ok", summary.ok);
    out.set("plan", plan.id);
    out.set("steps", std::move(rows));
    out.set("passed", passed);
    out.set("required_total", required_total);
    out.set("ledger_skipped", ledger_skipped);
    out.set("all_skipped", summary.all_skipped);
    if (!summary.note.empty()) {
        out.set("note", summary.note);
    }
    return true;
}

} // namespace plan_runner
} // namespace maa
