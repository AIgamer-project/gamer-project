/**
 * @file emulator.hpp
 * @brief 模拟器实例查询、自启动与关闭。
 */

#pragma once

#include <string>
#include <vector>

#include "maa_mcp/json.hpp"

namespace maa_mcp {

struct EmulatorInfo
{
    std::string id;
    std::string provider;
    std::string name;
    int index = 0;
    bool process_started = false;
    bool android_started = false;
    bool adb_online = false;
    std::string adb_address;
    std::string adb_path;
    std::string main_wnd;

    mjson::Value to_json() const;
};

struct EmulatorConfig
{
    std::string mumu_manager;
    std::string mumu_adb;
    int default_index = 0;
};

/// MuMuManager.exe 所在目录的上一级，即 MuMu 安装根（extras.mumu.path）。
std::string mumu_root_from_manager(const std::string& manager);

class EmulatorManager
{
public:
    void configure(const EmulatorConfig& config);

    bool auto_detect(std::string& err);
    bool list(std::vector<EmulatorInfo>& out, std::string& err);
    bool start(const std::string& id, int timeout_ms, EmulatorInfo& out, std::string& err);
    bool stop(const std::string& id, std::string& err);
    bool ensure_online(const std::string& id, int timeout_ms, EmulatorInfo& out, std::string& err);

    const EmulatorConfig& config() const { return config_; }

private:
    static bool run_capture(
        const std::string& program,
        const std::vector<std::string>& args,
        std::string& output,
        std::string& err);

    bool info_all(mjson::Value& out, std::string& err);
    bool info_one(int index, mjson::Value& out, std::string& err);
    bool adb_online_addresses(std::vector<std::string>& out, std::string& err);
    bool connect_adb(const std::string& address, std::string& err);
    bool find(const std::string& id, EmulatorInfo& out, std::string& err);
    static int parse_index(const std::string& id, int default_index);

    EmulatorConfig config_;
};

} // namespace maa_mcp
