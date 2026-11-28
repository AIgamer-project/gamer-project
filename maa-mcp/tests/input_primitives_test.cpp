/**
 * @file input_primitives_test.cpp
 * @brief Device-free test of P1 manual-input primitives (long_press / scroll / drag).
 *
 * Against tests/mock/MaaFramework.dll (no device, no adb):
 *   + long_press: exactly 1 touch_down + 1 touch_up and ZERO touch_move
 *     (this is the whole point: PostSwipe would emit move events and be read
 *      as a drag on a real device)
 *   + long_press rejects ms <= 0 and ms > 10000
 *   + scroll forwards dx/dy and issues exactly one PostScroll
 *   + drag: 1 down, `steps` moves, 1 up, last move lands on the target point
 *   + drag rejects steps <= 0 and ms < 0
 *
 * NOT covered here (needs a real device): whether Android reads a 1000ms
 * down/up as long-press rather than a fling, and whether MuMu's touch injector
 * keeps the finger stationary between down and up.
 *
 * Build (from repo root; mock DLL must exist):
 *   g++ -std=c++20 -O2 -I maa-mcp/include -I maa-mcp/third_party/MaaFramework/include \
 *       maa-mcp/src/maa_api.cpp maa-mcp/tests/input_primitives_test.cpp \
 *       -o maa-mcp/build/input_primitives_test.exe -lpthread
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

#ifdef _WIN32
/// FARPROC -> typed function pointer 的统一转换点（避免 -Wcast-function-type）。
template <typename Fn>
Fn resolve(HMODULE dll, const char* name)
{
    return reinterpret_cast<Fn>(reinterpret_cast<void*>(GetProcAddress(dll, name)));
}
#endif

struct MockProbe
{
#ifdef _WIN32
    HMODULE dll = nullptr;
    int32_t (*down)() = nullptr;
    int32_t (*move)() = nullptr;
    int32_t (*up)() = nullptr;
    int32_t (*last_x)() = nullptr;
    int32_t (*last_y)() = nullptr;
    int32_t (*scrolls)() = nullptr;
    int32_t (*scroll_dx)() = nullptr;
    int32_t (*scroll_dy)() = nullptr;
    void (*reset)() = nullptr;

    explicit MockProbe(const std::string& dir)
    {
        dll = LoadLibraryA((dir + "/MaaFramework.dll").c_str());
        if (!dll) {
            return;
        }
        down = resolve<int32_t (*)()>(dll, "MaaMockTouchDownCount");
        move = resolve<int32_t (*)()>(dll, "MaaMockTouchMoveCount");
        up = resolve<int32_t (*)()>(dll, "MaaMockTouchUpCount");
        last_x = resolve<int32_t (*)()>(dll, "MaaMockLastTouchX");
        last_y = resolve<int32_t (*)()>(dll, "MaaMockLastTouchY");
        scrolls = resolve<int32_t (*)()>(dll, "MaaMockScrollCount");
        scroll_dx = resolve<int32_t (*)()>(dll, "MaaMockLastScrollDx");
        scroll_dy = resolve<int32_t (*)()>(dll, "MaaMockLastScrollDy");
        reset = resolve<void (*)()>(dll, "MaaMockResetCounters");
    }
    ~MockProbe()
    {
        if (dll) {
            FreeLibrary(dll);
        }
    }
    bool ok() const
    {
        return down && move && up && last_x && last_y && scrolls && scroll_dx && scroll_dy && reset;
    }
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
    check(probe.ok(), "mock probe resolved");
    if (!probe.ok()) {
        std::printf("input_primitives_test: skip (no mock probe)\n");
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
    const bool connected = session.connect(args, out, err);
    check(connected, "connect(mock) -> " + err);
    if (!connected) {
        std::printf("input_primitives_test: cannot connect, aborting\n");
        return failures ? 1 : 0;
    }

    // ---- long_press ----
    probe.reset();
    err.clear();
    check(session.long_press(640, 360, 1000, err), "long_press(640,360,1000) -> " + err);
    check(probe.down() == 1, "long_press issues exactly 1 touch_down");
    check(probe.up() == 1, "long_press issues exactly 1 touch_up");
    check(probe.move() == 0, "long_press issues ZERO touch_move (not a swipe)");
    check(probe.last_x() == 640 && probe.last_y() == 360, "long_press used the given point");

    probe.reset();
    err.clear();
    check(!session.long_press(1, 1, 0, err) && !err.empty(), "long_press ms=0 rejected");
    check(probe.down() == 0, "rejected long_press sent nothing");

    err.clear();
    check(!session.long_press(1, 1, maa::Session::kMaxPressMs + 1, err) && !err.empty(),
          "long_press ms > kMaxPressMs rejected");

    // ---- scroll ----
    probe.reset();
    err.clear();
    check(session.scroll(-3, 7, err), "scroll(-3,7) -> " + err);
    check(probe.scrolls() == 1, "scroll issues exactly 1 PostScroll");
    check(probe.scroll_dx() == -3 && probe.scroll_dy() == 7, "scroll forwards dx/dy");

    // ---- drag ----
    probe.reset();
    err.clear();
    check(session.drag(100, 100, 500, 300, 4, 200, err), "drag(100,100 -> 500,300, steps=4) -> " + err);
    check(probe.down() == 1, "drag issues exactly 1 touch_down");
    check(probe.move() == 4, "drag issues exactly `steps` touch_move");
    check(probe.up() == 1, "drag issues exactly 1 touch_up");
    check(probe.last_x() == 500 && probe.last_y() == 300, "drag last move lands on target point");

    probe.reset();
    err.clear();
    check(!session.drag(0, 0, 10, 10, 0, 100, err) && !err.empty(), "drag steps=0 rejected");
    check(probe.down() == 0, "rejected drag sent nothing");

    err.clear();
    check(!session.drag(0, 0, 10, 10, 3, -1, err) && !err.empty(), "drag ms<0 rejected");

    if (failures) {
        std::printf("input_primitives_test: %d FAILURE(S)\n", failures);
        return 1;
    }
    std::printf("input_primitives_test: PASS\n");
    return 0;
}
