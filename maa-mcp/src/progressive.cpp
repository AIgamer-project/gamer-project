/**
 * @file progressive.cpp
 * @brief Page classification, node clicking and L0 episode recording.
 */

#include "maa_mcp/progressive.hpp"
#include "maa_mcp/task_index.hpp"
#include "maa_mcp/task_validation.hpp"
#include "maa_mcp/disk_cache.hpp"
#include "maa_mcp/usage_view.hpp"
#include "maa_mcp/guard.hpp"
#include "maa_mcp/watcher.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <deque>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <thread>

namespace maa {
namespace {

namespace fs = std::filesystem;

std::string local_stamp(const char* pattern)
{
    auto now = std::chrono::system_clock::now();
    std::time_t seconds = std::chrono::system_clock::to_time_t(now);
    std::tm local {};
#ifdef _WIN32
    localtime_s(&local, &seconds);
#else
    localtime_r(&seconds, &local);
#endif
    char text[64] = {};
    std::strftime(text, sizeof(text), pattern, &local);
    return text;
}

std::string now_iso()
{
    auto now = std::chrono::system_clock::now();
    auto millis = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count() % 1000;
    char suffix[8] = {};
    std::snprintf(suffix, sizeof(suffix), ".%03d", static_cast<int>(millis));
    return local_stamp("%Y-%m-%dT%H:%M:%S") + suffix;
}

std::string sanitize(std::string text)
{
    for (char& c : text) {
        const bool safe = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_';
        if (!safe) {
            c = '_';
        }
    }
    return text;
}

fs::path resolve_graph_dir(const std::string& configured)
{
    std::error_code ec;
    const fs::path direct(configured);
    if (fs::is_directory(direct, ec)) {
        return fs::absolute(direct, ec);
    }
    for (const char* prefix : { "../", "../../", "../../../" }) {
        const fs::path alt = std::string(prefix) + configured;
        if (fs::is_directory(alt, ec)) {
            return fs::absolute(alt, ec);
        }
    }
    return fs::absolute(direct, ec);
}

/// 廉价文件指纹（size + mtime），只做 stat，不读内容。JIT-1 用它把索引缓存键
/// 绑定到 alas_nav_tasks.json / 索引文件本身：任一文件被重编译或篡改，键就变，
/// JsonCache 未命中 -> 重新解析并复算 source_sha256 -> 不一致即回退（fail-safe）。
/// 未改动时键稳定，命中缓存完全不重读、不重解析。
std::string file_stamp(const fs::path& p)
{
    std::error_code ec;
    const auto size = fs::file_size(p, ec);
    if (ec) {
        return "missing";
    }
    const auto mtime = fs::last_write_time(p, ec);
    if (ec) {
        return "no-mtime";
    }
    // 归一到毫秒再取 rep：避开 file_clock 平台相关的 rep 类型（Windows 的 epoch
    // 是 1601，纳秒计数会溢出 int64），也保证 std::to_string 有匹配的整型重载。
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
        mtime.time_since_epoch()).count();
    return std::to_string(static_cast<unsigned long long>(size)) + ":"
        + std::to_string(static_cast<long long>(ms));
}

/// 从当前工作目录向上找仓库根（需同时含 maa-alas/graph/pages.json 与
/// tools/alas2maa/out/pipeline/alas_nav_tasks.json）。与
/// tests/plan_schema_test.cpp::find_repo_root 同口径，便于从 build/、scripts/
/// 等子目录启动也能定位源数据——dry-run 全程只读，不需要设备。
fs::path find_repo_root()
{
    std::error_code ec;
    fs::path dir = fs::current_path(ec);
    if (ec) {
        return {};
    }
    for (int level = 0; level < 6; level++) {
        const bool has_pages = fs::exists(dir / "maa-alas" / "graph" / "pages.json", ec);
        const bool has_pipeline =
            fs::exists(dir / "tools" / "alas2maa" / "out" / "pipeline" / "alas_nav_tasks.json", ec);
        if (has_pages && has_pipeline) {
            return dir;
        }
        if (!dir.has_parent_path()) {
            break;
        }
        dir = dir.parent_path();
    }
    return {};
}

/// JIT-5：磁盘快照的固定位置——仓库根 / maa-mcp / .cache / pipeline_nodes.json。
/// 用 find_repo_root() 定位（与 dry_run 找源数据同口径），保证跨进程、跨工作目录
/// 都是同一个绝对路径；定位不到返回空 -> 磁盘缓存静默禁用（fail-safe）。
/// 绝不落进 pipeline/：MaaFramework 会把 pipeline/*.json 当节点加载，非节点文件
/// 会让整个资源包加载失败（JIT-1 的教训）。.cache/ 与 pipeline/ 平级、不在任何
/// pipeline/ 目录内。
fs::path disk_cache_path()
{
    const fs::path root = find_repo_root();
    if (root.empty()) {
        return {};
    }
    return root / "maa-mcp" / disk_cache::kCacheDir / disk_cache::kCacheFile;
}

/// 读快照文本；文件不存在 / 读不到返回 false。全程不抛异常、不写 stderr。
bool read_disk_snapshot(const fs::path& path, std::string& out)
{
    std::error_code ec;
    if (!fs::exists(path, ec) || ec) {
        return false;
    }
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        return false;
    }
    out.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
    return true;
}

/// 写快照文本；目录不存在先 create_directories。任何一步失败返回 false，调用方
/// 据此静默降级（结果已算出且正确，只是不加速）。
bool write_disk_snapshot(const fs::path& path, const std::string& text)
{
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    if (ec) {
        return false;
    }
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    if (!file) {
        return false;
    }
    file.write(text.data(), static_cast<std::streamsize>(text.size()));
    const bool ok = file.good();
    file.close();
    return ok && !file.fail();
}

/// 读资源包 pipeline/*.json 的顶层节点名（即 "resource bundle metadata"）。
/// 与 maa-alas/task_lint.py::load_pipeline_nodes 同口径：根节点为对象、且带
/// recognition/action/template/roi/target/next 之一即算一个节点；跳过
/// alas_nav_tasks.json 里带 "attach" 的任务容器（那是任务条目，不是识别节点）。
/// note 仅用于把"目录缺失"之类的信息回传给 dry-run 结果。
std::set<std::string> load_pipeline_nodes(const fs::path& pipeline_dir, std::string& note)
{
    std::set<std::string> nodes;
    std::error_code ec;
    if (pipeline_dir.empty() || !fs::is_directory(pipeline_dir, ec)) {
        note = "pipeline dir not found: " + pipeline_dir.string();
        return nodes;
    }
    for (fs::directory_iterator it(pipeline_dir, ec), end; it != end && !ec; it.increment(ec)) {
        const fs::path path = it->path();
        if (path.extension().string() != ".json") {
            continue;
        }
        // JIT-1 扁平索引是编译产物，不是资源节点：跳过它，保证「索引存在」与
        // 「临时改名强制回退」两种基准场景里 load_pipeline_nodes 读到的文件集一致。
        if (path.filename().string() == task_index::kIndexFile) {
            continue;
        }
        std::ifstream file(path, std::ios::binary);
        if (!file) {
            continue;
        }
        const std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
        mjson::Value doc;
        std::string parse_err;
        if (!mjson::Value::parse(text, doc, parse_err) || !doc.is_object()) {
            continue;
        }
        for (const auto& member : doc.members()) {
            const mjson::Value& body = member.second;
            if (!body.is_object() || body.find("attach")) {
                continue;
            }
            if (body.find("recognition") || body.find("action") || body.find("template")
                || body.find("roi") || body.find("target") || body.find("next")) {
                nodes.insert(member.first);
            }
        }
    }
    return nodes;
}

/// JIT-3：pipeline 目录的廉价文件戳（*.json 文件数 / 累计字节 / 最大 mtime）。
/// 全用 std::error_code 版本：任何一次 file_size / last_write_time / 目录迭代
/// 失败，或目录本身读不到，都返回 false。调用方据此直接返回 fresh 结果且
/// 【不写缓存】(fail-safe)——stamp 不可信时绝不复用旧集合。
/// mtime 归一到毫秒再取 rep（与 file_stamp 同口径），避开 file_clock 的
/// 平台相关 rep / epoch（Windows 是 1601，纳秒计数会溢出 int64）。
/// 不做 TTL：是否重算由调用方每次 sweep 时重算 stamp 决定。
bool pipeline_stamp(const fs::path& pipeline_dir, PipelineStamp& out)
{
    out = PipelineStamp{};
    std::error_code ec;
    if (pipeline_dir.empty() || !fs::is_directory(pipeline_dir, ec) || ec) {
        return false;
    }
    for (fs::directory_iterator it(pipeline_dir, ec), end; it != end && !ec; it.increment(ec)) {
        const fs::path path = it->path();
        if (path.extension().string() != ".json") {
            continue;
        }
        const auto size = fs::file_size(path, ec);
        if (ec) {
            return false;
        }
        const auto mtime = fs::last_write_time(path, ec);
        if (ec) {
            return false;
        }
        // Windows 下 file_clock 的原生 rep 以 1601 为原点、值为负；直接取
        // time_since_epoch() 会让 max_mtime 恒为 0（初始值），mtime 这一维就失效
        // （只改 mtime 不改字节的改动不会触发失效）。统一经 to_sys 转到
        // 1970 原点后再取毫秒，保证单调可比。
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
            fs::file_time_type::clock::to_sys(mtime).time_since_epoch()).count();
        out.files += 1;
        out.total_bytes += static_cast<uint64_t>(size);
        if (static_cast<int64_t>(ms) > out.max_mtime) {
            out.max_mtime = static_cast<int64_t>(ms);
        }
    }
    return !ec; // 迭代中途出错也算 stamp 不可信
}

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

int read_int(const mjson::Value& args, const char* key, int def)
{
    const mjson::Value* value = args.find(key);
    if (!value || !value->is_number()) {
        return def;
    }
    return value->as_int();
}

bool read_bool(const mjson::Value& args, const char* key, bool def)
{
    const mjson::Value* value = args.find(key);
    if (!value || !value->is_bool()) {
        return def;
    }
    return value->as_bool();
}

double read_double(const mjson::Value& args, const char* key, double def)
{
    const mjson::Value* value = args.find(key);
    if (!value || !value->is_number()) {
        return def;
    }
    return value->as_double();
}

std::vector<std::string> string_list(const mjson::Value& value)
{
    std::vector<std::string> out;
    if (value.is_string()) {
        out.push_back(value.as_string());
        return out;
    }
    if (value.is_array()) {
        for (const mjson::Value& item : value.items()) {
            if (item.is_string()) {
                out.push_back(item.as_string());
            }
        }
    }
    return out;
}

bool reco_hit(const mjson::Value& reco)
{
    const mjson::Value* flag = reco.find("hit");
    return flag && flag->as_bool();
}

void box_of(const mjson::Value& reco, int32_t box[4])
{
    const mjson::Value* value = reco.find("box");
    if (!value || !value->is_object()) {
        return;
    }
    const char* keys[4] = { "x", "y", "w", "h" };
    for (int i = 0; i < 4; i++) {
        if (const mjson::Value* item = value->find(keys[i])) {
            box[i] = item->as_int();
        }
    }
}

/// Click point for an already-probed node (recovery dismiss only): prefer the
/// node's explicit target, otherwise its recognition box. Pure geometry over
/// the probe; does not touch the device. Returns false when there is no usable
/// box, in which case the caller falls back to the primitive neutral tap.
bool node_click_center(const NodeProbe& probe, int32_t& cx, int32_t& cy)
{
    int32_t box[4] = { probe.box[0], probe.box[1], probe.box[2], probe.box[3] };
    int32_t target[4] = { 0, 0, 0, 0 };
    bool has_target = false;
    if (probe.local && probe.local->has_target) {
        for (int i = 0; i < 4; i++) {
            target[i] = probe.local->target[i];
        }
        has_target = true;
    }
    else if (probe.has_def) {
        const mjson::Value* t = probe.def.find("target");
        if (!t) {
            if (const mjson::Value* act = probe.def.find("action")) {
                if (const mjson::Value* param = act->find("param")) {
                    t = param->find("target");
                }
            }
        }
        if (t && t->is_array() && t->items().size() == 4) {
            for (int i = 0; i < 4; i++) {
                target[i] = t->items()[i].as_int();
            }
            has_target = target[2] > 0 && target[3] > 0;
        }
    }
    if (has_target) {
        for (int i = 0; i < 4; i++) {
            box[i] = target[i];
        }
    }
    cx = box[0] + box[2] / 2;
    cy = box[1] + box[3] / 2;
    return box[2] > 0 && box[3] > 0 && !(cx <= 0 && cy <= 0);
}

/// Read the match score from detail.best.score, or the first number in a detail string.
double score_of(const mjson::Value& reco)
{
    const mjson::Value* detail = reco.find("detail");
    if (!detail) {
        return 0.0;
    }
    if (detail->is_object()) {
        const mjson::Value* best = detail->find("best");
        if (best && best->is_object()) {
            const mjson::Value* score = best->find("score");
            if (score && score->is_number()) {
                return score->as_double();
            }
        }
        return 0.0;
    }
    if (!detail->is_string()) {
        return 0.0;
    }
    const std::string text = detail->as_string();
    for (size_t i = 0; i + 1 < text.size(); i++) {
        const char c = text[i];
        const bool start = (c >= '0' && c <= '9') || (c == '-' && text[i + 1] >= '0' && text[i + 1] <= '9');
        if (!start) {
            continue;
        }
        try {
            return std::stod(text.substr(i));
        }
        catch (...) {
            return 0.0;
        }
    }
    return 0.0;
}

/// 共用同一个 check 的页（page_munitions -> page_shop）在导航时视为同页。
std::string canonical_page(const std::map<std::string, std::string>& alias, const std::string& page)
{
    const auto it = alias.find(page);
    return it == alias.end() ? page : it->second;
}

bool same_page(const std::map<std::string, std::string>& alias, const std::string& a, const std::string& b)
{
    return !a.empty() && !b.empty() && canonical_page(alias, a) == canonical_page(alias, b);
}

void append_box(mjson::Value& out, const int32_t box[4])
{
    mjson::Value array = mjson::Value::array();
    for (int i = 0; i < 4; i++) {
        array.push_back(box[i]);
    }
    out.set("box", array);
}

void append_named_box(mjson::Value& out, const char* key, const int32_t box[4])
{
    mjson::Value array = mjson::Value::array();
    for (int i = 0; i < 4; i++) {
        array.push_back(box[i]);
    }
    out.set(key, array);
}

mjson::Value page_json(const PageHit& hit)
{
    mjson::Value out = mjson::Value::object();
    if (hit.page.empty()) {
        out.set("page", mjson::Value());
    }
    else {
        out.set("page", hit.page);
    }
    out.set("node", hit.node);
    out.set("score", hit.score);
    return out;
}

// L2 操作合并（方案 A）的三个计数键。挂在文件里**已有的** JitStats 通道上
// （bump_hit / snapshot / cache_stats_json().jit），不新造统计机制。
// 只在 trust_prev_page 打开时累加、上报：关闭时连 map 键都不新增，
// 保证关闭路径的日志与 maa_cache stats 输出与改造前逐字节等价。
constexpr const char* kClassifyTotal  = "classify_total";
constexpr const char* kClassifyReused = "classify_reused";
constexpr const char* kClassifyFresh  = "classify_fresh";

/// 复用帧的"尺寸"体检：PNG 签名 + IHDR 宽高必须合法。
/// 帧被截断、尺寸为 0、或明显超出合理范围（分辨率切换 / 半张图）时返回 false，
/// 调用方据此回退到新截图。不需要额外的截图/设备调用。
bool png_frame_size_ok(const std::vector<uint8_t>& png)
{
    static constexpr uint8_t signature[8] = { 0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A };
    if (png.size() < 24) {
        return false;
    }
    for (int i = 0; i < 8; ++i) {
        if (png[static_cast<size_t>(i)] != signature[i]) {
            return false;
        }
    }
    // IHDR: 8 字节签名 + 4 字节长度 + 4 字节 "IHDR" + 4 字节宽 + 4 字节高（大端）
    if (png[12] != 'I' || png[13] != 'H' || png[14] != 'D' || png[15] != 'R') {
        return false;
    }
    const auto be32 = [&png](size_t at) -> uint32_t {
        return (static_cast<uint32_t>(png[at]) << 24)
             | (static_cast<uint32_t>(png[at + 1]) << 16)
             | (static_cast<uint32_t>(png[at + 2]) << 8)
             | static_cast<uint32_t>(png[at + 3]);
    };
    const uint32_t width = be32(16);
    const uint32_t height = be32(20);
    // 8192 覆盖 1080p / 2K 竖屏；超限视为尺寸不符。
    return width > 0 && height > 0 && width <= 8192 && height <= 8192;
}

} // namespace

bool TraceRecorder::begin(
    const std::string& root,
    const std::string& intent,
    const std::string& server,
    const std::string& account,
    const std::string& device,
    int32_t width,
    int32_t height,
    mjson::Value& out,
    std::string& err)
{
    if (active_) {
        out = mjson::Value::object();
        out.set("episode", id_);
        out.set("path", dir_);
        out.set("already_active", true);
        return true;
    }

    std::error_code ec;
    const fs::path base(root.empty() ? "episodes" : root);
    fs::create_directories(base, ec);
    if (ec) {
        err = "cannot create " + base.string() + ": " + ec.message();
        return false;
    }

    const std::string slug = sanitize(device);
    id_ = "ep_" + local_stamp("%Y%m%d_%H%M%S") + (slug.empty() ? "" : "_" + slug);
    dir_ = (base / id_).string();

    fs::create_directories(fs::path(dir_) / "shots", ec);
    if (ec) {
        err = "cannot create " + dir_ + ": " + ec.message();
        return false;
    }

    mjson::Value meta = mjson::Value::object();
    meta.set("id", id_);
    meta.set("started_at", now_iso());
    meta.set("server", server);
    meta.set("account", account);
    meta.set("resolution_w", width);
    meta.set("resolution_h", height);
    meta.set("intent", intent);
    meta.set("tool", "maa-mcp");

    std::ofstream file(fs::path(dir_) / "meta.json", std::ios::binary);
    if (!file) {
        err = "cannot write meta.json under " + dir_;
        return false;
    }
    file << meta.dump();
    file.close();

    active_ = true;
    steps_ = 0;
    shots_ = 0;

    out = mjson::Value::object();
    out.set("episode", id_);
    out.set("path", dir_);
    return true;
}

