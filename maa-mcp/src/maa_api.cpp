/**
 * @file maa_api.cpp
 * @brief Runtime binding of the MaaFramework C API and session implementation.
 */

#include "maa_mcp/maa_api.hpp"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <system_error>
#include <thread>

#include "maa_mcp/util.hpp"

#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace maa {

namespace {

struct Api
{
#define MAA_API_FN(name) decltype(&::name) fn_##name = nullptr;
    MAA_API_FN(MaaTaskerCreate)
    MAA_API_FN(MaaTaskerDestroy)
    MAA_API_FN(MaaTaskerBindResource)
    MAA_API_FN(MaaTaskerBindController)
    MAA_API_FN(MaaTaskerInited)
    MAA_API_FN(MaaTaskerPostTask)
    MAA_API_FN(MaaTaskerPostRecognition)
    MAA_API_FN(MaaTaskerStatus)
    MAA_API_FN(MaaTaskerRunning)
    MAA_API_FN(MaaTaskerPostStop)
    MAA_API_FN(MaaTaskerGetTaskDetail)
    MAA_API_FN(MaaTaskerGetNodeDetail)
    MAA_API_FN(MaaTaskerGetRecognitionDetail)
    MAA_API_FN(MaaTaskerGetActionDetail)

    MAA_API_FN(MaaResourceCreate)
    MAA_API_FN(MaaResourceDestroy)
    MAA_API_FN(MaaResourcePostBundle)
    MAA_API_FN(MaaResourceWait)
    MAA_API_FN(MaaResourceStatus)
    MAA_API_FN(MaaResourceLoaded)
    MAA_API_FN(MaaResourceGetNodeList)
    MAA_API_FN(MaaResourceGetNodeData)
    MAA_API_FN(MaaResourcePostOcrModel)

    MAA_API_FN(MaaAdbControllerCreate)
    MAA_API_FN(MaaWin32ControllerCreate)
    MAA_API_FN(MaaDbgControllerCreate)
    MAA_API_FN(MaaControllerDestroy)
    MAA_API_FN(MaaControllerPostConnection)
    MAA_API_FN(MaaControllerWait)
    MAA_API_FN(MaaControllerStatus)
    MAA_API_FN(MaaControllerConnected)
    MAA_API_FN(MaaControllerCachedImage)
    MAA_API_FN(MaaControllerGetResolution)
    MAA_API_FN(MaaControllerGetUuid)
    MAA_API_FN(MaaControllerGetInfo)
    MAA_API_FN(MaaControllerPostScreencap)
    MAA_API_FN(MaaControllerPostClick)
    MAA_API_FN(MaaControllerPostSwipe)
    MAA_API_FN(MaaControllerPostInputText)
    MAA_API_FN(MaaControllerPostClickKey)
    MAA_API_FN(MaaControllerPostScroll)
    // P1：之前完全没绑定，导致 ScreenshotTargetShortSide / UseRawSize 无法设置，
    // 只能依赖 MaaFramework 的默认值（ControllerAgent.h:331 short_side=720）。
    MAA_API_FN(MaaControllerSetOption)
    // P1：「手动操作」三原语。长按/拖动必须用 touch down/move/up，
    // 不能用 PostSwipe（它会在 duration 内插值出多个 move 事件）。
    MAA_API_FN(MaaControllerPostTouchDown)
    MAA_API_FN(MaaControllerPostTouchMove)
    MAA_API_FN(MaaControllerPostTouchUp)

    MAA_API_FN(MaaStringBufferCreate)
    MAA_API_FN(MaaStringBufferDestroy)
    MAA_API_FN(MaaStringBufferGet)
    MAA_API_FN(MaaStringListBufferCreate)
    MAA_API_FN(MaaStringListBufferDestroy)
    MAA_API_FN(MaaStringListBufferSize)
    MAA_API_FN(MaaStringListBufferAt)
    MAA_API_FN(MaaImageBufferCreate)
    MAA_API_FN(MaaImageBufferDestroy)
    MAA_API_FN(MaaImageBufferGetRawData)
    MAA_API_FN(MaaImageBufferGetEncoded)
    MAA_API_FN(MaaImageBufferGetEncodedSize)
    MAA_API_FN(MaaImageBufferSetEncoded)
    MAA_API_FN(MaaImageBufferWidth)
    MAA_API_FN(MaaImageBufferHeight)
    MAA_API_FN(MaaImageBufferChannels)
    MAA_API_FN(MaaImageListBufferCreate)
    MAA_API_FN(MaaImageListBufferDestroy)
#undef MAA_API_FN
};

struct ToolkitApi
{
#define MAA_API_FN(name) decltype(&::name) fn_##name = nullptr;
    MAA_API_FN(MaaToolkitAdbDeviceListCreate)
    MAA_API_FN(MaaToolkitAdbDeviceListDestroy)
    MAA_API_FN(MaaToolkitAdbDeviceFind)
    MAA_API_FN(MaaToolkitAdbDeviceListSize)
    MAA_API_FN(MaaToolkitAdbDeviceListAt)
    MAA_API_FN(MaaToolkitAdbDeviceGetName)
    MAA_API_FN(MaaToolkitAdbDeviceGetAdbPath)
    MAA_API_FN(MaaToolkitAdbDeviceGetAddress)
    MAA_API_FN(MaaToolkitAdbDeviceGetScreencapMethods)
    MAA_API_FN(MaaToolkitAdbDeviceGetInputMethods)
    MAA_API_FN(MaaToolkitDesktopWindowListCreate)
    MAA_API_FN(MaaToolkitDesktopWindowListDestroy)
    MAA_API_FN(MaaToolkitDesktopWindowFindAll)
    MAA_API_FN(MaaToolkitDesktopWindowListSize)
    MAA_API_FN(MaaToolkitDesktopWindowListAt)
    MAA_API_FN(MaaToolkitDesktopWindowGetHandle)
    MAA_API_FN(MaaToolkitDesktopWindowGetWindowName)
    MAA_API_FN(MaaToolkitDesktopWindowGetClassName)
#undef MAA_API_FN
};

Api g_api;
ToolkitApi g_toolkit;

void* dl_open(const std::string& path)
{
#ifdef _WIN32
    return (void*)LoadLibraryA(path.c_str());
#else
    return dlopen(path.c_str(), RTLD_NOW | RTLD_GLOBAL);
#endif
}

void dl_close(void* handle)
{
    if (!handle) {
        return;
    }
#ifdef _WIN32
    FreeLibrary((HMODULE)handle);
#else
    dlclose(handle);
#endif
}

void* dl_sym(void* handle, const char* name)
{
#ifdef _WIN32
    return (void*)GetProcAddress((HMODULE)handle, name);
#else
    return dlsym(handle, name);
#endif
}

std::string dll_error()
{
#ifdef _WIN32
    return "windows error " + std::to_string(GetLastError());
#else
    const char* e = dlerror();
    return e ? e : "unknown error";
#endif
}

template <typename T>
bool resolve(T& fn, void* handle, const char* name, std::string& missing)
{
    void* sym = dl_sym(handle, name);
    if (!sym) {
        missing += missing.empty() ? name : (std::string(", ") + name);
        return false;
    }
    fn = reinterpret_cast<T>(sym);
    return true;
}

std::string join_path(const std::string& dir, const std::string& name)
{
    if (dir.empty()) {
        return name;
    }
    char sep = '/';
#ifdef _WIN32
    sep = '\\';
#endif
    if (dir.back() == '/' || dir.back() == '\\') {
        return dir + name;
    }
    return dir + sep + name;
}

class StringBuf
{
public:
    StringBuf() : handle_(g_api.fn_MaaStringBufferCreate()) {}
    ~StringBuf()
    {
        if (handle_) {
            g_api.fn_MaaStringBufferDestroy(handle_);
        }
    }
    StringBuf(const StringBuf&) = delete;
    StringBuf& operator=(const StringBuf&) = delete;

