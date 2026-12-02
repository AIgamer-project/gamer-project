/**
 * @file main.cpp
 * @brief Entry point of the MaaFramework MCP server (stdio transport).
 */

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <memory>
#include <string>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#else
#include <unistd.h>
#endif

#include "maa_mcp/maa_api.hpp"
#include "maa_mcp/mcp_server.hpp"
#include "maa_mcp/emulator.hpp"
#include "maa_mcp/asset_pipeline.hpp"
#include "maa_mcp/asset_registry.hpp"
#include "maa_mcp/progressive.hpp"
#include "maa_mcp/discovery.hpp"

std::shared_ptr<maa::Progressive> register_maa_tools(
    mcp::Server& server,
    maa::Session& session,
    maa_mcp::EmulatorManager& emulators,
    maa_mcp::AssetPipeline& assets,
    int64_t cache_ttl_ms = 600000,
    const std::vector<std::string>& dismiss_nodes = {},
    int max_dismiss_per_step = 3);

namespace {

void print_help()
{
    std::fputs(
        "maa_mcp_server - MaaFramework MCP server (stdio JSON-RPC)\n"
        "\n"
        "Options:\n"
        "  --config <file>         JSON config file (see config/mcp.example.json)\n"
        "  --framework-dir <dir>   directory containing MaaFramework.dll (default: executable dir)\n"
        "  --resource <dir>        resource bundle directory, auto connect when given\n"
        "  --controller <type>     adb | win32 | dbg (default: adb)\n"
        "  --device <value>        adb address / win32 hwnd / dbg image directory\n"
        "  --adb-path <path>       adb executable path\n"
        "  --image-dir <dir>       directory for saved screenshots (default: maa_screenshots)\n"
        "  --mumu-manager <path>   MuMuManager.exe path\n"
        "  --mumu-adb <path>       MuMu adb.exe path\n"
        "  --asset-root <dir>      resource root for generated image/ and pipeline/ (default: connected resource)\n"
        "  --emulator-index <n>    default emulator instance index (default: 0)\n"
        "  --auto-start            start the default emulator before auto connecting\n"
        "  --help                  show this message\n",
        stderr);
}

bool load_config(const std::string& path, mjson::Value& out, std::string& err)
{
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        err = "cannot open config: " + path;
        return false;
    }
    std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    return mjson::Value::parse(text, out, err);
}

std::string config_string(const mjson::Value& cfg, const char* key)
{
    const mjson::Value* value = cfg.find(key);
    return value && value->is_string() ? value->as_string() : std::string();
}

/**
 * @brief 构建期命令：资产表与设备、框架都无关，跑完即退，不走 MCP 协议。
 */
