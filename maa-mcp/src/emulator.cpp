/**
 * @file emulator.cpp
 * @brief 模拟器实例查询、自启动与关闭（MuMu）。
 */

#include "maa_mcp/emulator.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <thread>

#ifdef _WIN32
#include <windows.h>
#else
#include <array>
#endif

namespace maa_mcp {
namespace {

bool file_exists(const std::string& path)
{
    if (path.empty()) {
        return false;
    }
    std::FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) {
        return false;
    }
    std::fclose(f);
    return true;
}

std::string env_or(const char* name, const std::string& fallback)
{
    const char* value = std::getenv(name);
    return value && *value ? value : fallback;
}

std::vector<std::string> split_lines(const std::string& text)
{
    std::vector<std::string> lines;
    std::string current;
    for (char c : text) {
        if (c == '\n') {
            if (!current.empty() && current.back() == '\r') {
                current.pop_back();
            }
            lines.push_back(current);
            current.clear();
        }
        else {
            current.push_back(c);
        }
    }
    if (!current.empty()) {
        lines.push_back(current);
    }
    return lines;
}

std::string first_token(const std::string& line)
{
    size_t begin = line.find_first_not_of(" \t");
    if (begin == std::string::npos) {
        return {};
    }
    size_t end = line.find_first_of(" \t", begin);
    return line.substr(begin, end == std::string::npos ? end : end - begin);
}

void fill_instance(EmulatorInfo& info, const mjson::Value& value)
{
    if (const mjson::Value* name = value.find("name")) {
        info.name = name->as_string(info.name);
    }
    if (const mjson::Value* started = value.find("is_android_started")) {
        info.android_started = started->as_bool();
    }
    if (const mjson::Value* started = value.find("is_process_started")) {
        info.process_started = started->as_bool();
    }
    if (const mjson::Value* wnd = value.find("main_wnd")) {
        info.main_wnd = wnd->as_string(info.main_wnd);
    }
    if (const mjson::Value* host = value.find("adb_host_ip")) {
        const mjson::Value* port = value.find("adb_port");
        if (host->is_string() && port && port->is_number() && port->as_int() > 0) {
            info.adb_address = host->as_string() + ":" + std::to_string(port->as_int());
        }
    }
}

} // namespace

mjson::Value EmulatorInfo::to_json() const
{
    mjson::Value out = mjson::Value::object();
    out.set("id", id);
    out.set("provider", provider);
    out.set("name", name);
    out.set("index", index);
    out.set("process_started", process_started);
    out.set("android_started", android_started);
    out.set("adb_online", adb_online);
    out.set("adb_address", adb_address);
    out.set("adb_path", adb_path);
    out.set("main_wnd", main_wnd);
    return out;
}

void EmulatorManager::configure(const EmulatorConfig& config)
{
    config_ = config;
}

