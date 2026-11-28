/**
 * @file asset_pipeline.hpp
 * @brief 从截图裁剪模板、写入识别库并生成 TemplateMatch 节点。
 */

#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "maa_mcp/json.hpp"

namespace maa_mcp {

struct CropRect
{
    int32_t x = 0;
    int32_t y = 0;
    int32_t w = 0;
    int32_t h = 0;
};

struct AssetInfo
{
    std::string name;
    std::string node;
    std::string image_path;
    std::string bundle_path;
    CropRect rect;
    double threshold = 0.7;

    mjson::Value to_json() const;
};

class AssetPipeline
{
public:
    static constexpr const char* kBundleName = "maa_mcp_generated.json";

    bool set_root(const std::string& resource_root, std::string& err);
    const std::string& root() const { return root_; }

    static bool crop_png(
        const std::vector<uint8_t>& raw,
        int32_t width,
        int32_t height,
        int32_t channels,
        CropRect rect,
        int32_t padding,
        std::vector<uint8_t>& png,
        CropRect& applied,
        std::string& err);

    bool add(
        const std::string& name,
        const std::vector<uint8_t>& png,
        CropRect rect,
        double threshold,
        const CropRect* roi,
        AssetInfo& out,
        std::string& err);

    bool list(mjson::Value& out, std::string& err);
    bool remove(const std::string& name, std::string& err);

    static std::string node_name(const std::string& name);

private:
    std::string image_dir() const;
    std::string pipeline_dir() const;
    std::string bundle_path() const;
    bool read_bundle(mjson::Value& out, std::string& err);
    bool write_bundle(const mjson::Value& bundle, std::string& err);

    std::string root_;
};

} // namespace maa_mcp
