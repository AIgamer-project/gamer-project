/**
 * @file page_reuse_test.cpp
 * @brief L2 操作合并（方案 A）的 device-free 证据：复用上一帧 = 0 次截图。
 *
 * 断言（全部走 tests/mock/MaaFramework.dll，无设备）：
 *   1. `Session::recognize_on_image` 在给定 PNG 上识别时，**不触发 screencap**
 *      （mock 计数器 MaaMockScreencapCount 前后不变）；而 `Session::recognize`
 *      的内部截图路径会 +1 —— 这正是"能省一次截图"的机制证明。
 *   2. `Progressive::classify_png` 对空图返回 false ⇒ 调用方必须回退全量 classify
 *      （方案 A 的回退条件之一）。
 *   3. `Progressive::classify_chain` 能从 pipeline 的 `alas_nav_classify.json`
 *      读出真实页面链（>40 项、首项 page_main_white），保证复用路径与生产链一致。
 *
 * 说明：这里证明的是"机制与回退"；step 级接线（trust_prev_page=true 时走
 * classify_png）由 classify_png 的返回值和 mock 计数共同约束，但没有真机，
 * 无法证明"页面确实没变"。真机验收见文档「真机没验过」清单。
 *
 * Build（仓库根；先建 mock）：
 *   g++ -std=c++20 -O2 -I maa-mcp/include -I maa-mcp/third_party/MaaFramework/include \
 *       maa-mcp/src/maa_api.cpp maa-mcp/src/progressive.cpp \
 *       maa-mcp/tests/page_reuse_test.cpp -o maa-mcp/build/page_reuse_test.exe -lpthread
 */

#include "maa_mcp/maa_api.hpp"
#include "maa_mcp/progressive.hpp"

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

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

#ifdef _WIN32
template <typename Fn>
Fn resolve(HMODULE dll, const char* name)
{
    return reinterpret_cast<Fn>(reinterpret_cast<void*>(GetProcAddress(dll, name)));
}
#endif

struct Probe
{
#ifdef _WIN32
    HMODULE dll = nullptr;
    int32_t (*screencaps)() = nullptr;
    void (*reset)() = nullptr;
    explicit Probe(const std::string& dir)
    {
        dll = LoadLibraryA((dir + "/MaaFramework.dll").c_str());
        if (!dll) {
            return;
        }
        screencaps = resolve<int32_t (*)()>(dll, "MaaMockScreencapCount");
        reset = resolve<void (*)()>(dll, "MaaMockResetCounters");
    }
    ~Probe()
    {
        if (dll) {
            FreeLibrary(dll);
        }
    }
    bool ok() const { return screencaps && reset; }
#else
    explicit Probe(const std::string&) {}
    bool ok() const { return false; }
#endif
};

} // namespace

int main(int argc, char** argv)
{
    const std::string framework_dir = argc > 1 ? argv[1] : "maa-mcp/tests/mock";
    Probe probe(framework_dir);
    check(probe.ok(), "mock probe resolved");
    if (!probe.ok()) {
        std::printf("page_reuse_test: skip (no mock probe)\n");
        return failures ? 1 : 0;
    }

    maa::Session session;
    std::string err;
    check(session.load(framework_dir, err), "Session::load(mock) -> " + err);

    maa::ConnectArgs args;
    args.controller = "adb";
    args.device = "mock-device";
    args.resource_path = framework_dir;
    mjson::Value out;
    err.clear();
    check(session.connect(args, out, err), "connect(mock) -> " + err);

    // 拿一张真实 PNG（mock 的 cached image 编码而来），作为"上一步的帧"。
    std::vector<uint8_t> png;
    int32_t w = 0;
    int32_t h = 0;
    int32_t c = 0;
    err.clear();
    const bool got_png = session.capture_png(png, w, h, c, err) && !png.empty();
    check(got_png, "capture_png yields a frame to reuse");

    // ---- 1. 复用路径不截图；recognize 的内部截图路径会截图 ----
    probe.reset();
    mjson::Value reco;
    err.clear();
    const bool img_ok = session.recognize_on_image(png, "TemplateMatch", "{}", reco, err);
    check(img_ok, "recognize_on_image ok -> " + err);
    check(probe.screencaps() == 0,
          "recognize_on_image performs ZERO screencap (count=" + std::to_string(probe.screencaps()) + ")");

    probe.reset();
    mjson::Value reco2;
    err.clear();
    session.recognize("TemplateMatch", "{}", nullptr, reco2, err);
    check(probe.screencaps() >= 1,
          "Session::recognize still screenshots (count=" + std::to_string(probe.screencaps()) + ")");

    // ---- 2. 空图 → classify_png 返回 false（调用方必须回退） ----
    maa::Progressive progressive(session);
    maa::PageHit hit;
    std::vector<uint8_t> empty_png;
    err.clear();
    check(!progressive.classify_png(empty_png, hit, err),
          "classify_png(empty) returns false -> caller falls back");

    // ---- 3. 页面链可从 pipeline 读出（复用路径与生产链同源） ----
    std::vector<std::string> chain;
    err.clear();
    const bool chain_ok = progressive.classify_chain(chain, err);
    check(chain_ok, "classify_chain loaded -> " + err);
    check(chain.size() > 40, "classify chain has >40 pages (" + std::to_string(chain.size()) + ")");
    check(!chain.empty() && chain.front() == "PAGE_page_main_white",
          "classify chain starts with PAGE_page_main_white");

    // ---- 4. 有图 → classify_png 不增加截图次数 ----
    probe.reset();
    maa::PageHit png_hit;
    err.clear();
    const bool png_classified = progressive.classify_png(png, png_hit, err);
    check(png_classified, "classify_png(png) ok -> " + err);
    check(probe.screencaps() == 0,
          "classify_png performs ZERO screencap (count=" + std::to_string(probe.screencaps()) + ")");
    check(png_hit.capture_ms == 0, "classify_png reports capture_ms=0");

    if (failures) {
        std::printf("page_reuse_test: %d FAILURE(S)\n", failures);
        return 1;
    }
    std::printf("page_reuse_test: PASS\n");
    return 0;
}