    MaaStringBuffer* get() const { return handle_; }
    std::string str() const
    {
        if (!handle_) {
            return {};
        }
        const char* s = g_api.fn_MaaStringBufferGet(handle_);
        return s ? s : "";
    }

private:
    MaaStringBuffer* handle_ = nullptr;
};

mjson::Value box_to_json(const MaaRect& box)
{
    mjson::Value v = mjson::Value::object();
    v.set("x", box.x);
    v.set("y", box.y);
    v.set("w", box.width);
    v.set("h", box.height);
    return v;
}

void put_json_field(mjson::Value& out, const char* key, const std::string& json_text)
{
    if (json_text.empty()) {
        return;
    }
    mjson::Value parsed;
    std::string err;
    if (mjson::Value::parse(json_text, parsed, err)) {
        out.set(key, parsed);
    }
    else {
        out.set(key, json_text);
    }
}

std::string status_name(MaaStatus status)
{
    switch (status) {
    case MaaStatus_Pending: return "pending";
    case MaaStatus_Running: return "running";
    case MaaStatus_Succeeded: return "succeeded";
    case MaaStatus_Failed: return "failed";
    default: return "invalid";
    }
}

uint64_t parse_handle(const std::string& text)
{
    if (text.empty()) {
        return 0;
    }
    return std::strtoull(text.c_str(), nullptr, 0);
}

} // namespace

Session::~Session()
{
    disconnect();
}

bool Session::load(const std::string& framework_dir, std::string& err)
{
    if (loaded_) {
        return true;
    }

#ifdef _WIN32
    if (!framework_dir.empty()) {
        SetDllDirectoryA(framework_dir.c_str());
    }
#endif

    framework_dll_ = dl_open(join_path(framework_dir, "MaaFramework.dll"));
    if (!framework_dll_) {
        framework_dll_ = dl_open(join_path(framework_dir, "libMaaFramework.so"));
    }
    if (!framework_dll_) {
        framework_dll_ = dl_open(join_path(framework_dir, "libMaaFramework.dylib"));
    }
    if (!framework_dll_ && framework_dir.empty()) {
        // 只有调用方没给目录时才走裸名查找；给了目录却找不到 = 明确失败，
        // 否则会被上一个 attach 设过的 DLL 目录"兜住"，热插拔就失去边界。
        framework_dll_ = dl_open("MaaFramework.dll");
    }
    if (!framework_dll_) {
        err = "cannot load MaaFramework library: " + dll_error();
        return false;
    }

    toolkit_dll_ = dl_open(join_path(framework_dir, "MaaToolkit.dll"));
    if (!toolkit_dll_) {
        toolkit_dll_ = dl_open(join_path(framework_dir, "libMaaToolkit.so"));
    }
    if (!toolkit_dll_ && framework_dir.empty()) {
        toolkit_dll_ = dl_open("MaaToolkit.dll");
    }

    std::string missing;
#define MAA_RESOLVE(name) resolve(g_api.fn_##name, framework_dll_, #name, missing);
    MAA_RESOLVE(MaaTaskerCreate)
    MAA_RESOLVE(MaaTaskerDestroy)
    MAA_RESOLVE(MaaTaskerBindResource)
    MAA_RESOLVE(MaaTaskerBindController)
    MAA_RESOLVE(MaaTaskerInited)
    MAA_RESOLVE(MaaTaskerPostTask)
    MAA_RESOLVE(MaaTaskerPostRecognition)
    MAA_RESOLVE(MaaTaskerStatus)
    MAA_RESOLVE(MaaTaskerRunning)
    MAA_RESOLVE(MaaTaskerPostStop)
    MAA_RESOLVE(MaaTaskerGetTaskDetail)
    MAA_RESOLVE(MaaTaskerGetNodeDetail)
    MAA_RESOLVE(MaaTaskerGetRecognitionDetail)
    MAA_RESOLVE(MaaTaskerGetActionDetail)
    MAA_RESOLVE(MaaResourceCreate)
    MAA_RESOLVE(MaaResourceDestroy)
    MAA_RESOLVE(MaaResourcePostBundle)
    MAA_RESOLVE(MaaResourceWait)
    MAA_RESOLVE(MaaResourceStatus)
    MAA_RESOLVE(MaaResourceLoaded)
    MAA_RESOLVE(MaaResourceGetNodeList)
    MAA_RESOLVE(MaaResourceGetNodeData)
    // OCR 模型 API 可选：老版本框架缺此符号，缺失不应导致整体加载失败
    {
        std::string ocr_missing;
        resolve(g_api.fn_MaaResourcePostOcrModel, framework_dll_, "MaaResourcePostOcrModel", ocr_missing);
    }
    MAA_RESOLVE(MaaAdbControllerCreate)
    MAA_RESOLVE(MaaWin32ControllerCreate)
    MAA_RESOLVE(MaaDbgControllerCreate)
    MAA_RESOLVE(MaaControllerDestroy)
    MAA_RESOLVE(MaaControllerPostConnection)
    MAA_RESOLVE(MaaControllerWait)
    MAA_RESOLVE(MaaControllerStatus)
    MAA_RESOLVE(MaaControllerConnected)
    MAA_RESOLVE(MaaControllerCachedImage)
    MAA_RESOLVE(MaaControllerGetResolution)
    MAA_RESOLVE(MaaControllerGetUuid)
    MAA_RESOLVE(MaaControllerGetInfo)
    MAA_RESOLVE(MaaControllerPostScreencap)
    MAA_RESOLVE(MaaControllerPostClick)
    MAA_RESOLVE(MaaControllerPostSwipe)
    MAA_RESOLVE(MaaControllerPostInputText)
    MAA_RESOLVE(MaaControllerPostClickKey)
    MAA_RESOLVE(MaaControllerPostScroll)
    MAA_RESOLVE(MaaControllerSetOption)
    MAA_RESOLVE(MaaControllerPostTouchDown)
    MAA_RESOLVE(MaaControllerPostTouchMove)
    MAA_RESOLVE(MaaControllerPostTouchUp)
    MAA_RESOLVE(MaaStringBufferCreate)
    MAA_RESOLVE(MaaStringBufferDestroy)
    MAA_RESOLVE(MaaStringBufferGet)
    MAA_RESOLVE(MaaStringListBufferCreate)
    MAA_RESOLVE(MaaStringListBufferDestroy)
    MAA_RESOLVE(MaaStringListBufferSize)
    MAA_RESOLVE(MaaStringListBufferAt)
    MAA_RESOLVE(MaaImageBufferCreate)
    MAA_RESOLVE(MaaImageBufferDestroy)
    MAA_RESOLVE(MaaImageBufferGetRawData)
    MAA_RESOLVE(MaaImageBufferGetEncoded)
    MAA_RESOLVE(MaaImageBufferGetEncodedSize)
    MAA_RESOLVE(MaaImageBufferSetEncoded)
    MAA_RESOLVE(MaaImageBufferWidth)
    MAA_RESOLVE(MaaImageBufferHeight)
    MAA_RESOLVE(MaaImageBufferChannels)
    MAA_RESOLVE(MaaImageListBufferCreate)
    MAA_RESOLVE(MaaImageListBufferDestroy)
#undef MAA_RESOLVE

    if (!missing.empty()) {
        err = "missing symbols in MaaFramework: " + missing;
        return false;
    }

    if (toolkit_dll_) {
        std::string tk_missing;
#define MAA_RESOLVE_TK(name) resolve(g_toolkit.fn_##name, toolkit_dll_, #name, tk_missing);
        MAA_RESOLVE_TK(MaaToolkitAdbDeviceListCreate)
        MAA_RESOLVE_TK(MaaToolkitAdbDeviceListDestroy)
        MAA_RESOLVE_TK(MaaToolkitAdbDeviceFind)
        MAA_RESOLVE_TK(MaaToolkitAdbDeviceListSize)
        MAA_RESOLVE_TK(MaaToolkitAdbDeviceListAt)
        MAA_RESOLVE_TK(MaaToolkitAdbDeviceGetName)
        MAA_RESOLVE_TK(MaaToolkitAdbDeviceGetAdbPath)
        MAA_RESOLVE_TK(MaaToolkitAdbDeviceGetAddress)
        MAA_RESOLVE_TK(MaaToolkitAdbDeviceGetScreencapMethods)
        MAA_RESOLVE_TK(MaaToolkitAdbDeviceGetInputMethods)
        MAA_RESOLVE_TK(MaaToolkitDesktopWindowListCreate)
        MAA_RESOLVE_TK(MaaToolkitDesktopWindowListDestroy)
        MAA_RESOLVE_TK(MaaToolkitDesktopWindowFindAll)
        MAA_RESOLVE_TK(MaaToolkitDesktopWindowListSize)
        MAA_RESOLVE_TK(MaaToolkitDesktopWindowListAt)
        MAA_RESOLVE_TK(MaaToolkitDesktopWindowGetHandle)
        MAA_RESOLVE_TK(MaaToolkitDesktopWindowGetWindowName)
        MAA_RESOLVE_TK(MaaToolkitDesktopWindowGetClassName)
#undef MAA_RESOLVE_TK
    }

    if (auto set_option = reinterpret_cast<decltype(&::MaaGlobalSetOption)>(
            dl_sym(framework_dll_, "MaaGlobalSetOption"))) {
        MaaLoggingLevel stdout_level = MaaLoggingLevel_Off;
        set_option(MaaGlobalOption_StdoutLevel, &stdout_level, sizeof(stdout_level));
    }

    loaded_ = true;
    return true;
}