bool TraceRecorder::end(mjson::Value& out, std::string& err)
{
    if (!active_) {
        out = mjson::Value::object();
        out.set("active", false);
        return true;
    }

    const fs::path meta_path = fs::path(dir_) / "meta.json";
    std::ifstream in(meta_path, std::ios::binary);
    mjson::Value meta = mjson::Value::object();
    if (in) {
        std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        in.close();
        std::string parse_err;
        mjson::Value parsed;
        if (mjson::Value::parse(text, parsed, parse_err) && parsed.is_object()) {
            meta = parsed;
        }
    }
    meta.set("ended_at", now_iso());
    meta.set("steps", steps_);
    meta.set("shots", shots_);

    std::ofstream file(meta_path, std::ios::binary | std::ios::trunc);
    if (!file) {
        err = "cannot rewrite meta.json under " + dir_;
        return false;
    }
    file << meta.dump();
    file.close();

    out = mjson::Value::object();
    out.set("episode", id_);
    out.set("path", dir_);
    out.set("steps", steps_);
    out.set("shots", shots_);

    active_ = false;
    return true;
}

bool TraceRecorder::append(mjson::Value& step, std::string& err)
{
    if (!active_) {
        err = "no active episode, call maa_trace with action=begin first";
        return false;
    }

    steps_ += 1;
    step.set("step", steps_);
    if (!step.has("t")) {
        step.set("t", now_iso());
    }

    std::ofstream file(fs::path(dir_) / "trace.jsonl", std::ios::binary | std::ios::app);
    if (!file) {
        err = "cannot append trace.jsonl under " + dir_;
        steps_ -= 1;
        return false;
    }
    file << step.dump() << '\n';
    return true;
}

bool TraceRecorder::save_shot(const std::vector<uint8_t>& png, std::string& rel_path, std::string& err)
{
    if (!active_) {
        err = "no active episode";
        return false;
    }
    if (png.empty()) {
        err = "empty screenshot";
        return false;
    }

    char name[32] = {};
    std::snprintf(name, sizeof(name), "shots/%03d.png", shots_);
    const fs::path path = fs::path(dir_) / name;

    std::ofstream file(path, std::ios::binary);
    if (!file) {
        err = "cannot write " + path.string();
        return false;
    }
    file.write(reinterpret_cast<const char*>(png.data()), static_cast<std::streamsize>(png.size()));
    file.close();

    shots_ += 1;
    rel_path = name;
    return true;
}

bool Progressive::classify(PageHit& hit, std::string& shot, bool keep_shot, std::string& err)
{
    // L2 计数（仅开关打开时）：一次"新截图 + 全页识别"记为 fresh。
    if (trust_prev_page_) {
        jit_stats_.bump_hit(kClassifyTotal);
        jit_stats_.bump_hit(kClassifyFresh);
    }
    hit = PageHit{};

    if (keep_shot) {
        std::vector<uint8_t> png;
        int32_t width = 0;
        int32_t height = 0;
        int32_t channels = 0;
        std::string shot_err;
        const auto cap_start = std::chrono::steady_clock::now();
        if (session_.capture_png(png, width, height, channels, shot_err) && recorder_.active()) {
            recorder_.save_shot(png, shot, shot_err);
        }
        hit.capture_ms = static_cast<int>(
            std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - cap_start).count());
    }

    mjson::Value result;
    const auto reco_start = std::chrono::steady_clock::now();
    if (!session_.run_task(classify_entry_, "", 8000, result, err)) {
        return false;
    }
    hit.classify_ms = static_cast<int>(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - reco_start).count());

    const mjson::Value* nodes = result.find("nodes");
    if (!nodes || !nodes->is_array()) {
        err = "classifier produced no nodes; is " + classify_entry_ + " loaded from the resource bundle?";
        return false;
    }

    for (const mjson::Value& node : nodes->items()) {
        const mjson::Value* name = node.find("name");
        if (!name || !name->is_string()) {
            continue;
        }
        const std::string text = name->as_string();
        if (text.rfind("PAGE_", 0) != 0 || text == "PAGE_CLASSIFY") {
            continue;
        }

        hit.probes.push_back(text);
        if (text == "PAGE_UNKNOWN") {
            continue;
        }

        const mjson::Value* reco = node.find("recognition");
        if (!reco || !reco->is_object()) {
            continue;
        }
        const mjson::Value* flag = reco->find("hit");
        if (!flag || !flag->as_bool()) {
            continue;
        }

        hit.node = text;
        hit.page = text.substr(5);
        hit.score = score_of(*reco);
        box_of(*reco, hit.box);
        return true;
    }
    return true;
}

bool Progressive::classify_chain(std::vector<std::string>& chain, std::string& err)
{
    if (classify_chain_loaded_) {
        chain = classify_chain_;
        if (chain.empty()) {
            err = "classify chain is empty";
            return false;
        }
        return true;
    }

    std::string resource_path;
    fs::path pipeline_dir;
    const fs::path root = find_repo_root();
    if (!root.empty()) {
        pipeline_dir = root / "tools" / "alas2maa" / "out" / "pipeline";
    }
    if (pipeline_dir.empty()) {
        err = "pipeline dir unknown";
        return false;
    }

    const fs::path path = pipeline_dir / "alas_nav_classify.json";
    mjson::Value doc;
    if (!cache_.get(path.string(), load_json_file, doc, err)) {
        return false;
    }
    const mjson::Value* entry = doc.find(classify_entry_);
    if (!entry || !entry->is_object()) {
        err = "classify entry missing: " + classify_entry_;
        return false;
    }
    const mjson::Value* next = entry->find("next");
    if (!next || !next->is_array()) {
        err = "classify entry has no next list";
        return false;
    }
    for (const mjson::Value& item : next->items()) {
        if (item.is_string()) {
            chain.push_back(item.as_string());
        }
    }
    classify_chain_ = chain;
    classify_chain_loaded_ = true;
    if (chain.empty()) {
        err = "classify chain is empty";
        return false;
    }
    return true;
}

bool Progressive::classify_png(const std::vector<uint8_t>& png, PageHit& hit, std::string& err)
{
    // L2 计数（仅开关打开时）：一次"复用已有帧"的识别记为 reused。
    if (trust_prev_page_) {
        jit_stats_.bump_hit(kClassifyTotal);
        jit_stats_.bump_hit(kClassifyReused);
    }
    hit = PageHit{};
    if (png.empty()) {
        err = "classify_png: empty image";
        return false;
    }
    // 尺寸不符（截断 / IHDR 宽高非法 / 超限）→ 返回 false，调用方回退新截图。
    if (!png_frame_size_ok(png)) {
        err = "classify_png: frame size mismatch";
        return false;
    }

    std::vector<std::string> chain;
    if (!classify_chain(chain, err)) {
        return false;
    }

    const auto started = std::chrono::steady_clock::now();
    for (const std::string& name : chain) {
        if (name.rfind("PAGE_", 0) != 0 || name == classify_entry_) {
            continue;
        }
        if (name == "PAGE_UNKNOWN") {
            // 兜底节点：不是模板节点，遇到即表示"没有页面命中"。
            hit.probes.push_back(name);
            break;
        }

        std::string node_json;
        std::string node_err;
        if (!session_.node_data(name, node_json, node_err) || node_json.empty()) {
            continue;
        }
        mjson::Value def;
        std::string parse_err;
        if (!mjson::Value::parse(node_json, def, parse_err) || !def.is_object()) {
            continue;
        }

        mjson::Value param = mjson::Value::object();
        if (const mjson::Value* tpl = def.find("template")) {
            if (tpl->is_array()) {
                param.set("template", *tpl);
            }
            else if (tpl->is_string()) {
                mjson::Value list = mjson::Value::array();
                list.push_back(*tpl);
                param.set("template", list);
            }
        }
        if (const mjson::Value* roi = def.find("roi")) {
            param.set("roi", *roi);
        }
        if (const mjson::Value* threshold = def.find("threshold")) {
            param.set("threshold", *threshold);
        }
        if (!param.find("template")) {
            continue;
        }

        mjson::Value reco;
        std::string reco_err;
        if (!session_.recognize_on_image(png, "TemplateMatch", param.dump(), reco, reco_err)) {
            err = "classify_png: " + reco_err;
            return false;
        }

        hit.probes.push_back(name);
        if (!reco_hit(reco)) {
            continue;
        }
        hit.node = name;
        hit.page = name.substr(5);
        hit.score = score_of(reco);
        box_of(reco, hit.box);
        break;
    }

    hit.capture_ms = 0; // 复用已有帧，没有额外截图
    hit.classify_ms = static_cast<int>(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - started).count());
    return true;
}

