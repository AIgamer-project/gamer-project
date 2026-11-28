/**
 * @file report_cli.cpp
 * @brief `maa_report` —— coverage.py / usage.py / cli.py status 的等价只读 C++ 端口。
 *
 * 设计意图（PORT-B）
 * ------------------
 * 写盘产物（maa-alas/usage/frequent-tasks.json、docs/coverage.md 等）仍由 Python
 * 生成；本程序只提供**等价的只读 CLI**，供 agent/CI 直接调用，并用 --compare
 * 与 Python 现场输出做语义比对，防止两边算法漂移。它不连设备、不写任何产物。
 *
 * 关于页面可达性口径（重要）：
 *   progressive.cpp::ensure_graph 的导航口径是 status∈{declared,mechanized}、
 *   排除 alias 源点、并用 canonical_page()/page_alias_ 把落点归一。那是**导航期**
 *   口径：归一会吃掉 page_main/page_munitions/page_supply_pack 这些 alias 页的
 *   入边，把它们从 coverage 定义的 missing_task 改判为 unreachable。
 *   coverage.py::reachable_pages 的统计口径是「ambiguous=false 且恰好一个落点」
 *   的单义机械边，且**不**做 alias 归一——它服务于「分类页覆盖矩阵」这个固定分区。
 *   本 CLI 既然声明与 coverage.py 等价、且 --compare 要求集合相等，就必须采用
 *   **生成器的口径**；采用导航口径会让 --compare 恒为 false。两者目的不同，不是
 *   哪一方写错。BFS 本身被拆成纯函数 bfs_reachable()，由单测用假邻接表单独验证。
 *
 * 关于任务闸门：只读 proposal.evidence 里已算好的 support/contradict，
 * 不实现 evidence_since 时间窗（那是 Python induct 的职责）。
 *
 * 布局：纯逻辑放在 maa::report 命名空间（单测通过 `#define MAA_REPORT_NO_MAIN`
 * + `#include "../src/report_cli.cpp"` 取得）；safety 最小加载器按约束放在本文件
 * 的匿名 namespace 里，绝不新建 include/maa_mcp/safety_policy.hpp。
 *
 * 编译（仓库根）：
 *   g++ -std=c++20 -O2 -I maa-mcp/include maa-mcp/src/report_cli.cpp \
 *       -o maa-mcp/build/maa_report.exe
 */
#include "maa_mcp/json.hpp"
#include "maa_mcp/task_index.hpp" // 复用项目内的 SHA256（与 hashlib 同结果）

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace fs = std::filesystem;

