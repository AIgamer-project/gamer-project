/**
 * @file discovery.hpp
 * @brief 运行时路径机械发现：换机 / 换目录时不依赖任何硬编码路径。
 *
 * 逐条尝试固定候选，命中即停；全部落空时返回空字段 + 可读 note（fail-closed），
 * 避免上层在缺 dll 时抛出难以定位的 "windows error 126"。
 * header-only：所有函数均为 inline，不进 build.ps1 的固定源文件列表。
 * 仅依赖 C++20 + <filesystem>/<string>/<vector>/<cstdlib>，不使用 Win32 API。
 */

#pragma once

#include <cstdlib>
#include <filesystem>
#include <string>
#include <vector>

namespace maa {
namespace discovery {

struct Paths {
    std::string framework_dir;     ///< 含 MaaFramework.dll 的目录；找不到留空
    std::string emulator_manager;  ///< MuMuManager.exe 完整路径；找不到留空
    std::string emulator_adb;      ///< adb.exe 完整路径；找不到留空
    std::string image_dir;         ///< 截图目录；找不到留空，由调用方决定默认
    std::vector<std::string> searched;  ///< 尝试过的候选，格式 "kind=path"
    std::string note;              ///< 命中了哪条规则，或为什么全空
};

namespace detail {

inline std::string env(const char* name)
{
    const char* v = std::getenv(name);
    if (!v) {
        return {};
    }
    std::string s(v);
    for (char& c : s) {           // 统一成 '/'，std::filesystem 在 Windows 同样接受
        if (c == '\\') {
            c = '/';
        }
    }
    return s;
}

/// 用 '/' 拼接两段；已带分隔符则不重复添加。
inline std::string join(const std::string& a, const std::string& b)
{
    if (a.empty()) {
        return b;
    }
    if (b.empty()) {
        return a;
    }
    const char last = a.back();
    if (last == '/' || last == '\\') {
        return a + b;
    }
    return a + "/" + b;
}

/// 有界、异常安全的存在性探测：坏盘 / 离线网络盘只会得到 false，不会抛出。
inline bool exists(const std::string& p)
{
    if (p.empty()) {
        return false;
    }
    try {
        return std::filesystem::exists(std::filesystem::path(p));
    }
    catch (...) {
        return false;
    }
}

inline void record(Paths& out, const std::string& kind, const std::string& path)
{
    out.searched.push_back(kind + "=" + path);
}

/// 某个已确认存在的盘符下，固定、有界的 nx_main 候选目录（不做任何递归遍历）。
inline std::vector<std::string> nx_main_dirs(const std::string& drive_root)
{
    const std::vector<std::string> suffixes = {
        "MuMu Player 12/nx_main",
        "MuMu Player/nx_main",
        "app/game/mumu/MuMuPlayer/nx_main",
        "Program Files/Netease/MuMuPlayer-12.0/nx_main",
        "Program Files/MuMuPlayer-12.0/nx_main",
    };
    std::vector<std::string> dirs;
    dirs.reserve(suffixes.size());
    for (const auto& s : suffixes) {
        dirs.push_back(join(drive_root, s));
    }
    return dirs;
}

}  // namespace detail

inline Paths discover(const std::string& repo_root,
                      const std::string& explicit_framework_dir,
                      const std::string& explicit_manager,
                      const std::string& explicit_adb,
                      const std::string& explicit_image_dir)
{
    using detail::env;
    using detail::join;
    using detail::exists;
    using detail::record;

    Paths out;
    std::vector<std::string> clauses;   // note 由若干可读短句拼成

    // 一条候选 = (待探测路径, 命中时写入 note 的规则名)。
    struct Cand {
        std::string path;
        std::string rule;
    };

    // ---- framework_dir：目录里确实存在 MaaFramework.dll 才算命中，命中即停 ----
    // 说明：exe 自身所在目录在本模块里不可得（禁用 Win32 API，仅 filesystem），
    // 故不用 repo_root 冒充 exe 目录，只尝试 repo_root 下已知的固定候选。
    std::vector<Cand> fw;
    if (!explicit_framework_dir.empty()) {
        fw.push_back({ explicit_framework_dir, "explicit" });
    }
    if (const std::string e = env("MAA_FRAMEWORK_DIR"); !e.empty()) {
        fw.push_back({ e, "env/MAA_FRAMEWORK_DIR" });
    }
    fw.push_back({ join(repo_root, "runtime/bin"), "repo/runtime/bin" });
    fw.push_back({ join(repo_root, "maa-mcp/build"), "repo/maa-mcp/build" });
    fw.push_back({ join(repo_root, "tools/maa-runtime/bin"), "repo/tools/maa-runtime/bin" });
    if (const std::string t = env("TEMP"); !t.empty()) {
        fw.push_back({ join(t, "maa-runtime/bin"), "temp/maa-runtime/bin" });
    }
    if (const std::string t = env("TMP"); !t.empty()) {
        fw.push_back({ join(t, "maa-runtime/bin"), "tmp/maa-runtime/bin" });
    }
    if (const std::string l = env("LOCALAPPDATA"); !l.empty()) {
        fw.push_back({ join(l, "maa-framework/bin"), "localappdata/maa-framework/bin" });
    }

    std::string fw_rule;
    for (const auto& c : fw) {
        record(out, "framework", c.path);
        if (exists(join(c.path, "MaaFramework.dll"))) {
            out.framework_dir = c.path;
            fw_rule = c.rule;
            break;                       // 命中即停
        }
    }
    if (!out.framework_dir.empty()) {
        clauses.push_back("framework: " + out.framework_dir + " (rule=" + fw_rule + ")");
    }
    else {
        std::string s = "framework NOT FOUND; tried " + std::to_string(fw.size()) + " candidates [";
        bool first = true;
        for (const auto& c : fw) {       // 把主要候选写进去，便于 fail-closed 排查
            if (!first) {
                s += ", ";
            }
            s += c.path;
            first = false;
        }
        s += "]";
        clauses.push_back(s);
    }

    // ---- emulator_manager / emulator_adb：explicit -> 环境变量 -> 有界盘符扫描 ----
    // 把某个盘符下的固定候选目录展开成 (exe 完整路径, drive-scan) 候选。
    auto append_drive_candidates = [&](std::vector<Cand>& cands, const std::string& filename) {
        for (char d = 'A'; d <= 'Z'; ++d) {
            const std::string root = std::string(1, d) + ":/";
            if (!exists(root)) {         // 只处理确实存在的盘符
                continue;
            }
            for (const auto& dir : detail::nx_main_dirs(root)) {
                cands.push_back({ join(dir, filename), "drive-scan" });
            }
        }
    };

    auto build_emulator = [&](const std::string& explicit_path,
                              const char* env_name,
                              const std::string& filename) {
        std::vector<Cand> cands;
        if (!explicit_path.empty()) {
            cands.push_back({ explicit_path, "explicit" });
        }
        if (const std::string e = env(env_name); !e.empty()) {
            cands.push_back({ e, std::string("env/") + env_name });
        }
        append_drive_candidates(cands, filename);
        return cands;
    };

    // 逐条探测，命中即停；每个被探测的候选都记进 searched。
    auto probe = [&](const std::vector<Cand>& cands,
                     const char* kind,
                     std::string& result,
                     std::string& rule) {
        for (const auto& c : cands) {
            record(out, kind, c.path);
            if (exists(c.path)) {        // 对应 exe 真实存在才算命中
                result = c.path;
                rule = c.rule;
                return;
            }
        }
    };

    const std::vector<Cand> mgr = build_emulator(explicit_manager, "MAA_MUMU_MANAGER", "MuMuManager.exe");
    const std::vector<Cand> adb = build_emulator(explicit_adb, "MAA_MUMU_ADB", "adb.exe");
    std::string mgr_rule;
    std::string adb_rule;
    probe(mgr, "manager", out.emulator_manager, mgr_rule);
    probe(adb, "adb", out.emulator_adb, adb_rule);

    if (!out.emulator_manager.empty()) {
        clauses.push_back("emulator: " + out.emulator_manager + " (rule=" + mgr_rule + ")");
    }
    else {
        clauses.push_back("emulator NOT FOUND; tried " + std::to_string(mgr.size()) + " candidates");
    }
    if (!out.emulator_adb.empty()) {
        clauses.push_back("adb: " + out.emulator_adb + " (rule=" + adb_rule + ")");
    }
    else {
        clauses.push_back("adb NOT FOUND; tried " + std::to_string(adb.size()) + " candidates");
    }

    // ---- image_dir：允许目录不存在（调用方创建），第一个非空候选即采用 ----
    std::vector<Cand> img;
    if (!explicit_image_dir.empty()) {
        img.push_back({ explicit_image_dir, "explicit" });
    }
    if (const std::string e = env("MAA_IMAGE_DIR"); !e.empty()) {
        img.push_back({ e, "env/MAA_IMAGE_DIR" });
    }
    {
        std::string t = env("TEMP");
        if (t.empty()) {
            t = env("TMP");
        }
        if (!t.empty()) {
            img.push_back({ join(t, "maa-shots"), "temp/maa-shots" });
        }
    }
    std::string img_rule;
    for (const auto& c : img) {
        record(out, "image", c.path);
        if (!c.path.empty()) {
            out.image_dir = c.path;
            img_rule = c.rule;
            break;                       // 命中即停
        }
    }
    if (!out.image_dir.empty()) {
        clauses.push_back("image: " + out.image_dir + " (rule=" + img_rule + ")");
    }
    else {
        clauses.push_back("image NOT FOUND (no explicit / MAA_IMAGE_DIR / TEMP)");
    }

    // ---- 拼接 note ----
    bool first = true;
    for (const auto& c : clauses) {
        if (!first) {
            out.note += " | ";
        }
        out.note += c;
        first = false;
    }
    return out;
}

}  // namespace discovery
}  // namespace maa