bool Progressive::wait_for_page(
    const std::string& expect,
    PageHit& hit,
    std::string& shot,
    int timeout_ms,
    std::string& err)
{
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(std::max(timeout_ms, 0));
    while (true) {
        PageHit current;
        std::string ignored;
        std::string local_err;
        const bool ok = classify(current, ignored, false, local_err);

        if (ok && (expect.empty() || current.page == expect)) {
            hit = current;
            std::vector<uint8_t> png;
            int32_t width = 0;
            int32_t height = 0;
            int32_t channels = 0;
            std::string shot_err;
            // 记录器需要存档；操作层合并（方案 A）还需要这帧本身用于下一步的分类复用。
            const bool want_png = recorder_.active() || trust_prev_page_;
            if (want_png && session_.capture_png(png, width, height, channels, shot_err)) {
                if (recorder_.active()) {
                    recorder_.save_shot(png, shot, shot_err);
                }
                if (trust_prev_page_) {
                    last_after_png_ = png;
                }
            }
            return true;
        }

        if (std::chrono::steady_clock::now() >= deadline) {
            hit = current;
            err = "page did not become " + expect + " within " + std::to_string(timeout_ms) + " ms";
            return false;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
    }
}

bool Progressive::page(const mjson::Value& args, mjson::Value& out, std::string& err)
{
    (void)args;
    sweep_cache(); // 空闲卸载，无需独立线程

    PageHit hit;
    std::string shot;
    // 没有录制时 keep_shot 没有任何产出，只会多截一张图（约 350 ms）
    if (!classify(hit, shot, recorder_.active(), err)) {
        return false;
    }

    out = page_json(hit);
    append_box(out, hit.box);
    out.set("source", hit.page.empty() ? "none" : "mech");
    out.set("need_ai", hit.page.empty());
    // 四段计时里的两段：这次页面判定花了多少（截图 / 识别）。
    // 放在 maa_page 的返回值里，便于离线基准（dbg 回放控制器）直接采样。
    out.set("capture_ms", hit.capture_ms);
    out.set("classify_ms", hit.classify_ms);

    mjson::Value probes = mjson::Value::array();
    for (const std::string& name : hit.probes) {
        probes.push_back(name);
    }
    out.set("probes", probes);

    if (!shot.empty()) {
        out.set("shot", shot);
    }
    if (recorder_.active()) {
        out.set("episode", recorder_.id());
    }
    return true;
}

bool Progressive::probe_node(const std::string& name, int roi_margin, NodeProbe& result, std::string& err,
                             int timeout_ms)
{
    result = NodeProbe{};
    result.name = name;
    std::string node_err;
    session_.node_data(name, result.json, node_err);
    if (!result.json.empty()) {
        std::string parse_err;
        result.has_def = mjson::Value::parse(result.json, result.def, parse_err);
    }
    const auto it = local_nodes_.find(name);
    if (it != local_nodes_.end()) {
        result.local = &it->second;
    }

    mjson::Value node_override = mjson::Value::object();
    node_override.set("action", "DoNothing");
    node_override.set("timeout", std::max(timeout_ms, 50));
  // DoNothing 探针不产生动作，框架默认 pre/post_delay 各 200ms 纯属空等。
    node_override.set("pre_delay", 0);
    node_override.set("post_delay", 0);
    if (result.local) {
        if (!result.local->templates.empty()) {
            mjson::Value templates = mjson::Value::array();
            for (const std::string& tpl : result.local->templates) {
                templates.push_back(tpl);
            }
            node_override.set("template", templates);
        }
        if (result.local->has_threshold) {
            node_override.set("threshold", result.local->threshold);
        }
        if (result.local->has_roi) {
            mjson::Value roi = mjson::Value::array();
            for (int i = 0; i < 4; i++) {
                roi.push_back(result.local->roi[i]);
            }
            node_override.set("roi", roi);
        }
    }
    if (result.has_def && !(result.local && result.local->has_roi)) {
        const mjson::Value* roi = result.def.find("roi");
        if (!roi) {
            if (const mjson::Value* reco = result.def.find("recognition")) {
                if (const mjson::Value* param = reco->find("param")) {
                    roi = param->find("roi");
                }
            }
        }
        if (roi && roi->is_array() && roi->items().size() == 4) {
            const auto& values = roi->items();
            int32_t rx = values[0].as_int();
            int32_t ry = values[1].as_int();
            int32_t rw = values[2].as_int();
            int32_t rh = values[3].as_int();
            if (rw > 0 && rh > 0) {
                mjson::Value expanded = mjson::Value::array();
                expanded.push_back(std::max(0, rx - roi_margin));
                expanded.push_back(std::max(0, ry - roi_margin));
                expanded.push_back(rw + roi_margin * 2);
                expanded.push_back(rh + roi_margin * 2);
                node_override.set("roi", expanded);
            }
        }
    }
    mjson::Value override_root = mjson::Value::object();
    override_root.set(name, node_override);

    mjson::Value reco_out;
    if (!session_.run_task(name, override_root.dump(), 5000, reco_out, err)) {
        return false;
    }
    if (const mjson::Value* nodes = reco_out.find("nodes")) {
        for (const mjson::Value& item : nodes->items()) {
            const mjson::Value* item_name = item.find("name");
            if (!item_name || item_name->as_string() != name) {
                continue;
            }
            if (const mjson::Value* reco = item.find("recognition")) {
                result.hit = reco_hit(*reco);
                result.score = score_of(*reco);
                box_of(*reco, result.box);
            }
            break;
        }
    }
    return true;
}

bool Progressive::wait_for_node(const std::string& name, int timeout_ms, NodeProbe& result, std::string& err)
{
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(std::max(timeout_ms, 0));
    while (true) {
        if (!probe_node(name, 30, result, err)) {
            return false;
        }
        if (result.hit) {
            return true;
        }
        if (std::chrono::steady_clock::now() >= deadline) {
            err = "node " + name + " did not appear within " + std::to_string(timeout_ms) + " ms";
            return false;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
    }
}

bool Progressive::wait_for_any_node(
    const std::vector<std::string>& names,
    int timeout_ms,
    NodeProbe& result,
    std::string& err)
{
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(std::max(timeout_ms, 0));
    std::string joined;
    for (size_t i = 0; i < names.size(); i++) {
        joined += (i ? "|" : "") + names[i];
    }
    while (true) {
        for (const std::string& name : names) {
            if (!probe_node(name, 30, result, err)) {
                return false;
            }
            if (result.hit) {
                return true;
            }
        }
        if (std::chrono::steady_clock::now() >= deadline) {
            err = "none of [" + joined + "] appeared within " + std::to_string(timeout_ms) + " ms";
            return false;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
    }
}

bool Progressive::click_node(const mjson::Value& args, mjson::Value& out, std::string& err)
{
    sweep_cache(); // 空闲卸载，无需独立线程

    const std::string node = read_string(args, "node");
    if (node.empty()) {
        err = "node is required";
        return false;
    }

    const std::string expect = read_string(args, "expect_page");
    const std::string intent = read_string(args, "intent");
    // local/ 覆盖层由 ensure_graph 加载；没走导航时也要先加载，否则会用 ALAS 的旧模板。
    // 软加载：图缺失/未连接时退化为只用 ALAS 模板（与改动前一致）。
    if (!graph_loaded_) {
        std::string ignore;
        ensure_graph(ignore);
    }
    // 岛屿等重资源页从点击到可识别要 8~10 s（中途是 LOADING），8 s 会稳定误判为失败
    const int timeout_ms = read_int(args, "timeout_ms", 15000);
    const int settle_ms = read_int(args, "settle_ms", 350);
    const auto started = std::chrono::steady_clock::now();

    PageHit before;
    std::string before_shot;
    std::string before_err;
    classify(before, before_shot, recorder_.active(), before_err);

    // 识别一个节点；返回 false 表示 RPC/任务级失败，true 时看 result.hit。
    // 同一段逻辑要给 GOTO_MAIN 的两个 UI 版本各跑一次，所以抽成 lambda。
    const int roi_margin = std::max(read_int(args, "roi_margin", 30), 0);
    auto probe_node = [&](const std::string& name, NodeProbe& result) -> bool {
        return this->probe_node(name, roi_margin, result, err);
    };

    // 当前客户端混了两套 UI 的“回主界面”图标：白 UI 是右上角圆角方块，
    // OS / 主线等旧界面还是蓝色菱形。图里只能存一个，识别不到就试另一个。
    std::vector<std::string> candidates { node };
    if (node == "ALAS_UI_GOTO_MAIN") {
        candidates.push_back("ALAS_UI_WHITE_GOTO_MAIN_WHITE");
    }
    else if (node == "ALAS_UI_WHITE_GOTO_MAIN_WHITE") {
        candidates.push_back("ALAS_UI_GOTO_MAIN");
    }

    NodeProbe probe;
    for (const std::string& candidate : candidates) {
        if (!probe_node(candidate, probe)) {
            return false;
        }
        if (probe.hit) {
            break;
        }
    }

    const std::string used_node = probe.name;
    const LocalNode* local = probe.local;
    const mjson::Value& def = probe.def;
    const bool has_def = probe.has_def;
    const std::string& node_json = probe.json;
    int32_t box[4] = { probe.box[0], probe.box[1], probe.box[2], probe.box[3] };
    bool hit = probe.hit;
    double score = probe.score;

    int32_t drift[2] = { 0, 0 };
    bool has_drift = false;
    bool has_fallback_box = false;
    int32_t target_box[4] = { 0, 0, 0, 0 };
    bool has_target = false;
    if (local && local->has_target) {
        for (int i = 0; i < 4; i++) {
            target_box[i] = local->target[i];
        }
        has_target = true;
    }
    else if (has_def) {
        const mjson::Value* target = def.find("target");
        if (!target) {
            if (const mjson::Value* act = def.find("action")) {
                if (const mjson::Value* param = act->find("param")) {
                    target = param->find("target");
                }
            }
        }
        if (target && target->is_array() && target->items().size() == 4) {
            const auto& values = target->items();
            target_box[0] = values[0].as_int();
            target_box[1] = values[1].as_int();
            target_box[2] = values[2].as_int();
            target_box[3] = values[3].as_int();
            has_target = target_box[2] > 0 && target_box[3] > 0;
        }
    }
    if (has_target) {
        if (box[2] <= 0 || box[3] <= 0) {
            for (int i = 0; i < 4; i++) {
                box[i] = target_box[i];
            }
            has_fallback_box = true;
        }
        if (!has_fallback_box) {
            drift[0] = (box[0] + box[2] / 2) - (target_box[0] + target_box[2] / 2);
            drift[1] = (box[1] + box[3] / 2) - (target_box[1] + target_box[3] / 2);
            has_drift = true;
        }
    }

    // ALAS 的 Button 语义：template/roi 负责“找得到”，点击用 target。但模板命中框
    // 会随实际布局平移，target 是旧坐标；两者重合时用命中框中心能吃到这点漂移
    // （REWARD_GOTO_TACTICAL 的“前往”实测偏 20 px）。模板只是状态图标、和按钮
    // 不在一起时（REWARD_GOTO_MAIN 会命中食堂图标）必须用 target。
    bool use_target = has_target;
    if (has_target && box[2] > 0 && box[3] > 0) {
        const int32_t bx = box[0] + box[2] / 2;
        const int32_t by = box[1] + box[3] / 2;
        const bool inside = bx >= target_box[0] - roi_margin
            && bx <= target_box[0] + target_box[2] + roi_margin
            && by >= target_box[1] - roi_margin
            && by <= target_box[1] + target_box[3] + roi_margin;
        use_target = !inside;
    }
    int32_t click_box[4] = { box[0], box[1], box[2], box[3] };
    if (use_target) {
        for (int i = 0; i < 4; i++) {
            click_box[i] = target_box[i];
        }
    }

    out = mjson::Value::object();
    out.set("node", node);
    if (used_node != node) {
        out.set("fallback_node", used_node);
    }
    out.set("hit", hit);
    out.set("score", score);
    append_box(out, box);
    out.set("page_before", before.page);

    if (!hit) {
        out.set("clicked", false);
        out.set("page_after", before.page);
        out.set("ok", false);
        std::string shot_path;
        std::string shot_err;
        if (save_failure_shot(node, shot_path, shot_err)) {
            out.set("shot", shot_path);
        }
        else {
            out.set("shot_error", shot_err);
        }
        if (recorder_.active()) {
            mjson::Value step = mjson::Value::object();
            step.set("intent", intent);
            mjson::Value action = mjson::Value::object();
            action.set("op", "click");
            action.set("node", node);
            step.set("action", action);
            step.set("before", page_json(before));
            step.set("after", page_json(before));
            step.set("ok", false);
            step.set("reason", "recognition miss");
            recorder_.append(step, err);
            out.set("step", recorder_.steps());
        }
        return true;
    }

    const int32_t cx = click_box[0] + click_box[2] / 2;
    const int32_t cy = click_box[1] + click_box[3] / 2;
    append_named_box(out, "click_box", click_box);
    if (cx <= 0 && cy <= 0) {
        err = "node has no clickable box: " + node;
        if (click_box[2] <= 0 || click_box[3] <= 0) {
            err += " (empty recognition box, node data: " + node_json + ")";
        }
        return false;
    }
    if (!session_.click(cx, cy, err)) {
        return false;
    }

    std::this_thread::sleep_for(std::chrono::milliseconds(std::max(settle_ms, 0)));

    PageHit after;
    std::string after_shot;
    std::string wait_err;
    if (expect.empty()) {
        classify(after, after_shot, recorder_.active(), wait_err);
    }
    else if (!wait_for_page(expect, after, after_shot, timeout_ms, wait_err)) {
        out.set("clicked", true);
        out.set("page_after", after.page);
        out.set("ok", false);
        out.set("reason", wait_err);
        std::string shot_path;
        std::string shot_err;
        if (!after_shot.empty() && recorder_.active()) {
            shot_path = (fs::path(recorder_.dir()) / after_shot).string();
        }
        else if (!save_failure_shot(node, shot_path, shot_err)) {
            out.set("shot_error", shot_err);
        }
        if (!shot_path.empty()) {
            out.set("shot", shot_path);
        }
        if (has_drift) {
            mjson::Value array = mjson::Value::array();
            array.push_back(drift[0]);
            array.push_back(drift[1]);
            out.set("box_vs_target", array);
        }
        if (recorder_.active()) {
            mjson::Value step = mjson::Value::object();
            step.set("intent", intent);
            mjson::Value action = mjson::Value::object();
            action.set("op", "click");
            action.set("node", node);
            if (used_node != node) {
                action.set("fallback_node", used_node);
            }
            append_box(action, box);
            append_named_box(action, "click_box", click_box);
            step.set("action", action);
            step.set("shot_before", before_shot);
            step.set("before", page_json(before));
            step.set("after", page_json(after));
            step.set("ok", false);
            step.set("reason", wait_err);
            if (!after_shot.empty()) {
                step.set("shot", after_shot);
            }
            recorder_.append(step, err);
            out.set("step", recorder_.steps());
        }
        return true;
    }

    const bool ok = expect.empty() || after.page == expect;

    out.set("clicked", true);
    out.set("page_after", after.page);
    out.set("ok", ok);
    if (has_drift) {
        mjson::Value array = mjson::Value::array();
        array.push_back(drift[0]);
        array.push_back(drift[1]);
        out.set("box_vs_target", array);
    }
    if (!after_shot.empty()) {
        out.set("shot", after_shot);
    }

    const auto cost = std::chrono::duration_cast<std::chrono::milliseconds>(
                          std::chrono::steady_clock::now() - started)
                          .count();
    out.set("cost_ms", static_cast<int>(cost));

    if (recorder_.active()) {
        mjson::Value step = mjson::Value::object();
        step.set("intent", intent);
        mjson::Value action = mjson::Value::object();
        action.set("op", "click");
        action.set("node", node);
        if (used_node != node) {
            action.set("fallback_node", used_node);
        }
        append_box(action, box);
        append_named_box(action, "click_box", click_box);
        step.set("action", action);
        step.set("shot_before", before_shot);
        step.set("before", page_json(before));
        step.set("after", page_json(after));
        step.set("ok", ok);
        step.set("cost_ms", static_cast<int>(cost));
        if (!after_shot.empty()) {
            step.set("shot", after_shot);
        }
        if (has_drift) {
            mjson::Value array = mjson::Value::array();
            array.push_back(drift[0]);
            array.push_back(drift[1]);
            step.set("box_vs_target", array);
        }
        if (recorder_.append(step, err)) {
            out.set("step", recorder_.steps());
        }
        out.set("episode", recorder_.id());
    }
    return true;
}

bool Progressive::run_proposal_step(
    const mjson::Value& step,
    const std::string& task_id,
    const std::string& default_intent,
    int default_timeout,
    int settle_ms,
    bool& skipped,
    std::string& reason,
    std::string& err,
    int& recovery_attempts,
    bool& recovered,
    bool& business_empty)
{
    skipped = false;
    reason.clear();
    recovered = false;
    business_empty = false;

    const std::string mode = read_string(step, "mode", "click");
    const std::string node = read_string(step, "node");
    if (node.empty() && mode != "key") {
        err = "proposal step.node is required";
        return false;
    }
    const std::string step_intent = read_string(step, "intent", default_intent);
    const int step_timeout = std::max(read_int(step, "timeout_ms", default_timeout), 500);
    const bool optional = read_bool(step, "optional", false);
    const auto started = std::chrono::steady_clock::now();

    PageHit before;
    std::string before_shot;
    std::string local_err;
    // 操作层合并（方案 A）的接线处：
    // 为什么能复用 —— step N 的 wait_for_page(expect) 成功后留下的 after_shot，
    // 与 step N+1 的 before 是同一个事实：中间没有别的动作。把同一张图喂给
    // classify_png 做页面分类，即可省掉这一次截图 + 全页识别。
    // 必须回退新截图的情形：开关关闭；上一步没产出图（last_after_png_ 为空）；
    // 帧尺寸不符（签名 / IHDR 宽高非法或超限）；classify_png 失败（识别错误、
    // 页面链缺失）；或本步走 ALAS 快路径（probe_only_step，本来就不判页）。
    // 无论复用成功与否都清掉缓存帧：只复用一帧，本步点击后画面就变了。
    bool reused_prev_frame = false;
    // ALAS 式快路径：有 node 的步骤只做"找目标→点"，不做事前全页判页。
    // 判页只保留三处：任务入口、步骤失败诊断、任务收尾。
    const bool probe_only_step = fast_sequence_ && !node.empty();
    if (!probe_only_step) {
        if (trust_prev_page_ && !last_after_png_.empty()) {
            if (png_frame_size_ok(last_after_png_)
                && classify_png(last_after_png_, before, local_err)) {
                reused_prev_frame = true;
            }
            last_after_png_.clear();
        }
        if (!reused_prev_frame && !classify(before, before_shot, recorder_.active(), local_err)) {
            return false;
        }
    }
    int probe_ms = 0;
    int click_ms = 0;
    const auto probe_start = std::chrono::steady_clock::now();

    // when_node：只有该节点可见时才执行本步（用于“弹窗开着才按键关闭”这类收尾）。
    const std::string when_node = read_string(step, "when_node");
    if (!when_node.empty()) {
        NodeProbe gate;
        if (!probe_node(when_node, 30, gate, err)) {
            return false;
        }
        if (!gate.hit) {
            skipped = true;
            return true;
        }
    }

    NodeProbe probe;
    if (!node.empty()) {
        if (!probe_node(node, 30, probe, err)) {
            return false;
        }
    }
    probe_ms = static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - probe_start).count());

    bool verified = true;
    bool clicked = false;
    std::string verify_reason;
    PageHit after = before;
    std::string after_shot;

    // 期望值只从 step 读取、无副作用，放到函数作用域：maa_task 的失败路径
    // 也要用它们判断「点了节点但落点不对」并生成负证据（见下方 !verified 分支）。
    const std::string expect_page = read_string(step, "expect");
    std::vector<std::string> expect_nodes;
    if (const mjson::Value* expect_node = step.find("expect_node")) {
        expect_nodes = string_list(*expect_node);
    }
    if (const mjson::Value* expect_any = step.find("expect_any")) {
        for (const std::string& name : string_list(*expect_any)) {
            expect_nodes.push_back(name);
        }
    }

    if (!node.empty() && !probe.hit) {
        const bool empty_if_missing = read_bool(step, "empty_if_missing", false);
        if (mode == "click_if_present" || optional) {
            skipped = true;
        }
        else if (empty_if_missing) {
            // 业务为空：目标节点不存在即表示“今天没有可领/无可做”，
            // 任务应当干净结束为 empty（ok:true, mechanical_ok:true），不点击、
            // 不污染证据（empty 不计 support）。signal 由 business_empty 带回 task()。
            // skipped 保持 false、reason 保持空、verified 保持 true：本步既不算失败
            // 也不计 skipped，只作为触发 business_empty 的标记。
            business_empty = true;
        }
        else {
            verified = false;
            verify_reason = "node not found: " + node;
        }
    }
    else if (mode == "key") {
        const int keycode = read_int(step, "keycode", 4);
        if (!session_.click_key(keycode, err)) {
            return false;
        }
        clicked = true;
        std::this_thread::sleep_for(std::chrono::milliseconds(std::max(settle_ms, 0)));
    }
    else if (mode == "ensure_checked") {
        // 复选框是 toggle：只有确认未选中时才点，避免把已勾选点掉。
        // 注意：tab 里可能有同款 checkbox（筛选组），模板会在多个位置命中；
        // 状态检查与点击都必须用节点自己的 target（本节点定义的那个框）。
        int32_t check_box[4] = { probe.box[0], probe.box[1], probe.box[2], probe.box[3] };
        bool has_check_box = check_box[2] > 0 && check_box[3] > 0;
        if (probe.local && probe.local->has_target) {
            for (int i = 0; i < 4; i++) {
                check_box[i] = probe.local->target[i];
            }
            has_check_box = check_box[2] > 0 && check_box[3] > 0;
        }
        else if (probe.has_def) {
            const mjson::Value* target = probe.def.find("target");
            if (!target) {
                if (const mjson::Value* act = probe.def.find("action")) {
                    if (const mjson::Value* param = act->find("param")) {
                        target = param->find("target");
                    }
                }
            }
            if (target && target->is_array() && target->items().size() == 4) {
                const auto& values = target->items();
                for (int i = 0; i < 4; i++) {
                    check_box[i] = values[i].as_int();
                }
                has_check_box = check_box[2] > 0 && check_box[3] > 0;
            }
        }

        mjson::Value param = mjson::Value::object();
        param.set("method", 4);
        mjson::Value lower = mjson::Value::array();
        mjson::Value upper = mjson::Value::array();
        const int defaults_lo[3] = { 27, 26, 27 };
        const int defaults_hi[3] = { 87, 86, 87 };
        const mjson::Value* step_lo = step.find("lower");
        const mjson::Value* step_hi = step.find("upper");
        for (int i = 0; i < 3; i++) {
            const mjson::Value* lo_item = step_lo && step_lo->is_array() && step_lo->items().size() == 3
                ? &step_lo->items()[i]
                : nullptr;
            const mjson::Value* hi_item = step_hi && step_hi->is_array() && step_hi->items().size() == 3
                ? &step_hi->items()[i]
                : nullptr;
            lower.push_back(lo_item ? lo_item->as_int() : defaults_lo[i]);
            upper.push_back(hi_item ? hi_item->as_int() : defaults_hi[i]);
        }
        param.set("lower", lower);
        param.set("upper", upper);
        param.set("count", read_int(step, "count", 50));

        if (!has_check_box) {
            verified = false;
            verify_reason = "checkbox node has no target/box: " + node;
        }
        else {
            int32_t roi[4] = { check_box[0], check_box[1], check_box[2], check_box[3] };
            mjson::Value color;
            if (!session_.recognize("ColorMatch", param.dump(), roi, color, err)) {
                return false;
            }
            if (!reco_hit(color)) {
                const int32_t cx = check_box[0] + check_box[2] / 2;
                const int32_t cy = check_box[1] + check_box[3] / 2;
                if (!session_.click(cx, cy, err)) {
                    return false;
                }
                clicked = true;
                std::this_thread::sleep_for(std::chrono::milliseconds(std::max(settle_ms, 0)));
                mjson::Value again;
                if (!session_.recognize("ColorMatch", param.dump(), roi, again, err)) {
                    return false;
                }
                if (!reco_hit(again)) {
                    verified = false;
                    verify_reason = "checkbox did not become checked: " + node;
                }
            }
        }
    }
    else {
        // click / click_if_present：点击框规则与 click_node 一致（命中框与 target 重合时用命中框）。
        int32_t target_box[4] = { 0, 0, 0, 0 };
        bool has_target = false;
        if (probe.local && probe.local->has_target) {
            for (int i = 0; i < 4; i++) {
                target_box[i] = probe.local->target[i];
            }
            has_target = true;
        }
        else if (probe.has_def) {
            const mjson::Value* target = probe.def.find("target");
            if (!target) {
                if (const mjson::Value* act = probe.def.find("action")) {
                    if (const mjson::Value* param = act->find("param")) {
                        target = param->find("target");
                    }
                }
            }
            if (target && target->is_array() && target->items().size() == 4) {
                const auto& values = target->items();
                for (int i = 0; i < 4; i++) {
                    target_box[i] = values[i].as_int();
                }
                has_target = target_box[2] > 0 && target_box[3] > 0;
            }
        }

        int32_t click_box[4] = { probe.box[0], probe.box[1], probe.box[2], probe.box[3] };
        if (has_target) {
            bool use_target = true;
            if (probe.box[2] > 0 && probe.box[3] > 0) {
                const int32_t bx = probe.box[0] + probe.box[2] / 2;
                const int32_t by = probe.box[1] + probe.box[3] / 2;
                const bool inside = bx >= target_box[0] - 30 && bx <= target_box[0] + target_box[2] + 30
                    && by >= target_box[1] - 30 && by <= target_box[1] + target_box[3] + 30;
                use_target = !inside;
            }
            if (use_target) {
                for (int i = 0; i < 4; i++) {
                    click_box[i] = target_box[i];
                }
            }
        }

        const int32_t cx = click_box[0] + click_box[2] / 2;
        const int32_t cy = click_box[1] + click_box[3] / 2;
        if (click_box[2] <= 0 || click_box[3] <= 0 || (cx <= 0 && cy <= 0)) {
            verified = false;
            verify_reason = "node has no clickable box: " + node;
        }
        else {
            const auto click_start = std::chrono::steady_clock::now();
            const bool clicked_ok = session_.click(cx, cy, err);
            if (!clicked_ok) {
                return false;
            }
            clicked = true;
            std::this_thread::sleep_for(std::chrono::milliseconds(std::max(settle_ms, 0)));
            click_ms = static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - click_start).count());
        }
    }

    if (verified) {
        // watch：数据文件里的"盯屏循环器"。用于战斗：等结束节点 + 低血量撤退。
        if (const mjson::Value* watch_spec = step.find("watch")) {
            watch::Spec spec;
            if (const mjson::Value* done = watch_spec->find("done_nodes")) {
                for (const std::string& name : string_list(*done)) {
                    spec.done_nodes.push_back(name);
                }
            }
            if (const mjson::Value* any = step.find("expect_any")) {
                for (const std::string& name : string_list(*any)) {
                    spec.done_nodes.push_back(name);
                }
            }
            if (const mjson::Value* ab = watch_spec->find("absent_nodes")) {
                for (const std::string& name : string_list(*ab)) {
                    spec.absent_nodes.push_back(name);
                }
            }
            spec.absent_confirm = read_int(*watch_spec, "absent_confirm", 5);
            spec.absent_arm_ms = read_int(*watch_spec, "absent_arm_ms", 4000);
            spec.absent_require_seen =
                read_bool(*watch_spec, "absent_require_seen", true);
            spec.hp_node = read_string(*watch_spec, "hp_node");
            spec.retreat_node = read_string(*watch_spec, "retreat_node");
            spec.retreat_confirm_node = read_string(*watch_spec, "retreat_confirm_node");
            if (const mjson::Value* seq = watch_spec->find("retreat_sequence")) {
                for (const std::string& name : string_list(*seq)) {
                    spec.retreat_sequence.push_back(name);
                }
            }
            spec.retreat_step_timeout_ms =
                read_int(*watch_spec, "retreat_step_timeout_ms", 3000);
            spec.retreat_verify_ms = read_int(*watch_spec, "retreat_verify_ms", 10000);
            spec.hp_threshold = read_double(*watch_spec, "hp_threshold", 0.4);
            spec.hp_confirm = read_int(*watch_spec, "hp_confirm", 2);
            spec.hp_gate_node = read_string(*watch_spec, "hp_gate_node");
            spec.hp_confirm_window_ms = read_int(*watch_spec, "hp_confirm_window_ms", 3000);
            spec.poll_ms = read_int(*watch_spec, "poll_ms", 300);
            spec.timeout_ms = read_int(*watch_spec, "timeout_ms", step_timeout);

            const auto probe_fn = [this](const std::string& name, watch::ProbeOut& wout,
                                         std::string& werr) -> bool {
                NodeProbe p;
                if (!probe_node(name, 30, p, werr)) {
                    return false;
                }
                wout.hit = p.hit;
                for (int i = 0; i < 4; ++i) {
                    wout.box[i] = p.box[i];
                }
                wout.has_box = p.hit;
                return true;
            };
            const auto click_fn = [this, settle_ms](const std::string& name, std::string& cerr) -> bool {
                NodeProbe p;
                if (!probe_node(name, 30, p, cerr)) {
                    return false;
                }
                if (!p.hit) {
                    cerr = "watch: node not visible: " + name;
                    return false;
                }
                const int32_t cx = p.box[0] + p.box[2] / 2;
                const int32_t cy = p.box[1] + p.box[3] / 2;
                if (!session_.click(cx, cy, cerr)) {
                    return false;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(std::max(settle_ms, 0)));
                return true;
            };
            const auto shot_fn = [this](std::vector<uint8_t>& px, int32_t& w, int32_t& h,
                                        int32_t& ch, std::string& serr) -> bool {
                return session_.capture_raw(px, w, h, ch, serr);
            };
            const auto roi_fn = [this](const std::string& name, int32_t roi[4],
                                       std::string& rerr) -> bool {
                if (!name.empty()) {
                    const auto it = local_nodes_.find(name);
                    if (it != local_nodes_.end() && it->second.has_target) {
                        for (int i = 0; i < 4; ++i) {
                            roi[i] = it->second.target[i];
                        }
                        return true;
                    }
                    if (it != local_nodes_.end() && it->second.has_roi) {
                        for (int i = 0; i < 4; ++i) {
                            roi[i] = it->second.roi[i];
                        }
                        return true;
                    }
                }

                // 直接读资源里的节点定义（不走探针：探针是 DoNothing 覆盖，看不回 ROI）。
                std::string def_json;
                if (!session_.node_data(name, def_json, rerr) || def_json.empty()) {
                    rerr = "watch: node_data failed for " + name;
                    return false;
                }
                mjson::Value def;
                std::string parse_err;
                if (!mjson::Value::parse(def_json, def, parse_err)) {
                    rerr = "watch: bad node json for " + name;
                    return false;
                }

                const auto read_area = [](const mjson::Value* v, int32_t out[4]) -> bool {
                    if (!v || !v->is_array() || v->items().size() != 4) {
                        return false;
                    }
                    for (int i = 0; i < 4; ++i) {
                        out[i] = v->items()[i].as_int();
                    }
                    return (out[2] > 0 && out[3] > 0);
                };

                // 框架规范化结构：target 在 action.param，roi 在 recognition.param。
                // 顶层字段只在少数旧格式里出现，一并保留以兼容。
                int32_t area[4] = { 0, 0, 0, 0 };
                bool have = false;

                // 1) 真正的血条框：action.param.target（如 [266,40,326,9]）
                if (const mjson::Value* act = def.find("action")) {
                    if (const mjson::Value* param = act->find("param")) {
                        have = read_area(param->find("target"), area);
                    }
                }
                // 2) 兼容：顶层 target
                if (!have) {
                    have = read_area(def.find("target"), area);
                }
                // 3) 搜索框兜底：recognition.param.roi（如 [236,10,386,69]）
                if (!have) {
                    if (const mjson::Value* reco = def.find("recognition")) {
                        if (const mjson::Value* param = reco->find("param")) {
                            have = read_area(param->find("roi"), area);
                        }
                    }
                }
                // 4) 兼容：顶层 roi
                if (!have) {
                    have = read_area(def.find("roi"), area);
                }

                if (have) {
                    for (int i = 0; i < 4; ++i) {
                        roi[i] = area[i];
                    }
                    return true;
                }
                rerr = "watch: no roi for " + name;
                return false;
            };

            watch::Result wres;
            std::string werr;
            if (!watch::run(spec, probe_fn, click_fn, shot_fn, roi_fn, wres, werr)) {
                err = werr;
                return false;
            }
            // 两种收尾都算 watch 达成了目的：
            //   done    = 等到了结束节点（战斗正常结束）
            //   retreated = 血量跌破阈值并执行了撤退序列（主动撤退，也是本步的预期结果）
            // 只认 done 会把"正确撤退"误判成失败（实测 ep_20261125_212313：
            // retreated=true / min_hp=0.1117，却被判 ok=false）。
            // 撤退必须被验证过才算完成本步：
            //   - 配置了 absent_nodes 时，只有 retreat_verified 才算（点了但战斗没结束 = 失败）
            //   - 没配置 absent_nodes 时保持旧的「点了就算」语义
            const bool retreat_ok = wres.retreated
                && (spec.absent_nodes.empty() || wres.retreat_verified);
            if (wres.done || retreat_ok) {
                after = before; // 页名交给任务收尾统一确认
            }
            else {
                verified = false;
                verify_reason = werr.empty()
                    ? "watch did not finish (no done node, no retreat trigger)"
                    : werr;
            }
            if (recorder_.active()) {
                mjson::Value wline = mjson::Value::object();
                wline.set("intent", step_intent);
                mjson::Value wa = mjson::Value::object();
                wa.set("op", "watch");
                wa.set("task", task_id);
                wa.set("node", node);
                wline.set("action", wa);
                wline.set("done", wres.done);
                wline.set("absent", wres.absent);
                wline.set("retreated", wres.retreated);
                wline.set("retreat_verified", wres.retreat_verified);
                wline.set("clicks", wres.retreat_clicks);
                wline.set("polls", wres.polls);
                wline.set("low_hp_hits", wres.low_hp_hits);
                wline.set("min_hp", wres.min_hp);
                wline.set("last_hp", wres.last_hp);
                wline.set("hp_gate_seen", wres.hp_gate_seen);
                if (!wres.node.empty()) {
                    wline.set("hit_node", wres.node);
                }
                recorder_.append(wline, local_err);
            }
            probe_ms = static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - probe_start).count());
        }
        // expect_page / expect_nodes 已在函数作用域读取（见本函数开头）。
        // 快路径（probe_only_step）只是不做事前的 classify(before)，**不能**跳过
        // 事后的 expect 落页校验：那是 proposal 声明"这一步该落到哪个页"的唯一
        // 校验点，跳掉等于所有带 expect 的步"落错页也报成功"（实测
        // TASK_NEG_PROBE 故意 expect=page_island 而落在 page_campaign_menu，
        // 结果仍返回 reached）。
        if (!expect_page.empty()) {
            // 快速失败：菜单跳转远快于 step_timeout。等满 12s 只会把"落错页"拖成
            // 十几秒的纯等待（实测 21.7s）。页面级等待封顶 2.5s，之后交给失败/恢复
            // 逻辑处理；真正慢的加载走 recover_unknown_page。ALAS 同位置是固定 settle。
            const int page_wait = std::min(step_timeout, 2500);
            if (!wait_for_page(expect_page, after, after_shot, page_wait, verify_reason)) {
                // 落页校验失败：本步声明了 expect 但没落到该页 → 本步失败。
                // 之前这里只写 verify_reason、不置 verified=false，导致 expect_page
                // 从来没有失败语义（line.set("ok", verified && !skipped) 恒 true）。
                // expect_node 分支（见下方 wait_for_any_node）一直是对的，只有这条漏了。
                verified = false;
                // PAGE_UNKNOWN recovery: a wait that times out on an unrecognized
                // screen (page=null) should try the bounded recovery instead of
                // failing after the full timeout. The budget is shared across the
                // whole maa_task call (recovery_attempts <= max_attempts total),
                // never per-step unlimited.
                if (after.page.empty() && recovery_attempts < recovery_policy_.max_attempts) {
                    PageHit recovered_hit;
                    const RecoveryInfo info = recover_unknown_page(recovery_policy_, recovered_hit, recovery_attempts, err);
                    // Only a clean recover triggers the re-check; a give-up or
                    // rpc_error leaves the original failure output untouched.
                    if (info.recovered) {
                        // Re-check the step's expect page once with a short wait.
                        std::string recheck_reason;
                        PageHit recheck;
                        std::string recheck_shot;
                        if (wait_for_page(expect_page, recheck, recheck_shot, 3000, recheck_reason)
                            && recheck.page == expect_page) {
                            after = recheck;
                            if (!recheck_shot.empty()) {
                                after_shot = recheck_shot;
                            }
                            verified = true;
                            verify_reason.clear();
                            recovered = true;
                        }
                    }
                }
            }
        }
        // expect_node 是"等某个节点出现"，是单模板等待，不是全页判页——
        // 快路径下必须保留，否则"开始演习→等战斗结束"会被直接跳过。
        if (verified && !expect_nodes.empty()) {
            NodeProbe found;
            if (!wait_for_any_node(expect_nodes, step_timeout, found, verify_reason)) {
                verified = false;
            }
            else {
                after_shot.clear();
            }
        }
        if (verified && !probe_only_step && expect_page.empty() && expect_nodes.empty()) {
            classify(after, after_shot, recorder_.active(), local_err);
        }
    }

    if (verified && recorder_.active() && after_shot.empty()) {
        std::vector<uint8_t> png;
        int32_t width = 0;
        int32_t height = 0;
        int32_t channels = 0;
        std::string shot_err;
        if (session_.capture_png(png, width, height, channels, shot_err)) {
            recorder_.save_shot(png, after_shot, shot_err);
        }
    }
    // 失败现场落盘：即使没有 episode 也保留一张，方便重训模板/复核业务拒绝。
    std::string failure_shot;
    if (!verified) {
        std::string failure_err;
        const std::string slug = node.empty() ? std::string("task") : node;
        if (!save_failure_shot(slug, failure_shot, failure_err)) {
            failure_shot.clear();
        }
    }

    const auto cost = std::chrono::duration_cast<std::chrono::milliseconds>(
                          std::chrono::steady_clock::now() - started)
                          .count();

    // 失败负证据：本步点了节点、确实判到了页，但页不是期望页。
    // 三者同时成立才记：!verified / 有期望 / after.page 非空。from 与 expected
    // 任一为空则跳过，绝不写脏数据。每任务最多 3 次，避免失败风暴打烂图。
    // 只记录证据：写盘失败仅落进 trace 的 negative_error，绝不改 verified / ok /
    // verify_reason，也不让本步失败。
    bool negative_recorded = false;
    std::string negative_error;
    std::string neg_from = before.page;
    if (neg_from.empty()) {
        neg_from = last_known_page_.page;
    }
    std::string neg_expected = expect_page;
    if (neg_expected.empty() && !expect_nodes.empty()) {
        neg_expected = expect_nodes.front();
    }
    const bool neg_recordable = !verified
        && !neg_from.empty()
        && !neg_expected.empty()
        && !after.page.empty()
        && negative_recorded_per_task_ < 3;
    if (neg_recordable) {
        std::string neg_err;
        if (record_negative(neg_from, node, neg_expected, after.page, neg_err)) {
            negative_recorded = true;
            ++negative_recorded_per_task_;
        }
        else {
            negative_error = neg_err;
        }
    }

    if (recorder_.active()) {
        mjson::Value line = mjson::Value::object();
        line.set("intent", step_intent);
        mjson::Value action = mjson::Value::object();
        action.set("op", "task");
        action.set("task", task_id);
        action.set("node", node);
        action.set("mode", mode);
        line.set("action", action);
        if (!clicked) {
            line.set("skipped", skipped);
        }
        line.set("before", page_json(before));
        line.set("after", page_json(after));
        line.set("ok", verified && !skipped);
        if (recovered) {
            line.set("recovery", true);
            line.set("recovery_attempts", recovery_attempts);
        }
        if (!verified) {
            line.set("reason", verify_reason);
        }
        if (negative_recorded) {
            line.set("negative_recorded", true);
        }
        if (!negative_error.empty()) {
            line.set("negative_error", negative_error);
        }
        line.set("cost_ms", static_cast<int>(cost));
        // 分段计时：把"截图 / 识别 / probe / 点击+settle"拆开，cost_ms 语义不变。
        line.set("capture_ms", before.capture_ms + after.capture_ms);
        line.set("classify_ms", before.classify_ms + after.classify_ms);
        line.set("probe_ms", probe_ms);
        line.set("click_ms", click_ms);
        agg_capture_ms_ += before.capture_ms + after.capture_ms;
        agg_classify_ms_ += before.classify_ms + after.classify_ms;
        agg_probe_ms_ += probe_ms;
        agg_click_ms_ += click_ms;
        if (trust_prev_page_) {
            line.set("reused_prev_frame", reused_prev_frame);
        }
        if (!before_shot.empty()) {
            line.set("shot_before", before_shot);
        }
        if (!after_shot.empty()) {
            line.set("shot", after_shot);
        }
        if (!failure_shot.empty()) {
            line.set("failure_shot", failure_shot);
        }
        recorder_.append(line, err);
    }

    if (!verified) {
        reason = verify_reason;
    }
    return true;
}