int run_assets_command(
    const std::string& action,
    const std::string& manifest_path,
    const std::string& out_path,
    const std::string& resource,
    const std::string& graph_dir)
{
    std::string err;
    maa_mcp::AssetRegistry registry;
    bool ok = true;

    // build 写基线，其余动作读已有表。这样 verify 才能发现模板图被重新导出。
    if (action == "build") {
        if (manifest_path.empty()) {
            std::fprintf(stderr, "[assets] --manifest is required for build\n");
            return 1;
        }
        std::ifstream file(manifest_path, std::ios::binary);
        if (!file) {
            std::fprintf(stderr, "[assets] cannot read %s\n", manifest_path.c_str());
            return 1;
        }
        const std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());

        mjson::Value manifest;
        if (!mjson::Value::parse(text, manifest, err)) {
            std::fprintf(stderr, "[assets] %s: %s\n", manifest_path.c_str(), err.c_str());
            return 1;
        }

        std::string report;
        ok = registry.build(manifest, report, resource);
        std::fputs(report.c_str(), stderr);
        if (!ok) {
            return 2;
        }
        if (!registry.save(out_path, err)) {
            std::fprintf(stderr, "[assets] %s\n", err.c_str());
            return 1;
        }
        std::printf("%s\n", out_path.c_str());
    }
    else {
        if (!registry.load(out_path, err)) {
            std::fprintf(stderr, "[assets] %s\n", err.c_str());
            return 1;
        }

        if (action == "lookup") {
            std::fputs(registry.to_json().dump().c_str(), stdout);
            std::fputc('\n', stdout);
            return 0;
        }
        if (action == "verify") {
            mjson::Value issues;
            ok = registry.verify(resource, issues, err);
            std::fputs(issues.dump().c_str(), stdout);
            std::fputc('\n', stdout);
            std::fprintf(stderr, "[assets] %s\n", err.c_str());
        }
        else if (action == "candidates") {
            const std::string dir = graph_dir.empty() ? "maa-alas/graph" : graph_dir;
            mjson::Value pages;
            mjson::Value edges;
            std::string text_buf;
            for (const auto& [name, out] : { std::pair<std::string, mjson::Value*>("pages.json", &pages),
                                             std::pair<std::string, mjson::Value*>("edges.json", &edges) }) {
                const std::string path = dir + "/" + name;
                std::ifstream in(path, std::ios::binary);
                if (!in) {
                    std::fprintf(stderr, "[assets] cannot read %s\n", path.c_str());
                    return 1;
                }
                text_buf.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
                if (!mjson::Value::parse(text_buf, *out, err)) {
                    std::fprintf(stderr, "[assets] %s: %s\n", path.c_str(), err.c_str());
                    return 1;
                }
            }
            mjson::Value result;
            ok = registry.candidates(pages, edges, result, err);
            std::fputs(result.dump().c_str(), stdout);
            std::fputc('\n', stdout);
            std::fprintf(stderr, "[assets] %s\n", err.c_str());
        }
        else if (action == "link") {
            const std::string dir = graph_dir.empty() ? "maa-alas/graph" : graph_dir;
            mjson::Value pages;
            mjson::Value edges;
            std::string text_buf;
            for (const auto& [name, out] : { std::pair<std::string, mjson::Value*>("pages.json", &pages),
                                             std::pair<std::string, mjson::Value*>("edges.json", &edges) }) {
                const std::string path = dir + "/" + name;
                std::ifstream in(path, std::ios::binary);
                if (!in) {
                    std::fprintf(stderr, "[assets] cannot read %s\n", path.c_str());
                    return 1;
                }
                text_buf.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
                if (!mjson::Value::parse(text_buf, *out, err)) {
                    std::fprintf(stderr, "[assets] %s: %s\n", path.c_str(), err.c_str());
                    return 1;
                }
            }

            mjson::Value refs;
            ok = registry.link(pages, edges, refs, err);
            std::fputs(refs.dump().c_str(), stdout);
            std::fputc('\n', stdout);
            std::fprintf(stderr, "[assets] %s\n", err.c_str());
        }
        else {
            std::fprintf(stderr, "[assets] unknown action: %s\n", action.c_str());
            return 1;
        }
    }

    std::fprintf(stderr, "[assets] %s: %zu entries\n", action.c_str(), registry.size());
    return ok ? 0 : 2;
}

} // namespace

