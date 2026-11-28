/**
 * @file asset_registry.cpp
 * @brief 资产身份表的实现。
 */

#include "maa_mcp/asset_registry.hpp"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string_view>
#include <vector>

namespace maa_mcp {
namespace {

namespace fs = std::filesystem;

constexpr uint64_t kFnvOffset = 14695981039346656037ull;
constexpr uint64_t kFnvPrime = 1099511628211ull;

uint64_t fnv1a64(std::string_view text)
{
    uint64_t hash = kFnvOffset;
    for (unsigned char c : text) {
        hash ^= c;
        hash *= kFnvPrime;
    }
    return hash;
}

std::string base36(uint64_t value, std::size_t width)
{
    static const char* digits = "0123456789abcdefghijklmnopqrstuvwxyz";
    std::string out(width, '0');
    for (std::size_t i = width; i-- > 0;) {
        out[i] = digits[value % 36];
        value /= 36;
    }
    return out;
}

/// 统一成相对仓库根、正斜杠的形式：同一份源码在 Windows 和 Linux 上必须得到同一 ID。
std::string normalize_path(const std::string& path)
{
    std::string out;
    out.reserve(path.size());
    for (char c : path) {
        out.push_back(c == '\\' ? '/' : c);
    }
    while (out.size() >= 2 && out[0] == '.' && out[1] == '/') {
        out.erase(0, 2);
    }
    return out;
}

std::string join_key(const std::string& file, const std::string& name)
{
    return normalize_path(file) + "#" + name;
}

bool read_text(const std::string& path, std::string& text)
{
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        return false;
    }
    text.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
    return true;
}

std::string file_digest(const fs::path& path)
{
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        return {};
    }
    const std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    return base36(fnv1a64(text), 16);
}

mjson::Value roi_to_json(const std::array<int32_t, 4>& roi)
{
    mjson::Value out = mjson::Value::array();
    for (int32_t value : roi) {
        out.push_back(value);
    }
    return out;
}

} // namespace

std::string AssetRegistry::asset_id(const std::string& file, const std::string& name)
{
    return "a_" + base36(fnv1a64(join_key(file, name)), 12);
}

std::string AssetRegistry::page_id(const std::string& page)
{
    return "p_" + base36(fnv1a64("page#" + page), 12);
}

mjson::Value AssetEntry::to_json() const
{
    mjson::Value out = mjson::Value::object();
    out.set("id", id);
    out.set("node", node);
    out.set("file", file);
    out.set("name", name);
    out.set("module", module);
    out.set("kind", kind);
    out.set("line", line);
    out.set("tmpl", tmpl);
    out.set("roi", roi_to_json(roi));
    out.set("digest", digest);
    return out;
}

bool AssetEntry::from_json(const mjson::Value& value, AssetEntry& out, std::string& err)
{
    if (!value.is_object()) {
        err = "asset entry is not an object";
        return false;
    }
    if (const mjson::Value* field = value.find("id")) {
        out.id = field->as_string();
    }
    if (const mjson::Value* field = value.find("node")) {
        out.node = field->as_string();
    }
    if (const mjson::Value* field = value.find("file")) {
        out.file = field->as_string();
    }
    if (const mjson::Value* field = value.find("name")) {
        out.name = field->as_string();
    }
    if (const mjson::Value* field = value.find("module")) {
        out.module = field->as_string();
    }
    if (const mjson::Value* field = value.find("kind")) {
        out.kind = field->as_string("template");
    }
    if (const mjson::Value* field = value.find("line")) {
        out.line = field->as_int();
    }
    if (const mjson::Value* field = value.find("tmpl")) {
        out.tmpl = field->as_string();
    }
    if (const mjson::Value* field = value.find("digest")) {
        out.digest = field->as_string();
    }
    if (const mjson::Value* roi = value.find("roi")) {
        int index = 0;
        for (const mjson::Value& item : roi->items()) {
            if (index < 4) {
                out.roi[static_cast<std::size_t>(index)] = item.as_int();
            }
            index++;
        }
    }
    // 原料清单不含 id —— 那是这里算出来的。只有 file/name 是必需输入。
    if (out.file.empty() || out.name.empty()) {
        err = "asset entry missing file/name";
        return false;
    }
    return true;
}

