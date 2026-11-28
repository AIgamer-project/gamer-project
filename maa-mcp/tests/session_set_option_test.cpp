/**
 * @file session_set_option_test.cpp
 * @brief Device-free skeleton for P1 `Session::set_option` binding.
 *
 * What this proves (and what it does NOT):
 *   + MaaControllerSetOption is resolved from the framework/mock DLL
 *     (a missing binding used to make the whole server refuse to start:
 *      "missing symbols in MaaFramework: MaaControllerSetOption").
 *   + the key / size / payload are forwarded verbatim (mock records them).
 *   + null value / zero size / not-connected / framework-failure are hard
 *     errors, never silent no-ops.
 *   - It does NOT prove anything about real-device scaling. The
 *     "short side == 720 and aspect ratio preserved" assertion is step 2 and
 *     needs a connected controller; it is intentionally not asserted here.
 *
 * Build (from repo root, mock DLL must exist):
 *   g++ -std=c++20 -O2 -I maa-mcp/include -I maa-mcp/third_party/MaaFramework/include \
 *       maa-mcp/src/maa_api.cpp maa-mcp/tests/session_set_option_test.cpp \
 *       -o maa-mcp/build/session_set_option_test.exe -lpthread
 *   maa-mcp/build/session_set_option_test.exe
 */

#include "maa_mcp/maa_api.hpp"

#include <cstdint>
#include <cstdio>
#include <string>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace {

int failures = 0;

void check(bool cond, const std::string& what)
{
    if (cond) {
        std::printf("ok   %s\n", what.c_str());
    }
    else {
        std::fprintf(stderr, "FAIL %s\n", what.c_str());
        ++failures;
    }
}

/// Mock probe accessors live in the mock DLL, not in this exe, so they must be
/// resolved at runtime. On non-Windows the probe is unavailable and the
/// forwarding assertions are skipped (the repo's build.ps1 is Windows-only).
struct MockProbe
{
#ifdef _WIN32
    HMODULE dll = nullptr;
    int32_t (*last_key)() = nullptr;
    uint64_t (*last_size)() = nullptr;
    int32_t (*last_int)() = nullptr;
    void (*should_fail)(int32_t) = nullptr;

    explicit MockProbe(const std::string& framework_dir)
    {
        dll = LoadLibraryA((framework_dir + "/MaaFramework.dll").c_str());
        if (!dll) {
            return;
        }
        last_key = reinterpret_cast<int32_t (*)()>(GetProcAddress(dll, "MaaMockLastOptionKey"));
        last_size = reinterpret_cast<uint64_t (*)()>(GetProcAddress(dll, "MaaMockLastOptionSize"));
        last_int = reinterpret_cast<int32_t (*)()>(GetProcAddress(dll, "MaaMockLastOptionInt"));
        should_fail = reinterpret_cast<void (*)(int32_t)>(
            GetProcAddress(dll, "MaaMockSetOptionShouldFail"));
    }
    ~MockProbe()
    {
        if (dll) {
            FreeLibrary(dll);
        }
    }
    bool ok() const { return last_key && last_size && last_int && should_fail; }
#else
    explicit MockProbe(const std::string&) {}
    bool ok() const { return false; }
#endif
};

} // namespace

int main(int argc, char** argv)
{
    const std::string framework_dir = argc > 1 ? argv[1] : "maa-mcp/tests/mock";

    MockProbe probe(framework_dir);
    check(probe.ok(), "mock probe accessors resolved");

    maa::Session session;
    std::string err;
    check(session.load(framework_dir, err), "Session::load(mock) -> " + err);

    // 未连接就设置 option：必须报错，不能静默吞掉。
    int32_t short_side = 720;
    err.clear();
    check(!session.set_option(MaaCtrlOption_ScreenshotTargetShortSide, &short_side,
                              sizeof(short_side), err)
              && !err.empty(),
          "set_option before connect is an error");

    maa::ConnectArgs args;
    args.controller = "adb";
    args.device = "mock-device";
    args.resource_path = framework_dir;
    mjson::Value out;
    err.clear();
    const bool connected = session.connect(args, out, err);
    check(connected, "connect(mock) -> " + err);
    if (!connected) {
        std::printf("session_set_option_test: cannot connect to mock, aborting\n");
        return failures ? 1 : 0;
    }

    // 正常转发：key / size / payload 原样到达。
    err.clear();
    check(session.set_option(MaaCtrlOption_ScreenshotTargetShortSide, &short_side,
                             sizeof(short_side), err),
          "set_option(ScreenshotTargetShortSide=720) -> " + err);
    if (probe.ok()) {
        check(probe.last_key() == static_cast<int32_t>(MaaCtrlOption_ScreenshotTargetShortSide),
              "forwarded key == ScreenshotTargetShortSide");
        check(probe.last_size() == sizeof(int32_t), "forwarded size == sizeof(int32_t)");
        check(probe.last_int() == 720, "forwarded payload == 720");
    }
    else {
        std::printf("skip forwarded key/size/payload assertions (no mock probe)\n");
    }

    // 参数校验：null / size==0 一律报错。
    err.clear();
    check(!session.set_option(MaaCtrlOption_ScreenshotUseRawSize, nullptr, sizeof(bool), err),
          "null value is rejected");
    err.clear();
    check(!session.set_option(MaaCtrlOption_ScreenshotUseRawSize, &short_side, 0, err),
          "zero size is rejected");

    // 框架侧失败要冒泡成 false（不能假装成功）。
    if (probe.ok()) {
        probe.should_fail(1);
        err.clear();
        check(!session.set_option(MaaCtrlOption_ScreenshotTargetShortSide, &short_side,
                                  sizeof(short_side), err)
                  && err.find("set_option failed") != std::string::npos,
              "framework failure surfaces as an error");
        probe.should_fail(0);
    }

    if (failures) {
        std::printf("session_set_option_test: %d FAILURE(S)\n", failures);
        return 1;
    }
    std::printf("session_set_option_test: PASS\n");
    return 0;
}