void Session::disconnect()
{
    if (tasker_) {
        g_api.fn_MaaTaskerDestroy(tasker_);
        tasker_ = nullptr;
    }
    if (resource_) {
        g_api.fn_MaaResourceDestroy(resource_);
        resource_ = nullptr;
    }
    if (controller_) {
        g_api.fn_MaaControllerDestroy(controller_);
        controller_ = nullptr;
    }
}

bool Session::unload(std::string& err)
{
    // 顺序很重要：先用旧函数指针销毁对象，再释放 DLL，最后把指针表清零。
    disconnect();
    dl_close(toolkit_dll_);
    dl_close(framework_dll_);
    toolkit_dll_ = nullptr;
    framework_dll_ = nullptr;
    g_api = Api{};
    g_toolkit = ToolkitApi{};
    loaded_ = false;
    err.clear();
    return true;
}

bool Session::connect(const ConnectArgs& args, mjson::Value& out, std::string& err)
{
    if (!loaded_) {
        err = "MaaFramework is not loaded";
        return false;
    }

    disconnect();

    controller_type_ = args.controller.empty() ? "adb" : args.controller;
    device_ = args.device;
    resource_path_ = args.resource_path;
    if (!args.image_dir.empty()) {
        image_dir_ = args.image_dir;
    }

    if (controller_type_ == "adb") {
        std::string config = args.config;
        if (config.empty() && !args.mumu_path.empty()) {
            std::string root = args.mumu_path;
            for (char& c : root) {
                if (c == '\\') {
                    c = '/';
                }
            }
            config = "{\"extras\":{\"mumu\":{\"enable\":true,\"path\":\"" + root
                + "\",\"index\":" + std::to_string(args.mumu_index) + "}}}";
        }
        if (config.empty()) {
            config = "{}";
        }
        controller_ = g_api.fn_MaaAdbControllerCreate(
            args.adb_path.c_str(),
            device_.c_str(),
            args.screencap != 0 ? args.screencap : MaaAdbScreencapMethod_Default,
            MaaAdbInputMethod_Default,
            config.c_str(),
            "");
    }
    else if (controller_type_ == "win32") {
        controller_ = g_api.fn_MaaWin32ControllerCreate(
            reinterpret_cast<void*>(static_cast<uintptr_t>(parse_handle(device_))),
            MaaWin32ScreencapMethod_DXGI_DesktopDup_Window,
            MaaWin32InputMethod_SendMessage,
            MaaWin32InputMethod_SendMessage);
    }
    else if (controller_type_ == "dbg") {
        controller_ = g_api.fn_MaaDbgControllerCreate(device_.empty() ? nullptr : device_.c_str());
    }
    else {
        err = "unknown controller type: " + controller_type_ + " (expected adb, win32 or dbg)";
        return false;
    }

    if (!controller_) {
        err = "failed to create " + controller_type_ + " controller";
        return false;
    }

    MaaCtrlId conn_id = g_api.fn_MaaControllerPostConnection(controller_);
    MaaStatus conn_status = g_api.fn_MaaControllerWait(controller_, conn_id);
    if (conn_status != MaaStatus_Succeeded || !g_api.fn_MaaControllerConnected(controller_)) {
        err = "controller connection failed";
        return false;
    }

    // P1：显式钉住截图缩放，不再依赖框架默认值。
    // 失败只告警不中断连接——截图目标设不上不该让整个会话起不来，
    // 但必须在 out 里留痕，避免「以为设了其实没设」。
    mjson::Value shot;
    std::string shot_err;
    if (!set_screenshot_option("short_side_720", shot, shot_err)) {
        shot = mjson::Value::object();
        shot.set("error", shot_err);
    }

    resource_ = g_api.fn_MaaResourceCreate();
    if (!resource_) {
        err = "failed to create resource";
        return false;
    }

    if (!resource_path_.empty()) {
        MaaResId res_id = g_api.fn_MaaResourcePostBundle(resource_, resource_path_.c_str());
        MaaStatus res_status = g_api.fn_MaaResourceWait(resource_, res_id);
        if (res_status != MaaStatus_Succeeded) {
            err = "failed to load resource bundle: " + resource_path_;
            return false;
        }
    }

    bool ocr_model_loaded = false;
    std::string ocr_model_error;
    // OCR 模型：资源包下若有 PaddleOCR/{det,rec} 就显式注册。
    // 不注册时 MaaFramework 的 OCR 会静默返回 0 条结果。
    if (g_api.fn_MaaResourcePostOcrModel) {
        const std::string ocr_dir = join_path(resource_path_, "PaddleOCR");
        std::filesystem::path ocr_path(ocr_dir);
        std::error_code ocr_ec;
        if (std::filesystem::exists(ocr_path, ocr_ec)) {
            const MaaResId ocr_id = g_api.fn_MaaResourcePostOcrModel(resource_, ocr_dir.c_str());
            const MaaStatus ocr_status = g_api.fn_MaaResourceWait(resource_, ocr_id);
            ocr_model_loaded = ocr_status == MaaStatus_Succeeded;
            if (!ocr_model_loaded) {
                ocr_model_error = "PostOcrModel failed: " + ocr_dir;
            }
        }
        else {
            ocr_model_error = "PaddleOCR dir absent: " + ocr_dir;
        }
    }
    else {
        ocr_model_error = "MaaResourcePostOcrModel unavailable";
    }

    tasker_ = g_api.fn_MaaTaskerCreate();
    if (!tasker_) {
        err = "failed to create tasker";
        return false;
    }
    g_api.fn_MaaTaskerBindResource(tasker_, resource_);
    g_api.fn_MaaTaskerBindController(tasker_, controller_);

    if (!g_api.fn_MaaTaskerInited(tasker_)) {
        err = "tasker is not initialized";
        return false;
    }

    out = mjson::Value::object();
    out.set("connected", true);
    out.set("controller", controller_type_);
    out.set("device", device_);
    out.set("resource_path", resource_path_);
    out.set("resource_loaded", g_api.fn_MaaResourceLoaded(resource_));
    out.set("ocr_model_loaded", ocr_model_loaded);
    if (!ocr_model_error.empty()) {
        out.set("ocr_model_error", ocr_model_error);
    }
    if (!shot.is_null()) {
        out.set("screenshot_target", shot);
    }

    int32_t width = 0;
    int32_t height = 0;
    if (g_api.fn_MaaControllerGetResolution(controller_, &width, &height)) {
        mjson::Value res = mjson::Value::object();
        res.set("width", width);
        res.set("height", height);
        out.set("resolution", res);
    }

    StringBuf uuid;
    if (g_api.fn_MaaControllerGetUuid(controller_, uuid.get())) {
        out.set("uuid", uuid.str());
    }

    return true;
}