bool AssetRegistry::build(const mjson::Value& manifest, std::string& report, const std::string& resource_root)
{
    entries_.clear();
    by_source_.clear();
    by_node_.clear();

    const mjson::Value* items = nullptr;
    if (manifest.is_array()) {
        items = &manifest;
    }
    else if (const mjson::Value* list = manifest.find("assets")) {
        items = list;
    }
    if (!items || !items->is_array()) {
        report = "manifest has no assets array";
        return false;
    }

    int duplicates = 0;
    int collisions = 0;
    int invalid = 0;
    int index = 0;
    for (const mjson::Value& item : items->items()) {
        index++;
        AssetEntry entry;
        std::string err;
        if (!AssetEntry::from_json(item, entry, err)) {
            invalid++;
            report += "  [" + std::to_string(index) + "] " + err + "\n";
            continue;
        }
        entry.file = normalize_path(entry.file);
        const std::string key = join_key(entry.file, entry.name);
        const std::string id = asset_id(entry.file, entry.name);
        if (entry.kind == "template" && !resource_root.empty() && !entry.tmpl.empty()) {
            entry.digest = file_digest(fs::path(resource_root) / entry.tmpl);
        }

        if (entry.id != id) {
            entry.id = id;
        }

        auto same_source = by_source_.find(key);
        if (same_source != by_source_.end()) {
            duplicates++;
            report += "  duplicate source " + key + " (" + entry.module + ":" + std::to_string(entry.line) + ")\n";
            continue;
        }
        auto same_id = entries_.find(id);
        if (same_id != entries_.end()) {
            collisions++;
            report += "  id collision " + id + ": " + key + " vs " + join_key(same_id->second.file, same_id->second.name) + "\n";
            continue;
        }

        by_source_[key] = id;
        if (!entry.node.empty()) {
            by_node_[entry.node] = id;
        }
        entries_[id] = std::move(entry);
    }

    report = "assets " + std::to_string(entries_.size()) + ", duplicate source " + std::to_string(duplicates)
        + ", id collision " + std::to_string(collisions) + ", invalid " + std::to_string(invalid) + "\n" + report;
    return duplicates == 0 && collisions == 0 && invalid == 0;
}

bool AssetRegistry::save(const std::string& path, std::string& err) const
{
    fs::path target(path);
    std::error_code ec;
    if (target.has_parent_path()) {
        fs::create_directories(target.parent_path(), ec);
    }
    std::ofstream file(path, std::ios::binary);
    if (!file) {
        err = "cannot write " + path;
        return false;
    }
    file << to_json().dump() << "\n";
    if (!file) {
        err = "write failed " + path;
        return false;
    }
    return true;
}

bool AssetRegistry::load(const std::string& path, std::string& err)
{
    std::string text;
    if (!read_text(path, text)) {
        err = "cannot read " + path;
        return false;
    }
    mjson::Value root;
    if (!mjson::Value::parse(text, root, err)) {
        err = path + ": " + err;
        return false;
    }
    entries_.clear();
    by_source_.clear();
    by_node_.clear();
    const mjson::Value* list = root.find("assets");
    if (!list) {
        list = root.find("nodes");
    }
    if (!list || !list->is_array()) {
        err = path + ": no assets array";
        return false;
    }
    for (const mjson::Value& item : list->items()) {
        AssetEntry entry;
        std::string item_err;
        if (!AssetEntry::from_json(item, entry, item_err)) {
            continue;
        }
        entry.file = normalize_path(entry.file);
        by_source_[join_key(entry.file, entry.name)] = entry.id;
        if (!entry.node.empty()) {
            by_node_[entry.node] = entry.id;
        }
        entries_[entry.id] = std::move(entry);
    }
    return true;
}

const AssetEntry* AssetRegistry::find(const std::string& id) const
{
    auto it = entries_.find(id);
    return it == entries_.end() ? nullptr : &it->second;
}

const AssetEntry* AssetRegistry::find_by_source(const std::string& file, const std::string& name) const
{
    auto it = by_source_.find(join_key(file, name));
    if (it == by_source_.end()) {
        return nullptr;
    }
    return find(it->second);
}

const AssetEntry* AssetRegistry::find_by_node(const std::string& node) const
{
    auto it = by_node_.find(node);
    if (it == by_node_.end()) {
        return nullptr;
    }
    return find(it->second);
}

bool AssetRegistry::link(const mjson::Value& pages, const mjson::Value& edges, mjson::Value& report, std::string& err) const
{
    report = mjson::Value::array();
    int total = 0;
    int resolved = 0;
    int synthetic = 0;
    int orphan = 0;

    const auto check = [&](const std::string& where, const std::string& node) {
        total++;
        if (find_by_node(node)) {
            resolved++;
            return;
        }
        // PAGE_* 是导入器按页名生成的检查节点，本来就没有对应资产
        if (node.rfind("PAGE_", 0) == 0) {
            synthetic++;
            return;
        }
        orphan++;
        mjson::Value row = mjson::Value::object();
        row.set("where", where);
        row.set("node", node);
        row.set("issue", "orphan");
        report.push_back(row);
    };

    if (const mjson::Value* page_map = pages.find("pages")) {
        for (const auto& member : page_map->members()) {
            const mjson::Value* element = member.second.find("check_element");
            if (element && !element->as_string().empty()) {
                check(member.first + ".check_element", element->as_string());
            }
        }
    }

    if (const mjson::Value* edge_list = edges.find("edges")) {
        for (const mjson::Value& edge : edge_list->items()) {
            const mjson::Value* button = edge.find("button");
            if (!button || button->as_string().empty()) {
                continue;
            }
            const mjson::Value* from = edge.find("from");
            check((from ? from->as_string() : std::string("?")) + ".button", button->as_string());
        }
    }

    err = "refs " + std::to_string(total) + ", resolved " + std::to_string(resolved)
        + ", synthetic " + std::to_string(synthetic) + ", orphan " + std::to_string(orphan);
    return orphan == 0;
}

