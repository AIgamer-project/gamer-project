/**
 * @file runner_main.cpp
 * @brief Runtime（运行态）最小 main：读包 → 校验指纹 → 跑一个 unit → 写台账。
 *
 * 与 `main.cpp`（Studio 的 MCP 入口）共用同一份执行器实现
 * （progressive / plan_runner / recovery / guard / safety），差别只有：
 *   - 没有 LLM、没有 MCP 协议、没有 Agent Loop；
 *   - 输入不是工具调用，而是**产物包**（pack.json + 包内文件）。
 *
 * 关键设计：包目录 = 执行器的工作树。plan_runner 里那些 repo 相对路径
 * （maa-alas/graph、tools/alas2maa/out/pipeline、maa-alas/config/safety.json…）
 * 在包目录里是同样布局，所以真跑时 chdir 进包，代码零改动。
 *
 * 用法：
 *   maa_runner --pack <dir> [--unit EXERCISE] [--state <dir>] [--dry-run]
 *              [--framework-dir <dir> --resource <dir> --device <adb serial>
 *               --adb-path <adb> --mumu-path <MuMu root>]
 *
 * 退出码：0 正常 / 2 参数或包校验失败 / 3 今日已完成（跳过） / 4 执行失败。
 */

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <set>
#include <chrono>
#include <string>
#include <thread>
#include <vector>

#include "maa_mcp/json.hpp"
#include "maa_mcp/maa_api.hpp"
#include "maa_mcp/plan_runner.hpp"
#include "maa_mcp/plan_schema.hpp"
#include "maa_mcp/progressive.hpp"
#include "maa_mcp/task_index.hpp"      // sha256_hex
#include "maa_mcp/task_queue.hpp"      // local_date()

namespace fs = std::filesystem;
namespace tq = maa::task_queue;
namespace plan = maa::plan;

namespace {

constexpr int kExitOk = 0;
constexpr int kExitBadInput = 2;
constexpr int kExitSkipped = 3;
constexpr int kExitRunFailed = 4;
constexpr int kExitNotCompiled = 5;   // unit 的 ref 不在已编译清单里（安全退出，不碰设备）

struct Options
{
    std::string pack;
    std::string unit;
    std::string state;
    bool dry_run = false;
    bool list_units = false;
    bool probe = false;      // 只连设备 + 截一张图，不点任何东西（零游戏成本）
    std::string goto_page;   // 诊断用：只做一次导航，打印结果
    bool pick_opponent = false;  // 只做"读四个对手战力并排序"，不出击
    std::string run_node;        // 诊断：跑一个已加载的 pipeline 节点，打印结果
    std::string graph;           // 直接跑资源包里的一个节点图（入口节点名）
    std::string plan_graph;      // 节点序列：按 JSON 里的顺序逐个 run_task（不用 next，规避崩溃）
    int back_fallback = 6;   // 图路由失败时，最多按几次系统返回键（0 = 关闭）

    // 设备侧（只有真跑需要；包内不含这些，保持包可分发）
    std::string framework_dir;
    std::string resource;
    std::string device;
    std::string adb_path;
    std::string mumu_path;
    std::string save_shot;   // --probe 时把截图落盘（不打印 base64）
};

void usage()
{
    std::fprintf(stderr,
        "usage: maa_runner --pack <包目录> [--unit <ID>] [--state <目录>] [--dry-run] [--list] [--probe]\n"
        "  真跑另需：--framework-dir <含 MaaFramework.dll 的目录> --resource <resource 目录>\n"
        "            [--device <adb serial>] [--adb-path <adb>] [--mumu-path <MuMu 根>]\n");
}

bool read_text(const fs::path& path, std::string& out, std::string& err)
{
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        err = "读不了文件: " + path.string();
        return false;
    }
    out.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
    return true;
}

std::string field(const mjson::Value& obj, const char* key, const std::string& def = {})
{
    const mjson::Value* value = obj.find(key);
    return (value && value->is_string()) ? value->as_string() : def;
}

// ---------------------------------------------------------------- 包校验

struct VerifyResult
{
    bool ok = false;
    int files_checked = 0;
    std::vector<std::string> notes;   // 校验通过但需人知道的项
    std::vector<std::string> errors;
};

/**
 * 校验包：逐文件 sha256 + graph/safety 指纹重算 + classifier 规范化字节。
 *
 * 全部是**等值**比较，不引入任何版本区间/兼容矩阵（ADR-001 §4）。
 * classifier_sha 由 Studio 侧生成的 `maa-alas/graph/classifier.canon` 直接哈希，
 * 所以 C++ 不必复现 Python 的 sort_keys 规则。
 */
