/**
 * @file status_cli.cpp
 * @brief `maa_status` —— project_status.py / sync_local.py 的常用路径 C++ 端口（PORT-C）。
 *
 * 设计意图
 * --------
 * 这两个 Python 脚本属于「每次都要跑」的常用工具（看进度 / 改完 local 覆盖后同步），
 * 因此搬到 C++。写盘产物（proposals、pages/edges、eval/labels）仍由 Python 生成，
 * 本程序只读取它们；sync-local 只写 out/image/local/ 下的图片，不写任何 pipeline json。
 *
 * 为什么 sync-local 不写 pipeline 目录里的 json：
 * local/nodes.json 的键是「已由 ALAS pipeline 定义的节点名」，MaaFramework 不允许
 * 同名节点跨文件重复（实测 key already exists → 整个 bundle 加载失败）；
 * 覆盖是在运行时由 MCP 读 local/nodes.json 后以 pipeline_override 注入的。
 * 而把非节点结构的 json 放进 pipeline/ 会直接 load_all_json 失败。
 *
 *   panel [--json] [--compare]  : 与 project_status.py --json 的同名字段逐字节等价
 *   sync-local                  : 与 sync_local.py 等价，且图片仅内容不同才写
 *
 * SHA256 直接复用 task_index.hpp::sha256_hex（与 hashlib.sha256 同结果），不另写实现。
 * 纯逻辑放在 maa::status 命名空间，单测通过 `#define MAA_STATUS_NO_MAIN` +
 * `#include "../src/status_cli.cpp"` 取得，不连设备、不依赖真实目录。
 *
 * 编译（仓库根）：
 *   F:/c++/mingw64/bin/g++.exe -std=c++20 -O2 -I maa-mcp/include \
 *       maa-mcp/src/status_cli.cpp -o maa-mcp/build/maa_status.exe
 */
#include "maa_mcp/json.hpp"
#include "maa_mcp/task_index.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <utility>
#include <vector>

namespace fs = std::filesystem;