bool Progressive::task_from_index(const mjson::Value& args, const std::string& id,
                                  mjson::Value& doc, std::string& note, bool& log_reject)
{
    log_reject = false;

    // 索引只对应 compile.py 从默认 tasks/proposals 编出来的那一批任务。自定义
    // dir（fixtures / 别的提议集）一律直接读该目录里的 proposal，避免「索引只是
    // 加速」意外改变数据来源。
    const std::string dir = read_string(args, "dir", "maa-alas/tasks/proposals");
    if (dir != "maa-alas/tasks/proposals") {
        note = "custom proposal dir, index not applicable";
        jit_stats_.bump_miss(JitStats::kTaskIndex); // JIT-4：回退（含 fail-safe）= miss
        return false;
    }

    // 索引只放资源包 out 根，绝不放 pipeline/：MaaFramework 会把 pipeline/*.json
    // 全当节点文件加载，{schema,tasks} 扁平索引非节点文件会让整个资源包加载失败
    // （failed to load resource bundle）。resource_path 本身通常就是 .../out，
    // 所以索引即 resource_path / kIndexFile；未给或该文件不存在时回退仓库根
    // tools/alas2maa/out / kIndexFile。不再去 pipeline 子目录找索引。
    const std::string resource_path = read_string(args, "resource_path");
    auto has_index = [](const fs::path& out_root) {
        std::error_code ec;
        return !out_root.empty() && fs::exists(out_root / task_index::kIndexFile, ec);
    };
    fs::path index_root;
    if (has_index(fs::path(resource_path))) {
        index_root = fs::path(resource_path);
    } else {
        const fs::path root = find_repo_root();
        const fs::path repo_out = root.empty() ? fs::path()
            : root / "tools" / "alas2maa" / "out";
        if (has_index(repo_out)) {
            index_root = repo_out;
        }
    }
    if (index_root.empty()) {
        note = "task index absent";
        jit_stats_.bump_miss(JitStats::kTaskIndex); // JIT-4：回退 = miss
        return false; // 正常回退（benchmark 的强制回退场景）：静默，不记日志
    }

    const fs::path index_path = index_root / task_index::kIndexFile;
    // file_stamp 配对仍用 pipeline/ 里的 alas_nav_tasks.json（索引摘要的源文件），
    // 位置不变：索引移到 out 根，tasks 仍留在 out/pipeline/。
    const fs::path source_path = index_root / "pipeline" / task_index::kSourceFile;

    // 缓存键绑定两个文件的 size+mtime：索引或 alas_nav_tasks.json 一变就是新键，
    // 强制重新走加载器复算 sha256；未变则同一 TTL 窗口内命中缓存、不再读盘解析。
    // 索引走现有 JSON 缓存（TTL 10 分钟），不额外常驻，空闲到期由 sweep_cache 卸载。
    const std::string cache_key = index_path.string() + "|" + file_stamp(index_path)
        + "|" + file_stamp(source_path);

    // 加载器：解析索引 + 读 alas_nav_tasks.json 字节算 sha256 + 校验一致性。
    const auto loader = [&index_path, &source_path](const std::string&,
                                                    mjson::Value& out, std::string& lerr) -> bool {
        std::ifstream f(index_path, std::ios::binary);
        if (!f) {
            lerr = "cannot read " + index_path.string();
            return false;
        }
        const std::string itext((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        mjson::Value idx;
        std::string perr;
        if (!mjson::Value::parse(itext, idx, perr) || !idx.is_object()) {
            lerr = "task index parse error: " + perr;
            return false;
        }
        std::ifstream s(source_path, std::ios::binary);
        if (!s) {
            lerr = "cannot read " + source_path.string();
            return false;
        }
        const std::string sbytes((std::istreambuf_iterator<char>(s)), std::istreambuf_iterator<char>());
        const std::string sha = task_index::sha256_hex(sbytes);
        std::string vnote;
        if (!task_index::validate(idx, sha, vnote)) {
            lerr = vnote;
            return false;
        }
        out = idx;
        return true;
    };

    mjson::Value cached;
    std::string local_err;
    if (!cache_.get(cache_key, loader, cached, local_err)) {
        note = local_err;
        log_reject = true; // 索引存在却被拒（schema/摘要不符、源文件缺失、解析失败）
        jit_stats_.bump_miss(JitStats::kTaskIndex); // JIT-4：回退（含 fail-safe）= miss
        return false;
    }

    std::string lnote;
    if (!task_index::lookup(cached, id, doc, lnote)) {
        note = lnote; // 无该 id（未编译提议 / fixture）：正常回退，不记日志
        jit_stats_.bump_miss(JitStats::kTaskIndex); // JIT-4：回退 = miss
        return false;
    }
    note.clear();
    jit_stats_.bump_hit(JitStats::kTaskIndex); // JIT-4：索引命中 = hit
    return true;
}

std::set<std::string> Progressive::pipeline_nodes(const fs::path& pipeline_dir, std::string& note)
{
    const std::string key = pipeline_dir.string();
    pipeline_dir_ = key; // 记录本次解析结果对应的目录字符串（NodeCache 键）

    PipelineStamp stamp;
    const bool stamp_ok = pipeline_stamp(pipeline_dir, stamp);

    // JIT-5 诊断：磁盘快照路径（空 -> disabled），本调用默认未命中磁盘。
    const fs::path disk_path = disk_cache_path();
    disk_path_ = disk_path.string();
    disk_hit_last_ = false;

    // 命中内存缓存（JIT-3）：stamp 可信且与缓存一致 -> 直接复用集合
    // （local_nodes_ 覆盖名仍由调用方 task_dry_run 在返回后插入，与未命中路径
    // 完全同一份逻辑）。内存命中时磁盘层不查询，诊断保留上次结果。
    if (stamp_ok) {
        NodeSet cached;
        if (node_cache_.get(key, stamp, cached)) {
            jit_stats_.bump_hit(JitStats::kNodeSet); // JIT-4：节点集合缓存命中
            return std::set<std::string>(cached.names.begin(), cached.names.end());
        }
    }

    // 未命中 / stamp 不可信：与原逻辑一致地记一次 miss（jit.node_set 仍只描述
    // 内存 NodeCache 的命中，口径不变）。
    jit_stats_.bump_miss(JitStats::kNodeSet); // 含 stamp 不可信的 fail-safe = miss

    // 只有 stamp 可信、且能定位仓库根时磁盘层才有意义；任一条件不满足即禁用，
    // 绝不复用一个无法校验的旧集合。
    const bool disk_enabled = stamp_ok && !disk_path.empty();

    // ---- JIT-5：磁盘快照层（内存未命中后才查询）----
    // 读不到 / 解析失败 / 摘要不符 / dir 或 stamp 不匹配 / 写不进，一律静默降级：
    // 返回的节点集与改动前逐字节相同，只是不加速。不写 stderr（避免污染 MCP
    // stdio 客户端），最多把结果写进 maa_cache stats 的 disk_* 字段。
    if (disk_enabled) {
        std::string text;
        if (read_disk_snapshot(disk_path, text)) {
            disk_cache::CachedNodeSet snap;
            if (disk_cache::parse(text, snap)
                && snap.dir == key
                && snap.stamp == stamp) {
                // 磁盘命中：填入内存缓存后返回，跳过整个 scan+parse。
                node_cache_.put(key, stamp, snap.set);
                disk_hit_last_ = true;
                disk_status_ = "loaded";
                return std::set<std::string>(snap.set.names.begin(), snap.set.names.end());
            }
            disk_status_ = "invalid"; // 解析/校验/摘要不符或 dir/stamp 不匹配
        }
        else {
            disk_status_ = "absent";  // 文件不存在或读不到
        }
    }
    else {
        disk_status_ = "disabled";   // 无仓库根 / stamp 不可信：磁盘层不参与
    }

    // ---- 真正 scan+parse（与改动前逐字节相同的行为）----
    std::set<std::string> fresh = load_pipeline_nodes(pipeline_dir, note);

    // 只在 stamp 完整成功、且目录确实可读（note 为空，即不是 "dir not found"）
    // 时写入缓存。任何异常 / stat 失败 / 读不到目录都只是不缓存，不改结果。
    if (stamp_ok && note.empty()) {
        NodeSet set;
        set.names.assign(fresh.begin(), fresh.end()); // std::set 已有序 -> 确定性
        std::string text;
        if (disk_enabled) {
            text = disk_cache::dump(stamp, key, set.names);
        }
        node_cache_.put(key, stamp, std::move(set)); // 内存缓存（JIT-3，原逻辑）
        if (disk_enabled && !write_disk_snapshot(disk_path, text)) {
            disk_status_ = "write_failed"; // 只是不加速，结果已算出且正确
        }
    }
    return fresh;
}

bool Progressive::task_dry_run(const mjson::Value& args, mjson::Value& out, std::string& err)
{
    // 关键：dry-run 绝不写 err。mcp_server.cpp::call_tool 只要 err 非空就会把整次
    // 调用判成 isError=true；校验失败一律编码进 out.ok / out.issues，不是 RPC 错误。
    (void)err;

    const std::string id = read_string(args, "id");
    if (id.empty()) {
        out = task_validation::error_json(id, "id is required");
        return true;
    }
    if (id.find("..") != std::string::npos || id.find('/') != std::string::npos
        || id.find('\\') != std::string::npos) {
        out = task_validation::error_json(id, "invalid task id: " + id);
        return true;
    }

    const std::string dir = read_string(args, "dir", "maa-alas/tasks/proposals");

    // 只读图/页/local 表；require_connected=false 让控制器离线也能加载。
    std::string graph_err;
    if (!ensure_graph(graph_err, /*require_connected=*/false)) {
        out = task_validation::error_json(id, "graph tables unavailable: " + graph_err);
        return true;
    }

    // JIT-1：先读已编译扁平索引（缓存 + sha 校验）；未命中/被拒一律回退到
    // proposal JSON，索引只是加速，校验口径完全不变。
    mjson::Value proposal;
    std::string index_note;
    bool log_reject = false;
    if (!task_from_index(args, id, proposal, index_note, log_reject)) {
        if (log_reject) {
            std::fprintf(stderr, "[maa_task] JIT-1 %s; falling back to proposals\n",
                         index_note.c_str());
        }
        const fs::path proposal_path = resolve_graph_dir(dir) / (id + ".json");
        std::ifstream file(proposal_path, std::ios::binary);
        if (!file) {
            out = task_validation::error_json(id, "proposal not found: " + proposal_path.string());
            return true;
        }
        const std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
        std::string parse_err;
        if (!mjson::Value::parse(text, proposal, parse_err)) {
            out = task_validation::error_json(
                id, "proposal parse error: " + proposal_path.string() + ": " + parse_err);
            return true;
        }
    }

    // 资源包 pipeline 目录：优先用显式 resource_path，否则按仓库根自动定位。
    // 全程只读磁盘，不调用 session_ 的任何设备接口。
    // 操作层合并：proposal 可声明 trust_prev_page（默认 false），maa_task 参数可覆盖。
    set_trust_prev_page(read_bool(args, "trust_prev_page", read_bool(proposal, "trust_prev_page", false)));
    fs::path pipeline_dir;
    const std::string resource_path = read_string(args, "resource_path");
    if (!resource_path.empty()) {
        pipeline_dir = fs::path(resource_path) / "pipeline";
    }
    else {
        const fs::path root = find_repo_root();
        if (!root.empty()) {
            pipeline_dir = root / "tools" / "alas2maa" / "out" / "pipeline";
        }
    }

    std::string node_note;
    task_validation::Context ctx;
    // JIT-3：改走带缓存的 pipeline_nodes；命中复用集合、未命中才 scan+parse。
    // local_nodes_ 覆盖名照旧在下面插入，两条路径行为逐字节一致。
    ctx.nodes = pipeline_nodes(pipeline_dir, node_note);
    for (const auto& item : local_nodes_) {
        ctx.nodes.insert(item.first);
    }
    ctx.pages = known_pages_;
    ctx.alias = page_alias_;
    for (const NavEdge& edge : nav_edges_) {
        task_validation::NavEdge converted;
        converted.from = edge.from;
        converted.button = edge.button;
        converted.to = edge.to;
        ctx.edges.push_back(std::move(converted));
    }

    const task_validation::Result result = task_validation::validate(proposal, ctx);
    out = task_validation::to_json(result);

    // 资源包元数据目录没找到是源数据缺口，挂成 issue 让 CI 看见（仍不是设备错误）。
    if (!node_note.empty()) {
        mjson::Value issues = *out.find("issues");
        issues.push_back(node_note);
        out.set("issues", std::move(issues));
        out.set("ok", false);
    }
    return true;
}

bool Progressive::task(const mjson::Value& args, mjson::Value& out, std::string& err)
{
    sweep_cache(); // 空闲卸载，无需独立线程

    // dry_run:true 时转交离线校验：不连/不分类/不点击，控制器离线也能工作。
    // 兼容 bool / number / string 三种传法，与 mcp_tools.cpp 的 arg_bool 口径一致。
    const mjson::Value* dry = args.find("dry_run");
    const bool dry_run = dry
        && (dry->is_bool() ? dry->as_bool()
            : dry->is_number() ? dry->as_int() != 0
            : dry->is_string() ? (dry->as_string() == "true" || dry->as_string() == "1")
            : false);
    if (dry_run) {
        return task_dry_run(args, out, err);
    }

    const std::string id = read_string(args, "id");
    if (id.empty()) {
        err = "id is required";
        return false;
    }
    if (id.find("..") != std::string::npos || id.find('/') != std::string::npos
        || id.find('\\') != std::string::npos) {
        err = "invalid task id: " + id;
        return false;
    }

    const std::string dir = read_string(args, "dir", "maa-alas/tasks/proposals");
    const std::string intent = read_string(args, "intent", id);
    const int default_timeout = std::max(read_int(args, "timeout_ms", 12000), 1000);
    const int settle_ms = std::max(read_int(args, "settle_ms", 350), 0);
    // 操作层合并（方案 A）开关：默认关闭，关闭时逐步判页的顺序/日志/输出与原来
    // 逐字节一致。打开后，step N 成功后 wait_for_page 留下的 after_shot 会被
    // 复用于 step N+1 的 before 判定 —— 两者是同一个事实（中间没有别的动作），
    // 所以同一张图再分类一次即可省掉一次截图。
    // 回退条件：上一步没产出图、帧为空或尺寸不符、复用分类失败；任一满足都
    // 重新截图做全量 classify。计数 classify_total/reused/fresh 也只在开关打开时
    // 累加并出现在 maa_cache stats 的 jit 段（关闭时不新增这些字段）。
    set_trust_prev_page(read_bool(args, "trust_prev_page", false));
    last_after_png_.clear();
    negative_recorded_per_task_ = 0; // 每个 maa_task 重新计失败负证据预算（最多 3 次）
    agg_capture_ms_ = 0;
    agg_classify_ms_ = 0;
    agg_probe_ms_ = 0;
    agg_click_ms_ = 0;
    if (!graph_loaded_) {
        std::string ignore;
        ensure_graph(ignore);
    }

    // Shared PAGE_UNKNOWN recovery budget for the whole maa_task call: at most
    // policy.max_attempts (3) attempts across every step, including exit steps.
    int recovery_attempts = 0;

    const fs::path proposal_path = resolve_graph_dir(dir) / (id + ".json");

    // JIT-1：先读已编译扁平索引（缓存 + sha 校验）；未命中/被拒一律回退到
    // proposal JSON。命中时 proposal 是 attach 组装的等价文档，后续执行逻辑
    // 读到的字段（entry/steps/exit/empty_check/...）与读 proposal 完全一致。
    mjson::Value proposal;
    std::string index_note;
    bool log_reject = false;
    if (!task_from_index(args, id, proposal, index_note, log_reject)) {
        if (log_reject) {
            std::fprintf(stderr, "[maa_task] JIT-1 %s; falling back to proposals\n",
                         index_note.c_str());
        }
        std::ifstream file(proposal_path, std::ios::binary);
        if (!file) {
            err = "proposal not found: " + proposal_path.string();
            return false;
        }
        std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
        file.close();
        std::string parse_err;
        if (!mjson::Value::parse(text, proposal, parse_err)) {
            err = "proposal parse error: " + proposal_path.string() + ": " + parse_err;
            return false;
        }
    }

    out = mjson::Value::object();
    out.set("task", id);

    // M30 step pre-guard: config-gated, OFF by default (empty dismiss_nodes).
    // `dismiss_step_modals` owns the per-step budget; here we only accumulate
    // the dismissed node NAMES across the task and mirror them into the result.
    // With an empty allow-list this lambda is a pure no-op: the task output is
    // byte-for-byte what it was before (no dismissed / dismissed_nodes keys).
    std::vector<std::string> all_dismissed;
    auto guard_step = [&]() -> bool {
        if (recovery_policy_.dismiss_nodes.empty()) {
            return true; // feature off: zero probes / shots / logs / clicks
        }
        std::vector<std::string> step_hits; // fresh each step -> per-step budget
        if (!dismiss_step_modals(step_hits, err)) {
            return false; // RPC error
        }
        for (const std::string& name : step_hits) {
            all_dismissed.push_back(name);
        }
        if (!all_dismissed.empty()) {
            out.set("dismissed", static_cast<int>(all_dismissed.size()));
            mjson::Value names = mjson::Value::array();
            for (const std::string& name : all_dismissed) {
                names.push_back(name);
            }
            out.set("dismissed_nodes", std::move(names)); // names only
        }
        return true;
    };

    PageHit before;
    std::string before_shot;
    std::string local_err;
    if (!classify(before, before_shot, recorder_.active(), local_err)) {
        return false;
    }
    // 任务入口页作为失败负证据 from 的初始回退：快路径单步不判页时，
    // before.page 为空，用它给出「点击前的来源页」而不是写空 from。
    last_known_page_ = before;

    const std::string entry = read_string(proposal, "entry");
    // 用 alias 归一后再比：pages.json 里 page_main 是旧 UI 的代表页
    // （alias_of=page_main_white），goto_page 早就 canonical 了，entry 检查原来没有，
    // 于是"回主界面成功但停在 page_main"会被误判成 not at entry page。
    if (!entry.empty()
        && canonical_page(page_alias_, before.page) != canonical_page(page_alias_, entry)) {
        out.set("ok", false);
        out.set("page", before.page);
        out.set("entry", entry);
        out.set("degraded", true);
        // 显式给 outcome：否则 plan_runner 只能记 "unknown"，台账/日志都说不清原因。
        out.set("outcome", "failed");
        out.set("reason", "not at entry page");
        out.set("hint", "maa_goto " + entry + " first, then retry " + id);
        return true;
    }

    const mjson::Value* exit_steps = proposal.find("exit");
    auto run_exit = [&](bool required) -> bool {
        if (!exit_steps || !exit_steps->is_array()) {
            return true;
        }
        for (const mjson::Value& step : exit_steps->items()) {
            // M30: dismiss an allow-listed modal before each exit step too.
            if (!guard_step()) {
                return false;
            }
            bool skipped = false;
            std::string reason;
            bool step_recovered = false;
            bool exit_business_empty = false;
            if (!run_proposal_step(step, id, intent + " (exit)", default_timeout, settle_ms, skipped, reason, err, recovery_attempts, step_recovered, exit_business_empty)) {
                return false;
            }
            if (!reason.empty() && required) {
                err = reason;
                return false;
            }
        }
        return true;
    };

    auto final_page = [&]() -> std::string {
        PageHit hit;
        std::string shot;
        std::string local;
        if (!classify(hit, shot, false, local)) {
            return std::string();
        }
        return hit.page;
    };

    // 一条任务级汇总，供 induct_tasks.py 统计 evidence：
    // mech_ok 只看线性链自身是否走通，outcome 记录业务结果（claimed/empty/rejected/failed）。
    auto write_summary = [&](const std::string& outcome, bool mech_ok, bool ok, const std::string& reason) {
        if (!recorder_.active()) {
            return;
        }
        PageHit hit;
        std::string shot;
        std::string local;
        classify(hit, shot, false, local);
        mjson::Value line = mjson::Value::object();
        line.set("intent", intent);
        mjson::Value action = mjson::Value::object();
        action.set("op", "task");
        action.set("task", id);
        action.set("summary", true);
        action.set("outcome", outcome);
        action.set("mechanical_ok", mech_ok);
        line.set("action", action);
        line.set("before", page_json(hit));
        line.set("after", page_json(hit));
        line.set("ok", ok);
        if (!reason.empty()) {
            line.set("reason", reason);
        }
        // 四段计时的 task 级汇总（各步之和）。
        line.set("capture_ms", agg_capture_ms_);
        line.set("classify_ms", agg_classify_ms_);
        line.set("probe_ms", agg_probe_ms_);
        line.set("click_ms", agg_click_ms_);
        std::string local_err;
        recorder_.append(line, local_err);
    };

    // 邮件已经为空：不做任何点击链，直接退出并返回 ok:true。
    if (const mjson::Value* empty = proposal.find("empty_check")) {
        bool present = false;
        for (const std::string& name : string_list(*empty)) {
            NodeProbe found;
            if (!probe_node(name, 30, found, err)) {
                return false;
            }
            if (found.hit) {
                present = true;
                break;
            }
        }
        if (present) {
            run_exit(false);
            const std::string reason = read_string(proposal, "empty_reason", "already empty");
            out.set("ok", true);
            out.set("steps", 0);
            out.set("outcome", "empty");
            out.set("reason", reason);
            out.set("page", final_page());
            write_summary("empty", true, true, reason);
            return true;
        }
    }

    const mjson::Value* steps = proposal.find("steps");
    if (!steps || !steps->is_array()) {
        err = "proposal.steps must be an array: " + proposal_path.string();
        return false;
    }

    mjson::Value trail = mjson::Value::array();
    int executed = 0;
    int failed_step = 0;
    std::string fail_reason;
    std::string outcome;
    bool mechanical_ok = true;
    const auto& items = steps->items();
    for (size_t index = 0; index < items.size(); index++) {
        // M30 step pre-guard: before each step executes (and before any retry
        // of that step, which re-enters maa_task), clear an allow-listed modal
        // that would otherwise eat this step's click while the page still
        // classifies as known (so PAGE_UNKNOWN recovery never fires).
        if (!guard_step()) {
            return false;
        }
        bool skipped = false;
        std::string reason;
        bool step_recovered = false;
        bool business_empty = false;
        if (!run_proposal_step(items[index], id, intent, default_timeout, settle_ms, skipped, reason, err, recovery_attempts, step_recovered, business_empty)) {
            return false;
        }
        // 某步标了 empty_if_missing 且目标节点未出现：业务即为空，干净结束为
        // outcome=empty / ok=true / mechanical_ok=true，停止后续步（不跑 exit）。
        if (business_empty) {
            const std::string page = final_page();
            out.set("ok", true);
            out.set("steps", executed);
            out.set("outcome", "empty");
            out.set("page", page);
            write_summary("empty", true, true, "");
            return true;
        }
        if (skipped) {
            continue;
        }
        executed += 1;
        mjson::Value row = mjson::Value::object();
        row.set("index", static_cast<int>(index + 1));
        row.set("node", read_string(items[index], "node"));
        row.set("ok", reason.empty());
        if (step_recovered) {
            row.set("recovery", true);
            row.set("recovery_attempts", recovery_attempts);
        }
        if (!reason.empty()) {
            row.set("reason", reason);
            failed_step = static_cast<int>(index + 1);
            fail_reason = reason;
            // goal 步失败时，如果 proposal 指定了 reject_if_node 且它可见，
            // 说明游戏给出了明确答复（例如“领取失败：空间不足”）——这是业务结果，
            // 不是线性链坏了。否则按机械失败处理（contradict）。
            bool rejected = false;
            if (read_bool(items[index], "goal", false)) {
                const std::string reject_node = read_string(items[index], "reject_if_node");
                if (!reject_node.empty()) {
                    NodeProbe marker;
                    std::string probe_err;
                    if (probe_node(reject_node, 30, marker, probe_err) && marker.hit) {
                        rejected = true;
                    }
                }
            }
            if (rejected) {
                outcome = "rejected";
            }
            else {
                mechanical_ok = false;
                outcome = "failed";
            }
            trail.push_back(std::move(row));
            break;
        }
        trail.push_back(std::move(row));
    }

    if (failed_step > 0) {
        run_exit(false);
        const std::string page = final_page();
        out.set("ok", false);
        out.set("steps", executed);
        out.set("failed_step", failed_step);
        out.set("reason", fail_reason);
        // 这里原来的 `outcome` 局部变量在步骤循环里从未被赋值，恒为空串，
        // 上层（plan_runner）只好记 "unknown"。失败就要说 failed。
        out.set("outcome", outcome.empty() ? "failed" : outcome);
        out.set("degraded", true);
        out.set("page", page);
        out.set("hint", "task stopped; use maa_page/maa_click_node to inspect, "
                        "or maa_goto " + entry + " and retry " + id);
        write_summary(outcome, mechanical_ok, false, fail_reason);
        return true;
    }

    if (!run_exit(true)) {
        out.set("ok", false);
        out.set("steps", executed);
        out.set("failed_step", static_cast<int>(items.size()) + 1);
        out.set("reason", "exit step failed: " + err);
        out.set("outcome", "failed");
        out.set("degraded", true);
        out.set("page", final_page());
        out.set("hint", "task body done but returning to main failed; inspect current page");
        write_summary("failed", false, false, err);
        return true;
    }

    const std::string success_outcome = read_string(proposal, "success_outcome", "claimed");
    out.set("ok", true);
    out.set("steps", executed);
    out.set("page", final_page());
    out.set("outcome", success_outcome);
    out.set("trail", trail);
    write_summary(success_outcome, true, true, "");
    return true;
}

void Progressive::load_negatives(const std::string& dir)
{
    negative_counts_.clear();
    std::ifstream file(fs::path(dir) / "negatives.jsonl");
    if (!file) {
        return;
    }
    std::string line;
    while (std::getline(file, line)) {
        mjson::Value row;
        std::string parse_err;
        if (!mjson::Value::parse(line, row, parse_err)) {
            continue;
        }
        const mjson::Value* from = row.find("from");
        const mjson::Value* button = row.find("button");
        if (!from || !button) {
            continue;
        }
        negative_counts_[from->as_string() + "/" + button->as_string()] += 1;
    }
}

bool Progressive::record_negative(const std::string& from, const std::string& button,
                                  const std::string& expected, const std::string& landed, std::string& err)
{
    const fs::path path = resolve_graph_dir(graph_dir_) / "negatives.jsonl";
    std::ofstream file(path, std::ios::app);
    if (!file) {
        err = "cannot append " + path.string();
        return false;
    }
    mjson::Value row = mjson::Value::object();
    row.set("ts", now_iso());
    row.set("from", from);
    row.set("button", button);
    row.set("expected", expected);
    row.set("page_after", landed);
    file << row.dump() << "\n";
    negative_counts_[from + "/" + button] += 1;
    // JIT-2：负证据会改变 declared 边的可执行集（进而改变 BFS 路径/权重），
    // 立即作废路由缓存，不等下一次重新加载。
    invalidate_routes();
    graph_loaded_ = false; // 下一次 goto 重新读图，让这条边立刻退出可执行集
    return true;
}

bool Progressive::save_failure_shot(const std::string& node, std::string& path, std::string& err)
{
    std::vector<uint8_t> png;
    int32_t width = 0;
    int32_t height = 0;
    int32_t channels = 0;
    std::string capture_err;
    if (!session_.capture_png(png, width, height, channels, capture_err) || png.empty()) {
        err = "cannot capture failure shot: " + capture_err;
        return false;
    }

    const fs::path dir = resolve_graph_dir(graph_dir_) / "failed_clicks";
    std::error_code ec;
    fs::create_directories(dir, ec);
    const fs::path file = dir / (local_stamp("%Y%m%d_%H%M%S") + "_" + sanitize(node) + ".png");
    std::ofstream out(file, std::ios::binary);
    if (!out) {
        err = "cannot write " + file.string();
        return false;
    }
    out.write(reinterpret_cast<const char*>(png.data()), static_cast<std::streamsize>(png.size()));
    if (!out) {
        err = "write failed " + file.string();
        return false;
    }
    path = file.string();
    return true;
}

bool Progressive::ensure_graph(std::string& err, bool require_connected)
{
    // 图相关表只在控制器已连接时加载：未连接时既没设备可导航，也没必要占用内存。
    if (require_connected && !session_.ready()) {
        err = "controller not connected: call maa_connect with a controller/device first; "
              "graph tables (pages.json / edges.json / local nodes.json) are only loaded when a device is connected";
        return false;
    }
    if (graph_loaded_) {
        // 保持图表在活跃使用期间不被 TTL 卸载
        cache_.touch(graph_edges_path_);
        cache_.touch(graph_pages_path_);
        cache_.touch(graph_local_path_);
        return true;
    }

    std::error_code ec;
    fs::path dir(graph_dir_);
    if (!fs::is_directory(dir, ec)) {
        // 从 build/ 或更深目录启动时向上找一层
        for (const char* prefix : { "../", "../../" }) {
            const fs::path alt = prefix + graph_dir_;
            if (fs::is_directory(alt, ec)) {
                graph_dir_ = alt.string();
                dir = alt;
                break;
            }
        }
    }
    if (!fs::is_directory(dir, ec)) {
        err = "graph dir not found: " + graph_dir_ + " (run induct.py first, or pass graph=...)";
        return false;
    }
    dir = fs::absolute(dir, ec);

    const fs::path edges_path = dir / "edges.json";
    const fs::path pages_path = dir / "pages.json";
    const fs::path local_path = dir.parent_path() / "local" / "nodes.json";

    mjson::Value edges_val;
    if (!cache_.get(edges_path.string(), load_json_file, edges_val, err)) {
        return false;
    }

    // pages / local 是可选表：缺失不致命，yield 空对象即可
    mjson::Value pages_val;
    std::string optional_err;
    if (!cache_.get(pages_path.string(), load_json_file_optional, pages_val, optional_err)) {
        err = "pages.json: " + optional_err;
        return false;
    }
    mjson::Value local_val;
    if (!cache_.get(local_path.string(), load_json_file_optional, local_val, optional_err)) {
        err = "local nodes.json: " + optional_err;
        return false;
    }

    graph_edges_path_ = edges_path.string();
    graph_pages_path_ = pages_path.string();
    graph_local_path_ = local_path.string();

    load_negatives(dir.string());

    page_alias_.clear();
    known_pages_.clear();
    // pages.json 的 alias_of：page_munitions / page_supply_pack 共用商店的 check，
    // page_main 是旧 UI，分类器只会给出代表页（page_shop / page_main_white）。
    // 同时把页名（含 alias 目标）收进 known_pages_，供 dry-run 校验 expect / entry。
    if (const mjson::Value* pages = pages_val.find("pages")) {
        if (pages->is_object()) {
            for (const auto& item : pages->members()) {
                known_pages_.insert(item.first);
                const mjson::Value& info = item.second;
                const mjson::Value* alias = info.find("alias_of");
                if (alias && alias->is_string()) {
                    page_alias_[item.first] = alias->as_string();
                    known_pages_.insert(alias->as_string());
                }
            }
        }
    }

    const mjson::Value* edges = edges_val.find("edges");
    if (!edges || !edges->is_array()) {
        err = "edges.json has no edges array";
        graph_loaded_ = false;
        return false;
    }

    nav_edges_.clear();
    for (const mjson::Value& item : edges->items()) {
        const mjson::Value* from = item.find("from");
        const mjson::Value* button = item.find("button");
        const mjson::Value* status = item.find("status");
        if (!from || !button || !from->is_string() || !button->is_string()) {
            continue;
        }
        // 别名页的出边不再参与规划：page_main 的旧 UI 按钮在白 UI 上永远匹配不到，
        // 把它们和代表页混在一起会让 BFS 选中一条不存在的路。
        if (page_alias_.count(from->as_string()) != 0) {
            continue;
        }
        // declared（源码声明）/ mechanized（真机验证）可机械执行，其余交给 AI
        if (!status || !status->is_string()) {
            continue;
        }
        const std::string st = status->as_string();
        if (st != "mechanized" && st != "declared") {
            continue;
        }
        // 有实测负证据的 declared 边不再机械执行；mechanized 是真机验证过的，保留。
        // 单次落点异常可能只是弹窗/过场，和 DEMOTE_AFTER_FAILS 一样要 2 次才禁。
        if (st == "declared" && negative_counts_.count(from->as_string() + "/" + button->as_string()) != 0
            && negative_counts_[from->as_string() + "/" + button->as_string()] >= 2) {
            continue;
        }

        NavEdge edge;
        edge.from = from->as_string();
        edge.button = button->as_string();
        if (const mjson::Value* ambiguous = item.find("ambiguous")) {
            edge.ambiguous = ambiguous->as_bool();
        }
        if (const mjson::Value* to = item.find("to")) {
            for (const mjson::Value& page : to->items()) {
                if (page.is_string()) {
                    const std::string target = canonical_page(page_alias_, page.as_string());
                    if (std::find(edge.to.begin(), edge.to.end(), target) == edge.to.end()) {
                        edge.to.push_back(target);
                    }
                }
            }
        }
        if (edge.to.empty()) {
            continue;
        }
        nav_edges_.push_back(std::move(edge));
    }

    // local nodes 派生（从缓存的 JSON，不再单独读盘）
    local_nodes_.clear();
    if (local_val.is_object()) {
        for (const auto& item : local_val.members()) {
            const mjson::Value& spec = item.second;
            if (!spec.is_object()) {
                continue;
            }
            LocalNode node;
            if (const mjson::Value* templates = spec.find("template")) {
                if (templates->is_array()) {
                    for (const mjson::Value& tpl : templates->items()) {
                        if (tpl.is_string()) {
                            node.templates.push_back(tpl.as_string());
                        }
                    }
                }
            }
            if (const mjson::Value* roi = spec.find("roi")) {
                if (roi->is_array() && roi->items().size() == 4) {
                    for (int i = 0; i < 4; i++) {
                        node.roi[i] = roi->items()[i].as_int();
                    }
                    node.has_roi = node.roi[2] > 0 && node.roi[3] > 0;
                }
            }
            if (const mjson::Value* target = spec.find("target")) {
                if (target->is_array() && target->items().size() == 4) {
                    for (int i = 0; i < 4; i++) {
                        node.target[i] = target->items()[i].as_int();
                    }
                    node.has_target = node.target[2] > 0 && node.target[3] > 0;
                }
            }
            if (const mjson::Value* threshold = spec.find("threshold")) {
                if (threshold->is_number()) {
                    node.threshold = threshold->as_double();
                    node.has_threshold = true;
                }
            }
            local_nodes_[item.first] = std::move(node);
        }
    }

    // JIT-2：图重新加载 = 新版本，旧的 (start,target) 路由结果必须作废。
    invalidate_routes();
    graph_loaded_ = true;
    return true;
}

void Progressive::sweep_cache()
{
    const std::vector<std::string> removed = cache_.sweep(cache_.now());
    if (removed.empty()) {
        return;
    }
    // 若卸载的是图表相关文件，派生内存也一并释放；下一次导航调用会自动重新加载。
    bool graph_removed = false;
    for (const std::string& path : removed) {
        if (path == graph_edges_path_ || path == graph_pages_path_ || path == graph_local_path_) {
            graph_removed = true;
            break;
        }
    }
    if (graph_removed) {
        nav_edges_.clear();
        page_alias_.clear();
        local_nodes_.clear();
        known_pages_.clear();
        negative_counts_.clear();
        graph_loaded_ = false;
        // JIT-2：图表已卸载，下一次 ensure_graph 会重新加载；这里先推进代数，
        // 保证重新加载前残留的路由缓存也不会被命中。
        invalidate_routes();
        // JIT-3：卸载时同步清空节点名集合缓存并 ++代数（一致失效口径）。
        invalidate_nodes();
    }
}

mjson::Value Progressive::cache_stats_json() const
{
    mjson::Value out = mjson::Value::object();
    mjson::Value loaded = mjson::Value::array();
    for (const JsonCache::Stat& s : cache_.stats(cache_.now())) {
        mjson::Value row = mjson::Value::object();
        row.set("path", s.path);
        row.set("age_ms", static_cast<int>(s.age_ms));
        loaded.push_back(std::move(row));
    }
    out.set("loaded", loaded);
    out.set("ttl_ms", static_cast<int>(cache_.ttl_ms()));

    // JIT-3：节点名集合缓存诊断（供基准证明「缓存生效」场景确有该条目，且
    // 代数未被清空；「强制失效」场景因每次 clear 代数会持续递增）。
    mjson::Value nc = mjson::Value::object();
    nc.set("entries", static_cast<int>(node_cache_.size()));
    nc.set("generation", static_cast<int>(node_cache_.generation()));
    nc.set("pipeline_dir", pipeline_dir_);
    mjson::Value dirs = mjson::Value::array();
    for (const NodeCache::EntryInfo& info : node_cache_.snapshot()) {
        mjson::Value row = mjson::Value::object();
        row.set("dir", info.dir);
        row.set("files", static_cast<int>(info.stamp.files));
        row.set("total_bytes", static_cast<int>(info.stamp.total_bytes));
        row.set("names", static_cast<int>(info.names));
        dirs.push_back(std::move(row));
    }
    nc.set("dirs", std::move(dirs));
    // JIT-5：磁盘快照的只读诊断（只追加字段，既有字段形状不变）。
    nc.set("disk_path", disk_path_);
    nc.set("disk_hit_last", disk_hit_last_);
    nc.set("disk_status", disk_status_);
    out.set("node_cache", std::move(nc));

    // JIT-4：三个 JIT 缓存的命中/未命中/淘汰汇总到一处可观测。只发这三个
    // 常量键（json_cache 沿用现有 loaded / ttl_ms 口径，不在此重复）。
    mjson::Value jit = mjson::Value::object();
    const std::map<std::string, Counter> snap = jit_stats_.snapshot();
    for (const char* key : { JitStats::kTaskIndex, JitStats::kRoute, JitStats::kNodeSet }) {
        Counter c;
        const auto it = snap.find(key);
        if (it != snap.end()) {
            c = it->second;
        }
        mjson::Value row = mjson::Value::object();
        row.set("hits", static_cast<int64_t>(c.hits));
        row.set("misses", static_cast<int64_t>(c.misses));
        row.set("evictions", static_cast<int64_t>(c.evictions));
        jit.set(key, std::move(row));
    }
    // L2 操作合并：三个计数复用同一个 jit 输出口。只在开关打开时追加，
    // 关闭时 jit 的形状与三个既有键完全不变（逐字节等价）。
    if (trust_prev_page_) {
        for (const char* key : { kClassifyTotal, kClassifyReused, kClassifyFresh }) {
            Counter c;
            const auto it = snap.find(key);
            if (it != snap.end()) {
                c = it->second;
            }
            mjson::Value row = mjson::Value::object();
            row.set("hits", static_cast<int64_t>(c.hits));
            row.set("misses", static_cast<int64_t>(c.misses));
            row.set("evictions", static_cast<int64_t>(c.evictions));
            jit.set(key, std::move(row));
        }
    }
    out.set("jit", std::move(jit));
    return out;
}

int64_t Progressive::cache_clear()
{
    const int64_t n = cache_.clear();
    // 缓存已空，派生结构随之失效，立即释放
    nav_edges_.clear();
    page_alias_.clear();
    local_nodes_.clear();
    known_pages_.clear();
    negative_counts_.clear();
    graph_loaded_ = false;
    invalidate_routes(); // JIT-2：maa_cache clear 也要作废路由缓存
    invalidate_nodes();  // JIT-3：maa_cache clear 同步清空节点集合缓存并 ++代数
    // JIT-5：删除磁盘快照（删不掉也不报错），并复位只读诊断。
    {
        std::error_code ec;
        const fs::path p = disk_cache_path();
        if (!p.empty()) {
            fs::remove(p, ec); // ec 忽略：文件不存在 / 删不掉都静默
        }
    }
    disk_hit_last_ = false;
    disk_status_ = "absent";
    jit_stats_.reset();  // JIT-4：clear 是全量重置，计数一并归零（含上面两次失效产生的 eviction）
    return n;
}

mjson::Value Progressive::guard_verify()
{
    return guard_report(/*restore=*/false);
}

mjson::Value Progressive::guard_save(bool restore)
{
    return guard_report(restore);
}

mjson::Value Progressive::guard_report(bool restore)
{
    namespace gd = maa::guard;
    namespace fs = std::filesystem;
    using gd::DriftKind;

    mjson::Value entries = mjson::Value::array();
    mjson::Value write_failed = mjson::Value::array();
    mjson::Value backup_failed = mjson::Value::array();
    mjson::Value backups = mjson::Value::array();
    int64_t ok = 0, checked = 0, missing = 0, corrupt = 0, drifted = 0, restored = 0;

    // One clock reading for the whole report; guard.hpp itself has no clock.
    const int64_t epoch = system_clock_ms();

    for (const std::string& path : cache_.paths()) {
        const std::string* raw = cache_.raw_of(path);
        // 非文件型缓存键（JIT-1 的复合 index key）或「加载时缺失」的可选表没有
        // 权威字节，既不能核对也没有可写回的东西 —— 直接跳过，不当成 missing。
        if (!raw || raw->empty()) {
            continue;
        }
        ++checked;

        // 只读判定：exists / parse_ok / same_semantics 全部由纯逻辑 guard.hpp
        // 决定；这里只负责把磁盘字节读进内存（std::error_code，失败不抛）。
        std::error_code ec;
        const bool exists = fs::exists(path, ec) && !ec;
        std::string disk;
        if (exists) {
            std::ifstream file(path, std::ios::binary);
            if (file) {
                disk.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
            }
        }

        const gd::GuardEntry entry = gd::make_entry(path, *raw);
        const gd::Verdict verdict = gd::evaluate(exists, *raw, disk);
        const DriftKind kind = verdict.kind;
        switch (kind) {
        case DriftKind::Ok: ++ok; break;
        case DriftKind::Missing: ++missing; break;
        case DriftKind::Corrupt: ++corrupt; break;
        case DriftKind::Drifted: ++drifted; break;
        }
        entries.push_back(gd::report_json(entry, kind));

        // ---- 写回（仅 guard_save 且 restore=true 时）------------------------
        // HARD RULE：restore_on_exit 只影响 missing / corrupt 两类，drifted 永远
        // 不写。理由：会话期间 compile.py 会重写 alas_nav_tasks.json 与任务索引、
        // usage.py 会重写速查表，这些都是【合法改写】。若退出时无条件把内存里的
        // 旧副本写回，就会把刚编译好的新内容回滚成旧内容 = 数据破坏。因此
        // drifted 只报告（action=report），ok 无动作，二者绝不进入写分支。
        if (!restore) {
            continue;
        }
        if (kind != DriftKind::Missing && kind != DriftKind::Corrupt) {
            continue;
        }

        // corrupt：写回前先把损坏文件备份成 <name>.corrupt.<epochms>。
        // 全用 std::error_code；失败只计入 backup_failed、不中断修复。
        if (kind == DriftKind::Corrupt) {
            const std::string backup = gd::backup_name(path, epoch);
            std::error_code bec;
            fs::copy_file(path, backup, fs::copy_options::overwrite_existing, bec);
            if (bec) {
                backup_failed.push_back(path);
            }
            else {
                backups.push_back(backup);
            }
        }

        // 写回用 entry.raw（原始字节），绝不重新序列化 —— 避免格式 churn。
        // ofstream 默认不抛异常；检查流状态后只记录失败、不写 stdout/stderr。
        {
            std::ofstream out(path, std::ios::binary | std::ios::trunc);
            bool wrote = false;
            if (out) {
                out.write(raw->data(), static_cast<std::streamsize>(raw->size()));
                wrote = out.good();
                out.close();
            }
            if (!wrote) {
                write_failed.push_back(path);
            }
            else {
                ++restored;
            }
        }
    }

    mjson::Value out = mjson::Value::object();
    out.set("ok", ok);            // 判定为 Ok 的条目数（checked = ok + missing + corrupt + drifted）
    out.set("checked", checked);
    out.set("entries", std::move(entries));
    out.set("missing", missing);
    out.set("corrupt", corrupt);
    out.set("drifted", drifted);
    out.set("restored", restored);
    out.set("write_failed", std::move(write_failed));
    out.set("backup_failed", std::move(backup_failed));
    out.set("backups", std::move(backups));
    return out;
}

std::vector<NavHop> Progressive::plan_route(const std::string& start, const std::string& target) const
{
    // JIT-2：BFS 本体移到 route_cache.hpp::plan_route_bfs（逐字提取，行为不变），
    // 这样纯逻辑单测能用假邻接表直接复用同一段 BFS。
    return plan_route_bfs(nav_edges_, start, target);
}

void Progressive::invalidate_routes()
{
    jit_stats_.bump_eviction(JitStats::kRoute); // JIT-4：一次失效 = +1（不按条目数）
    route_cache_.clear();
    ++graph_generation_;
}

void Progressive::invalidate_nodes()
{
    jit_stats_.bump_eviction(JitStats::kNodeSet); // JIT-4：一次失效 = +1（不按条目数）
    // JIT-3：清空节点名集合缓存并 ++代数（与 invalidate_routes 一致的失效
    // 口径：old-generation 条目即使 stamp 相同也一律不再命中）。
    node_cache_.clear();
    node_cache_.bump_generation();
}

bool Progressive::nav_check(const std::string& from, const std::string& to, mjson::Value& out, std::string& err)
{
    if (!ensure_graph(err, /*require_connected=*/false)) {
        return false;
    }
    const std::string route_to = canonical_page(page_alias_, to);
    const std::vector<NavHop> route = plan_route(canonical_page(page_alias_, from), route_to);
    mjson::Value hops = mjson::Value::array();
    for (const NavHop& hop : route) {
        mjson::Value row = mjson::Value::object();
        row.set("button", hop.button);
        mjson::Value targets = mjson::Value::array();
        for (const std::string& page : hop.to) {
            targets.push_back(page);
        }
        row.set("to", targets);
        hops.push_back(row);
    }
    out.set("from", from);
    out.set("target", to);
    out.set("edges", static_cast<int>(nav_edges_.size()));
    out.set("negatives", static_cast<int>(negative_counts_.size()));
    out.set("reachable", !route.empty());
    out.set("route", hops);
    return true;
}

bool Progressive::route(const mjson::Value& args, mjson::Value& out, std::string& err)
{
    // 空闲卸载可能推进 graph_generation_（并清空路由缓存），先跑一遍。
    sweep_cache();

    const std::string from = read_string(args, "from");
    const std::string to = read_string(args, "to");
    if (from.empty() || to.empty()) {
        err = "from and to are required, e.g. {from:page_main_white, to:page_exercise_prepare}";
        return false;
    }
    const bool no_cache = read_bool(args, "no_cache", false);

    // 只读图/页/local 表；require_connected=false 让控制器离线也能规划。
    if (!ensure_graph(err, /*require_connected=*/false)) {
        return false;
    }

    // key 用 canonical 后的 (start,target)：别名页与代表页共用同一条缓存。
    const std::string cfrom = canonical_page(page_alias_, from);
    const std::string cto = canonical_page(page_alias_, to);
    const RouteResult result = resolve_route(
        nav_edges_, route_cache_, graph_generation_, cfrom, cto, no_cache);
    // JIT-4：resolve_route 的 cached 字段即本次是否命中路由缓存。no_cache=true
    // 恒为 false，按「未命中」计入（绕过缓存本就不算命中）。
    if (result.cached) {
        jit_stats_.bump_hit(JitStats::kRoute);
    } else {
        jit_stats_.bump_miss(JitStats::kRoute);
    }

    mjson::Value hops = mjson::Value::array();
    for (const NavHop& hop : result.route) {
        mjson::Value row = mjson::Value::object();
        row.set("button", hop.button);
        mjson::Value targets = mjson::Value::array();
        for (const std::string& page : hop.to) {
            targets.push_back(page);
        }
        row.set("to", targets);
        hops.push_back(row);
    }

    out = mjson::Value::object();
    out.set("ok", true);
    out.set("from", from);
    out.set("to", to);
    out.set("reachable", !result.route.empty());
    out.set("steps", static_cast<int>(result.route.size()));
    out.set("route", hops);
    out.set("cached", result.cached);
    return true;
}

bool Progressive::usage(const mjson::Value& args, mjson::Value& out, std::string& err)
{
    // 关键：本工具绝不写 err。mcp_server.cpp::call_tool 只要 err 非空就把整次
    // 调用判成 isError=true；文件缺失 / 解析失败一律编码进 out.ok=false + hint。
    (void)err;
    // 与图表同一套 TTL 卸载口径：空闲超时把该表从 JsonCache 里淘汰，下一次
    // 调用（下面的 get）会自动重新加载。
    sweep_cache();

    const int top = std::clamp(read_int(args, "top", 10), 1, 100);
    const std::string filter_s = read_string(args, "filter", "all");
    const bool include_blocked = read_bool(args, "include_blocked", true);
    const bool refresh = read_bool(args, "refresh", false);

    usage_view::UsageFilter filter = usage_view::UsageFilter::All;
    if (filter_s == "task") {
        filter = usage_view::UsageFilter::Tasks;
    }
    else if (filter_s == "plan") {
        filter = usage_view::UsageFilter::Plans;
    }

    // 仓库根 / maa-alas/usage/frequent-tasks.json（与 dry-run 同口径 find_repo_root）。
    const fs::path root = find_repo_root();
    fs::path usage_path = root.empty()
        ? fs::path("maa-alas") / "usage" / "frequent-tasks.json"
        : root / "maa-alas" / "usage" / "frequent-tasks.json";
    std::error_code ec;
    const std::string path = fs::absolute(usage_path, ec).string();

    // refresh:true 只清这一个文件的缓存条目再读，不动其它常驻表（与 clear() 区分）。
    if (refresh) {
        cache_.invalidate(path);
    }

    // 走现有 JsonCache：首次加载后常驻内存，命中直接返回缓存的 mjson::Value，
    // 直到 TTL 被 sweep 淘汰或 maa_cache clear 卸载。loader = load_json_file
    // （与 ensure_graph 读图表完全同一套）。
    mjson::Value doc;
    std::string load_err;
    std::string parse_err;
    std::vector<usage_view::UsageEntry> all_entries;
    std::vector<usage_view::UsagePlan> all_plans;
    if (!cache_.get(path, load_json_file, doc, load_err)
        || !doc.is_object()
        || !usage_view::parse_entries(doc, all_entries, parse_err)
        || !usage_view::parse_plans(doc, all_plans, parse_err)) {
        out = mjson::Value::object();
        out.set("ok", false);
        out.set("path", path);
        out.set("hint", "先运行 python maa-alas/usage.py 生成速查表");
        return true; // 不是 RPC 错误（err 保持空）
    }

    // age_ms = now - loaded_at，证明该表确实常驻在内存里（命中不会重置 loaded_at）。
    int64_t age_ms = 0;
    for (const JsonCache::Stat& s : cache_.stats(cache_.now())) {
        if (s.path == path) {
            age_ms = s.age_ms;
            break;
        }
    }

    std::vector<usage_view::UsageEntry> selected;
    if (filter != usage_view::UsageFilter::Plans) {
        selected = usage_view::select_top(all_entries, top, include_blocked);
    }
    std::vector<usage_view::UsagePlan> plans_out;
    if (filter != usage_view::UsageFilter::Tasks) {
        plans_out = all_plans;
    }

    // truncated / blocked_hidden 描述 entries 视图，与 filter 无关（plan 视图下置 0）。
    bool truncated = false;
    int blocked_hidden = 0;
    if (filter != usage_view::UsageFilter::Plans) {
        truncated = all_entries.size() > static_cast<size_t>(top);
        if (!include_blocked) {
            const std::vector<usage_view::UsageEntry> window =
                usage_view::select_top(all_entries, top, true);
            for (const usage_view::UsageEntry& e : window) {
                if (e.blocked) {
                    ++blocked_hidden;
                }
            }
        }
    }

    out = mjson::Value::object();
    out.set("ok", true);
    out.set("path", path);
    out.set("age_ms", static_cast<int>(age_ms));
    // 文件头字段原样透传；缺失时给类型正确的空值。
    if (const mjson::Value* v = doc.find("schema")) {
        out.set("schema", *v);
    }
    else {
        out.set("schema", 1);
    }
    if (const mjson::Value* v = doc.find("source")) {
        out.set("source", *v);
    }
    else {
        out.set("source", mjson::Value::object());
    }
    if (const mjson::Value* v = doc.find("safety")) {
        out.set("safety", *v);
    }
    else {
        out.set("safety", std::string());
    }
    if (const mjson::Value* v = doc.find("how_to_call")) {
        out.set("how_to_call", *v);
    }
    else {
        out.set("how_to_call", std::string());
    }
    if (const mjson::Value* v = doc.find("counting_rule")) {
        out.set("counting_rule", *v);
    }
    else {
        out.set("counting_rule", std::string());
    }
    out.set("entries", usage_view::to_json(selected));
    out.set("plans", usage_view::to_json(plans_out));
    out.set("truncated", truncated);
    out.set("blocked_hidden", blocked_hidden);
    return true;
}

bool Progressive::recovery_tap_blocked(
    const RecoveryPolicy& policy, std::string& blocked_by, std::string& err)
{
    static const char* kDanger[] = { "claim", "confirm", "purchase", "buy", "receive" };

    std::string graph_err;
    if (!ensure_graph(graph_err)) {
        return false; // no graph loaded: nothing to protect against
    }

    std::vector<std::string> candidates;
    for (const NavEdge& edge : nav_edges_) {
        std::string lower = edge.button;
        std::transform(lower.begin(), lower.end(), lower.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        for (const char* pattern : kDanger) {
            if (lower.find(pattern) != std::string::npos) {
                candidates.push_back(edge.button);
                break;
            }
        }
    }

    for (const std::string& name : candidates) {
        NodeProbe probe;
        std::string probe_err;
        if (!probe_node(name, 0, probe, probe_err) || !probe.hit) {
            continue;
        }
        const int x = probe.box[0];
        const int y = probe.box[1];
        const int w = probe.box[2];
        const int h = probe.box[3];
        if (tap_hits_box(policy.tap_x, policy.tap_y, x, y, w, h)) {
            blocked_by = name;
            return true;
        }
    }
    (void)err;
    return false;
}

bool Progressive::dismiss_step_modals(std::vector<std::string>& dismissed_nodes, std::string& err)
{
    // M30 step pre-guard. Config-gated: with an EMPTY allow-list the caller
    // never enters this method, so the default (unconfigured) behaviour is
    // byte-for-byte unchanged: no extra probe, no extra screenshot, no extra
    // log, no name-based click. Kept as a defensive early-out too.
    const std::vector<std::string>& allow = recovery_policy_.dismiss_nodes;
    if (allow.empty()) {
        return true;
    }
    const int max_dismiss = std::max(recovery_policy_.max_dismiss_per_step, 0);
    int dismissed = static_cast<int>(dismissed_nodes.size()); // per-step budget

    while (true) {
        // Probe ONLY the explicitly configured allow-list, in config order.
        std::set<std::string> visible;
        std::map<std::string, NodeProbe> probes;
        for (const std::string& name : allow) {
            NodeProbe probe;
            std::string probe_err;
            // 守卫探针：弹窗要么现在就在，要么下一步再抓。给 1500ms 会让
            // 每个"没弹窗"的步骤白等 1.5s（实测 5 步 ≈ 7.5s）。
            if (probe_node(name, 30, probe, probe_err, 250) && probe.hit) {
                visible.insert(name);
                probes[name] = probe;
            }
        }

        const StepGuardChoice choice =
            step_guard_decision(allow, visible, dismissed, max_dismiss);
        if (choice.decision != StepGuardDecision::Dismiss) {
            // Proceed (no allow-listed modal visible) or Exhausted (budget
            // spent): stop the guard. The step then runs by the ORIGINAL logic;
            // if a modal is still covering it, that step fails as it did
            // before, never looping here.
            return true;
        }

        // choice.node is guaranteed to be in `allow`, `visible` and `probes`.
        const NodeProbe& target = probes[choice.node];
        int32_t cx = 0;
        int32_t cy = 0;
        if (!node_click_center(target, cx, cy)) {
            // No usable box: cannot safely click by name. Do NOT fall back to
            // a neutral tap here (that could hit a confirm/purchase control).
            return true;
        }
        std::string click_err;
        if (!session_.click(cx, cy, click_err)) {
            err = "step guard dismiss click failed: " + click_err;
            return false; // RPC error
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(recovery_policy_.settle_ms));
        ++dismissed;
        dismissed_nodes.push_back(choice.node); // names only, no screenshot

        // Re-classify (does NOT consume the step). No screenshot, no trace
        // line, no C1 evidence: this is UI settling, not navigation.
        PageHit settle;
        std::string settle_shot;
        std::string classify_err;
        if (!classify(settle, settle_shot, false, classify_err)) {
            err = classify_err;
            return false;
        }
        // Loop: re-probe in case the modal is still (or again) present. Bounded
        // by step_guard_decision's Exhausted at max_dismiss.
    }
}

RecoveryInfo Progressive::recover_unknown_page(
    const RecoveryPolicy& policy, PageHit& hit, int& attempts_used, std::string& err)
{
    RecoveryInfo info;
    int local_attempt = 0;

    while (attempts_used < policy.max_attempts) {
        // Optional modal dismissal (config-gated). Only names from the explicit
        // allow-list can ever be clicked: recovery_decision never returns any
        // other name, and a visible node outside the list is ignored. This whole
        // branch is skipped when dismiss_nodes is empty, so with the default the
        // recovery below is exactly the original primitive-only behaviour.
        bool dismissed = false;
        if (!policy.dismiss_nodes.empty()) {
            std::set<std::string> visible;
            std::map<std::string, NodeProbe> probes;
            for (const std::string& name : policy.dismiss_nodes) { // in order
                NodeProbe probe;
                std::string probe_err;
                if (probe_node(name, 30, probe, probe_err) && probe.hit) {
                    visible.insert(name);
                    probes[name] = probe;
                }
            }
            const RecoveryChoice choice = recovery_decision(
                policy.dismiss_nodes, visible, attempts_used, policy.max_attempts);
            if (choice.decision == RecoveryDecision::GiveUp) {
                break; // shared budget spent (defensive; the while guard also enforces it)
            }
            if (choice.decision == RecoveryDecision::Dismiss) {
                // choice.node is guaranteed to be in dismiss_nodes and visible.
                int32_t cx = 0;
                int32_t cy = 0;
                if (node_click_center(probes[choice.node], cx, cy)) {
                    std::string click_err;
                    if (!session_.click(cx, cy, click_err)) {
                        info.rpc_error = true;
                        err = "recovery dismiss click failed: " + click_err;
                        return info;
                    }
                    std::this_thread::sleep_for(std::chrono::milliseconds(policy.settle_ms));
                    dismissed = true;
                }
                // No usable box -> fall through to the neutral tap below.
            }
            // Retry: no allow-listed modal visible -> neutral tap path.
        }

        ++attempts_used;
        ++local_attempt;
        ++info.attempts;

        if (!dismissed) {
            // Optional BACK: only from the 2nd attempt of this call, so the first,
            // least-invasive attempt is a pure neutral tap. Bounded, never a loop.
            if (local_attempt >= policy.back_from_attempt) {
                std::string key_err;
                if (!session_.click_key(policy.back_keycode, key_err)) {
                    info.rpc_error = true;
                    err = "recovery back key failed: " + key_err;
                    return info;
                }
            }

            // Deny-list guard: if a claim/confirm/purchase-style node is matched on
            // top of the tap point, skip the tap entirely rather than risk a
            // destructive click on an unknown screen. Give up (bounded).
            std::string blocked_by;
            if (recovery_tap_blocked(policy, blocked_by, err)) {
                info.blocked_by = blocked_by;
                return info;
            }

            // Fixed neutral tap on the doze/clock overlay. No button/node names,
            // no mail, no task/claim, no purchase/sortie.
            std::string click_err;
            if (!session_.click(policy.tap_x, policy.tap_y, click_err)) {
                info.rpc_error = true;
                err = "recovery neutral tap failed: " + click_err;
                return info;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(policy.settle_ms));
        }

        std::string ignored_shot;
        std::string classify_err;
        if (!classify(hit, ignored_shot, false, classify_err)) {
            info.rpc_error = true;
            err = classify_err;
            return info;
        }

        const RecoveryStep step = recovery_step(hit.page, attempts_used, policy.max_attempts);
        if (step == RecoveryStep::Recovered) {
            info.recovered = true;
            info.page = hit.page;
            return info;
        }
        if (step == RecoveryStep::GiveUp) {
            break;
        }
        // RecoveryStep::Retry: loop while the shared budget remains.
    }

    // Exhausted: still unknown after the bounded attempts. Keep a现场 screenshot.
    std::string shot_err;
    if (!save_failure_shot("page_unknown_recovery", info.shot, shot_err)) {
        info.shot.clear();
        info.shot_error = shot_err;
    }
    return info;
}

bool Progressive::goto_page(const mjson::Value& args, mjson::Value& out, std::string& err)
{
    sweep_cache(); // 空闲卸载，无需独立线程

    const std::string target = read_string(args, "target");
    if (target.empty()) {
        err = "target is required, e.g. page_exercise_prepare";
        return false;
    }

    const std::string intent = read_string(args, "intent");
    const int max_steps = std::max(read_int(args, "max_steps", 8), 1);
    const int timeout_ms = read_int(args, "timeout_ms", 15000);
    const std::string requested_graph = read_string(args, "graph");
    if (!requested_graph.empty() && requested_graph != graph_dir_) {
        graph_dir_ = requested_graph;
        graph_loaded_ = false;
    }

    if (!ensure_graph(err)) {
        return false;
    }

    PageHit start;
    std::string shot;
    if (!classify(start, shot, false, err)) {
        return false;
    }

    out = mjson::Value::object();
    out.set("target", target);

    int recovery_attempts = 0; // shared budget across all triggers in this call

    // Trigger A: initial classify returned an empty page (decorative clock /
    // doze / PAGE_UNKNOWN). Without recovery, plan_route has no start node and
    // maa_goto stalls; try a bounded, primitive-only recovery first.
    if (start.page.empty()) {
        const RecoveryInfo info = recover_unknown_page(recovery_policy_, start, recovery_attempts, err);
        out.set("recovery_attempts", recovery_attempts);
        if (info.rpc_error) {
            return false;
        }
        if (!info.recovered) {
            out.set("start", std::string());
            out.set("ok", false);
            out.set("page", std::string());
            out.set("degraded", true);
            out.set("blocked_by", info.blocked_by);
            out.set("reason", info.blocked_by.empty()
                                   ? std::string("page unknown after 3 recovery attempts")
                                   : ("recovery neutral tap blocked by dangerous node: " + info.blocked_by));
            out.set("steps", 0);
            if (!info.shot.empty()) {
                out.set("shot", info.shot);
            } else {
                out.set("shot_error", std::string(info.shot_error.empty() ? "failure screenshot unavailable" : info.shot_error));
            }
            return true; // bounded: never loop
        }
        // `start` now holds a freshly classified page; re-plan the route from it.
    }

    out.set("start", start.page);

    if (same_page(page_alias_, start.page, target)) {
        consecutive_fails_ = 0;
        out.set("ok", true);
        out.set("page", start.page);
        out.set("steps", 0);
        out.set("degraded", false);
        return true;
    }

    std::vector<NavHop> route = plan_route(start.page, canonical_page(page_alias_, target));
    std::string page = start.page;
    int back_climb = 0;

    // 有页面身份但图里没有机械路径时，先用通用返回键逐步"往上爬"：
    // 每按一次 BACK 都重新分类，页面必须真的发生变化才继续，最多
    // recovery_policy_.max_attempts 次。BACK 是唯一的非破坏性兜底
    // （不点任何按钮/节点），且到达目标或出现可用路径就立刻停下重规划。
    while (route.empty() && back_climb < recovery_policy_.max_attempts) {
        std::string key_err;
        if (!session_.click_key(recovery_policy_.back_keycode, key_err)) {
            err = "back climb key failed: " + key_err;
            return false;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(recovery_policy_.settle_ms));
        PageHit climbed;
        std::string climb_shot;
        std::string climb_err;
        if (!classify(climbed, climb_shot, false, climb_err)) {
            err = "back climb classify failed: " + climb_err;
            return false;
        }
        ++back_climb;
        if (climbed.page.empty() || same_page(page_alias_, climbed.page, page)) {
            break; // BACK 没有改变页面（已到顶层或返回被拦），别空转
        }
        page = climbed.page;
        if (same_page(page_alias_, page, target)) {
            consecutive_fails_ = 0;
            out.set("ok", true);
            out.set("page", page);
            out.set("steps", 0);
            out.set("back_climb", back_climb);
            out.set("degraded", false);
            return true;
        }
        route = plan_route(page, canonical_page(page_alias_, target));
    }

    if (route.empty()) {
        out.set("ok", false);
        out.set("page", page);
        out.set("back_climb", back_climb);
        out.set("reason", "no mechanized route from " +
                              (page.empty() ? std::string("<unknown>") : page) + " to " + target
                              + (back_climb > 0 ? " (back climb exhausted)" : ""));
        out.set("degraded", consecutive_fails_ >= 2);
        out.set("hint", "没有机械路径，请用 maa_page + maa_click_node 自行走，走过的步会作为新证据");
        return true;
    }
    if (back_climb > 0) {
        out.set("back_climb", back_climb);
        out.set("start", page);
    }

    mjson::Value trail = mjson::Value::array();
    int executed = 0;

    for (const NavHop& hop : route) {
        if (executed >= max_steps) {
            out.set("ok", false);
            out.set("page", page);
            out.set("steps", executed);
            out.set("trail", trail);
            out.set("reason", "max_steps reached before " + target);
            out.set("degraded", consecutive_fails_ >= 2);
            return true;
        }

        // 单义边说得出期望页；歧义边只能点完重判，再核对落在 to 集合里。
        // 别名页（page_munitions）的 check 与 page_shop 相同，等待判定要用代表页。
        const std::string expect = hop.to.size() == 1
            ? canonical_page(page_alias_, hop.to.front())
            : std::string();
        mjson::Value hop_args = mjson::Value::object();
        hop_args.set("node", hop.button);
        if (!expect.empty()) {
            hop_args.set("expect_page", expect);
        }
        hop_args.set("intent", intent.empty() ? ("goto " + target) : intent);
        hop_args.set("timeout_ms", timeout_ms);

        mjson::Value step_out;
        std::string step_err;
        const bool click_ok = click_node(hop_args, step_out, step_err);
        executed += 1;
        if (!click_ok) {
            // 识别不到 / 点不动也算这一段失败，不能把整次导航变成 RPC 错误
            consecutive_fails_ += 1;
            out.set("ok", false);
            out.set("page", page);
            out.set("steps", executed);
            out.set("trail", trail);
            out.set("failed_edge", page + "/" + hop.button);
            out.set("reason", "click_node failed: " + step_err);
            out.set("degraded", consecutive_fails_ >= 2);
            if (consecutive_fails_ >= 2) {
                out.set("hint", "连续失败 2 次，该边应交回 AI；失败步已进 trace，重跑 induct.py 会修正 evidence");
            }
            return true;
        }

        std::string landed;
        if (const mjson::Value* after = step_out.find("page_after")) {
            if (after->is_string()) {
                landed = after->as_string();
            }
        }
        bool clicked = true;
        if (const mjson::Value* flag = step_out.find("clicked")) {
            clicked = flag->as_bool();
        }
        bool clicked_ok = false;
        if (const mjson::Value* flag = step_out.find("ok")) {
            clicked_ok = flag->as_bool();
        }

        // Trigger B: the hop landed on an unclassifiable (doze/clock) screen.
        // Bounded recovery re-establishes a page; never name-based clicks.
        if (landed.empty()) {
            PageHit recovered;
            const RecoveryInfo info = recover_unknown_page(recovery_policy_, recovered, recovery_attempts, err);
            out.set("recovery_attempts", recovery_attempts);
            if (info.rpc_error) {
                return false;
            }
            mjson::Value row = mjson::Value::object();
            row.set("from", page);
            row.set("button", hop.button);
            row.set("page_after", info.recovered ? info.page : std::string());
            row.set("ok", false);
            row.set("recovery", true);
            if (const mjson::Value* score = step_out.find("score")) {
                row.set("score", *score);
            }
            if (const mjson::Value* box = step_out.find("box")) {
                row.set("box", *box);
            }
            trail.push_back(row);

            out.set("ok", false);
            out.set("steps", executed);
            out.set("trail", trail);
            out.set("degraded", true);
            if (!info.recovered) {
                out.set("page", std::string());
                out.set("blocked_by", info.blocked_by);
                out.set("reason", info.blocked_by.empty()
                                       ? std::string("page unknown after 3 recovery attempts")
                                       : ("recovery neutral tap blocked by dangerous node: " + info.blocked_by));
                if (!info.shot.empty()) {
                    out.set("shot", info.shot);
                } else {
                    out.set("shot_error", std::string(info.shot_error.empty() ? "failure screenshot unavailable" : info.shot_error));
                }
                return true; // bounded: never loop
            }

            // Recovery only re-establishes a page; it does NOT prove this hop's
            // button worked (click_node may have failed before any click). Never
            // claim success on a stale route: stop and let the caller re-plan
            // from the recovered page.
            out.set("page", info.page);
            out.set("recovered", true);
            out.set("replan_required", true);
            out.set("reason", "hop landing unknown; recovered to " + info.page +
                                  " — route not replanned, retry from this page");
            return true;
        }

        // Does `landed` match what this edge declares as its target?
        // Single-target edges encode the expected page in `expect`; ambiguous
        // edges accept any page in `to`. Equivalent to the original verdict for
        // normal hops, and also fixes the case where a hop's landing came back
        // as page=null (previously treated as success with an empty page).
        bool in_targets = false;
        if (!landed.empty()) {
            const std::string landed_page = canonical_page(page_alias_, landed);
            if (!expect.empty()) {
                in_targets = (landed_page == expect);
            } else {
                in_targets = std::find_if(hop.to.begin(), hop.to.end(), [&](const std::string& p) {
                                 return canonical_page(page_alias_, p) == landed_page;
                             }) != hop.to.end();
            }
        }
        const bool hop_ok = clicked_ok && in_targets;

        mjson::Value row = mjson::Value::object();
        row.set("from", page);
        row.set("button", hop.button);
        row.set("page_after", landed);
        row.set("ok", hop_ok);
        // 现场诊断：识别分数与点击框，落点异常时能判断是模板误命中还是页面没动
        if (const mjson::Value* score = step_out.find("score")) {
            row.set("score", *score);
        }
        if (const mjson::Value* box = step_out.find("box")) {
            row.set("box", *box);
        }
        trail.push_back(row);

        if (!hop_ok) {
            // 歧义边的落点由当期活动决定（活动没开就停在入口页）。这不是边指错，
            // 记成负证据会把「今天没开的活动」永久钉死，所以只交回 AI，不降级。
            const bool ambiguous_hop = hop.to.size() > 1;
            if (!ambiguous_hop) {
                consecutive_fails_ += 1;
            }
            bool recorded = false;
            const std::string landed_page = canonical_page(page_alias_, landed);
            const bool landed_in_targets = std::find_if(hop.to.begin(), hop.to.end(), [&](const std::string& page) {
                                               return canonical_page(page_alias_, page) == landed_page;
                                           }) != hop.to.end();
            // “页面没动”要按别名组判断：商店/补给商店是同一个屏幕，
            // 字符串不同不代表点错了边。
            const bool same_origin = same_page(page_alias_, landed, page);
            // A doze-obscured landing is not solid evidence that the edge points
            // the wrong way, so never write a negative for a recovered hop.
            if (!ambiguous_hop && !landed.empty() && !same_origin && !landed_in_targets) {
                std::string neg_err;
                recorded = record_negative(page, hop.button, expect, landed, neg_err);
                if (!recorded) {
                    out.set("negative_error", neg_err);
                }
            }
            const bool noop = landed.empty() || same_origin;
            out.set("ok", false);
            out.set("page", landed);
            out.set("steps", executed);
            out.set("trail", trail);
            out.set("failed_edge", page + "/" + hop.button);
            out.set("negative_recorded", recorded);
            out.set("noop", noop);
            if (ambiguous_hop) {
                out.set("ambiguous", true);
            }
            if (const mjson::Value* shot = step_out.find("shot")) {
                out.set("shot", shot->as_string());
            }
            out.set("reason", expect.empty() ? "落点不在该边的 to 集合里" : "page did not become " + expect);
            out.set("degraded", consecutive_fails_ >= 2);
            if (!clicked) {
                out.set("hint", "按钮识别失败（未点击），现场截图已保存");
            }
            else if (ambiguous_hop) {
                out.set("hint", "歧义边的落点由游戏状态决定（活动可能未开放），已停止机械导航并交回 AI，不记为边的反证");
            }
            else if (noop) {
                std::string hint = "点了没反应（页面没动），按钮 " + hop.button;
                if (const mjson::Value* shot = step_out.find("shot")) {
                    hint += "，现场截图 " + shot->as_string();
                }
                out.set("hint", hint);
            }
            else if (recorded) {
                out.set("hint", "落点是别的页，已记为该边指错，下次不再机械执行");
            }
            else if (consecutive_fails_ >= 2) {
                out.set("hint", "连续失败 2 次，该边应交回 AI");
            }
            return true;
        }

        page = landed;
        if (same_page(page_alias_, page, target)) {
            consecutive_fails_ = 0;
            out.set("ok", true);
            out.set("page", page);
            out.set("steps", executed);
            out.set("trail", trail);
            out.set("degraded", false);
            return true;
        }
    }

    const bool arrived = same_page(page_alias_, page, target);
    if (arrived) {
        consecutive_fails_ = 0;
    } else {
        consecutive_fails_ += 1;
    }
    out.set("ok", arrived);
    out.set("page", page);
    out.set("steps", executed);
    out.set("trail", trail);
    out.set("degraded", consecutive_fails_ >= 2);
    if (!arrived) {
        out.set("reason", "route exhausted but landed on " + page);
    }
    return true;
}

bool Progressive::trace(const mjson::Value& args, mjson::Value& out, std::string& err)
{
    const std::string action = read_string(args, "action", "begin");
    out = mjson::Value::object();

    if (action == "begin") {
        int32_t width = 0;
        int32_t height = 0;
        std::vector<uint8_t> png;
        int32_t channels = 0;
        std::string shot_err;
        session_.capture_png(png, width, height, channels, shot_err);

        const std::string root = read_string(args, "dir", episodes_dir_);
        return recorder_.begin(
            root,
            read_string(args, "intent"),
            read_string(args, "server", "cn"),
            read_string(args, "account", "default"),
            read_string(args, "device"),
            width,
            height,
            out,
            err);
    }

    if (action == "end") {
        if (!recorder_.active()) {
            out.set("active", false);
            return true;
        }
        return recorder_.end(out, err);
    }

    if (action == "note") {
        if (!recorder_.active()) {
            err = "no active episode, call maa_trace with action=begin first";
            return false;
        }
        const std::string text = read_string(args, "text");
        if (text.empty()) {
            err = "text is required for note";
            return false;
        }
        mjson::Value step = mjson::Value::object();
        step.set("note", text);
        if (!recorder_.append(step, err)) {
            return false;
        }
        out.set("episode", recorder_.id());
        out.set("step", recorder_.steps());
        return true;
    }

    err = "unknown action: " + action + " (expected begin, end or note)";
    return false;
}

} // namespace maa