VerifyResult verify_pack(const fs::path& pack_dir)
{
    VerifyResult result;
    std::string err;
    std::string text;
    if (!read_text(pack_dir / "pack.json", text, err)) {
        result.errors.push_back(err);
        return result;
    }
    mjson::Value pack;
    if (!mjson::Value::parse(text, pack, err) || !pack.is_object()) {
        result.errors.push_back("pack.json 不是合法 JSON: " + err);
        return result;
    }
    if (const mjson::Value* schema = pack.find("schema");
        !schema || !schema->is_number() || static_cast<int>(schema->as_double()) != 2) {
        result.errors.push_back("包 schema 不是 2（本 Runtime 只认 schema 2）");
        return result;
    }
    const mjson::Value* units = pack.find("units");
    if (!units || !units->is_array() || units->items().empty()) {
        result.errors.push_back("包内 units 为空，没有可执行的单元");
        return result;
    }

    // 1) 逐文件哈希（清单里写什么就核什么）
    const mjson::Value* artifacts = pack.find("artifacts");
    if (!artifacts || !artifacts->is_object()) {
        result.errors.push_back("包缺 artifacts 清单，无法确认产物完整");
        return result;
    }
    for (const auto& item : artifacts->members()) {
        if (!item.second.is_string()) {
            continue;
        }
        const std::string rel = item.first;
        fs::path target = pack_dir / rel;
        std::error_code ec;
        if (!fs::is_regular_file(target, ec)) {
            result.errors.push_back("包内缺文件: " + rel);
            continue;
        }
        std::string bytes;
        if (!read_text(target, bytes, err)) {
            result.errors.push_back(err);
            continue;
        }
        const std::string actual = maa::task_index::sha256_hex(bytes);
        if (actual != item.second.as_string()) {
            result.errors.push_back("包内文件被改动: " + rel + "（清单 " + item.second.as_string().substr(0, 12)
                                    + "…，实际 " + actual.substr(0, 12) + "…）");
            continue;
        }
        result.files_checked += 1;
    }

    // 2) 指纹重算：graph_sha / safety_sha / classifier_sha
    const mjson::Value* fingerprint = pack.find("fingerprint");
    if (!fingerprint || !fingerprint->is_object()) {
        result.errors.push_back("包缺 fingerprint，拒绝启动");
        return result;
    }
    auto check_sha = [&](const char* key, const std::string& actual, const char* label) {
        const std::string declared = field(*fingerprint, key);
        if (declared.empty()) {
            result.errors.push_back(std::string("fingerprint 缺字段: ") + key);
        }
        else if (declared != actual) {
            result.errors.push_back(std::string("fingerprint.") + key + "（" + label + "）不符：声明 "
                                    + declared.substr(0, 12) + "…，重算 " + actual.substr(0, 12) + "…");
        }
    };

    std::string pages, edges, safety;
    const bool have_graph =
        read_text(pack_dir / "maa-alas/graph/pages.json", pages, err)
        && read_text(pack_dir / "maa-alas/graph/edges.json", edges, err);
    if (have_graph) {
        check_sha("graph_sha", maa::task_index::sha256_hex(pages + edges), "pages+edges 字节");
    }
    else {
        result.errors.push_back("包缺 graph/pages.json 或 edges.json");
    }
    if (read_text(pack_dir / "maa-alas/config/safety.json", safety, err)) {
        check_sha("safety_sha", maa::task_index::sha256_hex(safety), "safety.json 字节");
    }
    else {
        result.errors.push_back("包缺 config/safety.json");
    }
    std::string canon;
    if (read_text(pack_dir / "maa-alas/graph/classifier.canon", canon, err)) {
        check_sha("classifier_sha", maa::task_index::sha256_hex(canon), "classifier.canon 字节");
    }
    else {
        result.notes.push_back("classifier_sha 未重算（包内没有 classifier.canon）");
    }

    const std::string resolution = field(*fingerprint, "maafw");
    if (resolution.empty()) {
        result.notes.push_back("fingerprint.maafw 为空");
    }

    result.ok = result.errors.empty();
    return result;
}

// ---------------------------------------------------------------- 单元

const mjson::Value* find_unit(const mjson::Value& pack, const std::string& id)
{
    const mjson::Value* units = pack.find("units");
    if (!units || !units->is_array()) {
        return nullptr;
    }
    for (const mjson::Value& unit : units->items()) {
        if (field(unit, "id") == id) {
            return &unit;
        }
    }
    return nullptr;
}

std::string unit_expect_outcome(const mjson::Value& unit)
{
    const mjson::Value* snapshot = unit.find("snapshot");
    if (snapshot && snapshot->is_object()) {
        const std::string expect = field(*snapshot, "expect_outcome");
        if (!expect.empty()) {
            return expect;
        }
    }
    return "reached";
}

/**
 * @brief 读包内已编译任务表（alas_nav_tasks.json 的键）。
 *
 * plan_runner 会自己校验一次，但那是在**合成 plan 之后、连接设备之前**才报错，
 * 且只给一句 "未在 alas_nav_tasks.json 中编译"。这里提前到选单元阶段，
 * 附上相近名字，避免"以为跑通了其实门禁根本没挂牌"。
 */
bool load_compiled_tasks(const fs::path& pack_dir, std::set<std::string>& out, std::string& err)
{
    const fs::path path = pack_dir / "tools/alas2maa/out/pipeline/alas_nav_tasks.json";
    std::string text;
    if (!read_text(path, text, err)) {
        return false;
    }
    mjson::Value doc;
    if (!mjson::Value::parse(text, doc, err) || !doc.is_object()) {
        err = "已编译任务表不是合法 JSON: " + path.string();
        return false;
    }
    for (const auto& member : doc.members()) {
        out.insert(member.first);
    }
    return true;
}

/// 找与 ref 共享前缀的已编译任务（给人看的"你是不是想跑这个"）。
std::string near_compiled(const std::set<std::string>& compiled, const std::string& ref)
{
    std::vector<std::string> hits;
    for (const std::string& name : compiled) {
        const size_t n = std::min(name.size(), ref.size());
        size_t lcp = 0;
        while (lcp < n && name[lcp] == ref[lcp]) {
            lcp += 1;
        }
        if (lcp >= 8) {   // "TASK_EXER" 这种前缀就算相近
            hits.push_back(name);
        }
    }
    std::sort(hits.begin(), hits.end());
    if (hits.empty()) {
        return {};
    }
    std::string joined;
    for (const std::string& hit : hits) {
        joined += (joined.empty() ? "" : ", ") + hit;
    }
    return joined;
}