namespace maa {
namespace status {

constexpr const char* kDefaultPython = "python";
constexpr const char* kNavFile = "alas_nav_tasks.json";

// ---------------------------------------------------------------------------
// 通用小工具（纯逻辑）
// ---------------------------------------------------------------------------

std::string int_string(long long value)
{
    return std::to_string(value);
}

bool ends_with(const std::string& text, const std::string& suffix)
{
    return text.size() >= suffix.size()
        && text.compare(text.size() - suffix.size(), suffix.size(), suffix) == 0;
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

/** Python str.splitlines() 的最小版：按 '\n' 切，并吃掉行尾 '\r'。 */
std::vector<std::string> split_lines(const std::string& text)
{
    std::vector<std::string> out;
    size_t begin = 0;
    while (begin <= text.size()) {
        const size_t end = text.find('\n', begin);
        const size_t stop = (end == std::string::npos) ? text.size() : end;
        std::string line = text.substr(begin, stop - begin);
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        out.push_back(std::move(line));
        if (end == std::string::npos) {
            break;
        }
        begin = end + 1;
    }
    return out;
}

std::string pad_right(const std::string& text, size_t width)
{
    return text.size() < width ? text + std::string(width - text.size(), ' ') : text;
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

// ---------------------------------------------------------------------------
// 纯逻辑：episode 时间戳 / 状态字段聚合
// ---------------------------------------------------------------------------

/**
 * 与 project_status.py 的 STAMP = re.compile(r"(\d{8}_\d{6})") 等价：
 * 返回 text 中最左的 8 位数字 + '_' + 6 位数字，找不到返回空串。
 */
std::string find_stamp(const std::string& text)
{
    const size_t n = text.size();
    for (size_t i = 0; i + 15 <= n; i++) {
        bool ok = true;
        for (int k = 0; k < 8; k++) {
            if (!std::isdigit(static_cast<unsigned char>(text[i + k]))) {
                ok = false;
                break;
            }
        }
        if (!ok || text[i + 8] != '_') {
            continue;
        }
        for (int k = 0; k < 6; k++) {
            if (!std::isdigit(static_cast<unsigned char>(text[i + 9 + k]))) {
                ok = false;
                break;
            }
        }
        if (ok) {
            return text.substr(i, 15);
        }
    }
    return std::string();
}

struct EpisodeScan {
    std::string latest; // 空串 -> JSON null / 人类输出「无」
    int labels = 0;
};

/** 与 project_status.py::latest_episode 等价：非空行计数 + 最大时间戳。 */
EpisodeScan scan_labels(const std::vector<std::string>& lines)
{
    EpisodeScan out;
    for (const std::string& raw : lines) {
        if (trim(raw).empty()) {
            continue;
        }
        out.labels++;
        const std::string line = trim(raw);
        mjson::Value doc;
        std::string err;
        if (!mjson::Value::parse(line, doc, err) || !doc.is_object()) {
            continue;
        }
        const mjson::Value* image = doc.find("image");
        if (!image || !image->is_string()) {
            continue;
        }
        const std::string stamp = find_stamp(image->as_string());
        if (!stamp.empty() && (out.latest.empty() || stamp > out.latest)) {
            out.latest = stamp;
        }
    }
    return out;
}

/** panel 的 5 个标量字段，字段名与 Python 输出一致。 */
struct PanelFields {
    int proposals = 0;
    int compiled = 0;
    int labels = 0;
    std::string sha256;
    std::string latest_episode;
};

/**
 * 纯聚合：传入 proposals 文件名列表（已过滤为合法 *.json）、nav 原始字节、labels 行。
 * proposals 计数在此再按后缀过滤一次，便于单测用假目录名验证口径。
 */
bool aggregate_status(const std::vector<std::string>& proposal_files,
                      const std::string& nav_bytes,
                      const std::vector<std::string>& label_lines,
                      PanelFields& out, std::string& err)
{
    mjson::Value nav;
    std::string parse_err;
    if (!mjson::Value::parse(nav_bytes, nav, parse_err) || !nav.is_object()) {
        err = "alas_nav_tasks.json parse error: " + parse_err;
        return false;
    }
    for (const std::string& name : proposal_files) {
        if (ends_with(name, ".json")) {
            out.proposals++;
        }
    }
    out.compiled = static_cast<int>(nav.members().size());
    out.sha256 = maa::task_index::sha256_hex(nav_bytes);
    const EpisodeScan scan = scan_labels(label_lines);
    out.labels = scan.labels;
    out.latest_episode = scan.latest;
    return true;
}

mjson::Value panel_json(const PanelFields& fields)
{
    mjson::Value out = mjson::Value::object();
    out.set("proposals", fields.proposals);
    out.set("compiled", fields.compiled);
    out.set("sha256", fields.sha256);
    if (fields.latest_episode.empty()) {
        out.set("latest_episode", mjson::Value()); // Python None -> null
    }
    else {
        out.set("latest_episode", fields.latest_episode);
    }
    out.set("labels", fields.labels);
    return out;
}

void print_panel_human(const PanelFields& fields)
{
    std::cout << "proposals " << fields.proposals << " / compiled " << fields.compiled
              << " / labels " << fields.labels << "\n";
    std::cout << "SHA256 " << fields.sha256 << "\n";
    std::cout << "最近 episode " << (fields.latest_episode.empty() ? "无" : fields.latest_episode)
              << "\n";
}

// ---------------------------------------------------------------------------
// 纯逻辑：local/nodes.json 解析
// ---------------------------------------------------------------------------

struct LocalNode {
    std::string name;
    std::vector<std::string> templates;
    std::array<int, 4> roi {};
    std::array<int, 4> target {};
    double threshold = 0.0;
    bool has_roi = false;
    bool has_target = false;
    bool has_threshold = false;
};

bool parse_int_array4(const mjson::Value& value, std::array<int, 4>& out)
{
    if (!value.is_array() || value.items().size() != 4) {
        return false;
    }
    for (size_t i = 0; i < 4; i++) {
        if (!value.items()[i].is_number()) {
            return false;
        }
        out[i] = value.items()[i].as_int();
    }
    return true;
}

/**
 * 解析单个覆盖项。roi/target/template/threshold 都是可选字段（缺省即不覆盖），
 * 但一旦出现必须类型正确；非法字段会把该节点判为不可用（返回 false 并写 issues）。
 */
bool parse_local_node(const std::string& name, const mjson::Value& body,
                      LocalNode& out, std::vector<std::string>& issues)
{
    out.name = name;
    if (!body.is_object()) {
        issues.push_back(name + ": 节点不是对象");
        return false;
    }

    const mjson::Value* tpl = body.find("template");
    if (tpl) {
        if (!tpl->is_array()) {
            issues.push_back(name + ": template 不是数组");
            return false;
        }
        for (const mjson::Value& item : tpl->items()) {
            if (!item.is_string()) {
                issues.push_back(name + ": template 含非字符串项");
                return false;
            }
            out.templates.push_back(item.as_string());
        }
    }

    const mjson::Value* roi = body.find("roi");
    if (roi) {
        if (!parse_int_array4(*roi, out.roi)) {
            issues.push_back(name + ": roi 非法（需 4 个数字）");
            return false;
        }
        out.has_roi = true;
    }

    const mjson::Value* target = body.find("target");
    if (target) {
        if (!parse_int_array4(*target, out.target)) {
            issues.push_back(name + ": target 非法（需 4 个数字）");
            return false;
        }
        out.has_target = true;
    }

    const mjson::Value* threshold = body.find("threshold");
    if (threshold) {
        if (!threshold->is_number()) {
            issues.push_back(name + ": threshold 非法（需数字）");
            return false;
        }
        out.threshold = threshold->as_double();
        out.has_threshold = true;
    }
    return true;
}

/** 解析整个 nodes.json；不可用节点被剔除并记入 issues。 */
std::vector<LocalNode> parse_local_nodes(const mjson::Value& root, std::vector<std::string>& issues)
{
    std::vector<LocalNode> out;
    if (!root.is_object()) {
        issues.push_back("nodes.json 根节点不是对象");
        return out;
    }
    for (const auto& member : root.members()) {
        LocalNode node;
        if (parse_local_node(member.first, member.second, node, issues)) {
            out.push_back(std::move(node));
        }
    }
    return out;
}

// ---------------------------------------------------------------------------
// 纯逻辑：「仅内容不同才写」判定（单测用假 path / mtime / size 驱动）
// ---------------------------------------------------------------------------

struct FileStamp {
    bool exists = false;
    std::uintmax_t size = 0;
    long long mtime = 0;  // 同一文件系统内的 file_clock tick，仅用于比较
    std::string sha256;   // 内容摘要；空 = 未计算/未知
};

/**
 * 是否需要把 src 写到 dst。判定以「内容」为准（按字节比较的摘要），
 * size/mtime 只作为摘要缺失时的廉价近似：
 *   - src 不存在 -> 不写
 *   - dst 不存在 -> 写
 *   - size 不同 -> 内容必然不同 -> 写
 *   - 两边摘要都在 -> 仅看摘要；mtime 不同但内容相同也跳过（严格「仅内容不同才写」）
 *   - 摘要未知 -> 用 mtime 作保守近似
 */
bool need_copy(const FileStamp& src, const FileStamp& dst)
{
    if (!src.exists) {
        return false;
    }
    if (!dst.exists) {
        return true;
    }
    if (src.size != dst.size) {
        return true;
    }
    if (!src.sha256.empty() && !dst.sha256.empty()) {
        return src.sha256 != dst.sha256;
    }
    return src.mtime != dst.mtime;
}

// ---------------------------------------------------------------------------
// 纯逻辑：json.dumps(indent=2, ensure_ascii=False) 的等价 pretty printer
// ---------------------------------------------------------------------------

void pretty_dump(const mjson::Value& value, int level, std::string& out)
{
    const std::string pad(static_cast<size_t>(level) * 2, ' ');
    const std::string pad_child(static_cast<size_t>(level + 1) * 2, ' ');
    switch (value.type()) {
    case mjson::Value::Type::Null:
    case mjson::Value::Type::Bool:
    case mjson::Value::Type::Number:
    case mjson::Value::Type::String:
        out += value.dump(); // 标量 dump 即紧凑 JSON 字面量（字符串已是 UTF-8 原文）
        return;
    case mjson::Value::Type::Array: {
        if (value.items().empty()) {
            out += "[]";
            return;
        }
        out += "[\n";
        for (size_t i = 0; i < value.items().size(); i++) {
            out += pad_child;
            pretty_dump(value.items()[i], level + 1, out);
            if (i + 1 < value.items().size()) {
                out += ',';
            }
            out += '\n';
        }
        out += pad;
        out += ']';
        return;
    }
    case mjson::Value::Type::Object: {
        if (value.members().empty()) {
            out += "{}";
            return;
        }
        out += "{\n";
        for (size_t i = 0; i < value.members().size(); i++) {
            out += pad_child;
            const mjson::Value key(value.members()[i].first);
            out += key.dump();
            out += ": ";
            pretty_dump(value.members()[i].second, level + 1, out);
            if (i + 1 < value.members().size()) {
                out += ',';
            }
            out += '\n';
        }
        out += pad;
        out += '}';
        return;
    }
    }
}

// ---------------------------------------------------------------------------
// 文件 I/O（带 std::error_code，不抛异常）
// ---------------------------------------------------------------------------

bool read_bytes(const fs::path& path, std::string& out)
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
    if (!read_bytes(path, text)) {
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

std::vector<fs::path> list_files(const fs::path& dir, const std::string& ext)
{
    std::vector<fs::path> out;
    std::error_code ec;
    for (fs::directory_iterator it(dir, ec), end; it != end && !ec; it.increment(ec)) {
        if (it->path().extension() == ext && it->is_regular_file(ec) && !ec) {
            out.push_back(it->path());
        }
    }
    std::sort(out.begin(), out.end());
    return out;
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
            dir / "tools" / "alas2maa" / "out" / "pipeline" / kNavFile, ec);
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

FileStamp stamp_of(const fs::path& path, bool with_sha)
{
    FileStamp stamp;
    std::error_code ec;
    if (!fs::is_regular_file(path, ec) || ec) {
        return stamp;
    }
    stamp.exists = true;
    stamp.size = fs::file_size(path, ec);
    if (ec) {
        stamp.exists = false;
        return stamp;
    }
    stamp.mtime = static_cast<long long>(
        fs::last_write_time(path, ec).time_since_epoch().count());
    if (ec) {
        stamp.mtime = 0;
    }
    if (with_sha) {
        std::string bytes;
        if (read_bytes(path, bytes)) {
            stamp.sha256 = maa::task_index::sha256_hex(bytes);
        }
    }
    return stamp;
}

/** 二进制流复制；仅在 need_copy 判定为真时写，目标目录不存在先建。 */
bool copy_if_changed(const fs::path& src, const fs::path& dst, bool& wrote, std::string& err)
{
    wrote = false;
    const FileStamp source = stamp_of(src, true);
    if (!source.exists) {
        err = "missing source: " + src.string();
        return false;
    }
    const FileStamp target = stamp_of(dst, true);
    if (!need_copy(source, target)) {
        return true;
    }
    std::error_code ec;
    fs::create_directories(dst.parent_path(), ec);
    if (ec) {
        err = "cannot create dir: " + dst.parent_path().string();
        return false;
    }
    std::ifstream in(src, std::ios::binary);
    std::ofstream out(dst, std::ios::binary | std::ios::trunc);
    if (!in || !out) {
        err = "cannot copy: " + src.string();
        return false;
    }
    out << in.rdbuf();
    if (!out) {
        err = "write failed: " + dst.string();
        return false;
    }
    wrote = true;
    return true;
}

/** 文本产物同样只在内容不同时写，避免无谓地改动 mtime。 */
bool write_if_changed(const fs::path& dst, const std::string& content,
                      bool& wrote, std::string& err)
{
    wrote = false;
    std::string existing;
    if (read_bytes(dst, existing) && existing == content) {
        return true;
    }
    std::error_code ec;
    fs::create_directories(dst.parent_path(), ec);
    if (ec) {
        err = "cannot create dir: " + dst.parent_path().string();
        return false;
    }
    std::ofstream out(dst, std::ios::binary | std::ios::trunc);
    if (!out) {
        err = "cannot write: " + dst.string();
        return false;
    }
    out.write(content.data(), static_cast<std::streamsize>(content.size()));
    if (!out) {
        err = "write failed: " + dst.string();
        return false;
    }
    wrote = true;
    return true;
}

// ---------------------------------------------------------------------------
// panel：读取真实目录并聚合
// ---------------------------------------------------------------------------

bool compute_panel(const fs::path& root, PanelFields& out, std::string& err)
{
    const fs::path proposals_dir = root / "maa-alas" / "tasks" / "proposals";
    const fs::path nav_path = root / "tools" / "alas2maa" / "out" / "pipeline" / kNavFile;
    const fs::path labels_path = root / "maa-alas" / "eval" / "labels_all.jsonl";

    std::vector<std::string> proposal_names;
    for (const fs::path& path : list_files(proposals_dir, ".json")) {
        mjson::Value doc;
        std::string parse_err;
        if (load_json_file(path, doc, parse_err)) {
            proposal_names.push_back(path.filename().string());
        }
    }

    std::string nav_bytes;
    if (!read_bytes(nav_path, nav_bytes)) {
        err = "missing: " + nav_path.string();
        return false;
    }

    std::vector<std::string> label_lines;
    std::string labels_text;
    if (read_bytes(labels_path, labels_text)) {
        label_lines = split_lines(labels_text);
    }
    return aggregate_status(proposal_names, nav_bytes, label_lines, out, err);
}

// ---------------------------------------------------------------------------
// sync-local：读 local 覆盖层 -> 写资源包
// ---------------------------------------------------------------------------

struct SyncResult {
    int images = 0;
    int nodes = 0;
    std::vector<std::pair<std::string, std::string>> missing; // (node, template rel)
};

/**
 * 执行同步。输出与 sync_local.py 对齐（逐图行 / nodes.json 行在内部打印，
 * 收尾的 "synced N images -> <dir>" 留给 main 在未失败时打印）。
 * input_missing=true 表示 src image 目录或 nodes.json 不存在（退出码 2）。
 */
bool sync_local(const fs::path& root, SyncResult& out, std::string& err, bool& input_missing)
{
    const fs::path local = root / "maa-alas" / "local";
    const fs::path outroot = root / "tools" / "alas2maa" / "out";
    const fs::path src_dir = local / "image";
    const fs::path dst_dir = outroot / "image" / "local";

    std::error_code ec;
    if (!fs::is_directory(src_dir, ec) || ec) {
        err = "找不到 " + src_dir.string();
        input_missing = true;
        return false;
    }
    fs::create_directories(dst_dir, ec);
    if (ec) {
        err = "cannot create dir: " + dst_dir.string();
        return false;
    }

    // nodes.json：用于覆盖计数与 template 存在性检查（不生成 pipeline json）
    const fs::path nodes_path = local / "nodes.json";
    mjson::Value nodes = mjson::Value::object();
    if (!fs::is_regular_file(nodes_path, ec) || ec) {
        err = "找不到 " + nodes_path.string();
        input_missing = true;
        return false;
    }
    if (!load_json_file(nodes_path, nodes, err)) {
        return false;
    }
    if (!nodes.is_object()) {
        err = "nodes.json 根节点不是对象: " + nodes_path.string();
        return false;
    }

    // 图片：仅内容不同才写，文案与 Python 一致
    for (const fs::path& path : list_files(src_dir, ".png")) {
        const fs::path dst = dst_dir / path.filename();
        bool wrote = false;
        if (!copy_if_changed(path, dst, wrote, err)) {
            return false;
        }
        out.images++;
        std::cout << "  image/local/" << pad_right(path.filename().string(), 28)
                  << " <- " << path.string() << "\n";
    }

    out.nodes = static_cast<int>(nodes.members().size());
    std::cout << "  nodes.json: " << out.nodes << " 个节点覆盖\n";

    // 与 sync_local.py 一致的 template 存在性检查
    std::vector<std::string> issues;
    const std::vector<LocalNode> parsed = parse_local_nodes(nodes, issues);
    for (const LocalNode& node : parsed) {
        for (const std::string& rel : node.templates) {
            const fs::path template_path = outroot / "image" / rel;
            if (!fs::is_regular_file(template_path, ec) || ec) {
                out.missing.push_back({ node.name, rel });
            }
        }
    }
    return true;
}

// ---------------------------------------------------------------------------
// --compare：调用 Python 生成器并做语义比对
// ---------------------------------------------------------------------------

bool run_python_panel(const fs::path& root, const std::string& python,
                      std::string& out, std::string& err)
{
    const fs::path script = root / "maa-alas" / "project_status.py";
    const std::string command = python + " -X utf8 \"" + script.string() + "\" --json";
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

/** 比 proposals / compiled / labels / sha256 四个字段，输出差异明细。 */
bool compare_panel(const PanelFields& cpp, const mjson::Value& py)
{
    const int py_proposals = get_int(py, "proposals");
    const int py_compiled = get_int(py, "compiled");
    const int py_labels = get_int(py, "labels");
    const std::string py_sha256 = get_string(py, "sha256");

    const bool proposals_ok = cpp.proposals == py_proposals;
    const bool compiled_ok = cpp.compiled == py_compiled;
    const bool labels_ok = cpp.labels == py_labels;
    const bool sha256_ok = cpp.sha256 == py_sha256;

    std::cout << "  proposals cpp=" << cpp.proposals << " python=" << py_proposals
              << " compiled cpp=" << cpp.compiled << " python=" << py_compiled << "\n";
    std::cout << "  labels cpp=" << cpp.labels << " python=" << py_labels
              << " sha256 cpp=" << cpp.sha256 << " python=" << py_sha256 << "\n";
    if (!proposals_ok) {
        std::cout << "  DIFF proposals: cpp=" << cpp.proposals << " python=" << py_proposals << "\n";
    }
    if (!compiled_ok) {
        std::cout << "  DIFF compiled: cpp=" << cpp.compiled << " python=" << py_compiled << "\n";
    }
    if (!labels_ok) {
        std::cout << "  DIFF labels: cpp=" << cpp.labels << " python=" << py_labels << "\n";
    }
    if (!sha256_ok) {
        std::cout << "  DIFF sha256: cpp=" << cpp.sha256 << " python=" << py_sha256 << "\n";
    }
    return proposals_ok && compiled_ok && labels_ok && sha256_ok;
}

} // namespace status
} // namespace maa

#ifndef MAA_STATUS_NO_MAIN

namespace {

void usage()
{
    std::cout << "usage:\n"
              << "  maa_status panel [--json] [--compare] [--root PATH] [--python EXE]\n"
              << "  maa_status sync-local [--root PATH]\n"
              << "exit: 0 ok / 1 compare mismatch or sync failure / 2 missing input or bad args\n";
}

} // namespace

int main(int argc, char** argv)
{
    using namespace maa::status;

    if (argc < 2) {
        usage();
        return 2;
    }
    const std::string command = argv[1];
    if (command != "panel" && command != "sync-local") {
        std::fprintf(stderr, "unknown subcommand: %s\n", command.c_str());
        usage();
        return 2;
    }

    bool as_json = false;
    bool compare = false;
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

    if (command == "panel") {
        PanelFields fields;
        if (!compute_panel(root, fields, err)) {
            std::fprintf(stderr, "ERROR: %s\n", err.c_str());
            return 2;
        }
        bool match = true;
        if (compare) {
            std::string python_out;
            if (!run_python_panel(root, python, python_out, err)) {
                std::fprintf(stderr, "ERROR: %s\n", err.c_str());
                return 2;
            }
            mjson::Value py;
            std::string parse_err;
            if (!mjson::Value::parse(python_out, py, parse_err)) {
                std::fprintf(stderr, "ERROR: python output is not JSON: %s\n", parse_err.c_str());
                return 2;
            }
            std::cout << "panel --compare:\n";
            match = compare_panel(fields, py);
            std::cout << "match=" << (match ? "true" : "false") << "\n";
        }
        if (as_json) {
            mjson::Value out = panel_json(fields);
            if (compare) {
                out.set("match", match);
            }
            std::cout << out.dump() << "\n";
        }
        else if (!compare) {
            print_panel_human(fields);
        }
        return match ? 0 : 1;
    }

    // sync-local
    SyncResult result;
    bool input_missing = false;
    if (!sync_local(root, result, err, input_missing)) {
        std::fprintf(stderr, "ERROR: %s\n", err.c_str());
        return input_missing ? 2 : 1;
    }
    if (!result.missing.empty()) {
        for (const auto& item : result.missing) {
            std::fprintf(stderr, "  MISSING %-46s %s\n", item.first.c_str(), item.second.c_str());
        }
        return 1;
    }
    const fs::path dst_dir = root / "tools" / "alas2maa" / "out" / "image" / "local";
    std::cout << "synced " << result.images << " images -> " << dst_dir.string() << "\n";
    return 0;
}

#endif // MAA_STATUS_NO_MAIN