int main(int argc, char** argv)
{
    std::string config_path;
    for (int i = 1; i + 1 < argc; i++) {
        if (std::string(argv[i]) == "--config") {
            config_path = argv[i + 1];
            break;
        }
    }

    std::string framework_dir;
    std::string resource_path;
    std::string controller = "adb";
    std::string device;
    std::string adb_path;
    std::string image_dir;
    std::string mumu_manager;
    std::string mumu_adb;
    std::string asset_root;
    int emulator_index = 0;
    bool auto_start = false;
    int64_t cache_ttl_ms = 600000;
    std::vector<std::string> dismiss_nodes; // optional recovery.dismiss_nodes allow-list (empty = off)
    int max_dismiss_per_step = 3;           // optional recovery.max_dismiss_per_step (M30 step guard)
    // JIT-9 guard: defaults are BOTH true (absence of config == verify + restore).
    bool guard_verify_on_exit = true;
    bool guard_restore_on_exit = true;
    std::string assets_action;
    std::string assets_manifest;
    std::string assets_out;
    std::string assets_graph;
    std::string nav_from;
    std::string nav_to;

    if (!config_path.empty()) {
        mjson::Value cfg;
        std::string err;
        if (!load_config(config_path, cfg, err)) {
            std::fprintf(stderr, "[maa-mcp] %s\n", err.c_str());
            return 1;
        }
        framework_dir = config_string(cfg, "framework_dir");
        resource_path = config_string(cfg, "resource");
        controller = config_string(cfg, "controller").empty() ? "adb" : config_string(cfg, "controller");
        device = config_string(cfg, "device");
        adb_path = config_string(cfg, "adb_path");
        image_dir = config_string(cfg, "image_dir");
        asset_root = config_string(cfg, "asset_root");
        if (const mjson::Value* flag = cfg.find("auto_start")) {
            auto_start = flag->as_bool();
        }
        if (const mjson::Value* emu = cfg.find("emulator")) {
            if (emu->is_object()) {
                mumu_manager = config_string(*emu, "mumu_manager");
                mumu_adb = config_string(*emu, "mumu_adb");
                if (const mjson::Value* index = emu->find("default_index")) {
                    emulator_index = index->as_int(0);
                }
            }
        }
        if (const mjson::Value* ttl = cfg.find("cache_ttl_ms")) {
            if (ttl->is_number()) {
                cache_ttl_ms = ttl->as_int(600000);
            }
        }
        // Optional modal-close allow-list for PAGE_UNKNOWN recovery. ONLY names
        // explicitly listed here can ever be dismissed; code ships no default
        // node name. An absent/empty list keeps the recovery primitive-only.
        if (const mjson::Value* recovery = cfg.find("recovery")) {
            if (recovery->is_object()) {
                if (const mjson::Value* list = recovery->find("dismiss_nodes")) {
                    if (list->is_array()) {
                        for (const mjson::Value& item : list->items()) {
                            if (item.is_string()) {
                                dismiss_nodes.push_back(item.as_string());
                            }
                        }
                    }
                }
                // M30: per-step bound for the config-gated step pre-guard.
                // Absent -> default 3 (same hard bound as M27 recovery).
                if (const mjson::Value* bound = recovery->find("max_dismiss_per_step")) {
                    if (bound->is_number()) {
                        max_dismiss_per_step = bound->as_int(3);
                    }
                }
            }
        }
        // JIT-9 guard: sibling of `recovery`. Defaults (declared above) are
        // true/true, so an absent `guard` block still verifies + restores.
        // `restore_on_exit` only affects missing/corrupt; drifted is NEVER
        // overwritten by guard_save (see progressive.cpp).
        if (const mjson::Value* guard_cfg = cfg.find("guard")) {
            if (guard_cfg->is_object()) {
                if (const mjson::Value* v = guard_cfg->find("verify_on_exit")) {
                    if (v->is_bool()) {
                        guard_verify_on_exit = v->as_bool();
                    }
                    else if (v->is_number()) {
                        guard_verify_on_exit = v->as_int() != 0;
                    }
                }
                if (const mjson::Value* v = guard_cfg->find("restore_on_exit")) {
                    if (v->is_bool()) {
                        guard_restore_on_exit = v->as_bool();
                    }
                    else if (v->is_number()) {
                        guard_restore_on_exit = v->as_int() != 0;
                    }
                }
            }
        }
    }

    for (int i = 1; i < argc; i++) {
        std::string arg = argv[i];
        auto next = [&](std::string& target) {
            if (i + 1 < argc) {
                target = argv[++i];
            }
        };

        if (arg == "--config") {
            next(config_path);
        }
        else if (arg == "--framework-dir") {
            next(framework_dir);
        }
        else if (arg == "--resource") {
            next(resource_path);
        }
        else if (arg == "--controller") {
            next(controller);
        }
        else if (arg == "--device") {
            next(device);
        }
        else if (arg == "--adb-path") {
            next(adb_path);
        }
        else if (arg == "--image-dir") {
            next(image_dir);
        }
        else if (arg == "--mumu-manager") {
            next(mumu_manager);
        }
        else if (arg == "--mumu-adb") {
            next(mumu_adb);
        }
        else if (arg == "--asset-root") {
            next(asset_root);
        }
        else if (arg == "--emulator-index") {
            std::string value;
            next(value);
            if (!value.empty()) {
                emulator_index = std::atoi(value.c_str());
            }
        }
        else if (arg == "--auto-start") {
            auto_start = true;
        }
        else if (arg == "--assets") {
            next(assets_action);
        }
        else if (arg == "--manifest") {
            next(assets_manifest);
        }
        else if (arg == "--assets-out") {
            next(assets_out);
        }
        else if (arg == "--graph") {
            next(assets_graph);
        }
        else if (arg == "--nav-from") {
            next(nav_from);
        }
        else if (arg == "--nav-to") {
            next(nav_to);
        }
        else if (arg == "--help" || arg == "-h") {
            print_help();
            return 0;
        }
    }

    if (!nav_from.empty() && !nav_to.empty()) {
        maa::Session session;
        maa::Progressive progressive(session);
        if (!assets_graph.empty()) {
            progressive.set_graph_dir(assets_graph);
        }
        mjson::Value out;
        std::string err;
        if (!progressive.nav_check(nav_from, nav_to, out, err)) {
            std::fprintf(stderr, "[nav] %s\n", err.c_str());
            return 1;
        }
        std::fputs(out.dump().c_str(), stdout);
        std::fputc('\n', stdout);
        return 0;
    }

    // 资产表是构建期产物，不依赖框架和设备，跑完直接退出
    if (!assets_action.empty()) {
        if (assets_out.empty()) {
            assets_out = resource_path.empty() ? "assets.json" : resource_path + "/assets.json";
        }
        return run_assets_command(assets_action, assets_manifest, assets_out, resource_path, assets_graph);
    }

    // 运行时路径机械发现：framework_dir 为空，或它指向的目录里没有 MaaFramework.dll
    // 时，交给 maa::discovery::discover 逐条探测固定候选并回填，避免「当成 exe
    // 目录」那样缺 dll 时静默失败。显式给出的合法值（目录里确有 dll）不会触发发现，
    // 优先级最高、原样生效。
    {
        std::error_code dll_ec;
        const bool framework_has_dll =
            !framework_dir.empty()
            && std::filesystem::exists(
                std::filesystem::path(framework_dir) / "MaaFramework.dll", dll_ec);

        if (framework_dir.empty() || !framework_has_dll) {
            std::error_code cwd_ec;
            const std::filesystem::path root = std::filesystem::current_path(cwd_ec);
            const std::string repo_root = cwd_ec ? std::string() : root.string();

            const maa::discovery::Paths found = maa::discovery::discover(
                repo_root, framework_dir, mumu_manager, mumu_adb, image_dir);

            // 进到这里说明 framework_dir 为空或不含 dll，用发现结果覆盖；其余字段
            // 仅在为空时回填，保留 config / 命令行里的显式值。
            framework_dir = found.framework_dir;
            if (mumu_manager.empty()) {
                mumu_manager = found.emulator_manager;
            }
            if (mumu_adb.empty()) {
                mumu_adb = found.emulator_adb;
            }
            if (image_dir.empty()) {
                image_dir = found.image_dir;
            }

            // stdout 是 JSON-RPC 通道，诊断只走 stderr，绝不污染。
            std::fprintf(stderr, "[maa-mcp] discovery: %s\n", found.note.c_str());
            if (framework_dir.empty()) {
                std::fprintf(stderr,
                    "[maa-mcp] discovery: framework NOT FOUND; set --framework-dir, "
                    "MAA_FRAMEWORK_DIR, or put MaaFramework.dll under <repo>/runtime/bin\n");
            }
        }
    }

    if (image_dir.empty()) {
        image_dir = "maa_screenshots";
    }

    maa_mcp::EmulatorConfig emulator_config;
    emulator_config.mumu_manager = mumu_manager;
    emulator_config.mumu_adb = mumu_adb;
    emulator_config.default_index = emulator_index;

    maa_mcp::EmulatorManager emulators;
    emulators.configure(emulator_config);
    std::string emulator_err;
    if (!emulators.auto_detect(emulator_err)) {
        std::fprintf(stderr, "[maa-mcp] emulator support disabled: %s\n", emulator_err.c_str());
    }

    maa::Session session;
    session.set_image_dir(image_dir);

    std::string err;
    if (!session.load(framework_dir, err)) {
        // 框架是可拆的：这里不能退出，否则"热插拔"就不成立。
        // 以"无框架"模式继续服务，agent 只会看到管理类工具；
        // 之后用 maa_attach_framework 挂载，maa_* 才会出现在 tools/list。
        std::fprintf(stderr, "[maa-mcp] framework NOT attached: %s\n", err.c_str());
        std::fprintf(stderr, "[maa-mcp] running in framework-less mode; "
                             "call maa_attach_framework to attach\n");
    }

    maa_mcp::AssetPipeline assets;
    if (!asset_root.empty()) {
        std::string asset_err;
        if (!assets.set_root(asset_root, asset_err)) {
            std::fprintf(stderr, "[maa-mcp] asset library disabled: %s\n", asset_err.c_str());
        }
    }

    mcp::Server server;
    std::shared_ptr<maa::Progressive> progressive =
        register_maa_tools(server, session, emulators, assets, cache_ttl_ms, dismiss_nodes,
                           max_dismiss_per_step);

    // 始终可见的管理/设备发现类工具；其余 maa_* 仅在框架挂载后出现。
    // 这就是 agent 的"后知后觉"：它不需要知道框架在不在，重拉 tools/list 即可。
    server.set_tool_filter([&session](const std::string& name) {
        if (name == "maa_attach_framework" || name == "maa_detach_framework" ||
            name == "maa_list_adb_devices" || name == "maa_list_emulators" ||
            name == "maa_list_windows" || name == "maa_status") {
            return true;
        }
        return session.loaded();
    });

    if (!resource_path.empty()) {
        if (auto_start && controller == "adb") {
            maa_mcp::EmulatorInfo info;
            if (!emulators.ensure_online("", 120000, info, err)) {
                std::fprintf(stderr, "[maa-mcp] auto start failed: %s\n", err.c_str());
            }
            else {
                if (device.empty()) {
                    device = info.adb_address;
                }
                if (adb_path.empty()) {
                    adb_path = info.adb_path;
                }
            }
        }

        maa::ConnectArgs args;
        args.controller = controller;
        args.device = device;
        args.resource_path = resource_path;
        args.adb_path = adb_path;
        args.image_dir = image_dir;
        args.mumu_path = maa_mcp::mumu_root_from_manager(emulators.config().mumu_manager);
        args.mumu_index = emulator_index;

        mjson::Value out;
        if (!session.connect(args, out, err)) {
            std::fprintf(stderr, "[maa-mcp] auto connect failed: %s\n", err.c_str());
        }
        else {
            std::fprintf(stderr, "[maa-mcp] connected to %s\n", device.c_str());
        }
    }

    std::string line;
    while (std::getline(std::cin, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        if (line.empty()) {
            continue;
        }

        std::string response = server.handle_line(line);
        if (!response.empty()) {
            std::fwrite(response.data(), 1, response.size(), stdout);
            std::fputc('\n', stdout);
            std::fflush(stdout);
        }
    }

    // JIT-9 exit hook: stdin closed (EOF / client disconnect / error). Verify
    // the resident global JSON tables and, when configured, restore missing /
    // corrupt ones. ONE summary line goes to STDERR only — stdout is reserved
    // for the stdio JSON-RPC protocol and must never be polluted.
    if (guard_verify_on_exit && progressive) {
        const mjson::Value summary = progressive->guard_save(guard_restore_on_exit);
        auto field = [&summary](const char* key) -> long long {
            const mjson::Value* v = summary.find(key);
            return v && v->is_number() ? static_cast<long long>(v->as_int()) : 0;
        };
        std::fprintf(stderr,
                     "[maa-mcp] guard: checked=%lld ok=%lld missing=%lld corrupt=%lld "
                     "drifted=%lld restored=%lld\n",
                     field("checked"), field("ok"), field("missing"), field("corrupt"),
                     field("drifted"), field("restored"));
    }

    return 0;
}