bool AssetRegistry::candidates(const mjson::Value& pages, const mjson::Value& edges, mjson::Value& out, std::string& err) const
{
    std::map<std::string, std::vector<std::string>> by_file;
    for (const auto& [id, entry] : entries_) {
        if (entry.kind == "direct") {
            continue;
        }
        by_file[entry.file].push_back(id);
    }

    // 已声明的边只用来排顺序：先验命中就省掉整轮穷举，全错也能靠兜底找到。
    std::map<std::string, std::vector<std::string>> priority;
    if (const mjson::Value* edge_list = edges.find("edges")) {
        for (const mjson::Value& edge : edge_list->items()) {
            const mjson::Value* from = edge.find("from");
            const mjson::Value* button = edge.find("button");
            if (!from || !button) {
                continue;
            }
            const AssetEntry* entry = find_by_node(button->as_string());
            if (!entry) {
                continue;
            }
            auto& ids = priority[from->as_string()];
            if (std::find(ids.begin(), ids.end(), entry->id) == ids.end()) {
                ids.push_back(entry->id);
            }
        }
    }

    out = mjson::Value::array();
    int page_count = 0;
    int unresolved = 0;
    int total_priority = 0;
    int total_fallback = 0;
    if (const mjson::Value* page_map = pages.find("pages")) {
        for (const auto& member : page_map->members()) {
            page_count++;
            const mjson::Value* element = member.second.find("check_element");
            const std::string node = element ? element->as_string() : std::string();
            const AssetEntry* check = node.empty() ? nullptr : find_by_node(node);
            if (!node.empty() && !check) {
                unresolved++;
            }

            const auto& declared = priority[member.first];
            mjson::Value ids = mjson::Value::array();
            int fallback = 0;
            for (const std::string& id : declared) {
                ids.push_back(id);
            }
            if (check) {
                auto it = by_file.find(check->file);
                if (it != by_file.end()) {
                    for (const std::string& id : it->second) {
                        if (std::find(declared.begin(), declared.end(), id) != declared.end()) {
                            continue;
                        }
                        ids.push_back(id);
                        fallback++;
                    }
                }
            }

            mjson::Value row = mjson::Value::object();
            row.set("page", member.first);
            row.set("file", check ? check->file : std::string());
            row.set("priority", static_cast<int>(declared.size()));
            row.set("fallback", fallback);
            row.set("ids", ids);
            out.push_back(row);
            total_priority += static_cast<int>(declared.size());
            total_fallback += fallback;
        }
    }

    err = "pages " + std::to_string(page_count) + ", unresolved " + std::to_string(unresolved)
        + ", priority " + std::to_string(total_priority) + ", fallback " + std::to_string(total_fallback);
    return unresolved == 0;
}

bool AssetRegistry::verify(const std::string& resource_root, mjson::Value& report, std::string& err) const
{
    report = mjson::Value::array();
    int missing_template = 0;
    int fullscreen = 0;
    int missing_digest = 0;
    int changed = 0;

    for (const auto& [id, entry] : entries_) {
        mjson::Value row = mjson::Value::object();
        row.set("id", id);

        // 坐标直击没有模板图，它的定义就是 roi 本身
        if (entry.kind == "direct") {
            continue;
        }
        // roi 为空是合法状态：Template 类和未指定 area 的 Button 都是全屏匹配
        if (entry.roi[2] <= 0 || entry.roi[3] <= 0) {
            fullscreen++;
        }
        if (entry.tmpl.empty()) {
            missing_template++;
            row.set("issue", "no_template_field");
            report.push_back(row);
            continue;
        }
        if (!resource_root.empty()) {
            const fs::path image = fs::path(resource_root) / entry.tmpl;
            std::error_code ec;
            if (!fs::is_regular_file(image, ec)) {
                missing_template++;
                row.set("issue", "missing_template");
                row.set("tmpl", entry.tmpl);
                report.push_back(row);
                continue;
            }
            if (!entry.digest.empty() && file_digest(image) != entry.digest) {
                changed++;
                row.set("issue", "template_changed");
                row.set("tmpl", entry.tmpl);
                report.push_back(row);
                continue;
            }
        }
        if (entry.digest.empty()) {
            missing_digest++;
            row.set("issue", "no_digest");
            report.push_back(row);
        }
    }

    err = "assets " + std::to_string(entries_.size()) + ", missing_template " + std::to_string(missing_template)
        + ", template_changed " + std::to_string(changed) + ", fullscreen " + std::to_string(fullscreen)
        + ", no_digest " + std::to_string(missing_digest);
    return missing_template == 0 && changed == 0;
}

mjson::Value AssetRegistry::to_json() const
{
    mjson::Value list = mjson::Value::array();
    for (const auto& [id, entry] : entries_) {
        list.push_back(entry.to_json());
    }
    mjson::Value root = mjson::Value::object();
    root.set("version", 1);
    root.set("algorithm", "fnv1a64-base36-12");
    root.set("assets", list);
    return root;
}

} // namespace maa_mcp
