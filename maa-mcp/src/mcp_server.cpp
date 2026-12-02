/**
 * @file mcp_server.cpp
 * @brief MCP protocol dispatch (initialize / tools/list / tools/call).
 */

#include "maa_mcp/mcp_server.hpp"

#include <algorithm>

namespace mcp {

namespace {

constexpr const char* kServerName = "maa-mcp-server";
constexpr const char* kServerVersion = "0.1.0";
constexpr const char* kDefaultProtocolVersion = "2024-11-05";

mjson::Value ok_result()
{
    return mjson::Value::object();
}

} // namespace

void Server::add_tool(
    const std::string& name,
    const std::string& description,
    mjson::Value schema,
    ToolHandler handler)
{
    Tool tool;
    tool.name = name;
    tool.description = description;
    tool.schema = std::move(schema);
    tool.handler = std::move(handler);

    for (auto& existing : tools_) {
        if (existing.name == name) {
            existing = std::move(tool);
            return;
        }
    }
    tools_.push_back(std::move(tool));
}

mjson::Value Server::make_result(const mjson::Value& id, const mjson::Value& result)
{
    mjson::Value response = mjson::Value::object();
    response.set("jsonrpc", "2.0");
    response.set("id", id);
    response.set("result", result);
    return response;
}

mjson::Value Server::make_error(const mjson::Value& id, int code, const std::string& message)
{
    mjson::Value error = mjson::Value::object();
    error.set("code", code);
    error.set("message", message);

    mjson::Value response = mjson::Value::object();
    response.set("jsonrpc", "2.0");
    response.set("id", id);
    response.set("error", error);
    return response;
}

mjson::Value Server::tools_list()
{
    mjson::Value list = mjson::Value::array();
    for (const auto& tool : tools_) {
        if (filter_ && !filter_(tool.name)) {
            continue;                     // 未挂载框架时，依赖框架的工具不出现
        }
        mjson::Value item = mjson::Value::object();
        item.set("name", tool.name);
        item.set("description", tool.description);
        item.set("inputSchema", tool.schema);
        list.push_back(item);
    }

    mjson::Value result = mjson::Value::object();
    result.set("tools", list);
    return result;
}

mjson::Value Server::call_tool(const mjson::Value& params)
{
    const mjson::Value* name_value = params.find("name");
    std::string name = name_value ? name_value->as_string() : "";

    const Tool* tool = nullptr;
    for (const auto& candidate : tools_) {
        if (candidate.name == name) {
            tool = &candidate;
            break;
        }
    }

    mjson::Value content = mjson::Value::array();

    if (!tool) {
        mjson::Value text = mjson::Value::object();
        text.set("type", "text");
        text.set("text", "unknown tool: " + name);
        content.push_back(text);

        mjson::Value result = mjson::Value::object();
        result.set("content", content);
        result.set("isError", true);
        return result;
    }

    mjson::Value args = mjson::Value::object();
    if (const mjson::Value* arguments = params.find("arguments")) {
        if (arguments->is_object()) {
            args = *arguments;
        }
    }

    std::string err;
    mjson::Value payload = tool->handler(args, err);

    mjson::Value text = mjson::Value::object();
    text.set("type", "text");
    if (!err.empty()) {
        text.set("text", "error: " + err);
        content.push_back(text);

        mjson::Value result = mjson::Value::object();
        result.set("content", content);
        result.set("isError", true);
        return result;
    }

    std::string image_base64;
    if (const mjson::Value* image = payload.find("image_base64")) {
        image_base64 = image->as_string();
    }

    mjson::Value printable = payload;
    if (printable.find("image_base64")) {
        mjson::Value copy = mjson::Value::object();
        for (const auto& member : printable.members()) {
            if (member.first != "image_base64") {
                copy.set(member.first, member.second);
            }
        }
        printable = copy;
    }

    text.set("text", printable.dump());
    content.push_back(text);

    if (!image_base64.empty()) {
        mjson::Value image = mjson::Value::object();
        image.set("type", "image");
        image.set("data", image_base64);
        image.set("mimeType", "image/png");
        content.push_back(image);
    }

    mjson::Value result = mjson::Value::object();
    result.set("content", content);
    result.set("isError", false);
    return result;
}

std::string Server::handle_line(const std::string& line)
{
    if (line.empty()) {
        return {};
    }

    mjson::Value request;
    std::string parse_err;
    if (!mjson::Value::parse(line, request, parse_err)) {
        return make_error(mjson::Value(), -32700, "parse error: " + parse_err).dump();
    }

    const mjson::Value* id = request.find("id");
    const mjson::Value* method_value = request.find("method");
    std::string method = method_value ? method_value->as_string() : "";

    if (id == nullptr) {
        // notification, no response
        return {};
    }

    mjson::Value id_value = *id;
    mjson::Value params = mjson::Value::object();
    if (const mjson::Value* params_value = request.find("params")) {
        params = *params_value;
    }

    if (method == "initialize") {
        std::string protocol_version = kDefaultProtocolVersion;
        if (const mjson::Value* requested = params.find("protocolVersion")) {
            protocol_version = requested->as_string(protocol_version);
        }

        mjson::Value capabilities = mjson::Value::object();
        mjson::Value tools_capability = mjson::Value::object();
        tools_capability.set("listChanged", false);
        capabilities.set("tools", tools_capability);

        mjson::Value server_info = mjson::Value::object();
        server_info.set("name", kServerName);
        server_info.set("version", kServerVersion);

        mjson::Value result = mjson::Value::object();
        result.set("protocolVersion", protocol_version);
        result.set("capabilities", capabilities);
        result.set("serverInfo", server_info);
        result.set("instructions", "Drive MaaFramework tasks: connect a device, run pipelines, inspect the screen.");
        return make_result(id_value, result).dump();
    }

    if (method == "ping") {
        return make_result(id_value, ok_result()).dump();
    }

    if (method == "tools/list") {
        return make_result(id_value, tools_list()).dump();
    }

    if (method == "tools/call") {
        return make_result(id_value, call_tool(params)).dump();
    }

    if (method == "resources/list") {
        mjson::Value result = mjson::Value::object();
        result.set("resources", mjson::Value::array());
        return make_result(id_value, result).dump();
    }

    if (method == "prompts/list") {
        mjson::Value result = mjson::Value::object();
        result.set("prompts", mjson::Value::array());
        return make_result(id_value, result).dump();
    }

    return make_error(id_value, -32601, "method not found: " + method).dump();
}

} // namespace mcp
