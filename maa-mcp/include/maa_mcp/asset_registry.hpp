/**
 * @file asset_registry.hpp
 * @brief 资产身份表：ID 由物理定义位置派生，不依赖任何命名约定。
 *
 * 名字只是给人看的标签，随时会变、会撞、会说谎（ALAS 里 page_main_white 就引用了
 * 旧 UI 的同名按钮）。真正稳定的身份是「哪个文件的哪个变量」，所以 ID 取
 * sha 家族之外的确定性哈希：同一 (file, name) 无论算多少次、在哪台机器上都相同。
 */

#pragma once

#include <array>
#include <cstdint>
#include <map>
#include <string>

#include "maa_mcp/json.hpp"

namespace maa_mcp {

struct AssetEntry
{
    std::string id;
    std::string node;   ///< pipeline 节点名，供旧引用反查
    std::string file;   ///< 相对仓库根、正斜杠分隔，如 module/retire/assets.py
    std::string name;   ///< 文件内变量名，如 EQUIP_CONFIRM
    std::string module; ///< 仅供人读，不参与 ID 计算
    std::string kind = "template"; ///< template 有模板图，direct 是坐标直击
    int line = 0;
    std::string tmpl;   ///< 模板图相对路径
    std::array<int32_t, 4> roi { 0, 0, 0, 0 };
    std::string digest; ///< 模板内容指纹，用于发现图片被重新导出

    mjson::Value to_json() const;
    static bool from_json(const mjson::Value& value, AssetEntry& out, std::string& err);
};

class AssetRegistry
{
public:
    /// 资产 ID：纯函数，与转换顺序、机器、时间无关。
    static std::string asset_id(const std::string& file, const std::string& name);
    /// 页 ID：与资产同一套编码，前缀区分，避免落到同一个命名空间。
    static std::string page_id(const std::string& page);

    /// 从转换器产出的原始清单建表；给了 resource_root 就同时写入模板基线指纹。
    /// 返回 false 表示存在致命问题（源重复或 ID 碰撞）。
    bool build(const mjson::Value& manifest, std::string& report, const std::string& resource_root = {});

    bool save(const std::string& path, std::string& err) const;
    bool load(const std::string& path, std::string& err);

    const AssetEntry* find(const std::string& id) const;
    const AssetEntry* find_by_source(const std::string& file, const std::string& name) const;
    const AssetEntry* find_by_node(const std::string& node) const;
    std::size_t size() const { return entries_.size(); }

    /// 校验：roi 合法、模板存在、指纹齐全。不做命名层面的任何检查。
    bool verify(const std::string& resource_root, mjson::Value& report, std::string& err) const;

    /// 对账：把 pages/edges 里的每个引用逐个查表，报出落空与歧义。
    bool link(const mjson::Value& pages, const mjson::Value& edges, mjson::Value& report, std::string& err) const;

    /// 穷举准备：按 check_element 的定义文件取同文件资产；已声明的边排在前，名字只影响顺序。
    bool candidates(const mjson::Value& pages, const mjson::Value& edges, mjson::Value& out, std::string& err) const;

    /// 导出人读映射，供日志和调试把 ID 翻回名字。
    mjson::Value to_json() const;

private:
    std::map<std::string, AssetEntry> entries_;     ///< id -> entry
    std::map<std::string, std::string> by_source_;  ///< "file#name" -> id
    std::map<std::string, std::string> by_node_;    ///< 节点名 -> id，供旧引用反查
};

} // namespace maa_mcp
