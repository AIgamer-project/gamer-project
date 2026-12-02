/**
 * @file maa_api.hpp
 * @brief Runtime binding of the MaaFramework C API and a high level session wrapper.
 */

#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "MaaFramework/MaaAPI.h"
#include "MaaToolkit/MaaToolkitAPI.h"

#include "maa_mcp/json.hpp"

namespace maa {

struct ConnectArgs
{
    std::string controller = "adb"; // adb | win32 | dbg
    std::string device;             // adb serial, win32 hwnd, dbg image path
    std::string resource_path;      // resource bundle directory
    std::string adb_path;           // adb executable path
    std::string config;             // extra controller config (json)
    std::string image_dir;          // directory for saved screenshots
    uint64_t screencap = 0;         // MaaAdbScreencapMethod flags, 0 = Default
    std::string mumu_path;          // MuMu install root, enables EmulatorExtras
    int mumu_index = 0;             // MuMu instance index for extras
};

class Session
{
public:
    ~Session();

    /// Load MaaFramework.dll / MaaToolkit.dll from the given directory.
    bool load(const std::string& framework_dir, std::string& err);

    bool loaded() const { return loaded_; }

    /// 卸载框架：销毁 tasker/controller/resource，然后 FreeLibrary；可反复 load/unload。
    bool unload(std::string& err);

    bool connect(const ConnectArgs& args, mjson::Value& out, std::string& err);
    void disconnect();
    bool ready() const { return tasker_ != nullptr && controller_ != nullptr; }

    bool screenshot(bool save, mjson::Value& out, std::string& err);
    /// Capture the current frame and return encoded PNG bytes.
    bool capture_png(
        std::vector<uint8_t>& png,
        int32_t& width,
        int32_t& height,
        int32_t& channels,
        std::string& err);
    /// Read the parsed pipeline definition of a loaded node as JSON text.
    bool node_data(const std::string& node, std::string& json, std::string& err);
    bool capture_raw(
        std::vector<uint8_t>& raw,
        int32_t& width,
        int32_t& height,
        int32_t& channels,
        std::string& err);
    bool reload_resource(std::string& err);
    const std::string& resource_path() const { return resource_path_; }
    bool recognize(
        const std::string& type,
        const std::string& param_json,
        const int32_t* roi,
        mjson::Value& out,
        std::string& err);
    /// 在**给定 PNG** 上跑一次识别，不再调用 screencap。
    /// 用途：操作层合并——复用上一步已经截好的帧做页面判定，省掉一次截图。
    /// 依据：MaaTaskerPostRecognition 接受 MaaImageBuffer（MaaTasker.h:61），
    /// 而 PipelineTask 的 classify 路径必然走 ControllerAgent::screencap()
    /// （ControllerAgent.cpp:342-349，内部直接 post screencap），无法喂图。
    bool recognize_on_image(
        const std::vector<uint8_t>& png,
        const std::string& type,
        const std::string& param_json,
        mjson::Value& out,
        std::string& err);
    bool run_task(
        const std::string& entry,
        const std::string& override_json,
        int timeout_ms,
        mjson::Value& out,
        std::string& err);
    bool click(int32_t x, int32_t y, std::string& err);
    /// Set a controller option (MaaCtrlOption key). `value`/`size` are forwarded
    /// verbatim to MaaControllerSetOption; see MaaDef.h for each key's expected
    /// type and size (int32_t, bool, int32_t[2], ...).
    ///
    /// Validation is deliberately strict: a null value, a zero size, or a not-yet
    /// connected controller is an error rather than a silent no-op. Silently
    /// ignoring an option is how "screenshot is 1280x720" became an unasserted
    /// assumption in the first place.
    bool set_option(int32_t key, const void* value, size_t size, std::string& err);

    // ---- 手动操作原语（P1）----

    /// 长按：TouchDown → sleep(ms) → TouchUp。
    ///
    /// 为什么不用 PostSwipe：swipe 会在 duration 内插值出多个 TouchMove，
    /// 真机上会被判定为「原地小幅度划动」而不是按住不动。
    /// ALAS 的 long_click 也是 down().wait().touch_up()（maatouch.py:349）。
    /// ms 合法区间 [1, kMaxPressMs]；越界直接报错，不 clamp（clamp 会掩盖调用方
    /// 的单位错误，例如把秒当毫秒传了 1000 倍）。
    bool long_press(int32_t x, int32_t y, int32_t ms, std::string& err);

    /// 滚轮：PostScroll(dx, dy)。坐标系与手势无关，由 control unit 决定方向。
    bool scroll(int32_t dx, int32_t dy, std::string& err);

    /// 拖动：TouchDown → steps 次插值 TouchMove → TouchUp。
    /// swipe 表达不了「按住之后再移动」，ALAS 的 drag 用的也是这条路径。
    /// steps 合法区间 [1, kMaxDragSteps]；ms 为整段耗时，[0, kMaxPressMs]。
    bool drag(int32_t x1, int32_t y1, int32_t x2, int32_t y2, int32_t steps, int32_t ms,
              std::string& err);

    /// 设定截图缩放目标并记录 raw/target 尺寸（供给 status 断言用）。
    /// mode: "short_side_720"（默认，ALAS 模板按 1280×720 标定）/ "raw" / "none"。
    bool set_screenshot_option(const std::string& mode, mjson::Value& out, std::string& err);

    static constexpr int32_t kMaxPressMs = 10000;
    static constexpr int32_t kMaxDragSteps = 500;

    const mjson::Value& screenshot_target() const { return screenshot_target_; }
    bool stop_task(std::string& err);
    bool swipe(int32_t x1, int32_t y1, int32_t x2, int32_t y2, int32_t duration, std::string& err);
    bool input_text(const std::string& text, std::string& err);
    bool click_key(int32_t keycode, std::string& err);
    bool status(mjson::Value& out, std::string& err);

    bool list_adb_devices(mjson::Value& out, std::string& err);
    bool list_desktop_windows(mjson::Value& out, std::string& err);

    const std::string& image_dir() const { return image_dir_; }
    void set_image_dir(std::string dir) { image_dir_ = std::move(dir); }

private:
    bool capture(MaaImageBuffer** out, std::string& err);
    bool wait_task(MaaTaskId id, int timeout_ms, std::string& err);
    void collect_task_nodes(MaaTaskId task_id, mjson::Value& out);

    void* framework_dll_ = nullptr;
    void* toolkit_dll_ = nullptr;
    bool loaded_ = false;

    MaaController* controller_ = nullptr;
    MaaResource* resource_ = nullptr;
    MaaTasker* tasker_ = nullptr;

    std::string resource_path_;
    std::string controller_type_;
    std::string device_;
    std::string image_dir_;
    uint64_t last_task_id_ = 0;
    int32_t last_width_ = 0;
    int32_t last_height_ = 0;
    mjson::Value screenshot_target_;   ///< {mode, raw:{w,h}, target:{w,h}, aspect_ok, ...}
};

} // namespace maa
