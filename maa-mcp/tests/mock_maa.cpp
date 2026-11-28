/**
 * @file mock_maa.cpp
 * @brief Fake MaaFramework implementation used by the local smoke test.
 *
 * Build: g++ -std=c++20 -shared -DMAA_FRAMEWORK_EXPORTS -I ../../include -o MaaFramework.dll mock_maa.cpp
 */

#define MAA_FRAMEWORK_EXPORTS
#include "MaaFramework/MaaAPI.h"

#include <cstring>
#include <string>
#include <vector>

struct MaaStringBuffer
{
    std::string value;
};

struct MaaStringListBuffer
{
    std::vector<MaaStringBuffer*> items;
};

struct MaaImageBuffer
{
    int32_t width = 0;
    int32_t height = 0;
    int32_t channels = 0;
    std::vector<uint8_t> raw;
    std::vector<uint8_t> encoded;
};

struct MaaImageListBuffer
{
    std::vector<MaaImageBuffer*> items;
};

struct MaaController
{
    bool connected = false;
};

struct MaaResource
{
    bool loaded = false;
};

struct MaaTasker
{
    MaaController* ctrl = nullptr;
    MaaResource* res = nullptr;
    bool inited = false;
};

// P1 探针：记录手动操作原语被调用的次数与最后一次参数。
// 这些 g_* 必须在第一次使用前定义（MaaControllerPostScroll 等在其下方）。
static int32_t g_touch_down_count = 0;
static int32_t g_touch_move_count = 0;
static int32_t g_touch_up_count = 0;
static int32_t g_scroll_count = 0;
static int32_t g_last_touch_x = 0;
static int32_t g_last_touch_y = 0;
static int32_t g_last_scroll_dx = 0;
static int32_t g_last_scroll_dy = 0;
static int32_t g_screencap_count = 0;