namespace maa {
namespace report {

constexpr int kPromoteSupport = 3;
constexpr int kDefaultTop = 20;
constexpr int kMaxTop = 100;
constexpr const char* kStartPage = "page_main_white";
constexpr const char* kDefaultPython = "python";

// ---------------------------------------------------------------------------
// 通用小工具（纯逻辑，可被单测直接调用）
// ---------------------------------------------------------------------------

// 前置声明：safety 加载器（匿名 namespace）在 read_text 定义之前用到它。
bool read_text(const fs::path& path, std::string& out);

bool starts_with(const std::string& text, const std::string& prefix)
{
    return text.size() >= prefix.size() && text.compare(0, prefix.size(), prefix) == 0;
}

bool is_page(const std::string& value)
{
    return starts_with(value, "page_");
}

std::string lower_copy(std::string text)
{
    for (char& c : text) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return text;
}

std::string trim(const std::string& text)
{
    size_t begin = 0;
    size_t end = text.size();
    while (begin < end && std::isspace(static_cast<unsigned char>(text[begin]))) {
        begin++;
    }
    while (end > begin && std::isspace(static_cast<unsigned char>(text[end - 1]))) {
        end--;
    }
    return text.substr(begin, end - begin);
}

std::string int_string(long long value)
{
    return std::to_string(value);
}

int clamp_top(int value)
{
    if (value < 1) {
        return 1;
    }
    if (value > kMaxTop) {
        return kMaxTop;
    }
    return value;
}

// Python repr 的最小实现：只为 gate 原因里的 success_outcome 文案服务。
std::string py_repr(const mjson::Value* value)
{
    if (!value || value->is_null()) {
        return "None";
    }
    if (value->is_string()) {
        return "'" + value->as_string() + "'";
    }
    if (value->is_bool()) {
        return value->as_bool() ? "True" : "False";
    }
    return value->dump();
}

std::string get_string(const mjson::Value& obj, const char* key)
{
    const mjson::Value* v = obj.find(key);
    return (v && v->is_string()) ? v->as_string() : std::string();
}

int get_int(const mjson::Value& obj, const char* key, int def = 0)
{
    const mjson::Value* v = obj.find(key);
    return (v && v->is_number()) ? v->as_int() : def;
}

bool get_bool(const mjson::Value& obj, const char* key, bool def = false)
{
    const mjson::Value* v = obj.find(key);
    return (v && v->is_bool()) ? v->as_bool() : def;
}

// ---------------------------------------------------------------------------
// 纯逻辑：邻接表 + BFS
// ---------------------------------------------------------------------------

using Adjacency = std::map<std::string, std::set<std::string>>;

/** 纯 BFS：只认邻接表，不关心邻接表是怎么来的。单测直接喂假邻接表。 */
std::set<std::string> bfs_reachable(const Adjacency& adjacency, const std::string& start)
{
    std::set<std::string> seen { start };
    std::deque<std::string> queue { start };
    while (!queue.empty()) {
        const std::string current = queue.front();
        queue.pop_front();
        const auto it = adjacency.find(current);
        if (it == adjacency.end()) {
            continue;
        }
        for (const std::string& next : it->second) {
            if (seen.insert(next).second) {
                queue.push_back(next);
            }
        }
    }
    return seen;
}

/**
 * 与 coverage.py::reachable_pages 同口径的边过滤：
 * ambiguous 必须显式为 false、to 恰好一个落点、两端都是 page_ 前缀。
 * 与 progressive.cpp 的导航口径差异见文件头注释。
 */
Adjacency build_adjacency(const mjson::Value& edges)
{
    Adjacency adjacency;
    if (!edges.is_array()) {
        return adjacency;
    }
    for (const mjson::Value& edge : edges.items()) {
        if (!edge.is_object()) {
            continue;
        }
        const mjson::Value* ambiguous = edge.find("ambiguous");
        if (!ambiguous || !ambiguous->is_bool() || ambiguous->as_bool()) {
            continue;
        }
        const mjson::Value* to = edge.find("to");
        if (!to || !to->is_array() || to->items().size() != 1) {
            continue;
        }
        const mjson::Value* from = edge.find("from");
        if (!from || !from->is_string() || !is_page(from->as_string())) {
            continue;
        }
        const mjson::Value& dest = to->items()[0];
        if (!dest.is_string() || !is_page(dest.as_string())) {
            continue;
        }
        adjacency[from->as_string()].insert(dest.as_string());
    }
    return adjacency;
}

std::set<std::string> reachable_pages(const mjson::Value& edges)
{
    return bfs_reachable(build_adjacency(edges), kStartPage);
}

// ---------------------------------------------------------------------------
// 纯逻辑：proposal 解析 / 任务闸门
// ---------------------------------------------------------------------------

void add_page(std::set<std::string>& target, const std::string& value)
{
    if (is_page(value)) {
        target.insert(value);
    }
}

/** 与 coverage.py::task_pages 一致：entry + steps/exit 的 expect/expect_page/expect_any。 */
std::set<std::string> task_pages(const mjson::Value& proposal)
{
    std::set<std::string> pages;
    add_page(pages, get_string(proposal, "entry"));
    for (const char* section : { "steps", "exit" }) {
        const mjson::Value* steps = proposal.find(section);
        if (!steps || !steps->is_array()) {
            continue;
        }
        for (const mjson::Value& step : steps->items()) {
            if (!step.is_object()) {
                continue;
            }
            add_page(pages, get_string(step, "expect"));
            add_page(pages, get_string(step, "expect_page"));
            const mjson::Value* any = step.find("expect_any");
            if (any && any->is_array()) {
                for (const mjson::Value& item : any->items()) {
                    if (item.is_string()) {
                        add_page(pages, item.as_string());
                    }
                }
            }
        }
    }
    return pages;
}

/** 与 coverage.py::proposal_texts / forbidden_hit 一致：命中禁词的首个原文。 */
bool forbidden_hit(const std::string& task_id, const mjson::Value& proposal, std::string& hit)
{
    static const std::vector<std::string> tokens { "purchase", "buy", "mail" };
    std::vector<std::string> texts;
    texts.push_back(task_id);
    texts.push_back(get_string(proposal, "entry"));
    for (const char* section : { "steps", "exit" }) {
        const mjson::Value* steps = proposal.find(section);
        if (!steps || !steps->is_array()) {
            continue;
        }
        for (const mjson::Value& step : steps->items()) {
            if (!step.is_object()) {
                continue;
            }
            for (const char* key : { "node", "expect", "expect_node" }) {
                const mjson::Value* value = step.find(key);
                if (value && value->is_string()) {
                    texts.push_back(value->as_string());
                }
            }
            const mjson::Value* any = step.find("expect_any");
            if (any && any->is_array()) {
                for (const mjson::Value& item : any->items()) {
                    if (item.is_string()) {
                        texts.push_back(item.as_string());
                    }
                }
            }
        }
    }
    const mjson::Value* empty_check = proposal.find("empty_check");
    if (empty_check && empty_check->is_array()) {
        for (const mjson::Value& item : empty_check->items()) {
            if (item.is_string()) {
                texts.push_back(item.as_string());
            }
        }
    }
    for (const std::string& text : texts) {
        const std::string lowered = lower_copy(text);
        for (const std::string& token : tokens) {
            if (lowered.find(token) != std::string::npos) {
                hit = text;
                return true;
            }
        }
    }
    return false;
}

/** 与 coverage.py::gate_reasons 一致。compiled=true 时不会追加「不在 nav」原因。 */
std::vector<std::string> gate_reasons(
    const std::string& task_id, const mjson::Value& proposal, bool compiled)
{
    const mjson::Value* evidence = proposal.find("evidence");
    const int support = evidence && evidence->is_object() ? get_int(*evidence, "support") : 0;
    const int contradict = evidence && evidence->is_object() ? get_int(*evidence, "contradict") : 0;

    std::vector<std::string> reasons;
    if (contradict > 0) {
        reasons.push_back("contradict=" + int_string(contradict) + " > 0");
    }
    if (support < kPromoteSupport) {
        reasons.push_back("support=" + int_string(support) + " < " + int_string(kPromoteSupport));
    }
    const mjson::Value* outcome = proposal.find("success_outcome");
    const bool valid_outcome = outcome && outcome->is_string()
        && (outcome->as_string() == "reached" || outcome->as_string() == "claimed"
            || outcome->as_string() == "empty");
    if (!valid_outcome) {
        reasons.push_back("success_outcome 缺失或非法: " + py_repr(outcome));
    }
    std::string hit;
    if (forbidden_hit(task_id, proposal, hit)) {
        reasons.push_back("禁词/邮件阻塞: " + hit);
    }
    if (!compiled && reasons.empty()) {
        reasons.push_back("未出现在 alas_nav_tasks.json");
    }
    return reasons;
}

/** 任务闸门主判据：support >= 3 且 contradict <= 0。不实现时间窗。 */
bool gate_pass(const mjson::Value& proposal)
{
    const mjson::Value* evidence = proposal.find("evidence");
    if (!evidence || !evidence->is_object()) {
        return false;
    }
    return get_int(*evidence, "support") >= kPromoteSupport
        && get_int(*evidence, "contradict") <= 0;
}

// ---------------------------------------------------------------------------
// 纯逻辑：trace 行统计（不碰文件，单测喂假行）
// ---------------------------------------------------------------------------

using Counts = std::map<std::string, long long>;

/** 与 usage.py::scan_episodes 的行口径一致：action.op=="task" 且 action.task 非空串。 */
void count_trace_line(const std::string& line, Counts& counts)
{
    const std::string text = trim(line);
    if (text.empty()) {
        return;
    }
    mjson::Value doc;
    std::string err;
    if (!mjson::Value::parse(text, doc, err) || !doc.is_object()) {
        return;
    }
    const mjson::Value* action = doc.find("action");
    if (!action || !action->is_object() || get_string(*action, "op") != "task") {
        return;
    }
    const std::string task = get_string(*action, "task");
    if (task.empty()) {
        return;
    }
    counts[task] += 1;
}

// ---------------------------------------------------------------------------
// safety.json 最小加载器（按硬约束放在匿名 namespace，不新建安全头文件）
// ---------------------------------------------------------------------------

namespace {

struct SafetyItem {
    std::string value;
    std::string why;
};

struct SafetyPolicy {
    std::vector<SafetyItem> tasks;  // 精确匹配，按文件顺序
    std::vector<SafetyItem> tokens; // 大小写不敏感子串，按文件顺序