bool EmulatorManager::run_capture(
    const std::string& program,
    const std::vector<std::string>& args,
    std::string& output,
    std::string& err)
{
    if (program.empty() || !file_exists(program)) {
        err = "executable not found: " + program;
        return false;
    }

    output.clear();

#ifdef _WIN32
    std::string command = "\"" + program + "\"";
    for (const auto& arg : args) {
        command += " \"" + arg + "\"";
    }

    SECURITY_ATTRIBUTES sa {};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;
    HANDLE read_handle = nullptr;
    HANDLE write_handle = nullptr;
    if (!CreatePipe(&read_handle, &write_handle, &sa, 0)) {
        err = "CreatePipe failed";
        return false;
    }
    SetHandleInformation(read_handle, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOA startup {};
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    startup.hStdOutput = write_handle;
    startup.hStdError = write_handle;
    startup.wShowWindow = SW_HIDE;

    PROCESS_INFORMATION process {};
    std::vector<char> command_line(command.begin(), command.end());
    command_line.push_back('\0');

    BOOL created = CreateProcessA(
        program.c_str(),
        command_line.data(),
        nullptr,
        nullptr,
        TRUE,
        0,
        nullptr,
        nullptr,
        &startup,
        &process);
    CloseHandle(write_handle);
    if (!created) {
        CloseHandle(read_handle);
        err = "CreateProcess failed for " + program;
        return false;
    }

    char buffer[4096];
    DWORD read = 0;
    while (ReadFile(read_handle, buffer, sizeof(buffer), &read, nullptr) && read > 0) {
        output.append(buffer, read);
    }
    WaitForSingleObject(process.hProcess, 60000);

    DWORD code = 0;
    GetExitCodeProcess(process.hProcess, &code);
    CloseHandle(process.hProcess);
    CloseHandle(process.hThread);
    CloseHandle(read_handle);

    if (code != 0) {
        err = program + " exited with code " + std::to_string(code) + ": " + output;
        return false;
    }
    return true;
#else
    std::string command = "\"" + program + "\"";
    for (const auto& arg : args) {
        command += " \"" + arg + "\"";
    }
    std::FILE* pipe = popen(command.c_str(), "r");
    if (!pipe) {
        err = "popen failed";
        return false;
    }
    char buffer[4096];
    size_t read = 0;
    while ((read = std::fread(buffer, 1, sizeof(buffer), pipe)) > 0) {
        output.append(buffer, read);
    }
    int code = pclose(pipe);
    if (code != 0) {
        err = program + " exited with code " + std::to_string(code);
        return false;
    }
    return true;
#endif
}

std::string mumu_root_from_manager(const std::string& manager)
{
    if (manager.empty()) {
        return {};
    }
    std::string path = manager;
    for (char& c : path) {
        if (c == '\\') {
            c = '/';
        }
    }
    const size_t slash = path.find_last_of('/');
    if (slash == std::string::npos) {
        return {};
    }
    path = path.substr(0, slash); // .../nx_main
    const size_t parent = path.find_last_of('/');
    if (parent == std::string::npos) {
        return {};
    }
    return path.substr(0, parent); // .../MuMuPlayer
}

bool EmulatorManager::auto_detect(std::string& err)
{
    if (config_.mumu_manager.empty()) {
        config_.mumu_manager = env_or("MUMU_MANAGER", {});
    }
    if (config_.mumu_adb.empty()) {
        config_.mumu_adb = env_or("MUMU_ADB", {});
    }

    const std::vector<std::string> candidates = {
        "F:/app/game/mumu/MuMuPlayer/nx_main",
        "C:/Program Files/Netease/MuMuPlayer/nx_main",
        "C:/Program Files/MuMuPlayer/nx_main",
        "D:/Program Files/Netease/MuMuPlayer/nx_main",
    };

    for (const auto& dir : candidates) {
        std::string manager = dir + "/MuMuManager.exe";
        if (config_.mumu_manager.empty() && file_exists(manager)) {
            config_.mumu_manager = manager;
        }
        if (config_.mumu_adb.empty() && file_exists(dir + "/adb.exe")) {
            config_.mumu_adb = dir + "/adb.exe";
        }
    }

    if (config_.mumu_manager.empty()) {
        err = "MuMuManager.exe not found; set --mumu-manager or MUMU_MANAGER";
        return false;
    }
    if (config_.mumu_adb.empty()) {
        err = "adb.exe not found; set --mumu-adb or MUMU_ADB";
        return false;
    }
    return true;
}

bool EmulatorManager::info_all(mjson::Value& out, std::string& err)
{
    std::string text;
    if (!run_capture(config_.mumu_manager, { "info", "-v", "all" }, text, err)) {
        return false;
    }
    std::string parse_err;
    if (!mjson::Value::parse(text, out, parse_err) || !out.is_object()) {
        err = "cannot parse emulator list: " + parse_err;
        return false;
    }
    return true;
}

bool EmulatorManager::info_one(int index, mjson::Value& out, std::string& err)
{
    std::string text;
    if (!run_capture(config_.mumu_manager, { "info", "-v", std::to_string(index) }, text, err)) {
        return false;
    }
    std::string parse_err;
    if (!mjson::Value::parse(text, out, parse_err) || !out.is_object()) {
        err = "cannot parse emulator info: " + parse_err;
        return false;
    }
    return true;
}

bool EmulatorManager::adb_online_addresses(std::vector<std::string>& out, std::string& err)
{
    std::string text;
    if (!run_capture(config_.mumu_adb, { "devices" }, text, err)) {
        return false;
    }
    for (const auto& line : split_lines(text)) {
        std::string address = first_token(line);
        if (address.empty() || address.rfind("List", 0) == 0) {
            continue;
        }
        size_t gap = line.find_first_of(" \t", line.find_first_not_of(" \t"));
        if (gap == std::string::npos) {
            continue;
        }
        size_t state = line.find_first_not_of(" \t", gap);
        if (state != std::string::npos && line.compare(state, 6, "device") == 0) {
            out.push_back(address);
        }
    }
    return true;
}

bool EmulatorManager::connect_adb(const std::string& address, std::string& err)
{
    if (address.empty()) {
        err = "emulator has no adb address yet";
        return false;
    }
    std::string output;
    if (!run_capture(config_.mumu_adb, { "connect", address }, output, err)) {
        return false;
    }
    if (output.find("connected to") == std::string::npos &&
        output.find("already connected") == std::string::npos) {
        err = "adb connect failed: " + output;
        return false;
    }
    return true;
}

int EmulatorManager::parse_index(const std::string& id, int default_index)
{
    if (id.empty()) {
        return default_index;
    }
    std::string digits = id;
    size_t colon = id.rfind(':');
    if (colon != std::string::npos) {
        digits = id.substr(colon + 1);
    }
    if (digits.empty() || digits.find_first_not_of("0123456789") != std::string::npos) {
        return default_index;
    }
    return std::atoi(digits.c_str());
}

bool EmulatorManager::list(std::vector<EmulatorInfo>& out, std::string& err)
{
    if (!auto_detect(err)) {
        return false;
    }

    mjson::Value instances;
    if (!info_all(instances, err)) {
        return false;
    }

    std::vector<std::string> online;
    std::string adb_err;
    if (!adb_online_addresses(online, adb_err)) {
        online.clear();
    }

    out.clear();
    for (const auto& member : instances.members()) {
        EmulatorInfo info;
        info.index = parse_index(member.first, -1);
        if (info.index < 0) {
            continue;
        }
        info.provider = "mumu";
        info.id = "mumu:" + std::to_string(info.index);
        info.adb_path = config_.mumu_adb;
        fill_instance(info, member.second);

        mjson::Value detail;
        std::string detail_err;
        if (info_one(info.index, detail, detail_err)) {
            fill_instance(info, detail);
        }

        if (!info.adb_address.empty()) {
            info.adb_online =
                std::find(online.begin(), online.end(), info.adb_address) != online.end();
        }
        out.push_back(info);
    }
    return true;
}

bool EmulatorManager::find(const std::string& id, EmulatorInfo& out, std::string& err)
{
    std::vector<EmulatorInfo> all;
    if (!list(all, err)) {
        return false;
    }
    int wanted = parse_index(id, config_.default_index);
    for (const auto& item : all) {
        if (item.index == wanted) {
            out = item;
            return true;
        }
    }
    err = "emulator instance not found: " + (id.empty() ? std::to_string(wanted) : id);
    return false;
}

bool EmulatorManager::start(const std::string& id, int timeout_ms, EmulatorInfo& out, std::string& err)
{
    if (!auto_detect(err)) {
        return false;
    }
    int index = parse_index(id, config_.default_index);
    if (timeout_ms <= 0) {
        timeout_ms = 120000;
    }

    std::string launch_output;
    if (!run_capture(config_.mumu_manager, { "control", "-v", std::to_string(index), "launch" }, launch_output, err)) {
        return false;
    }

    auto begin = std::chrono::steady_clock::now();
    while (true) {
        mjson::Value detail;
        std::string detail_err;
        if (info_one(index, detail, detail_err)) {
            out = EmulatorInfo {};
            out.index = index;
            out.provider = "mumu";
            out.id = "mumu:" + std::to_string(index);
            out.adb_path = config_.mumu_adb;
            fill_instance(out, detail);
            if (out.android_started && !out.adb_address.empty()) {
                break;
            }
        }

        auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                           std::chrono::steady_clock::now() - begin)
                           .count();
        if (elapsed >= timeout_ms) {
            err = "emulator did not become ready within " + std::to_string(elapsed) + " ms";
            return false;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(2000));
    }

    if (!connect_adb(out.adb_address, err)) {
        return false;
    }
    out.adb_online = true;
    return true;
}