extern "C" {

MAA_FRAMEWORK_API MaaStringBuffer* MaaStringBufferCreate()
{
    return new MaaStringBuffer();
}

MAA_FRAMEWORK_API void MaaStringBufferDestroy(MaaStringBuffer* handle)
{
    delete handle;
}

MAA_FRAMEWORK_API const char* MaaStringBufferGet(const MaaStringBuffer* handle)
{
    return handle ? handle->value.c_str() : nullptr;
}

MAA_FRAMEWORK_API MaaBool MaaStringBufferSet(MaaStringBuffer* handle, const char* str)
{
    if (!handle) {
        return false;
    }
    handle->value = str ? str : "";
    return true;
}

MAA_FRAMEWORK_API MaaStringListBuffer* MaaStringListBufferCreate()
{
    return new MaaStringListBuffer();
}

MAA_FRAMEWORK_API void MaaStringListBufferDestroy(MaaStringListBuffer* handle)
{
    if (!handle) {
        return;
    }
    for (auto* item : handle->items) {
        delete item;
    }
    delete handle;
}

MAA_FRAMEWORK_API MaaSize MaaStringListBufferSize(const MaaStringListBuffer* handle)
{
    return handle ? handle->items.size() : 0;
}

MAA_FRAMEWORK_API const MaaStringBuffer* MaaStringListBufferAt(const MaaStringListBuffer* handle, MaaSize index)
{
    if (!handle || index >= handle->items.size()) {
        return nullptr;
    }
    return handle->items[index];
}

MAA_FRAMEWORK_API MaaBool MaaStringListBufferAppend(MaaStringListBuffer* handle, const MaaStringBuffer* value)
{
    if (!handle || !value) {
        return false;
    }
    handle->items.push_back(new MaaStringBuffer { value->value });
    return true;
}

MAA_FRAMEWORK_API MaaImageBuffer* MaaImageBufferCreate()
{
    return new MaaImageBuffer();
}

MAA_FRAMEWORK_API void MaaImageBufferDestroy(MaaImageBuffer* handle)
{
    delete handle;
}

MAA_FRAMEWORK_API MaaBool MaaImageBufferSetEncoded(
    MaaImageBuffer* handle, MaaImageEncodedData data, MaaSize size)
{
    if (!handle || !data || size < 24) {
        return false;
    }
    const uint8_t* bytes = static_cast<const uint8_t*>(data);
    handle->encoded.assign(bytes, bytes + size);
    // PNG：8 字节签名 + 4 长度 + 4 "IHDR" + 4 宽 + 4 高（大端）
    auto be32 = [](const uint8_t* p) {
        return (int32_t(p[0]) << 24) | (int32_t(p[1]) << 16) | (int32_t(p[2]) << 8) | int32_t(p[3]);
    };
    handle->width = be32(bytes + 16);
    handle->height = be32(bytes + 20);
    handle->channels = 3;
    return true;
}

MAA_FRAMEWORK_API MaaImageRawData MaaImageBufferGetRawData(const MaaImageBuffer* handle)
{
    return handle ? const_cast<uint8_t*>(handle->raw.data()) : nullptr;
}

MAA_FRAMEWORK_API MaaImageEncodedData MaaImageBufferGetEncoded(const MaaImageBuffer* handle)
{
    return handle ? const_cast<uint8_t*>(handle->encoded.data()) : nullptr;
}

MAA_FRAMEWORK_API MaaSize MaaImageBufferGetEncodedSize(const MaaImageBuffer* handle)
{
    return handle ? handle->encoded.size() : 0;
}

MAA_FRAMEWORK_API int32_t MaaImageBufferWidth(const MaaImageBuffer* handle)
{
    return handle ? handle->width : 0;
}

MAA_FRAMEWORK_API int32_t MaaImageBufferHeight(const MaaImageBuffer* handle)
{
    return handle ? handle->height : 0;
}

MAA_FRAMEWORK_API int32_t MaaImageBufferChannels(const MaaImageBuffer* handle)
{
    return handle ? handle->channels : 0;
}

MAA_FRAMEWORK_API MaaImageListBuffer* MaaImageListBufferCreate()
{
    return new MaaImageListBuffer();
}

MAA_FRAMEWORK_API void MaaImageListBufferDestroy(MaaImageListBuffer* handle)
{
    delete handle;
}

MAA_FRAMEWORK_API MaaController* MaaAdbControllerCreate(
    const char* adb_path,
    const char* address,
    MaaAdbScreencapMethod screencap_methods,
    MaaAdbInputMethod input_methods,
    const char* config,
    const char* agent_path)
{
    return new MaaController();
}

MAA_FRAMEWORK_API MaaController* MaaWin32ControllerCreate(
    void* hWnd,
    MaaWin32ScreencapMethod screencap_method,
    MaaWin32InputMethod mouse_method,
    MaaWin32InputMethod keyboard_method)
{
    return new MaaController();
}

MAA_FRAMEWORK_API MaaController* MaaDbgControllerCreate(const char* read_path)
{
    return new MaaController();
}

MAA_FRAMEWORK_API void MaaControllerDestroy(MaaController* ctrl)
{
    delete ctrl;
}

MAA_FRAMEWORK_API MaaCtrlId MaaControllerPostConnection(MaaController* ctrl)
{
    if (ctrl) {
        ctrl->connected = true;
    }
    return 1;
}

MAA_FRAMEWORK_API MaaStatus MaaControllerWait(const MaaController* ctrl, MaaCtrlId id)
{
    return MaaStatus_Succeeded;
}

MAA_FRAMEWORK_API MaaStatus MaaControllerStatus(const MaaController* ctrl, MaaCtrlId id)
{
    return MaaStatus_Succeeded;
}

MAA_FRAMEWORK_API MaaBool MaaControllerConnected(const MaaController* ctrl)
{
    return ctrl && ctrl->connected;
}

MAA_FRAMEWORK_API MaaBool MaaControllerCachedImage(const MaaController* ctrl, MaaImageBuffer* buffer)
{
    if (!buffer) {
        return false;
    }
    buffer->width = 4;
    buffer->height = 4;
    buffer->channels = 3;
    buffer->raw.assign(4 * 4 * 3, 0x40);
    // minimal valid PNG payload
    static const uint8_t png[] = {
        0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A, 0x00, 0x00, 0x00, 0x0D, 0x49, 0x48, 0x44, 0x52,
        0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01, 0x08, 0x02, 0x00, 0x00, 0x00, 0x90, 0x77, 0x53,
        0xDE, 0x00, 0x00, 0x00, 0x0C, 0x49, 0x44, 0x41, 0x54, 0x08, 0xD7, 0x63, 0xF8, 0xCF, 0xC0, 0x00,
        0x00, 0x03, 0x01, 0x01, 0x00, 0x18, 0xDD, 0x8D, 0xB0, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4E,
        0x44, 0xAE, 0x42, 0x60, 0x82,
    };
    buffer->encoded.assign(png, png + sizeof(png));
    return true;
}

// 真机顺序依赖（MaaController.h:373 -> "not connected or no screenshot taken
// yet"）：首次截图之前 GetResolution 返回 false / 0x0，之后才给 1280x720。
// 门闩就是第一次 MaaControllerPostScreencap，由 g_screencap_count 表示。
MAA_FRAMEWORK_API MaaBool MaaControllerGetResolution(const MaaController* ctrl, int32_t* width, int32_t* height)
{
    if (g_screencap_count == 0) {
        if (width) {
            *width = 0;
        }
        if (height) {
            *height = 0;
        }
        return false;          // 与真机一致：截图前不可用
    }
    if (width) {
        *width = 1280;
    }
    if (height) {
        *height = 720;
    }
    return true;
}

MAA_FRAMEWORK_API MaaBool MaaControllerGetUuid(MaaController* ctrl, MaaStringBuffer* buffer)
{
    return MaaStringBufferSet(buffer, "mock-uuid");
}

MAA_FRAMEWORK_API MaaBool MaaControllerGetInfo(const MaaController* ctrl, MaaStringBuffer* buffer)
{
    return MaaStringBufferSet(buffer, "{\"mock\":true}");
}

MAA_FRAMEWORK_API MaaCtrlId MaaControllerPostScreencap(MaaController* ctrl)
{
    g_screencap_count += 1;
    return 1;
}

MAA_FRAMEWORK_API int32_t MaaMockScreencapCount() { return g_screencap_count; }

// 供测试显式复位「首次截图」门闩（与 MaaMockResetCounters 中清零的同一变量）。
MAA_FRAMEWORK_API void MaaMockResetScreencapCount() { g_screencap_count = 0; }

MAA_FRAMEWORK_API MaaCtrlId MaaControllerPostClick(MaaController* ctrl, int32_t x, int32_t y)
{
    return 2;
}

MAA_FRAMEWORK_API MaaCtrlId MaaControllerPostSwipe(MaaController* ctrl, int32_t x1, int32_t y1, int32_t x2, int32_t y2, int32_t duration)
{
    return 3;
}

MAA_FRAMEWORK_API MaaCtrlId MaaControllerPostInputText(MaaController* ctrl, const char* text)
{
    return 4;
}

MAA_FRAMEWORK_API MaaCtrlId MaaControllerPostClickKey(MaaController* ctrl, int32_t keycode)
{
    return 5;
}

MAA_FRAMEWORK_API MaaCtrlId MaaControllerPostScroll(MaaController* ctrl, int32_t dx, int32_t dy)
{
    g_last_scroll_dx = dx;
    g_last_scroll_dy = dy;
    g_scroll_count += 1;
    return 6;
}

// P1：手动操作三原语。计数 + 记录最后一次参数，供 input_primitives_test 断言。
MAA_FRAMEWORK_API MaaCtrlId MaaControllerPostTouchDown(
    MaaController* ctrl, int32_t contact, int32_t x, int32_t y, int32_t pressure)
{
    g_touch_down_count += 1;
    g_last_touch_x = x;
    g_last_touch_y = y;
    return 7;
}

MAA_FRAMEWORK_API MaaCtrlId MaaControllerPostTouchMove(
    MaaController* ctrl, int32_t contact, int32_t x, int32_t y, int32_t pressure)
{
    g_touch_move_count += 1;
    g_last_touch_x = x;
    g_last_touch_y = y;
    return 8;
}

MAA_FRAMEWORK_API MaaCtrlId MaaControllerPostTouchUp(MaaController* ctrl, int32_t contact)
{
    g_touch_up_count += 1;
    return 9;
}

MAA_FRAMEWORK_API int32_t MaaMockTouchDownCount() { return g_touch_down_count; }
MAA_FRAMEWORK_API int32_t MaaMockTouchMoveCount() { return g_touch_move_count; }
MAA_FRAMEWORK_API int32_t MaaMockTouchUpCount() { return g_touch_up_count; }
MAA_FRAMEWORK_API int32_t MaaMockLastTouchX() { return g_last_touch_x; }
MAA_FRAMEWORK_API int32_t MaaMockLastTouchY() { return g_last_touch_y; }
MAA_FRAMEWORK_API int32_t MaaMockScrollCount() { return g_scroll_count; }
MAA_FRAMEWORK_API int32_t MaaMockLastScrollDx() { return g_last_scroll_dx; }
MAA_FRAMEWORK_API int32_t MaaMockLastScrollDy() { return g_last_scroll_dy; }
MAA_FRAMEWORK_API void MaaMockResetCounters()
{
    g_touch_down_count = 0;
    g_touch_move_count = 0;
    g_touch_up_count = 0;
    g_scroll_count = 0;
    g_last_touch_x = 0;
    g_last_touch_y = 0;
    g_last_scroll_dx = 0;
    g_last_scroll_dy = 0;
    g_screencap_count = 0;
}

// P1: Session::set_option 依赖这个符号。mock 记录最后一次设置，供
// tests/session_set_option_test.cpp 断言（真机不需要，纯核对转发是否正确）。
namespace {
MaaCtrlOption g_last_option_key = MaaCtrlOption_Invalid;
uint64_t g_last_option_size = 0;
int32_t g_last_option_int = 0;
bool g_set_option_should_fail = false;
} // namespace

MAA_FRAMEWORK_API MaaBool MaaControllerSetOption(
    MaaController* ctrl, MaaCtrlOption key, MaaOptionValue value, MaaOptionValueSize val_size)
{
    if (g_set_option_should_fail) {
        return false;
    }
    g_last_option_key = key;
    g_last_option_size = val_size;
    g_last_option_int = (value && val_size >= sizeof(int32_t))
        ? *static_cast<const int32_t*>(value)
        : 0;
    return true;
}

MAA_FRAMEWORK_API int32_t MaaMockLastOptionKey()
{
    return static_cast<int32_t>(g_last_option_key);
}

MAA_FRAMEWORK_API uint64_t MaaMockLastOptionSize()
{
    return g_last_option_size;
}

MAA_FRAMEWORK_API int32_t MaaMockLastOptionInt()
{
    return g_last_option_int;
}

MAA_FRAMEWORK_API void MaaMockSetOptionShouldFail(int32_t value)
{
    g_set_option_should_fail = value != 0;
}

MAA_FRAMEWORK_API MaaResource* MaaResourceCreate()
{
    return new MaaResource();
}

MAA_FRAMEWORK_API void MaaResourceDestroy(MaaResource* res)
{
    delete res;
}

MAA_FRAMEWORK_API MaaResId MaaResourcePostBundle(MaaResource* res, const char* path)
{
    if (res) {
        res->loaded = true;
    }
    return 1;
}

MAA_FRAMEWORK_API MaaStatus MaaResourceWait(const MaaResource* res, MaaResId id)
{
    return MaaStatus_Succeeded;
}

MAA_FRAMEWORK_API MaaStatus MaaResourceStatus(const MaaResource* res, MaaResId id)
{
    return MaaStatus_Succeeded;
}

MAA_FRAMEWORK_API MaaBool MaaResourceLoaded(const MaaResource* res)
{
    return res && res->loaded;
}

MAA_FRAMEWORK_API MaaBool MaaResourceGetNodeList(const MaaResource* res, MaaStringListBuffer* buffer)
{
    if (!buffer) {
        return false;
    }
    const char* names[] = { "StartGame", "EnterGame", "DailyTask" };
    for (const char* name : names) {
        auto* item = new MaaStringBuffer { name };
        buffer->items.push_back(item);
    }
    return true;
}

MAA_FRAMEWORK_API MaaBool MaaResourceGetNodeData(
    MaaResource* res,
    const char* node_name,
    MaaStringBuffer* buffer)
{
    if (!buffer || !node_name) {
        return false;
    }
    *buffer = MaaStringBuffer {
        "{\"recognition\":\"TemplateMatch\",\"action\":\"Click\",\"target\":[0,0,100,100]}"
    };
    return true;
}

MAA_FRAMEWORK_API MaaTasker* MaaTaskerCreate()
{
    return new MaaTasker();
}

MAA_FRAMEWORK_API void MaaTaskerDestroy(MaaTasker* tasker)
{
    delete tasker;
}

MAA_FRAMEWORK_API MaaBool MaaTaskerBindResource(MaaTasker* tasker, MaaResource* res)
{
    if (tasker) {
        tasker->res = res;
    }
    return true;
}

MAA_FRAMEWORK_API MaaBool MaaTaskerBindController(MaaTasker* tasker, MaaController* ctrl)
{
    if (tasker) {
        tasker->ctrl = ctrl;
        tasker->inited = tasker->res != nullptr && tasker->ctrl != nullptr;
    }
    return true;
}

MAA_FRAMEWORK_API MaaBool MaaTaskerInited(const MaaTasker* tasker)
{
    return tasker && tasker->inited;
}

MAA_FRAMEWORK_API MaaTaskId MaaTaskerPostTask(MaaTasker* tasker, const char* entry, const char* pipeline_override)
{
    return 10;
}

MAA_FRAMEWORK_API MaaTaskId
    MaaTaskerPostRecognition(MaaTasker* tasker, const char* reco_type, const char* reco_param, const MaaImageBuffer* image)
{
    return 11;
}

MAA_FRAMEWORK_API MaaStatus MaaTaskerStatus(const MaaTasker* tasker, MaaTaskId id)
{
    return MaaStatus_Succeeded;
}

MAA_FRAMEWORK_API MaaBool MaaTaskerRunning(const MaaTasker* tasker)
{
    return false;
}

MAA_FRAMEWORK_API MaaTaskId MaaTaskerPostStop(MaaTasker* tasker)
{
    return 12;
}

MAA_FRAMEWORK_API MaaBool MaaTaskerGetTaskDetail(
    const MaaTasker* tasker,
    MaaTaskId task_id,
    MaaStringBuffer* entry,
    MaaNodeId* node_id_list,
    MaaSize* node_id_list_size,
    MaaStatus* status)
{
    if (status) {
        *status = MaaStatus_Succeeded;
    }
    MaaStringBufferSet(entry, "MockEntry");

    if (!node_id_list_size) {
        return false;
    }
    if (!node_id_list) {
        *node_id_list_size = 1;
        return true;
    }
    if (*node_id_list_size >= 1) {
        node_id_list[0] = 100;
        *node_id_list_size = 1;
    }
    return true;
}

MAA_FRAMEWORK_API MaaBool MaaTaskerGetNodeDetail(
    const MaaTasker* tasker,
    MaaNodeId node_id,
    MaaStringBuffer* node_name,
    MaaRecoId* reco_id,
    MaaActId* action_id,
    MaaBool* completed)
{
    MaaStringBufferSet(node_name, "MockNode");
    if (reco_id) {
        *reco_id = 200;
    }
    if (action_id) {
        *action_id = 300;
    }
    if (completed) {
        *completed = true;
    }
    return true;
}

MAA_FRAMEWORK_API MaaBool MaaTaskerGetRecognitionDetail(
    const MaaTasker* tasker,
    MaaRecoId reco_id,
    MaaStringBuffer* node_name,
    MaaStringBuffer* algorithm,
    MaaBool* hit,
    MaaRect* box,
    MaaStringBuffer* detail_json,
    MaaImageBuffer* raw,
    MaaImageListBuffer* draws)
{
    MaaStringBufferSet(node_name, "MockNode");
    MaaStringBufferSet(algorithm, "OCR");
    if (hit) {
        *hit = true;
    }
    if (box) {
        box->x = 10;
        box->y = 20;
        box->width = 100;
        box->height = 40;
    }
    MaaStringBufferSet(detail_json, "{\"text\":\"mock\",\"recognition\":{\"algorithm\":\"OCR\"}}");
    return true;
}

MAA_FRAMEWORK_API MaaBool MaaTaskerGetActionDetail(
    const MaaTasker* tasker,
    MaaActId action_id,
    MaaStringBuffer* node_name,
    MaaStringBuffer* action,
    MaaRect* box,
    MaaBool* success,
    MaaStringBuffer* detail_json)
{
    MaaStringBufferSet(node_name, "MockNode");
    MaaStringBufferSet(action, "Click");
    if (box) {
        box->x = 10;
        box->y = 20;
        box->width = 100;
        box->height = 40;
    }
    if (success) {
        *success = true;
    }
    MaaStringBufferSet(detail_json, "{\"action\":\"Click\"}");
    return true;
}

} // extern "C"
