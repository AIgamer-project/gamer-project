/**
 * @file mcp_server.hpp
 * @brief Minimal MCP (Model Context Protocol) server over stdio JSON-RPC.
 */

#pragma once

#include <functional>
#include <map>
#include <string>
#include <vector>

#include "maa_mcp/json.hpp"

namespace mcp {

/// Tool handler: takes the tool arguments and returns the payload, or sets err.
using ToolHandler = std::function<mjson::Value(const mjson::Value& args, std::string& err)>;

struct Tool
{
    std::string name;
    std::string description;
    mjson::Value schema;
    ToolHandler handler;
};

class Server
{
public:
    void add_tool(const std::string& name, const std::string& description, mjson::Value schema, ToolHandler handler);

    /// 工具可见性过滤：返回 false 的工具不出现在 tools/list（未挂载框架时隐藏 maa_*）。
    void set_tool_filter(std::function<bool(const std::string&)> filter) { filter_ = std::move(filter); }

    /// Handle one raw JSON-RPC line, return the raw response line (empty for notifications).
    std::string handle_line(const std::string& line);

private:
    mjson::Value make_result(const mjson::Value& id, const mjson::Value& result);
    mjson::Value make_error(const mjson::Value& id, int code, const std::string& message);
    mjson::Value call_tool(const mjson::Value& params);
    mjson::Value tools_list();

    std::vector<Tool> tools_;
    std::function<bool(const std::string&)> filter_;
};

} // namespace mcp