bool Session::capture(MaaImageBuffer** out, std::string& err)
{
    if (!controller_) {
        err = "controller is not connected";
        return false;
    }

    MaaCtrlId id = g_api.fn_MaaControllerPostScreencap(controller_);
    g_api.fn_MaaControllerWait(controller_, id);

    MaaImageBuffer* buffer = g_api.fn_MaaImageBufferCreate();
    if (!buffer) {
        err = "failed to create image buffer";
        return false;
    }
    if (!g_api.fn_MaaControllerCachedImage(controller_, buffer)) {
        g_api.fn_MaaImageBufferDestroy(buffer);
        err = "no screenshot available";
        return false;
    }

    *out = buffer;
    return true;
}

bool Session::capture_png(
    std::vector<uint8_t>& png,
    int32_t& width,
    int32_t& height,
    int32_t& channels,
    std::string& err)
{
    png.clear();

    MaaImageBuffer* buffer = nullptr;
    if (!capture(&buffer, err)) {
        return false;
    }

    width = g_api.fn_MaaImageBufferWidth(buffer);
    height = g_api.fn_MaaImageBufferHeight(buffer);
    channels = g_api.fn_MaaImageBufferChannels(buffer);

    uint8_t* encoded = g_api.fn_MaaImageBufferGetEncoded(buffer);
    MaaSize encoded_size = g_api.fn_MaaImageBufferGetEncodedSize(buffer);
    if (encoded && encoded_size > 0) {
        png.assign(encoded, encoded + encoded_size);
    }
    else {
        auto* raw = static_cast<uint8_t*>(g_api.fn_MaaImageBufferGetRawData(buffer));
        png = util::encode_png(raw, width, height, channels);
    }
    g_api.fn_MaaImageBufferDestroy(buffer);

    if (png.empty()) {
        err = "failed to encode screenshot";
        return false;
    }

    last_width_ = width;
    last_height_ = height;
    return true;
}

bool Session::node_data(const std::string& node, std::string& json, std::string& err)
{
    if (!resource_) {
        err = "resource is not loaded";
        return false;
    }

    StringBuf buffer;
    if (!g_api.fn_MaaResourceGetNodeData(resource_, node.c_str(), buffer.get())) {
        err = "node not found: " + node;
        return false;
    }

    json = buffer.str();
    if (json.empty()) {
        err = "node data is empty: " + node;
        return false;
    }
    return true;
}

bool Session::screenshot(bool save, mjson::Value& out, std::string& err)
{
    std::vector<uint8_t> png;
    int32_t width = 0;
    int32_t height = 0;
    int32_t channels = 0;
    if (!capture_png(png, width, height, channels, err)) {
        return false;
    }

    out = mjson::Value::object();
    out.set("width", width);
    out.set("height", height);
    out.set("channels", channels);

    if (save && !image_dir_.empty()) {
        auto now = std::chrono::system_clock::now();
        auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count();
        std::string path = join_path(image_dir_, "maa_screenshot_" + std::to_string(ms) + ".png");
        std::ofstream file(path, std::ios::binary);
        if (file) {
            file.write(reinterpret_cast<const char*>(png.data()), static_cast<std::streamsize>(png.size()));
            out.set("path", path);
        }
    }

    out.set("image_base64", util::base64_encode(png.data(), png.size()));
    return true;
}

bool Session::capture_raw(
    std::vector<uint8_t>& raw,
    int32_t& width,
    int32_t& height,
    int32_t& channels,
    std::string& err)
{
    MaaImageBuffer* buffer = nullptr;
    if (!capture(&buffer, err)) {
        return false;
    }

    width = g_api.fn_MaaImageBufferWidth(buffer);
    height = g_api.fn_MaaImageBufferHeight(buffer);
    channels = g_api.fn_MaaImageBufferChannels(buffer);
    auto* data = static_cast<uint8_t*>(g_api.fn_MaaImageBufferGetRawData(buffer));
    if (!data || width <= 0 || height <= 0 || (channels != 3 && channels != 4)) {
        g_api.fn_MaaImageBufferDestroy(buffer);
        err = "screenshot raw data is unavailable";
        return false;
    }

    size_t size = static_cast<size_t>(width) * height * channels;
    raw.assign(data, data + size);
    g_api.fn_MaaImageBufferDestroy(buffer);
    return true;
}