    /** 与 safety.py::Safety.hit(text, kinds=("tasks","tokens")) 同优先级。 */
    bool hit(const std::string& text, std::string& why) const
    {
        if (text.empty()) {
            return false;
        }
        for (const SafetyItem& item : tasks) {
            if (text == item.value) {
                why = item.why;
                return true;
            }
        }
        const std::string lowered = lower_copy(text);
        for (const SafetyItem& item : tokens) {
            if (!item.value.empty() && lowered.find(lower_copy(item.value)) != std::string::npos) {
                why = item.why;
                return true;
            }
        }
        return false;
    }
};

void load_disabled_items(const mjson::Value& root, const char* kind, std::vector<SafetyItem>& out)
{
    const mjson::Value* array = root.find(kind);
    if (!array || !array->is_array()) {
        return;
    }
    for (const mjson::Value& item : array->items()) {
        if (!item.is_object() || !get_bool(item, "disabled")) {
            continue;
        }
        const std::string value = get_string(item, "value");
        if (!value.empty()) {
            out.push_back({ value, get_string(item, "why") });
        }
    }
}

bool load_safety(const fs::path& path, SafetyPolicy& policy, std::string& err)
{
    std::string text;
    if (!read_text(path, text)) {
        err = "safety file missing: " + path.string();
        return false;
    }
    mjson::Value doc;
    std::string parse_err;
    if (!mjson::Value::parse(text, doc, parse_err) || !doc.is_object()) {
        err = "safety parse error: " + parse_err;
        return false;
    }
    const mjson::Value* schema = doc.find("schema");
    if (!schema || !schema->is_number() || schema->as_int() != 1) {
        err = "safety schema must be 1";
        return false;
    }
    load_disabled_items(doc, "tasks", policy.tasks);
    load_disabled_items(doc, "tokens", policy.tokens);
    return true;
}

} // namespace

// ---------------------------------------------------------------------------
// 文件 / 目录 / 仓库根
// ---------------------------------------------------------------------------

bool read_text(const fs::path& path, std::string& out)
{
    std::error_code ec;
    if (!fs::is_regular_file(path, ec) || ec) {
        return false;
    }
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        return false;
    }
    out.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
    return true;
}

bool load_json_file(const fs::path& path, mjson::Value& out, std::string& err)
{
    std::string text;
    if (!read_text(path, text)) {
        err = "missing: " + path.string();
        return false;
    }
    std::string parse_err;
    if (!mjson::Value::parse(text, out, parse_err)) {
        err = "parse error: " + path.string() + ": " + parse_err;
        return false;
    }
    return true;
}

/** 与 coverage.py::load_proposals 一致：按文件名 stem 建键，解析失败跳过。 */
bool load_proposals(const fs::path& dir, std::map<std::string, mjson::Value>& out, std::string& err)
{
    std::error_code ec;
    if (!fs::is_directory(dir, ec) || ec) {
        err = "proposals dir missing: " + dir.string();
        return false;
    }
    std::vector<fs::path> files;
    for (fs::directory_iterator it(dir, ec), end; it != end && !ec; it.increment(ec)) {
        if (it->path().extension() == ".json") {
            files.push_back(it->path());
        }
    }
    std::sort(files.begin(), files.end());
    for (const fs::path& path : files) {
        mjson::Value doc;
        std::string parse_err;
        if (load_json_file(path, doc, parse_err) && doc.is_object()) {
            out[path.stem().string()] = doc;
        }
    }
    return true;
}

fs::path find_repo_root(const std::string& override_root)
{
    std::error_code ec;
    if (!override_root.empty()) {
        return fs::absolute(fs::path(override_root), ec);
    }
    fs::path dir = fs::current_path(ec);
    for (int level = 0; level < 10; level++) {
        const bool has_graph = fs::exists(dir / "maa-alas" / "graph" / "pages.json", ec);
        const bool has_nav = fs::exists(
            dir / "tools" / "alas2maa" / "out" / "pipeline" / "alas_nav_tasks.json", ec);
        if (has_graph && has_nav) {
            return dir;
        }
        if (!dir.has_parent_path()) {
            break;
        }
        dir = dir.parent_path();
    }
    return {};
}

// ---------------------------------------------------------------------------
// coverage 报告
// ---------------------------------------------------------------------------

struct UncompiledTask {
    std::string id;
    int support = 0;
    int contradict = 0;
    std::vector<std::string> reasons;
};

struct CompiledGap {
    std::string id;
    int support = 0;
    int contradict = 0;
};

struct CoverageReport {
    int total = 0;
    int covered = 0;
    std::vector<std::string> missing_task;
    std::vector<std::string> unreachable;
    int proposals = 0;
    int compiled = 0;
    std::vector<UncompiledTask> uncompiled;
    std::vector<CompiledGap> compiled_gaps;
};

bool compute_coverage(const fs::path& root, CoverageReport& report, std::string& err)
{
    const fs::path pipeline = root / "tools" / "alas2maa" / "out" / "pipeline";
    const fs::path nav_path = pipeline / "alas_nav_tasks.json";
    const fs::path classify_path = pipeline / "alas_nav_classify.json";

    mjson::Value classify;
    if (!load_json_file(classify_path, classify, err) || !classify.is_object()) {
        return false;
    }
    mjson::Value edges_doc;
    if (!load_json_file(root / "maa-alas" / "graph" / "edges.json", edges_doc, err)) {
        return false;
    }
    mjson::Value nav;
    if (!load_json_file(nav_path, nav, err) || !nav.is_object()) {
        return false;
    }
    std::map<std::string, mjson::Value> proposals;
    if (!load_proposals(root / "maa-alas" / "tasks" / "proposals", proposals, err)) {
        return false;
    }

    // classify_pages：剥掉 "PAGE_" 前缀，等价于 coverage.py 的 PAGE_NAME_PREFIX 过滤。
    std::vector<std::string> classify_pages;
    for (const auto& member : classify.members()) {
        if (starts_with(member.first, "PAGE_page_")) {
            classify_pages.push_back(member.first.substr(5)); // len("PAGE_")
        }
    }
    std::sort(classify_pages.begin(), classify_pages.end());

    std::set<std::string> covered_pages;
    for (const auto& entry : proposals) {
        const std::set<std::string> pages = task_pages(entry.second);
        covered_pages.insert(pages.begin(), pages.end());
    }

    const mjson::Value empty_edges = mjson::Value::array();
    const mjson::Value* edges = edges_doc.find("edges");
    const std::set<std::string> reachable = reachable_pages(edges ? *edges : empty_edges);

    for (const std::string& page : classify_pages) {
        if (covered_pages.count(page) != 0) {
            continue;
        }
        if (reachable.count(page) != 0) {
            report.missing_task.push_back(page);
        }
        else {
            report.unreachable.push_back(page);
        }
    }
    report.total = static_cast<int>(classify_pages.size());
    report.covered = report.total
        - static_cast<int>(report.missing_task.size() + report.unreachable.size());

    report.proposals = static_cast<int>(proposals.size());
    report.compiled = static_cast<int>(nav.members().size());

    for (const auto& entry : proposals) { // std::map 已按 id 排序
        const std::string& id = entry.first;
        const bool compiled = nav.find(id) != nullptr;
        if (compiled) {
            continue;
        }
        const mjson::Value* evidence = entry.second.find("evidence");
        UncompiledTask item;
        item.id = id;
        if (evidence && evidence->is_object()) {
            item.support = get_int(*evidence, "support");
            item.contradict = get_int(*evidence, "contradict");
        }
        item.reasons = gate_reasons(id, entry.second, false);
        report.uncompiled.push_back(std::move(item));
    }

    for (const auto& member : nav.members()) {
        const mjson::Value* attach = member.second.find("attach");
        const mjson::Value* evidence = attach ? attach->find("evidence") : nullptr;
        const int support = evidence && evidence->is_object() ? get_int(*evidence, "support") : 0;
        const int contradict = evidence && evidence->is_object() ? get_int(*evidence, "contradict") : 0;
        if (support < kPromoteSupport) {
            report.compiled_gaps.push_back({ member.first, support, contradict });
        }
    }
    return true;
}

mjson::Value coverage_json(const CoverageReport& report)
{
    mjson::Value out = mjson::Value::object();
    mjson::Value pages = mjson::Value::object();
    pages.set("total", report.total);
    pages.set("covered", report.covered);
    mjson::Value missing = mjson::Value::array();
    for (const std::string& page : report.missing_task) {
        missing.push_back(page);
    }
    pages.set("missing_task", std::move(missing));
    mjson::Value unreachable = mjson::Value::array();
    for (const std::string& page : report.unreachable) {
        unreachable.push_back(page);
    }
    pages.set("unreachable", std::move(unreachable));
    out.set("pages", std::move(pages));

    mjson::Value tasks = mjson::Value::object();
    tasks.set("proposals", report.proposals);
    tasks.set("compiled", report.compiled);
    mjson::Value uncompiled = mjson::Value::array();
    for (const UncompiledTask& item : report.uncompiled) {
        mjson::Value row = mjson::Value::object();
        row.set("id", item.id);
        row.set("support", item.support);
        row.set("contradict", item.contradict);
        mjson::Value reasons = mjson::Value::array();
        for (const std::string& reason : item.reasons) {
            reasons.push_back(reason);
        }
        row.set("reasons", std::move(reasons));
        uncompiled.push_back(std::move(row));
    }
    tasks.set("uncompiled", std::move(uncompiled));
    mjson::Value gaps = mjson::Value::array();
    for (const CompiledGap& gap : report.compiled_gaps) {
        mjson::Value row = mjson::Value::object();
        row.set("id", gap.id);
        row.set("support", gap.support);
        row.set("contradict", gap.contradict);
        gaps.push_back(std::move(row));
    }
    tasks.set("compiled_gaps", std::move(gaps));
    out.set("tasks", std::move(tasks));
    return out;
}

std::string join(const std::vector<std::string>& values)
{
    std::string out;
    for (size_t i = 0; i < values.size(); i++) {
        if (i) {
            out += ", ";
        }
        out += values[i];
    }
    return out;
}

void print_coverage_human(const CoverageReport& report)
{
    std::cout << "页面覆盖 " << report.covered << "/" << report.total << "，未覆盖 "
              << report.missing_task.size() + report.unreachable.size()
              << " = missing_task " << report.missing_task.size()
              << " + unreachable " << report.unreachable.size() << "\n";
    if (!report.missing_task.empty()) {
        std::cout << "  missing_task（可达但无任务）: " << join(report.missing_task) << "\n";
    }
    if (!report.unreachable.empty()) {
        std::cout << "  unreachable（图中无路径，不计失败）: " << join(report.unreachable) << "\n";
    }
    std::cout << "任务证据 proposals " << report.proposals << " / compiled " << report.compiled
              << " / 未编译 " << report.uncompiled.size()
              << " / compiled 缺口 " << report.compiled_gaps.size() << "\n";
    for (const UncompiledTask& item : report.uncompiled) {
        std::cout << "  - " << item.id << " support=" << item.support
                  << " contradict=" << item.contradict << " | " << join(item.reasons) << "\n";
    }
    for (const CompiledGap& gap : report.compiled_gaps) {
        std::cout << "  - " << gap.id << " compiled 但 support=" << gap.support
                  << " contradict=" << gap.contradict << "\n";
    }
}

// ---------------------------------------------------------------------------
// usage 报告
// ---------------------------------------------------------------------------

struct UsageEntry {
    int rank = 0;
    std::string id;
    long long count = 0;
    double share = 0.0;
    bool blocked = false;
    std::string blocked_reason;
};

struct UsageReport {
    int episodes = 0;
    long long total = 0;
    int distinct = 0;
    int top = kDefaultTop;
    std::vector<UsageEntry> entries;
};

bool compute_usage(const fs::path& root, int top, const SafetyPolicy& safety,
                   UsageReport& report, std::string& err)
{
    (void)err;
    report.top = clamp_top(top);

    const fs::path episodes_root = root / "episodes";
    std::error_code ec;
    std::vector<fs::path> traces;
    if (fs::is_directory(episodes_root, ec)) {
        for (fs::directory_iterator it(episodes_root, ec), end; it != end && !ec; it.increment(ec)) {
            const fs::path dir = it->path();
            if (!it->is_directory(ec) || ec || !starts_with(dir.filename().string(), "ep_")) {
                continue;
            }
            const fs::path trace = dir / "trace.jsonl";
            if (fs::is_regular_file(trace, ec)) {
                traces.push_back(trace);
            }
        }
    }
    std::sort(traces.begin(), traces.end());

    Counts counts;
    for (const fs::path& trace : traces) {
        std::string text;
        if (!read_text(trace, text)) {
            continue;
        }
        size_t begin = 0;
        while (begin <= text.size()) {
            size_t end = text.find('\n', begin);
            if (end == std::string::npos) {
                end = text.size();
            }
            count_trace_line(text.substr(begin, end - begin), counts);
            if (end == text.size()) {
                break;
            }
            begin = end + 1;
        }
    }
    report.episodes = static_cast<int>(traces.size());
    report.distinct = static_cast<int>(counts.size());
    for (const auto& entry : counts) {
        report.total += entry.second;
    }

    std::vector<std::pair<std::string, long long>> ordered(counts.begin(), counts.end());
    std::sort(ordered.begin(), ordered.end(),
              [](const std::pair<std::string, long long>& a,
                 const std::pair<std::string, long long>& b) {
                  if (a.second != b.second) {
                      return a.second > b.second;
                  }
                  return a.first < b.first;
              });

    const size_t limit = std::min<size_t>(ordered.size(), static_cast<size_t>(report.top));
    for (size_t i = 0; i < limit; i++) {
        UsageEntry item;
        item.rank = static_cast<int>(i) + 1;
        item.id = ordered[i].first;
        item.count = ordered[i].second;
        item.share = report.total > 0
            ? static_cast<double>(item.count) / static_cast<double>(report.total)
            : 0.0;
        item.blocked = safety.hit(item.id, item.blocked_reason);
        report.entries.push_back(std::move(item));
    }
    return true;
}

mjson::Value usage_json(const UsageReport& report, bool with_source)
{
    mjson::Value out = mjson::Value::object();
    if (with_source) {
        mjson::Value source = mjson::Value::object();
        source.set("episodes", report.episodes);
        source.set("task_calls", report.total);
        source.set("distinct_tasks", report.distinct);
        source.set("top", report.top);
        out.set("source", std::move(source));
    }
    mjson::Value entries = mjson::Value::array();
    for (const UsageEntry& item : report.entries) {
        mjson::Value row = mjson::Value::object();
        row.set("rank", item.rank);
        row.set("id", item.id);
        row.set("count", static_cast<int>(item.count));
        row.set("share", item.share);
        row.set("blocked", item.blocked);
        row.set("blocked_reason", item.blocked_reason);
        entries.push_back(std::move(row));
    }
    out.set("entries", std::move(entries));
    return out;
}

void print_usage_human(const UsageReport& report)
{
    std::cout << "高频用法速查表（只读 C++ 端口）：episodes=" << report.episodes
              << " task_calls=" << report.total << " distinct_tasks=" << report.distinct
              << " top=" << report.top << "\n";
    for (const UsageEntry& item : report.entries) {
        std::cout << "  #" << item.rank << " " << item.id << " count=" << item.count
                  << " share=" << item.share;
        if (item.blocked) {
            std::cout << " [blocked] " << item.blocked_reason;
        }
        std::cout << "\n";
    }
}

// ---------------------------------------------------------------------------
// surface 报告
// ---------------------------------------------------------------------------

struct SurfaceReport {
    int proposals = 0;
    int compiled = 0;
    std::string sha256;
};

bool compute_surface(const fs::path& root, SurfaceReport& report, std::string& err)
{
    std::map<std::string, mjson::Value> proposals;
    if (!load_proposals(root / "maa-alas" / "tasks" / "proposals", proposals, err)) {
        return false;
    }
    const fs::path nav_path = root / "tools" / "alas2maa" / "out" / "pipeline"
        / "alas_nav_tasks.json";
    std::string bytes;
    if (!read_text(nav_path, bytes)) {
        err = "missing: " + nav_path.string();
        return false;
    }
    mjson::Value nav;
    std::string parse_err;
    if (!mjson::Value::parse(bytes, nav, parse_err) || !nav.is_object()) {
        err = "nav parse error: " + parse_err;
        return false;
    }
    report.proposals = static_cast<int>(proposals.size());
    report.compiled = static_cast<int>(nav.members().size());
    report.sha256 = task_index::sha256_hex(bytes);
    return true;
}

// ---------------------------------------------------------------------------
// --compare：调用 Python 生成器并做语义比对
// ---------------------------------------------------------------------------

bool run_python_json(const fs::path& root, const std::string& python, const char* script,
                     const std::vector<std::string>& extra, std::string& out, std::string& err)
{
    const fs::path path = root / "maa-alas" / script;
    std::string command = python + " -X utf8 \"" + path.string() + "\" --json";
    for (const std::string& arg : extra) {
        command += " " + arg;
    }
#ifdef _WIN32
    FILE* pipe = _popen(command.c_str(), "r");
#else
    FILE* pipe = popen(command.c_str(), "r");
#endif
    if (!pipe) {
        err = "cannot start python: " + python;
        return false;
    }
    char buffer[4096];
    while (std::fgets(buffer, sizeof(buffer), pipe) != nullptr) {
        out += buffer;
    }
#ifdef _WIN32
    const int status = _pclose(pipe);
#else
    const int status = pclose(pipe);
#endif
    if (status != 0) {
        err = "python exited with " + int_string(status);
        return false;
    }
    return true;
}

bool parse_json_text(const std::string& text, mjson::Value& out, std::string& err)
{
    std::string parse_err;
    if (!mjson::Value::parse(text, out, parse_err)) {
        err = "python output is not JSON: " + parse_err;
        return false;
    }
    return true;
}

std::set<std::string> string_array_set(const mjson::Value* array)
{
    std::set<std::string> out;
    if (!array || !array->is_array()) {
        return out;
    }
    for (const mjson::Value& item : array->items()) {
        if (item.is_string()) {
            out.insert(item.as_string());
        }
    }
    return out;
}

void print_set_diff(const char* name, const std::set<std::string>& cpp,
                    const std::set<std::string>& python)
{
    std::vector<std::string> cpp_only;
    std::vector<std::string> py_only;
    std::set_difference(cpp.begin(), cpp.end(), python.begin(), python.end(),
                        std::back_inserter(cpp_only));
    std::set_difference(python.begin(), python.end(), cpp.begin(), cpp.end(),
                        std::back_inserter(py_only));
    std::cout << "  " << name << " cpp_only=[" << join(cpp_only) << "] python_only=["
              << join(py_only) << "]\n";
}

/** coverage --compare：比 missing_task 集合、unreachable 集合、compiled 数量。 */
bool compare_coverage(const CoverageReport& cpp, const mjson::Value& py)
{
    std::set<std::string> cpp_missing(cpp.missing_task.begin(), cpp.missing_task.end());
    std::set<std::string> cpp_unreachable(cpp.unreachable.begin(), cpp.unreachable.end());

    const mjson::Value* pages = py.find("pages");
    const mjson::Value* tasks = py.find("tasks");
    const std::set<std::string> py_missing = string_array_set(
        pages ? pages->find("missing_task") : nullptr);
    const std::set<std::string> py_unreachable = string_array_set(
        pages ? pages->find("unreachable") : nullptr);
    const int py_compiled = tasks ? get_int(*tasks, "compiled") : 0;

    const bool missing_ok = cpp_missing == py_missing;
    const bool unreachable_ok = cpp_unreachable == py_unreachable;
    const bool compiled_ok = cpp.compiled == py_compiled;

    std::cout << "  missing_task cpp=" << cpp_missing.size() << " python=" << py_missing.size()
              << " unreachable cpp=" << cpp_unreachable.size()
              << " python=" << py_unreachable.size()
              << " compiled cpp=" << cpp.compiled << " python=" << py_compiled << "\n";
    if (!missing_ok) {
        print_set_diff("missing_task", cpp_missing, py_missing);
    }
    if (!unreachable_ok) {
        print_set_diff("unreachable", cpp_unreachable, py_unreachable);
    }
    if (!compiled_ok) {
        std::cout << "  compiled cpp=" << cpp.compiled << " python=" << py_compiled << "\n";
    }
    return missing_ok && unreachable_ok && compiled_ok;
}

using UsageKey = std::pair<std::string, long long>;
using UsageKeySet = std::set<UsageKey>;

UsageKeySet usage_keys(const std::vector<UsageEntry>& entries)
{
    UsageKeySet out;
    for (const UsageEntry& item : entries) {
        out.insert({ item.id, item.count });
    }
    return out;
}

/** usage --compare：比 (id,count) 二元组集合与 blocked 标记。 */
bool compare_usage(const UsageReport& cpp, const mjson::Value& py)
{
    const UsageKeySet cpp_keys = usage_keys(cpp.entries);
    std::map<std::string, bool> cpp_blocked;
    for (const UsageEntry& item : cpp.entries) {
        cpp_blocked[item.id] = item.blocked;
    }

    UsageKeySet py_keys;
    std::map<std::string, bool> py_blocked;
    const mjson::Value* entries = py.find("entries");
    if (entries && entries->is_array()) {
        for (const mjson::Value& item : entries->items()) {
            if (!item.is_object()) {
                continue;
            }
            const std::string id = get_string(item, "id");
            if (id.empty()) {
                continue;
            }
            py_keys.insert({ id, static_cast<long long>(get_int(item, "count")) });
            py_blocked[id] = get_bool(item, "blocked");
        }
    }

    const bool keys_ok = cpp_keys == py_keys;
    bool blocked_ok = true;
    for (const auto& entry : cpp_blocked) {
        const auto it = py_blocked.find(entry.first);
        if (it == py_blocked.end() || it->second != entry.second) {
            blocked_ok = false;
        }
    }
    for (const auto& entry : py_blocked) {
        if (cpp_blocked.find(entry.first) == cpp_blocked.end()) {
            blocked_ok = false;
        }
    }

    std::cout << "  entries cpp=" << cpp_keys.size() << " python=" << py_keys.size()
              << " blocked_match=" << (blocked_ok ? "true" : "false") << "\n";
    if (!keys_ok) {
        std::vector<std::string> cpp_only;
        std::vector<std::string> py_only;
        for (const auto& key : cpp_keys) {
            if (py_keys.count(key) == 0) {
                cpp_only.push_back(key.first + ":" + int_string(key.second));
            }
        }
        for (const auto& key : py_keys) {
            if (cpp_keys.count(key) == 0) {
                py_only.push_back(key.first + ":" + int_string(key.second));
            }
        }
        std::cout << "  entries cpp_only=[" << join(cpp_only) << "] python_only=["
                  << join(py_only) << "]\n";
    }
    return keys_ok && blocked_ok;
}

} // namespace report
} // namespace maa