std::string unit_home(const mjson::Value& unit)
{
    const mjson::Value* when = unit.find("when");
    if (when && when->is_object()) {
        const std::string home = field(*when, "home");
        if (!home.empty()) {
            return home;
        }
    }
    return "page_main_white";
}

/// 合成单单元 plan v2：只用 plan_schema 白名单里的键。
mjson::Value build_unit_plan(const mjson::Value& unit, const std::string& today)
{
    const std::string id = "UNIT_" + field(unit, "id");
    mjson::Value step = mjson::Value::object();
    step.set("kind", std::string("task"));
    step.set("ref", field(unit, "ref"));
    step.set("expect_outcome", unit_expect_outcome(unit));
    step.set("once_per_day", true);

    mjson::Value steps = mjson::Value::array();
    steps.push_back(std::move(step));

    mjson::Value plan_doc = mjson::Value::object();
    plan_doc.set("id", id);
    plan_doc.set("title", std::string("Runtime unit ") + field(unit, "id"));
    plan_doc.set("created", today);
    plan_doc.set("entry", unit_home(unit));
    plan_doc.set("steps", std::move(steps));
    return plan_doc;
}

} // namespace

int main(int argc, char** argv)
{
    Options opt;
    for (int i = 1; i < argc; i++) {
        const std::string arg = argv[i];
        auto next = [&](std::string& dst) {
            if (i + 1 < argc) {
                dst = argv[++i];
            }
        };
        if (arg == "--pack") {
            next(opt.pack);
        }
        else if (arg == "--unit") {
            next(opt.unit);
        }
        else if (arg == "--state") {
            next(opt.state);
        }
        else if (arg == "--dry-run") {
            opt.dry_run = true;
        }
        else if (arg == "--list") {
            opt.list_units = true;
        }
        else if (arg == "--probe") {
            opt.probe = true;
        }
        else if (arg == "--goto") {
            next(opt.goto_page);
        }
        else if (arg == "--pick-opponent") {
            opt.pick_opponent = true;
        }
        else if (arg == "--run-node") {
            next(opt.run_node);
        }
        else if (arg == "--graph") {
            next(opt.graph);
        }
        else if (arg == "--plan-graph") {
            next(opt.plan_graph);
        }
        else if (arg == "--framework-dir") {
            next(opt.framework_dir);
        }
        else if (arg == "--resource") {
            next(opt.resource);
        }
        else if (arg == "--device") {
            next(opt.device);
        }
        else if (arg == "--adb-path") {
            next(opt.adb_path);
        }
        else if (arg == "--mumu-path") {
            next(opt.mumu_path);
        }
        else if (arg == "--save-shot") {
            next(opt.save_shot);
        }
        else if (arg == "--back-fallback") {
            std::string value;
            next(value);
            opt.back_fallback = value.empty() ? 0 : std::atoi(value.c_str());
        }
        else if (arg == "--help" || arg == "-h") {
            usage();
            return kExitOk;
        }
        else {
            std::fprintf(stderr, "ERROR: 未知参数 %s\n", arg.c_str());
            usage();
            return kExitBadInput;
        }
    }
    if (opt.pack.empty()) {
        usage();
        return kExitBadInput;
    }

    const fs::path pack_dir = fs::absolute(fs::path(opt.pack));
    const VerifyResult verify = verify_pack(pack_dir);
    for (const std::string& note : verify.notes) {
        std::fprintf(stderr, "[verify] %s\n", note.c_str());
    }
    if (!verify.ok) {
        for (const std::string& error : verify.errors) {
            std::fprintf(stderr, "拒绝启动：%s\n", error.c_str());
        }
        return kExitBadInput;
    }

    std::string text;
    std::string err;
    if (!read_text(pack_dir / "pack.json", text, err)) {
        std::fprintf(stderr, "ERROR: %s\n", err.c_str());
        return kExitBadInput;
    }
    mjson::Value pack;
    if (!mjson::Value::parse(text, pack, err)) {
        std::fprintf(stderr, "ERROR: pack.json 解析失败: %s\n", err.c_str());
        return kExitBadInput;
    }
    const mjson::Value* units = pack.find("units");
    if (opt.list_units) {
        for (const mjson::Value& unit : units->items()) {
            std::printf("%s\t[%s]\tref=%s\n", field(unit, "id").c_str(),
                        field(unit, "kind", "?").c_str(), field(unit, "ref").c_str());
        }
        return kExitOk;
    }

    if (opt.unit.empty()) {
        opt.unit = field(units->items()[0], "id");
    }
    const mjson::Value* unit = find_unit(pack, opt.unit);
    if (!unit) {
        std::fprintf(stderr, "ERROR: 包里没有 unit %s\n", opt.unit.c_str());
        return kExitBadInput;
    }
    // 门禁：unit 的 ref 必须在包内已编译任务表里，否则不算"可跑"（不碰设备）。
    std::set<std::string> compiled;
    std::string compile_err;
    const mjson::Value* when = unit->find("when");
    const std::string gate = (when && when->is_object()) ? field(*when, "gate") : std::string();
    if (gate == "compiled") {
        if (!load_compiled_tasks(pack_dir, compiled, compile_err)) {
            std::fprintf(stderr, "ERROR: %s\n", compile_err.c_str());
            return kExitBadInput;
        }
        const std::string ref_candidate = field(*unit, "ref");
        if (compiled.find(ref_candidate) == compiled.end()) {
            const std::string near_hits = near_compiled(compiled, ref_candidate);
            std::fprintf(stderr,
                "ERROR: unit %s 的 ref=%s 未编译（alas_nav_tasks.json 共 %zu 个任务里没有它）\n"
                "       相近已编译任务: %s\n"
                "       处置：改 unit 的 ref 指向已编译任务，或先让 Studio 把它编译进 bundle。\n",
                opt.unit.c_str(), ref_candidate.c_str(), compiled.size(),
                near_hits.empty() ? "（无）" : near_hits.c_str());
            return kExitNotCompiled;
        }
    }

    const std::string kind = field(*unit, "kind", "task");
    if (kind != "task") {
        std::fprintf(stderr, "ERROR: unit %s 的 kind=%s，本版 runner 只跑 task 单元\n",
                     opt.unit.c_str(), kind.c_str());
        return kExitBadInput;
    }

    // 状态目录与 plan：plan 放在 <state>/plans/，台账随之落在 <state>/plans/ledger/
    const fs::path state_dir = opt.state.empty() ? (pack_dir / ".state")
                                                 : fs::absolute(fs::path(opt.state));
    const fs::path plans_dir = state_dir / "plans";
    const fs::path plan_path = plans_dir / ("unit-" + opt.unit + ".json");
    const fs::path ledger_path = plans_dir / "ledger" / ".plan-ledger.json";
    std::error_code ec;
    fs::create_directories(plans_dir, ec);

    const std::string today = tq::local_date();
    mjson::Value plan_doc = build_unit_plan(*unit, today);
    {
        std::ofstream out(plan_path, std::ios::binary | std::ios::trunc);
        if (!out) {
            std::fprintf(stderr, "ERROR: 写不了 plan: %s\n", plan_path.string().c_str());
            return kExitBadInput;
        }
        out << plan_doc.dump() << "\n";
        if (!out) {
            std::fprintf(stderr, "ERROR: plan 落盘失败: %s\n", plan_path.string().c_str());
            return kExitBadInput;
        }
    }

    // 台账预检（设备动作之前；损坏即 fail-closed）
    plan::LedgerRows rows;
    if (!plan::ledger_load_rows(ledger_path, rows, err)) {
        std::fprintf(stderr, "拒绝启动：%s\n", err.c_str());
        return kExitBadInput;
    }
    const std::string ref = field(*unit, "ref");
    const std::int64_t last_success = plan::ledger_last_success_ms(rows, today, ref);
    const bool once_only = true;   // 本版单单元按 once_per_day 语义
    const bool done_today = once_only && last_success > 0;

    mjson::Value summary = mjson::Value::object();
    summary.set("pack", pack_dir.string());
    summary.set("units_checked", static_cast<double>(units->items().size()));
    summary.set("files_verified", static_cast<double>(verify.files_checked));
    summary.set("unit", opt.unit);
    summary.set("ref", ref);
    summary.set("plan", plan_path.string());
    summary.set("ledger", ledger_path.string());
    summary.set("done_today", done_today);

    if (done_today) {
        summary.set("action", std::string("skip"));
        summary.set("reason", std::string("done_today"));
        std::printf("%s\n", summary.dump().c_str());
        return kExitSkipped;
    }
    if (opt.dry_run) {
        summary.set("action", std::string("dry-run"));
        summary.set("would_run", plan_doc);
        std::printf("%s\n", summary.dump().c_str());
        return kExitOk;
    }

    // --plan-graph <file>：按 JSON 里的节点序列逐个 run_task。
    // 为什么不用 MAA 的 next 链：实测 next 会让 MAA 在 collect_task_nodes 处崩（access violation），
    // 单节点正常。所以编排放在这里 —— 图仍然是 JSON（可编辑），执行器逐节点跑。
    // 文件格式：{"nodes":[{"run":"EP_PICK_2","timeout":8000}, ...]}
    if (!opt.plan_graph.empty()) {
        if (opt.framework_dir.empty() || opt.resource.empty()) {
            std::fprintf(stderr, "ERROR: --plan-graph 需要 --framework-dir 与 --resource\n");
            return kExitBadInput;
        }
        std::string text;
        if (!read_text(opt.plan_graph, text, err)) {
            std::fprintf(stderr, "ERROR: %s\n", err.c_str());
            return kExitBadInput;
        }
        mjson::Value plan_doc;
        if (!mjson::Value::parse(text, plan_doc, err)) {
            std::fprintf(stderr, "ERROR: plan-graph 不是合法 JSON: %s\n", err.c_str());
            return kExitBadInput;
        }
        const mjson::Value* nodes = plan_doc.find("nodes");
        if (!nodes || !nodes->is_array() || nodes->items().empty()) {
            std::fprintf(stderr, "ERROR: plan-graph 缺 nodes 数组\n");
            return kExitBadInput;
        }
        maa::Session gs;
        if (!gs.load(opt.framework_dir, err)) {
            std::fprintf(stderr, "ERROR: 加载 MaaFramework 失败: %s\n", err.c_str());
            return kExitRunFailed;
        }
        maa::ConnectArgs ga;
        ga.controller = "adb";
        ga.device = opt.device;
        ga.resource_path = opt.resource;
        ga.adb_path = opt.adb_path;
        ga.mumu_path = opt.mumu_path;
        mjson::Value gout;
        if (!gs.connect(ga, gout, err)) {
            std::fprintf(stderr, "ERROR: 连接设备失败: %s\n", err.c_str());
            return kExitRunFailed;
        }
        mjson::Value trail = mjson::Value::array();
        double total_ms = 0;
        bool all_ok = true;
        for (const mjson::Value& step_node : nodes->items()) {
            // run_any：ALAS 式的"多弹层轮询" —— 每轮依次试几个节点，谁命中点谁；
            // 连续 idle_rounds 轮都没命中即认为战斗结束。
            if (const mjson::Value* any = step_node.find("run_any"); any && any->is_array()) {
                int rounds = 120, iter_timeout = 2500, idle_limit = 3;
                if (const mjson::Value* v = step_node.find("rounds"); v && v->is_number()) {
                    rounds = static_cast<int>(v->as_double());
                }
                if (const mjson::Value* v = step_node.find("iter_timeout"); v && v->is_number()) {
                    iter_timeout = static_cast<int>(v->as_double());
                }
                if (const mjson::Value* v = step_node.find("idle_rounds"); v && v->is_number()) {
                    idle_limit = static_cast<int>(v->as_double());
                }
                const std::string stop_when = field(step_node, "stop_when");
                int hits = 0, idle = 0;
                bool stopped_on_marker = false;
                for (int round = 0; round < rounds && idle < idle_limit; round++) {
                    // 先看"已经回到目标页"的判据：命中就收工，避免在演习页空点
                    if (!stop_when.empty()) {
                        mjson::Value mark;
                        std::string merr;
                        if (gs.run_task(stop_when, std::string(), 1200, mark, merr)) {
                            stopped_on_marker = true;
                            std::fprintf(stderr, "[graph]   stop_when hit %s\n", stop_when.c_str());
                            break;
                        }
                    }
                    bool any_hit = false;
                    for (const mjson::Value& candidate : any->items()) {
                        if (!candidate.is_string()) {
                            continue;
                        }
                        mjson::Value r;
                        std::string e;
                        if (gs.run_task(candidate.as_string(), std::string(), iter_timeout, r, e)) {
                            hits += 1;
                            any_hit = true;
                            std::fprintf(stderr, "[graph]   poll#%d hit %s\n", round + 1,
                                         candidate.as_string().c_str());
                            break;
                        }
                    }
                    idle = any_hit ? 0 : idle + 1;
                }
                mjson::Value row = mjson::Value::object();
                row.set("run_any", "poll");
                row.set("hits", hits);
                row.set("stopped_on_marker", stopped_on_marker);
                row.set("ok", hits > 0 || stopped_on_marker);
                trail.push_back(std::move(row));
                std::fprintf(stderr, "[graph] poll finished hits=%d\n", hits);
                if (hits == 0 && !stopped_on_marker) {
                    all_ok = false;
                    break;
                }
                continue;
            }
            const std::string name = field(step_node, "run");
            if (name.empty()) {
                continue;
            }
            int timeout = 15000;
            if (const mjson::Value* t = step_node.find("timeout"); t && t->is_number()) {
                timeout = static_cast<int>(t->as_double());
            }
            const auto started = std::chrono::steady_clock::now();
            mjson::Value result;
            std::string step_err;
            const bool ok = gs.run_task(name, std::string(), timeout, result, step_err);
            const double ms = static_cast<double>(
                std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::steady_clock::now() - started).count());
            total_ms += ms;
            mjson::Value row = mjson::Value::object();
            row.set("run", name);
            row.set("ok", ok);
            row.set("ms", ms);
            if (!ok) {
                row.set("error", step_err);
                all_ok = false;
            }
            trail.push_back(std::move(row));
            std::fprintf(stderr, "[graph] %-24s %s %5.0fms %s\n", name.c_str(),
                         ok ? "OK  " : "FAIL", ms, ok ? "" : step_err.c_str());
            if (!ok) {
                break;
            }
        }
        summary.set("action", std::string("plan-graph"));
        summary.set("nodes", trail);
        summary.set("total_ms", total_ms);
        summary.set("ok", all_ok);
        std::printf("%s\n", summary.dump().c_str());
        return all_ok ? kExitOk : kExitRunFailed;
    }

    // --graph <entry>：把资源包里的 pipeline 图直接交给 MaaFramework 跑（节点图模式）。
    // 与 --unit 的区别：不走 plan/proposal/台账，纯"图驱动"，用来验证 ALAS 逻辑的节点化。
    if (!opt.graph.empty()) {
        if (opt.framework_dir.empty() || opt.resource.empty()) {
            std::fprintf(stderr, "ERROR: --graph 需要 --framework-dir 与 --resource\n");
            return kExitBadInput;
        }
        maa::Session graph_session;
        if (!graph_session.load(opt.framework_dir, err)) {
            std::fprintf(stderr, "ERROR: 加载 MaaFramework 失败: %s\n", err.c_str());
            return kExitRunFailed;
        }
        maa::ConnectArgs graph_args;
        graph_args.controller = "adb";
        graph_args.device = opt.device;
        graph_args.resource_path = opt.resource;
        graph_args.adb_path = opt.adb_path;
        graph_args.mumu_path = opt.mumu_path;
        mjson::Value graph_out;
        if (!graph_session.connect(graph_args, graph_out, err)) {
            std::fprintf(stderr, "ERROR: 连接设备失败: %s\n", err.c_str());
            return kExitRunFailed;
        }
        mjson::Value result;
        const bool ran_graph = graph_session.run_task(opt.graph, std::string(), 600000, result, err);
        summary.set("action", std::string("graph"));
        summary.set("entry", opt.graph);
        summary.set("ok", ran_graph);
        summary.set("result", result);
        if (!ran_graph) {
            summary.set("error", err);
        }
        std::printf("%s\n", summary.dump().c_str());
        return ran_graph ? kExitOk : kExitRunFailed;
    }

    // --run-node <name>：只跑一个资源包里的节点并打印返回（诊断用，不写 plan）。
    if (!opt.run_node.empty()) {
        if (opt.framework_dir.empty() || opt.resource.empty()) {
            std::fprintf(stderr, "ERROR: --run-node 需要 --framework-dir 与 --resource\n");
            return kExitBadInput;
        }
        maa::Session node_session;
        if (!node_session.load(opt.framework_dir, err)) {
            std::fprintf(stderr, "ERROR: 加载 MaaFramework 失败: %s\n", err.c_str());
            return kExitRunFailed;
        }
        maa::ConnectArgs node_args;
        node_args.controller = "adb";
        node_args.device = opt.device;
        node_args.resource_path = opt.resource;
        node_args.adb_path = opt.adb_path;
        mjson::Value node_out;
        if (!node_session.connect(node_args, node_out, err)) {
            std::fprintf(stderr, "ERROR: 连接设备失败: %s\n", err.c_str());
            return kExitRunFailed;
        }
        mjson::Value result;
        const bool ran_node = node_session.run_task(opt.run_node, std::string(), 8000, result, err);
        summary.set("action", std::string("run-node"));
        summary.set("node", opt.run_node);
        summary.set("ok", ran_node);
        summary.set("result", result);
        if (!ran_node) {
            summary.set("error", err);
        }
        std::printf("%s\n", summary.dump().c_str());
        return ran_node ? kExitOk : kExitRunFailed;
    }

    // --pick-opponent：读演习页四个对手的战力并排序（不点任何"开始"，零消耗）。
    // 依据 ALAS：OPPONENT 卡 origin=(104,77) delta=(244,0)，卡片内"主力/先锋"黄色数字
    // 位于卡片相对坐标 (130..200, 180..215) 与 (130..200, 210..240)。
    if (opt.pick_opponent) {
        if (opt.framework_dir.empty() || opt.resource.empty()) {
            std::fprintf(stderr, "ERROR: --pick-opponent 需要 --framework-dir 与 --resource\n");
            return kExitBadInput;
        }
        maa::Session pick_session;
        if (!pick_session.load(opt.framework_dir, err)) {
            std::fprintf(stderr, "ERROR: 加载 MaaFramework 失败: %s\n", err.c_str());
            return kExitRunFailed;
        }
        maa::ConnectArgs pick_args;
        pick_args.controller = "adb";
        pick_args.device = opt.device;
        pick_args.resource_path = opt.resource;
        pick_args.adb_path = opt.adb_path;
        pick_args.mumu_path = opt.mumu_path;
        mjson::Value pick_out;
        if (!pick_session.connect(pick_args, pick_out, err)) {
            std::fprintf(stderr, "ERROR: 连接设备失败: %s\n", err.c_str());
            return kExitRunFailed;
        }
        fs::current_path(pack_dir, ec);
        maa::Progressive picker(pick_session);
        picker.set_graph_dir((pack_dir / "maa-alas/graph").string());
        mjson::Value nav = mjson::Value::object();
        nav.set("target", std::string("page_exercise"));
        nav.set("intent", std::string("pick opponent"));
        mjson::Value nav_res;
        if (!picker.goto_page(nav, nav_res, err)) {
            std::fprintf(stderr, "ERROR: 去演习页失败: %s\n", err.c_str());
            return kExitRunFailed;
        }

        mjson::Value shot;
        pick_session.screenshot(false, shot, err);
        summary.set("landed_page", field(nav_res, "page"));
        if (!opt.save_shot.empty()) {
            std::vector<uint8_t> png;
            int32_t pw = 0;
            int32_t ph = 0;
            int32_t pc = 0;
            if (pick_session.capture_png(png, pw, ph, pc, err)) {
                std::ofstream f(opt.save_shot, std::ios::binary | std::ios::trunc);
                f.write(reinterpret_cast<const char*>(png.data()), static_cast<std::streamsize>(png.size()));
                summary.set("saved_shot", opt.save_shot);
            }
        }

        auto ocr_digits = [&](int x, int y, int w, int h) -> int {
            int32_t roi[4] = { x, y, w, h };
            mjson::Value params;
            mjson::Value::parse(std::string("{\"expected\":[\"[0-9]{1,6}\"],\"threshold\":0.3}"),
                                params, err);
            mjson::Value result;
            std::string octx;
            if (!pick_session.recognize(std::string("OCR"), params.dump(), roi, result, octx)) {
                std::fprintf(stderr, "[pick] roi=(%d,%d,%d,%d) recognize failed: %s | params=%s\n",
                             x, y, w, h, octx.c_str(), params.dump().c_str());
                return -1;
            }
            std::fprintf(stderr, "[pick] roi=(%d,%d,%d,%d) raw=%s\n",
                         x, y, w, h, result.dump().c_str());
            // 把结果里所有数字拼起来（Maa 的 OCR 每个命中一个 entry）
            std::string digits;
            const mjson::Value* results = result.find("results");
            if (results && results->is_array()) {
                for (const mjson::Value& item : results->items()) {
                    const std::string text = field(item, "text");
                    for (char ch : text) {
                        if (ch >= '0' && ch <= '9') {
                            digits.push_back(ch);
                        }
                    }
                }
            }
            if (digits.empty()) {
                return -1;
            }
            return std::atoi(digits.c_str());
        };

        mjson::Value table = mjson::Value::array();
        int best_index = -1;
        int best_power = 1 << 30;
        for (int i = 0; i < 4; i++) {
            const int ox = 104 + i * 244;
            const int main_power = ocr_digits(ox + 130, 77 + 180, 70, 35);
            const int vanguard = ocr_digits(ox + 130, 77 + 210, 70, 35);
            const int total = (main_power < 0 ? 0 : main_power) + (vanguard < 0 ? 0 : vanguard);
            mjson::Value row = mjson::Value::object();
            row.set("index", static_cast<double>(i));
            row.set("node", "ALAS_EXERCISE_OPPONENT_" + std::to_string(i) + "_0");
            row.set("main", static_cast<double>(main_power));
            row.set("vanguard", static_cast<double>(vanguard));
            row.set("total", static_cast<double>(total));
            table.push_back(std::move(row));
            if (main_power > 0 && total < best_power) {
                best_power = total;
                best_index = i;
            }
        }
        summary.set("action", std::string("pick-opponent"));
        summary.set("opponents", table);
        summary.set("picked", static_cast<double>(best_index));
        summary.set("picked_power", static_cast<double>(best_power));
        summary.set("node", "ALAS_EXERCISE_OPPONENT_" + std::to_string(best_index) + "_0");
        std::printf("%s\n", summary.dump().c_str());
        return best_index >= 0 ? kExitOk : kExitRunFailed;
    }

    // --goto：只做一次导航（诊断入口，不进 plan/台账）。
    if (!opt.goto_page.empty()) {
        if (opt.framework_dir.empty() || opt.resource.empty()) {
            std::fprintf(stderr, "ERROR: --goto 需要 --framework-dir 与 --resource\n");
            return kExitBadInput;
        }
        maa::Session nav_session;
        if (!nav_session.load(opt.framework_dir, err)) {
            std::fprintf(stderr, "ERROR: 加载 MaaFramework 失败: %s\n", err.c_str());
            return kExitRunFailed;
        }
        maa::ConnectArgs nav_args;
        nav_args.controller = "adb";
        nav_args.device = opt.device;
        nav_args.resource_path = opt.resource;
        nav_args.adb_path = opt.adb_path;
        nav_args.mumu_path = opt.mumu_path;
        mjson::Value nav_out;
        if (!nav_session.connect(nav_args, nav_out, err)) {
            std::fprintf(stderr, "ERROR: 连接设备失败: %s\n", err.c_str());
            return kExitRunFailed;
        }
        fs::current_path(pack_dir, ec);
        maa::Progressive nav(nav_session);
        nav.set_graph_dir((pack_dir / "maa-alas/graph").string());
        mjson::Value nav_req = mjson::Value::object();
        nav_req.set("target", opt.goto_page);
        nav_req.set("intent", std::string("runner --goto ") + opt.goto_page);
        mjson::Value nav_res;
        const bool ok = nav.goto_page(nav_req, nav_res, err);
        summary.set("action", std::string("goto"));
        summary.set("target", opt.goto_page);
        summary.set("ok", ok);
        summary.set("result", nav_res);
        if (!ok) {
            summary.set("error", err);
        }
        std::printf("%s\n", summary.dump().c_str());
        return ok ? kExitOk : kExitRunFailed;
    }

    // --probe：只验证「框架能加载 + 控制器能连 + 能截到图」，不点任何东西（零游戏成本）。
    if (opt.probe) {
        if (opt.framework_dir.empty() || opt.resource.empty()) {
            std::fprintf(stderr, "ERROR: --probe 需要 --framework-dir 与 --resource\n");
            return kExitBadInput;
        }
        maa::Session probe_session;
        if (!probe_session.load(opt.framework_dir, err)) {
            std::fprintf(stderr, "ERROR: 加载 MaaFramework 失败: %s\n", err.c_str());
            return kExitRunFailed;
        }
        maa::ConnectArgs probe_args;
        probe_args.controller = "adb";
        probe_args.device = opt.device;
        probe_args.resource_path = opt.resource;
        probe_args.adb_path = opt.adb_path;
        probe_args.mumu_path = opt.mumu_path;
        mjson::Value probe_out;
        if (!probe_session.connect(probe_args, probe_out, err)) {
            std::fprintf(stderr, "ERROR: 连接设备失败: %s\n", err.c_str());
            return kExitRunFailed;
        }
        mjson::Value shot;
        const bool grabbed = probe_session.screenshot(false, shot, err);
        summary.set("action", std::string("probe"));
        summary.set("framework_loaded", true);
        summary.set("connected", probe_session.ready());
        summary.set("screenshot_ok", grabbed);
        if (!grabbed) {
            summary.set("error", err);
        }
        else {
            // 只报尺寸：整张 PNG 的 base64 会把 stdout 撑到 MB 级。
            summary.set("screenshot", shot.is_object() ? "ok" : "ok");
        }
        if (!opt.save_shot.empty()) {
            std::vector<uint8_t> png;
            int32_t width = 0;
            int32_t height = 0;
            int32_t channels = 0;
            if (probe_session.capture_png(png, width, height, channels, err)) {
                std::ofstream shot_file(opt.save_shot, std::ios::binary | std::ios::trunc);
                shot_file.write(reinterpret_cast<const char*>(png.data()),
                                static_cast<std::streamsize>(png.size()));
                summary.set("saved_shot", opt.save_shot);
                summary.set("shot_bytes", static_cast<double>(png.size()));
                summary.set("shot_size", std::to_string(width) + "x" + std::to_string(height));
            }
            else {
                summary.set("save_shot_error", err);
            }
        }
        std::printf("%s\n", summary.dump().c_str());
        return grabbed ? kExitOk : kExitRunFailed;
    }

    // 真跑：会话引导 → chdir 进包（让 plan_runner 的相对路径命中包内布局） → 执行
    if (opt.framework_dir.empty() || opt.resource.empty()) {
        std::fprintf(stderr, "ERROR: 真跑需要 --framework-dir 与 --resource（包内不含设备/框架路径）\n");
        return kExitBadInput;
    }
    maa::Session session;
    if (!session.load(opt.framework_dir, err)) {
        std::fprintf(stderr, "ERROR: 加载 MaaFramework 失败: %s\n", err.c_str());
        return kExitRunFailed;
    }
    maa::ConnectArgs connect_args;
    connect_args.controller = "adb";
    connect_args.device = opt.device;
    connect_args.resource_path = opt.resource;
    connect_args.adb_path = opt.adb_path;
    connect_args.mumu_path = opt.mumu_path;
    mjson::Value connect_out;
    if (!session.connect(connect_args, connect_out, err)) {
        std::fprintf(stderr, "ERROR: 连接设备失败: %s\n", err.c_str());
        return kExitRunFailed;
    }

    fs::current_path(pack_dir, ec);
    if (ec) {
        std::fprintf(stderr, "ERROR: 进不去包目录: %s\n", ec.message().c_str());
        return kExitRunFailed;
    }
    maa::Progressive progressive(session);
    progressive.set_graph_dir((pack_dir / "maa-alas/graph").string());

    // ---- 回主界面：图路由 + 系统返回键兜底 -------------------------------
    // 玩家视角的事实：演习对手信息这类**模态页没有 UI 返回键**，只能靠
    // Android 系统返回键（keyevent 4）退出。图上的返回边即使存在也点不动
    // （实测 score=0 / noop）。所以这里先用图路由，失败就按键，再重试用图路由。
    // 单元自己声明起始页（when.home）；不再固定"回主界面"，避免每次白绕一圈。
    std::string entry_page = "page_main_white";
    if (const mjson::Value* w = unit->find("when"); w && w->is_object()) {
        const std::string declared = field(*w, "home");
        if (!declared.empty()) {
            entry_page = declared;
        }
    }
    auto try_home = [&]() -> bool {
        mjson::Value req = mjson::Value::object();
        req.set("target", entry_page);
        req.set("intent", std::string("runtime ensure home"));
        mjson::Value res;
        std::string local_err;
        if (!progressive.goto_page(req, res, local_err)) {
            return false;
        }
        const mjson::Value* ok = res.find("ok");
        return ok && ok->as_bool();
    };

    auto ensure_home = [&](int& backs_used) -> bool {
        bool at = try_home();
        backs_used = 0;
        while (!at && backs_used < opt.back_fallback) {
            std::string key_err;
            if (!session.click_key(4, key_err)) {   // 4 = KEYCODE_BACK
                std::fprintf(stderr, "[runner] click_key(BACK) failed: %s\n", key_err.c_str());
                break;
            }
            backs_used += 1;
            std::this_thread::sleep_for(std::chrono::milliseconds(900));
            at = try_home();
        }
        return at;
    };

    int backs_used = 0;
    const bool at_home = ensure_home(backs_used);
    summary.set("home_reached", at_home);
    summary.set("back_keys_used", static_cast<double>(backs_used));
    if (!at_home) {
        std::fprintf(stderr, "[runner] 回不到主界面（图路由 + %d 次 BACK 都失败）\n", backs_used);
    }
    // 分类入口必须保持默认的 PAGE_CLASSIFY（资源包里的分发节点）。
    // 之前这里被误设成 "page_main_white"，导致 classify() 取不到任何 PAGE_*，
    // before.page 为空 -> 任务在 "not at entry page" 处直接失败。

    mjson::Value args = mjson::Value::object();
    args.set("plan", plan_path.string());
    args.set("session_note", std::string("runtime unit ") + opt.unit);
    mjson::Value out;
    const bool ran = maa::plan_runner::run(progressive, args, out, err);
    // 跑完再回一次主界面：单元应该自包含，别把"停在准备页"留给下一次。
    // 同样走 BACK 兜底（任务停在准备页时图上没有可点的返回键）。
    int backs_after = 0;
    const bool home_after = ensure_home(backs_after);
    summary.set("home_after", home_after);
    summary.set("back_keys_after", static_cast<double>(backs_after));
    summary.set("action", std::string("run"));
    summary.set("ok", ran);
    if (ran) {
        // plan_runner 返回 true 只代表"跑完了"，业务成败在 out["ok"] 里。
        // Runtime 的退出码必须反映业务结果，否则外层（cron/调度器/普通人看到的脚本）
        // 会把"任务失败"当成"成功"。
        const mjson::Value* business_ok = out.find("ok");
        const bool ok = business_ok && business_ok->as_bool();
        summary.set("result", out);
        std::printf("%s\n", summary.dump().c_str());
        return ok ? kExitOk : kExitRunFailed;
    }
    summary.set("error", err);
    std::printf("%s\n", summary.dump().c_str());
    return kExitRunFailed;
}