bool Session::reload_resource(std::string& err)
{
    if (!resource_) {
        err = "resource is not loaded, call maa_connect first";
        return false;
    }
    if (resource_path_.empty()) {
        err = "resource path is empty";
        return false;
    }

    MaaResId id = g_api.fn_MaaResourcePostBundle(resource_, resource_path_.c_str());
    if (id == 0) {
        err = "failed to post resource bundle";
        return false;
    }
    if (g_api.fn_MaaResourceWait(resource_, id) != MaaStatus_Succeeded) {
        err = "failed to reload resource bundle";
        return false;
    }
    return true;
}

bool Session::wait_task(MaaTaskId id, int timeout_ms, std::string& err)
{
    auto start = std::chrono::steady_clock::now();
    while (true) {
        MaaStatus status = g_api.fn_MaaTaskerStatus(tasker_, id);
        if (status != MaaStatus_Pending && status != MaaStatus_Running) {
            return true;
        }
        auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                           std::chrono::steady_clock::now() - start)
                           .count();
        if (timeout_ms > 0 && elapsed > timeout_ms) {
            err = "task timeout after " + std::to_string(elapsed) + " ms";
            return false;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
}

void Session::collect_task_nodes(MaaTaskId task_id, mjson::Value& out)
{
    StringBuf entry;
    MaaSize size = 0;
    MaaStatus status = MaaStatus_Invalid;

    g_api.fn_MaaTaskerGetTaskDetail(tasker_, task_id, entry.get(), nullptr, &size, &status);

    std::vector<MaaNodeId> node_ids(size ? size : 0);
    if (size > 0) {
        g_api.fn_MaaTaskerGetTaskDetail(tasker_, task_id, entry.get(), node_ids.data(), &size, &status);
    }

    out.set("entry", entry.str());
    out.set("status", status_name(status));

    mjson::Value nodes = mjson::Value::array();
    for (MaaNodeId node_id : node_ids) {
        StringBuf node_name;
        MaaRecoId reco_id = 0;
        MaaActId action_id = 0;
        MaaBool completed = false;
        if (!g_api.fn_MaaTaskerGetNodeDetail(tasker_, node_id, node_name.get(), &reco_id, &action_id, &completed)) {
            continue;
        }

        mjson::Value node = mjson::Value::object();
        node.set("name", node_name.str());
        node.set("completed", static_cast<bool>(completed));

        if (reco_id != 0) {
            StringBuf reco_node;
            StringBuf algorithm;
            StringBuf detail;
            MaaBool hit = false;
            MaaRect box { 0, 0, 0, 0 };
            MaaImageBuffer* raw = g_api.fn_MaaImageBufferCreate();
            MaaImageListBuffer* draws = g_api.fn_MaaImageListBufferCreate();
            if (g_api.fn_MaaTaskerGetRecognitionDetail(
                    tasker_,
                    reco_id,
                    reco_node.get(),
                    algorithm.get(),
                    &hit,
                    &box,
                    detail.get(),
                    raw,
                    draws)) {
                mjson::Value reco = mjson::Value::object();
                reco.set("algorithm", algorithm.str());
                reco.set("hit", static_cast<bool>(hit));
                reco.set("box", box_to_json(box));
                put_json_field(reco, "detail", detail.str());
                node.set("recognition", reco);
            }
            if (raw) {
                g_api.fn_MaaImageBufferDestroy(raw);
            }
            if (draws) {
                g_api.fn_MaaImageListBufferDestroy(draws);
            }
        }

        if (action_id != 0) {
            StringBuf act_node;
            StringBuf action;
            StringBuf detail;
            MaaRect box { 0, 0, 0, 0 };
            MaaBool success = false;
            if (g_api.fn_MaaTaskerGetActionDetail(
                    tasker_,
                    action_id,
                    act_node.get(),
                    action.get(),
                    &box,
                    &success,
                    detail.get())) {
                mjson::Value act = mjson::Value::object();
                act.set("type", action.str());
                act.set("success", static_cast<bool>(success));
                act.set("box", box_to_json(box));
                put_json_field(act, "detail", detail.str());
                node.set("action", act);
            }
        }

        nodes.push_back(node);
    }

    out.set("nodes", nodes);
}

bool Session::recognize_on_image(
    const std::vector<uint8_t>& png,
    const std::string& type,
    const std::string& param_json,
    mjson::Value& out,
    std::string& err)
{
    if (!ready()) {
        err = "not connected, call maa_connect first";
        return false;
    }
    if (png.empty()) {
        err = "recognize_on_image requires a non-empty PNG";
        return false;
    }
    if (!g_api.fn_MaaImageBufferSetEncoded) {
        err = "MaaImageBufferSetEncoded is not available in this MaaFramework build";
        return false;
    }

    MaaImageBuffer* buffer = g_api.fn_MaaImageBufferCreate();
    if (!buffer) {
        err = "failed to create image buffer";
        return false;
    }
    if (!g_api.fn_MaaImageBufferSetEncoded(
            buffer, const_cast<uint8_t*>(png.data()), static_cast<MaaSize>(png.size()))) {
        g_api.fn_MaaImageBufferDestroy(buffer);
        err = "failed to load PNG into image buffer";
        return false;
    }

    const MaaTaskId task_id = g_api.fn_MaaTaskerPostRecognition(
        tasker_, type.c_str(), param_json.empty() ? "{}" : param_json.c_str(), buffer);
    g_api.fn_MaaImageBufferDestroy(buffer);
    if (task_id == 0) {
        err = "failed to post recognition on image";
        return false;
    }
    if (!wait_task(task_id, 30000, err)) {
        return false;
    }

    out = mjson::Value::object();
    out.set("type", type);
    StringBuf entry;
    MaaSize size = 0;
    MaaStatus status = MaaStatus_Invalid;
    g_api.fn_MaaTaskerGetTaskDetail(tasker_, task_id, entry.get(), nullptr, &size, &status);
    std::vector<MaaNodeId> node_ids(size ? size : 0);
    if (size > 0) {
        g_api.fn_MaaTaskerGetTaskDetail(tasker_, task_id, entry.get(), node_ids.data(), &size, &status);
    }
    out.set("status", status_name(status));
    if (node_ids.empty()) {
        out.set("hit", false);
        return true;
    }

    StringBuf node_name;
    MaaRecoId reco_id = 0;
    MaaActId action_id = 0;
    MaaBool completed = false;
    g_api.fn_MaaTaskerGetNodeDetail(
        tasker_, node_ids.back(), node_name.get(), &reco_id, &action_id, &completed);
    if (reco_id == 0) {
        out.set("hit", false);
        return true;
    }

    StringBuf algo;
    StringBuf detail;
    MaaBool hit = false;
    MaaRect box { 0, 0, 0, 0 };
    MaaImageBuffer* raw = g_api.fn_MaaImageBufferCreate();
    MaaImageListBuffer* draws = g_api.fn_MaaImageListBufferCreate();
    const bool ok = g_api.fn_MaaTaskerGetRecognitionDetail(
        tasker_, reco_id, node_name.get(), algo.get(), &hit, &box, detail.get(), raw, draws);
    if (raw) {
        g_api.fn_MaaImageBufferDestroy(raw);
    }
    if (draws) {
        g_api.fn_MaaImageListBufferDestroy(draws);
    }
    if (!ok) {
        err = "failed to read recognition detail (image)";
        return false;
    }
    out.set("algorithm", algo.str());
    out.set("hit", static_cast<bool>(hit));
    out.set("box", box_to_json(box));
    put_json_field(out, "detail", detail.str());
    return true;
}

bool Session::recognize(
    const std::string& type,
    const std::string& param_json,
    const int32_t* roi,
    mjson::Value& out,
    std::string& err)
{
    if (!ready()) {
        err = "not connected, call maa_connect first";
        return false;
    }

    MaaImageBuffer* buffer = nullptr;
    if (!capture(&buffer, err)) {
        return false;
    }

    std::string param = param_json;
    if (roi) {
        mjson::Value obj = mjson::Value::object();
        std::string parse_err;
        if (!param.empty() && mjson::Value::parse(param, obj, parse_err)) {
            obj.set("roi", mjson::Value::array());
            obj.find("roi")->push_back(roi[0]);
            obj.find("roi")->push_back(roi[1]);
            obj.find("roi")->push_back(roi[2]);
            obj.find("roi")->push_back(roi[3]);
            param = obj.dump();
        }
    }

    MaaTaskId task_id = g_api.fn_MaaTaskerPostRecognition(
        tasker_,
        type.c_str(),
        param.empty() ? "{}" : param.c_str(),
        buffer);
    g_api.fn_MaaImageBufferDestroy(buffer);

    if (task_id == 0) {
        err = "failed to post recognition";
        return false;
    }

    if (!wait_task(task_id, 30000, err)) {
        return false;
    }

    out = mjson::Value::object();
    out.set("type", type);

    StringBuf entry;
    MaaSize size = 0;
    MaaStatus status = MaaStatus_Invalid;
    g_api.fn_MaaTaskerGetTaskDetail(tasker_, task_id, entry.get(), nullptr, &size, &status);
    std::vector<MaaNodeId> node_ids(size ? size : 0);
    if (size > 0) {
        g_api.fn_MaaTaskerGetTaskDetail(tasker_, task_id, entry.get(), node_ids.data(), &size, &status);
    }
    out.set("status", status_name(status));

    if (node_ids.empty()) {
        out.set("hit", false);
        return true;
    }

    MaaNodeId node_id = node_ids.back();
    StringBuf node_name;
    MaaRecoId reco_id = 0;
    MaaActId action_id = 0;
    MaaBool completed = false;
    g_api.fn_MaaTaskerGetNodeDetail(tasker_, node_id, node_name.get(), &reco_id, &action_id, &completed);
    out.set("node", node_name.str());

    if (reco_id == 0) {
        out.set("hit", false);
        return true;
    }

    StringBuf algo;
    StringBuf detail;
    MaaBool hit = false;
    MaaRect box { 0, 0, 0, 0 };
    MaaImageBuffer* raw = g_api.fn_MaaImageBufferCreate();
    MaaImageListBuffer* draws = g_api.fn_MaaImageListBufferCreate();
    bool ok = g_api.fn_MaaTaskerGetRecognitionDetail(
        tasker_,
        reco_id,
        node_name.get(),
        algo.get(),
        &hit,
        &box,
        detail.get(),
        raw,
        draws);
    if (raw) {
        g_api.fn_MaaImageBufferDestroy(raw);
    }
    if (draws) {
        g_api.fn_MaaImageListBufferDestroy(draws);
    }

    if (!ok) {
        err = "failed to read recognition detail";
        return false;
    }

    out.set("algorithm", algo.str());
    out.set("hit", static_cast<bool>(hit));
    out.set("box", box_to_json(box));
    put_json_field(out, "detail", detail.str());
    return true;
}

bool Session::run_task(
    const std::string& entry,
    const std::string& override_json,
    int timeout_ms,
    mjson::Value& out,
    std::string& err)
{
    if (!ready()) {
        err = "not connected, call maa_connect first";
        return false;
    }
    if (entry.empty()) {
        err = "entry is required";
        return false;
    }

    MaaTaskId task_id = g_api.fn_MaaTaskerPostTask(
        tasker_,
        entry.c_str(),
        override_json.empty() ? "{}" : override_json.c_str());
    if (task_id == 0) {
        err = "failed to post task";
        return false;
    }
    last_task_id_ = task_id;

    if (!wait_task(task_id, timeout_ms, err)) {
        // 超时后必须把任务停掉：否则它会继续抢设备，下一次 run_task 与它冲突，
        // 且 Session 析构时还在跑 -> access violation（真机复现过）。
        g_api.fn_MaaTaskerPostStop(tasker_);
        for (int i = 0; i < 60; i++) {
            const MaaStatus st = g_api.fn_MaaTaskerStatus(tasker_, task_id);
            if (st != MaaStatus_Pending && st != MaaStatus_Running) {
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
        return false;
    }

    out = mjson::Value::object();
    collect_task_nodes(task_id, out);
    return true;
}

bool Session::click(int32_t x, int32_t y, std::string& err)
{
    if (!controller_) {
        err = "not connected";
        return false;
    }
    MaaCtrlId id = g_api.fn_MaaControllerPostClick(controller_, x, y);
    MaaStatus status = g_api.fn_MaaControllerWait(controller_, id);
    if (status != MaaStatus_Succeeded) {
        err = "click failed";
        return false;
    }
    return true;
}

bool Session::set_option(int32_t key, const void* value, size_t size, std::string& err)
{
    if (!controller_) {
        err = "not connected";
        return false;
    }
    if (!value || size == 0) {
        // 静默忽略一个 option 设置，等于让调用方以为设置成功。直接报错。
        err = "set_option requires a non-null value and a non-zero size";
        return false;
    }
    const MaaBool ok = g_api.fn_MaaControllerSetOption(
        controller_, static_cast<MaaCtrlOption>(key), const_cast<void*>(value),
        static_cast<MaaOptionValueSize>(size));
    if (!ok) {
        err = "set_option failed: key=" + std::to_string(key);
        return false;
    }
    return true;
}

bool Session::long_press(int32_t x, int32_t y, int32_t ms, std::string& err)
{
    if (!controller_) {
        err = "not connected";
        return false;
    }
    if (ms <= 0 || ms > kMaxPressMs) {
        err = "long_press ms must be in [1, " + std::to_string(kMaxPressMs)
            + "], got " + std::to_string(ms);
        return false;
    }

    // 只走 touch down/up：PostSwipe 会在 duration 内插值出多个 move，
    // 真机上等价于「原地划动」，不是长按。
    MaaCtrlId down = g_api.fn_MaaControllerPostTouchDown(controller_, 0, x, y, 1);
    if (g_api.fn_MaaControllerWait(controller_, down) != MaaStatus_Succeeded) {
        err = "long_press touch_down failed";
        return false;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(ms));
    MaaCtrlId up = g_api.fn_MaaControllerPostTouchUp(controller_, 0);
    if (g_api.fn_MaaControllerWait(controller_, up) != MaaStatus_Succeeded) {
        err = "long_press touch_up failed";
        return false;
    }
    return true;
}

bool Session::scroll(int32_t dx, int32_t dy, std::string& err)
{
    if (!controller_) {
        err = "not connected";
        return false;
    }
    MaaCtrlId id = g_api.fn_MaaControllerPostScroll(controller_, dx, dy);
    if (g_api.fn_MaaControllerWait(controller_, id) != MaaStatus_Succeeded) {
        err = "scroll failed";
        return false;
    }
    return true;
}

bool Session::drag(
    int32_t x1, int32_t y1, int32_t x2, int32_t y2, int32_t steps, int32_t ms,
    std::string& err)
{
    if (!controller_) {
        err = "not connected";
        return false;
    }
    if (steps <= 0 || steps > kMaxDragSteps) {
        err = "drag steps must be in [1, " + std::to_string(kMaxDragSteps)
            + "], got " + std::to_string(steps);
        return false;
    }
    if (ms < 0 || ms > kMaxPressMs) {
        err = "drag ms must be in [0, " + std::to_string(kMaxPressMs)
            + "], got " + std::to_string(ms);
        return false;
    }

    MaaCtrlId down = g_api.fn_MaaControllerPostTouchDown(controller_, 0, x1, y1, 1);
    if (g_api.fn_MaaControllerWait(controller_, down) != MaaStatus_Succeeded) {
        err = "drag touch_down failed";
        // 仍然尝试抬起，避免手指卡在按下状态。
        g_api.fn_MaaControllerPostTouchUp(controller_, 0);
        return false;
    }

    const int32_t per_step_ms = steps > 0 ? ms / steps : 0;
    for (int32_t i = 1; i <= steps; i++) {
        const int32_t x = x1 + static_cast<int32_t>(
            std::llround(static_cast<double>(x2 - x1) * i / steps));
        const int32_t y = y1 + static_cast<int32_t>(
            std::llround(static_cast<double>(y2 - y1) * i / steps));
        MaaCtrlId move = g_api.fn_MaaControllerPostTouchMove(controller_, 0, x, y, 1);
        if (g_api.fn_MaaControllerWait(controller_, move) != MaaStatus_Succeeded) {
            g_api.fn_MaaControllerPostTouchUp(controller_, 0);
            err = "drag touch_move failed at step " + std::to_string(i);
            return false;
        }
        if (per_step_ms > 0) {
            std::this_thread::sleep_for(std::chrono::milliseconds(per_step_ms));
        }
    }

    MaaCtrlId up = g_api.fn_MaaControllerPostTouchUp(controller_, 0);
    if (g_api.fn_MaaControllerWait(controller_, up) != MaaStatus_Succeeded) {
        err = "drag touch_up failed";
        return false;
    }
    return true;
}

// 与 ControllerAgent::init_scale_info 同算法：给定 raw 尺寸与短边目标，
// 计算缩放后的 target 尺寸及宽高比一致性。short_side<=0 时不做缩放。
// A（设置结果）与 B（status 回填）共用，保证两处算法一致。
static void compute_screenshot_target(
    int32_t raw_width, int32_t raw_height, int32_t short_side,
    int32_t& target_width, int32_t& target_height, bool& aspect_ok)
{
    target_width = raw_width;
    target_height = raw_height;
    if (short_side > 0) {
        const double scale = static_cast<double>(raw_width) / raw_height;
        if (raw_width >= raw_height) {
            target_height = short_side;
            target_width = static_cast<int32_t>(std::lround(short_side * scale));
        }
        else {
            target_width = short_side;
            target_height = static_cast<int32_t>(std::lround(short_side / scale));
        }
    }
    const double raw_aspect = static_cast<double>(raw_width) / raw_height;
    const double target_aspect = static_cast<double>(target_width) / target_height;
    aspect_ok = std::fabs(raw_aspect - target_aspect) <= 0.01;
}

bool Session::set_screenshot_option(const std::string& mode, mjson::Value& out, std::string& err)
{
    out = mjson::Value::object();
    screenshot_target_ = mjson::Value::object();
    if (!controller_) {
        err = "not connected";
        return false;
    }

    const std::string effective = mode.empty() ? "short_side_720" : mode;
    int32_t short_side = 0;

    // 1. 先无条件应用选项：设置缩放不依赖分辨率。首次截图前
    //    MaaControllerGetResolution 必然读不到，不能把它当前置条件。
    if (effective == "short_side_720") {
        short_side = 720;
        int32_t value = short_side;
        if (!set_option(MaaCtrlOption_ScreenshotTargetShortSide, &value, sizeof(value), err)) {
            return false;
        }
    }
    else if (effective == "raw") {
        uint8_t value = 1;
        if (!set_option(MaaCtrlOption_ScreenshotUseRawSize, &value, sizeof(value), err)) {
            return false;
        }
    }
    else if (effective != "none") {
        err = "unknown screenshot mode: " + effective + " (expected short_side_720, raw or none)";
        return false;
    }

    screenshot_target_ = mjson::Value::object();
    screenshot_target_.set("mode", effective);
    screenshot_target_.set("short_side", short_side);
    screenshot_target_.set("applied", true);

    // 2. 再尝试读分辨率（允许失败）：分辨率只用于报告实际生效的目标尺寸。
    int32_t raw_width = 0;
    int32_t raw_height = 0;
    const bool has_raw = g_api.fn_MaaControllerGetResolution(controller_, &raw_width, &raw_height)
                         && raw_width > 0 && raw_height > 0;

    if (has_raw) {
        int32_t target_width = raw_width;
        int32_t target_height = raw_height;
        bool aspect_ok = false;
        compute_screenshot_target(raw_width, raw_height, short_side,
                                  target_width, target_height, aspect_ok);

        mjson::Value raw = mjson::Value::object();
        raw.set("width", raw_width);
        raw.set("height", raw_height);
        mjson::Value target = mjson::Value::object();
        target.set("width", target_width);
        target.set("height", target_height);

        screenshot_target_.set("raw", raw);
        screenshot_target_.set("target", target);
        screenshot_target_.set("aspect_ok", aspect_ok);
    }
    else {
        // 3. 分辨率读不到：不写 raw/target，留说明，等 status 在首次截图后回填。
        screenshot_target_.set("note", "resolution unknown until first screencap");
    }

    out = screenshot_target_;
    return true;
}

bool Session::stop_task(std::string& err)
{
    if (!tasker_) {
        err = "not connected";
        return false;
    }
    g_api.fn_MaaTaskerPostStop(tasker_);
    return true;
}

bool Session::swipe(int32_t x1, int32_t y1, int32_t x2, int32_t y2, int32_t duration, std::string& err)
{
    if (!controller_) {
        err = "not connected";
        return false;
    }
    MaaCtrlId id = g_api.fn_MaaControllerPostSwipe(controller_, x1, y1, x2, y2, duration);
    MaaStatus status = g_api.fn_MaaControllerWait(controller_, id);
    if (status != MaaStatus_Succeeded) {
        err = "swipe failed";
        return false;
    }
    return true;
}

bool Session::input_text(const std::string& text, std::string& err)
{
    if (!controller_) {
        err = "not connected";
        return false;
    }
    MaaCtrlId id = g_api.fn_MaaControllerPostInputText(controller_, text.c_str());
    MaaStatus status = g_api.fn_MaaControllerWait(controller_, id);
    if (status != MaaStatus_Succeeded) {
        err = "input text failed";
        return false;
    }
    return true;
}

bool Session::click_key(int32_t keycode, std::string& err)
{
    if (!controller_) {
        err = "not connected";
        return false;
    }
    MaaCtrlId id = g_api.fn_MaaControllerPostClickKey(controller_, keycode);
    MaaStatus status = g_api.fn_MaaControllerWait(controller_, id);
    if (status != MaaStatus_Succeeded) {
        err = "click key failed";
        return false;
    }
    return true;
}

bool Session::status(mjson::Value& out, std::string&)
{
    out = mjson::Value::object();
    out.set("loaded", loaded_);
    out.set("connected", controller_ != nullptr);
    out.set("controller", controller_type_);
    out.set("device", device_);
    out.set("resource_path", resource_path_);

    if (!controller_) {
        return true;
    }

    out.set("controller_connected", g_api.fn_MaaControllerConnected(controller_));
    out.set("tasker_inited", tasker_ != nullptr && g_api.fn_MaaTaskerInited(tasker_));
    out.set("running", tasker_ != nullptr && g_api.fn_MaaTaskerRunning(tasker_));

    int32_t width = 0;
    int32_t height = 0;
    const bool has_raw = g_api.fn_MaaControllerGetResolution(controller_, &width, &height)
                         && width > 0 && height > 0;
    if (has_raw) {
        mjson::Value res = mjson::Value::object();
        res.set("width", width);
        res.set("height", height);
        out.set("raw_resolution", res);
    }

    // P1：首次截图前 set_screenshot_option 读不到分辨率，screenshot_target_
    // 只有 mode/short_side/applied + note。此刻分辨率可用了，回填实测的
    // raw/target/aspect_ok，让 status 给出真实的缩放目标；has_raw 为 false 时保持原样。
    if (has_raw && !screenshot_target_.is_null() && !screenshot_target_.has("raw")) {
        int32_t short_side = 0;
        if (const mjson::Value* ss = screenshot_target_.find("short_side")) {
            short_side = ss->as_int();
        }
        int32_t target_width = width;
        int32_t target_height = height;
        bool aspect_ok = false;
        compute_screenshot_target(width, height, short_side,
                                  target_width, target_height, aspect_ok);

        mjson::Value raw = mjson::Value::object();
        raw.set("width", width);
        raw.set("height", height);
        mjson::Value target = mjson::Value::object();
        target.set("width", target_width);
        target.set("height", target_height);

        screenshot_target_.set("raw", raw);
        screenshot_target_.set("target", target);
        screenshot_target_.set("aspect_ok", aspect_ok);
    }

    if (last_width_ > 0 && last_height_ > 0) {
        mjson::Value res = mjson::Value::object();
        res.set("width", last_width_);
        res.set("height", last_height_);
        out.set("screenshot_size", res);
    }

    // P1：截图缩放目标的实测值（连接时设定），供调用方确认坐标空间。
    if (!screenshot_target_.is_null()) {
        out.set("screenshot_target", screenshot_target_);
    }

    StringBuf uuid;
    if (g_api.fn_MaaControllerGetUuid(controller_, uuid.get())) {
        out.set("uuid", uuid.str());
    }

    StringBuf info;
    if (g_api.fn_MaaControllerGetInfo(controller_, info.get())) {
        put_json_field(out, "controller_info", info.str());
    }

    if (resource_) {
        out.set("resource_loaded", g_api.fn_MaaResourceLoaded(resource_));
        MaaStringListBuffer* nodes = g_api.fn_MaaStringListBufferCreate();
        if (nodes && g_api.fn_MaaResourceGetNodeList(resource_, nodes)) {
            mjson::Value list = mjson::Value::array();
            MaaSize count = g_api.fn_MaaStringListBufferSize(nodes);
            for (MaaSize i = 0; i < count; i++) {
                const MaaStringBuffer* item = g_api.fn_MaaStringListBufferAt(nodes, i);
                const char* text = item ? g_api.fn_MaaStringBufferGet(item) : nullptr;
                list.push_back(mjson::Value(text ? text : ""));
            }
            out.set("node_list", list);
        }
        if (nodes) {
            g_api.fn_MaaStringListBufferDestroy(nodes);
        }
    }

    return true;
}

bool Session::list_adb_devices(mjson::Value& out, std::string& err)
{
    if (!toolkit_dll_ || !g_toolkit.fn_MaaToolkitAdbDeviceListCreate) {
        err = "MaaToolkit is not available";
        return false;
    }

    MaaToolkitAdbDeviceList* list = g_toolkit.fn_MaaToolkitAdbDeviceListCreate();
    if (!list) {
        err = "failed to create adb device list";
        return false;
    }

    mjson::Value devices = mjson::Value::array();
    if (g_toolkit.fn_MaaToolkitAdbDeviceFind(list)) {
        MaaSize count = g_toolkit.fn_MaaToolkitAdbDeviceListSize(list);
        for (MaaSize i = 0; i < count; i++) {
            const MaaToolkitAdbDevice* device = g_toolkit.fn_MaaToolkitAdbDeviceListAt(list, i);
            if (!device) {
                continue;
            }
            mjson::Value item = mjson::Value::object();
            const char* name = g_toolkit.fn_MaaToolkitAdbDeviceGetName(device);
            const char* adb_path = g_toolkit.fn_MaaToolkitAdbDeviceGetAdbPath(device);
            const char* address = g_toolkit.fn_MaaToolkitAdbDeviceGetAddress(device);
            item.set("name", name ? name : "");
            item.set("adb_path", adb_path ? adb_path : "");
            item.set("address", address ? address : "");
            devices.push_back(item);
        }
    }
    g_toolkit.fn_MaaToolkitAdbDeviceListDestroy(list);

    out = devices;
    return true;
}

bool Session::list_desktop_windows(mjson::Value& out, std::string& err)
{
    if (!toolkit_dll_ || !g_toolkit.fn_MaaToolkitDesktopWindowListCreate) {
        err = "MaaToolkit is not available";
        return false;
    }

    MaaToolkitDesktopWindowList* list = g_toolkit.fn_MaaToolkitDesktopWindowListCreate();
    if (!list) {
        err = "failed to create window list";
        return false;
    }

    mjson::Value windows = mjson::Value::array();
    if (g_toolkit.fn_MaaToolkitDesktopWindowFindAll(list)) {
        MaaSize count = g_toolkit.fn_MaaToolkitDesktopWindowListSize(list);
        for (MaaSize i = 0; i < count; i++) {
            const MaaToolkitDesktopWindow* window = g_toolkit.fn_MaaToolkitDesktopWindowListAt(list, i);
            if (!window) {
                continue;
            }
            mjson::Value item = mjson::Value::object();
            const char* title = g_toolkit.fn_MaaToolkitDesktopWindowGetWindowName(window);
            const char* cls = g_toolkit.fn_MaaToolkitDesktopWindowGetClassName(window);
            item.set(
                "hwnd",
                static_cast<int64_t>(
                    reinterpret_cast<uintptr_t>(g_toolkit.fn_MaaToolkitDesktopWindowGetHandle(window))));
            item.set("title", title ? title : "");
            item.set("class", cls ? cls : "");
            windows.push_back(item);
        }
    }
    g_toolkit.fn_MaaToolkitDesktopWindowListDestroy(list);

    out = windows;
    return true;
}

} // namespace maa