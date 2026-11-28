/**
 * @file asset_pipeline.cpp
 * @brief 从截图裁剪模板、写入识别库并生成 TemplateMatch 节点。
 */

#include "maa_mcp/asset_pipeline.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>

#include "maa_mcp/util.hpp"

namespace maa_mcp {
namespace {

namespace fs = std::filesystem;

bool valid_name(const std::string& name)
{
    if (name.empty()) {
        return false;
    }
    for (char c : name) {
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                  (c >= '0' && c <= '9') || c == '_' || c == '-';
        if (!ok) {
            return false;
        }
    }
    return true;
}

int32_t clamp_value(int32_t value, int32_t low, int32_t high)
{
    return std::max(low, std::min(value, high));
}

std::string join(const std::string& dir, const std::string& name)
{
    if (dir.empty()) {
        return name;
    }
    char last = dir.back();
    if (last == '/' || last == '\\') {
        return dir + name;
    }
    return dir + "/" + name;
}

mjson::Value rect_to_json(CropRect rect)
{
    mjson::Value out = mjson::Value::array();
    out.push_back(rect.x);
    out.push_back(rect.y);
    out.push_back(rect.w);
    out.push_back(rect.h);
    return out;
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

bool write_text(const std::string& path, const std::string& text)
{
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    if (!file) {
        return false;
    }
    file.write(text.data(), static_cast<std::streamsize>(text.size()));
    return file.good();
}

} // namespace

mjson::Value AssetInfo::to_json() const
{
    mjson::Value out = mjson::Value::object();
    out.set("name", name);
    out.set("node", node);
    out.set("image_path", image_path);
    out.set("bundle_path", bundle_path);
    out.set("rect", rect_to_json(rect));
    out.set("threshold", threshold);
    return out;
}

std::string AssetPipeline::node_name(const std::string& name)
{
    return "Tpl_" + name;
}

std::string AssetPipeline::image_dir() const
{
    return join(root_, "image");
}

std::string AssetPipeline::pipeline_dir() const
{
    return join(root_, "pipeline");
}

std::string AssetPipeline::bundle_path() const
{
    return join(pipeline_dir(), kBundleName);
}

bool AssetPipeline::set_root(const std::string& resource_root, std::string& err)
{
    if (resource_root.empty()) {
        err = "asset root is empty";
        return false;
    }
    root_ = resource_root;

    std::error_code ec;
    fs::create_directories(image_dir(), ec);
    if (ec) {
        err = "cannot create image dir: " + ec.message();
        return false;
    }
    fs::create_directories(pipeline_dir(), ec);
    if (ec) {
        err = "cannot create pipeline dir: " + ec.message();
        return false;
    }
    return true;
}

bool AssetPipeline::crop_png(
    const std::vector<uint8_t>& raw,
    int32_t width,
    int32_t height,
    int32_t channels,
    CropRect rect,
    int32_t padding,
    std::vector<uint8_t>& png,
    CropRect& applied,
    std::string& err)
{
    if (width <= 0 || height <= 0 || (channels != 3 && channels != 4)) {
        err = "invalid screenshot format";
        return false;
    }
    if (raw.size() < static_cast<size_t>(width) * height * channels) {
        err = "screenshot raw data is truncated";
        return false;
    }
    if (rect.w <= 0 || rect.h <= 0) {
        err = "rect must have positive width and height";
        return false;
    }

    int32_t pad = std::max(0, padding);
    int32_t x1 = clamp_value(rect.x - pad, 0, width);
    int32_t y1 = clamp_value(rect.y - pad, 0, height);
    int32_t x2 = clamp_value(rect.x + rect.w + pad, 0, width);
    int32_t y2 = clamp_value(rect.y + rect.h + pad, 0, height);
    if (x2 <= x1 || y2 <= y1) {
        err = "rect is outside the screenshot";
        return false;
    }

    int32_t crop_width = x2 - x1;
    int32_t crop_height = y2 - y1;
    size_t row_bytes = static_cast<size_t>(crop_width) * channels;
    std::vector<uint8_t> cropped(row_bytes * crop_height);
    for (int32_t row = 0; row < crop_height; row++) {
        const uint8_t* src =
            raw.data() + (static_cast<size_t>(y1 + row) * width + x1) * channels;
        std::memcpy(cropped.data() + static_cast<size_t>(row) * row_bytes, src, row_bytes);
    }

    png = util::encode_png(cropped.data(), crop_width, crop_height, channels);
    if (png.empty()) {
        err = "failed to encode cropped image";
        return false;
    }
    applied = { x1, y1, crop_width, crop_height };
    return true;
}

bool AssetPipeline::read_bundle(mjson::Value& out, std::string& err)
{
    out = mjson::Value::object();
    std::string text;
    if (!read_text(bundle_path(), text)) {
        return true;
    }
    if (text.empty()) {
        return true;
    }
    std::string parse_err;
    if (!mjson::Value::parse(text, out, parse_err) || !out.is_object()) {
        err = "cannot parse generated bundle: " + parse_err;
        return false;
    }
    return true;
}

bool AssetPipeline::write_bundle(const mjson::Value& bundle, std::string& err)
{
    std::string text = "{\n";
    const auto& members = bundle.members();
    for (size_t i = 0; i < members.size(); i++) {
        text += "  \"" + members[i].first + "\": " + members[i].second.dump();
        text += (i + 1 == members.size()) ? "\n" : ",\n";
    }
    text += "}\n";
    if (!write_text(bundle_path(), text)) {
        err = "cannot write bundle: " + bundle_path();
        return false;
    }
    return true;
}

bool AssetPipeline::add(
    const std::string& name,
    const std::vector<uint8_t>& png,
    CropRect rect,
    double threshold,
    const CropRect* roi,
    AssetInfo& out,
    std::string& err)
{
    if (!valid_name(name)) {
        err = "name must contain only letters, digits, '_' or '-'";
        return false;
    }
    if (png.empty()) {
        err = "cropped image is empty";
        return false;
    }
    if (root_.empty()) {
        err = "asset root is not configured, call maa_connect first";
        return false;
    }

    std::string image_path = join(image_dir(), name + ".png");
    if (!write_text(image_path, std::string(png.begin(), png.end()))) {
        err = "cannot write template: " + image_path;
        return false;
    }

    mjson::Value bundle;
    if (!read_bundle(bundle, err)) {
        return false;
    }

    mjson::Value node = mjson::Value::object();
    node.set("recognition", "TemplateMatch");
    node.set("template", name + ".png");
    node.set("threshold", threshold);
    node.set("method", 5);
    node.set("timeout", 5000);
    node.set("action", "DoNothing");
    if (roi) {
        node.set("roi", rect_to_json(*roi));
    }
    bundle.set(node_name(name), node);

    if (!write_bundle(bundle, err)) {
        return false;
    }

    out.name = name;
    out.node = node_name(name);
    out.image_path = image_path;
    out.bundle_path = bundle_path();
    out.rect = rect;
    out.threshold = threshold;
    return true;
}

bool AssetPipeline::list(mjson::Value& out, std::string& err)
{
    if (root_.empty()) {
        err = "asset root is not configured, call maa_connect first";
        return false;
    }

    mjson::Value bundle;
    if (!read_bundle(bundle, err)) {
        return false;
    }

    mjson::Value items = mjson::Value::array();
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(image_dir(), ec)) {
        if (!entry.is_regular_file() || entry.path().extension() != ".png") {
            continue;
        }
        std::string stem = entry.path().stem().string();
        std::string node = node_name(stem);
        mjson::Value item = mjson::Value::object();
        item.set("name", stem);
        item.set("node", node);
        item.set("image_path", entry.path().string());
        item.set("size", static_cast<int64_t>(entry.file_size(ec)));
        item.set("registered", bundle.find(node) != nullptr);
        if (const mjson::Value* existing = bundle.find(node)) {
            if (const mjson::Value* value = existing->find("threshold")) {
                item.set("threshold", *value);
            }
        }
        items.push_back(item);
    }

    out = mjson::Value::object();
    out.set("root", root_);
    out.set("bundle", bundle_path());
    out.set("count", static_cast<int>(items.items().size()));
    out.set("templates", items);
    return true;
}

bool AssetPipeline::remove(const std::string& name, std::string& err)
{
    if (!valid_name(name)) {
        err = "invalid template name";
        return false;
    }
    if (root_.empty()) {
        err = "asset root is not configured";
        return false;
    }

    std::string image_path = join(image_dir(), name + ".png");
    std::error_code ec;
    if (!fs::remove(image_path, ec) && ec) {
        err = "cannot remove template: " + ec.message();
        return false;
    }

    mjson::Value bundle;
    if (!read_bundle(bundle, err)) {
        return false;
    }
    std::string node = node_name(name);
    if (bundle.find(node)) {
        mjson::Value rebuilt = mjson::Value::object();
        for (const auto& member : bundle.members()) {
            if (member.first != node) {
                rebuilt.set(member.first, member.second);
            }
        }
        if (!write_bundle(rebuilt, err)) {
            return false;
        }
    }
    return true;
}

} // namespace maa_mcp