bool EmulatorManager::stop(const std::string& id, std::string& err)
{
    if (!auto_detect(err)) {
        return false;
    }
    int index = parse_index(id, config_.default_index);
    std::string output;
    if (!run_capture(config_.mumu_manager, { "control", "-v", std::to_string(index), "shutdown" }, output, err)) {
        return false;
    }

    auto begin = std::chrono::steady_clock::now();
    while (std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now() - begin)
               .count() < 20000) {
        mjson::Value detail;
        std::string detail_err;
        if (!info_one(index, detail, detail_err)) {
            break;
        }
        const mjson::Value* started = detail.find("is_android_started");
        if (!started || !started->as_bool()) {
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1000));
    }
    return true;
}

bool EmulatorManager::ensure_online(
    const std::string& id,
    int timeout_ms,
    EmulatorInfo& out,
    std::string& err)
{
    EmulatorInfo current;
    if (!find(id, current, err)) {
        return false;
    }
    if (current.android_started && current.adb_online) {
        out = current;
        return true;
    }
    if (current.android_started && !current.adb_address.empty()) {
        if (connect_adb(current.adb_address, err)) {
            out = current;
            out.adb_online = true;
            return true;
        }
    }
    return start(id, timeout_ms, out, err);
}

} // namespace maa_mcp