#ifndef MAA_REPORT_NO_MAIN

namespace {

void usage()
{
    std::cout << "usage:\n"
              << "  maa_report coverage [--json] [--compare] [--root PATH] [--python EXE]\n"
              << "  maa_report usage    [--json] [--compare] [--top N] [--root PATH] [--python EXE]\n"
              << "  maa_report surface  [--json] [--root PATH]\n"
              << "exit: 0 ok / 1 compare mismatch / 2 missing input or bad args\n";
}

int parse_int_arg(const char* text, int def)
{
    try {
        return std::stoi(text);
    }
    catch (...) {
        return def;
    }
}

} // namespace

int main(int argc, char** argv)
{
    using namespace maa::report;

    if (argc < 2) {
        usage();
        return 2;
    }
    const std::string command = argv[1];
    if (command != "coverage" && command != "usage" && command != "surface") {
        std::fprintf(stderr, "unknown subcommand: %s\n", command.c_str());
        usage();
        return 2;
    }

    bool as_json = false;
    bool compare = false;
    int top = kDefaultTop;
    std::string root_override;
    std::string python = kDefaultPython;
    for (int i = 2; i < argc; i++) {
        const std::string arg = argv[i];
        if (arg == "--json") {
            as_json = true;
        }
        else if (arg == "--compare") {
            compare = true;
        }
        else if (arg == "--top" && i + 1 < argc) {
            top = parse_int_arg(argv[++i], kDefaultTop);
        }
        else if (arg == "--root" && i + 1 < argc) {
            root_override = argv[++i];
        }
        else if (arg == "--python" && i + 1 < argc) {
            python = argv[++i];
        }
        else {
            std::fprintf(stderr, "unknown arg: %s\n", arg.c_str());
            usage();
            return 2;
        }
    }

    const fs::path root = find_repo_root(root_override);
    if (root.empty()) {
        std::fprintf(stderr, "ERROR: repo root not found (use --root PATH)\n");
        return 2;
    }
    std::string err;

    if (command == "coverage") {
        CoverageReport report;
        if (!compute_coverage(root, report, err)) {
            std::fprintf(stderr, "ERROR: %s\n", err.c_str());
            return 2;
        }
        bool match = true;
        if (compare) {
            std::string python_out;
            if (!run_python_json(root, python, "coverage.py", {}, python_out, err)) {
                std::fprintf(stderr, "ERROR: %s\n", err.c_str());
                return 2;
            }
            mjson::Value py;
            if (!parse_json_text(python_out, py, err)) {
                std::fprintf(stderr, "ERROR: %s\n", err.c_str());
                return 2;
            }
            std::cout << "coverage --compare:\n";
            match = compare_coverage(report, py);
            std::cout << "match=" << (match ? "true" : "false") << "\n";
        }
        if (as_json) {
            mjson::Value out = coverage_json(report);
            if (compare) {
                out.set("match", match);
            }
            std::cout << out.dump() << "\n";
        }
        else if (!compare) {
            print_coverage_human(report);
        }
        return match ? 0 : 1;
    }

    if (command == "usage") {
        SafetyPolicy safety;
        const fs::path safety_path = root / "maa-alas" / "config" / "safety.json";
        if (!load_safety(safety_path, safety, err)) {
            std::fprintf(stderr, "ERROR: %s\n", err.c_str());
            return 2;
        }
        UsageReport report;
        if (!compute_usage(root, top, safety, report, err)) {
            std::fprintf(stderr, "ERROR: %s\n", err.c_str());
            return 2;
        }
        bool match = true;
        if (compare) {
            std::string python_out;
            const std::vector<std::string> extra { "--top", int_string(clamp_top(top)) };
            if (!run_python_json(root, python, "usage.py", extra, python_out, err)) {
                std::fprintf(stderr, "ERROR: %s\n", err.c_str());
                return 2;
            }
            mjson::Value py;
            if (!parse_json_text(python_out, py, err)) {
                std::fprintf(stderr, "ERROR: %s\n", err.c_str());
                return 2;
            }
            std::cout << "usage --compare:\n";
            match = compare_usage(report, py);
            std::cout << "match=" << (match ? "true" : "false") << "\n";
        }
        if (as_json) {
            mjson::Value out = usage_json(report, true);
            if (compare) {
                out.set("match", match);
            }
            std::cout << out.dump() << "\n";
        }
        else if (!compare) {
            print_usage_human(report);
        }
        return match ? 0 : 1;
    }

    // surface
    SurfaceReport report;
    if (!compute_surface(root, report, err)) {
        std::fprintf(stderr, "ERROR: %s\n", err.c_str());
        return 2;
    }
    if (as_json) {
        mjson::Value out = mjson::Value::object();
        out.set("proposals", report.proposals);
        out.set("compiled", report.compiled);
        out.set("sha256", report.sha256);
        std::cout << out.dump() << "\n";
    }
    else {
        std::cout << "proposals " << report.proposals << " / compiled " << report.compiled
                  << "\nSHA256 " << report.sha256 << "\n";
    }
    return 0;
}

#endif // MAA_REPORT_NO_MAIN
