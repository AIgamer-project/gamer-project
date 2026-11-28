// Load a resource bundle with the real MaaFramework.dll and report parsed nodes.
// No controller / device is needed: MaaResource is independent of the controller.
//
// build: g++ -std=c++20 -O2 -o validate_maa.exe validate_maa.cpp
// run  : validate_maa.exe <path\to\MaaFramework.dll> <bundle_dir>
#include <windows.h>

#include <cstdio>
#include <cstring>

using Res = void*;
using StrList = void*;
using StrBuf = void*;
using ResId = long long;

static void* sym(HMODULE mod, const char* name)
{
    void* fn = reinterpret_cast<void*>(GetProcAddress(mod, name));
    if (!fn) std::printf("missing symbol: %s\n", name);
    return fn;
}

int main(int argc, char** argv)
{
    if (argc < 3) {
        std::printf("usage: validate_maa <MaaFramework.dll> <bundle_dir>\n");
        return 2;
    }

    setvbuf(stdout, nullptr, _IONBF, 0);

    const char* dll_path = argv[1];
    const char* bundle = argv[2];
    std::printf("dll=%s\nbundle=%s\n", dll_path, bundle);

    // Let dependent DLLs (opencv_world4_maa, MaaUtils, ...) resolve next to MaaFramework.dll.
    char dll_dir[MAX_PATH] = {};
    std::snprintf(dll_dir, sizeof(dll_dir), "%s", dll_path);
    if (char* slash = std::strrchr(dll_dir, '\\')) *slash = '\0';
    SetDllDirectoryA(dll_dir);

    HMODULE mod = LoadLibraryA(dll_path);
    if (!mod) {
        std::printf("LoadLibrary failed: %lu\n", GetLastError());
        return 1;
    }

    auto create = reinterpret_cast<Res (*)()>(sym(mod, "MaaResourceCreate"));
    auto destroy = reinterpret_cast<void (*)(Res)>(sym(mod, "MaaResourceDestroy"));
    auto post = reinterpret_cast<ResId (*)(Res, const char*)>(sym(mod, "MaaResourcePostBundle"));
    auto wait = reinterpret_cast<int (*)(const Res, ResId)>(sym(mod, "MaaResourceWait"));
    auto loaded = reinterpret_cast<unsigned char (*)(const Res)>(sym(mod, "MaaResourceLoaded"));
    auto get_nodes = reinterpret_cast<unsigned char (*)(const Res, StrList)>(sym(mod, "MaaResourceGetNodeList"));
    auto list_create = reinterpret_cast<StrList (*)()>(sym(mod, "MaaStringListBufferCreate"));
    auto list_destroy = reinterpret_cast<void (*)(StrList)>(sym(mod, "MaaStringListBufferDestroy"));
    auto list_size = reinterpret_cast<unsigned long long (*)(const StrList)>(sym(mod, "MaaStringListBufferSize"));
    auto list_at = reinterpret_cast<const void* (*)(const StrList, unsigned long long)>(
        sym(mod, "MaaStringListBufferAt"));
    auto buf_get = reinterpret_cast<const char* (*)(const void*)>(sym(mod, "MaaStringBufferGet"));

    if (!create || !destroy || !post || !wait || !loaded || !get_nodes || !list_create || !list_destroy
        || !list_size || !list_at || !buf_get) {
        return 3;
    }

    Res res = create();
    if (!res) {
        std::printf("MaaResourceCreate failed\n");
        return 1;
    }
    std::printf("resource=%p\n", res);

    ResId id = post(res, bundle);
    std::printf("posted id=%lld\n", id);
    int status = wait(res, id);
    // MaaStatus: 0 Invalid, 1 Pending, 2 Running, 3 Succeeded, 4 Failed
    bool ok = loaded(res) != 0;
    std::printf("post id=%lld status=%d loaded=%d\n", id, status, ok ? 1 : 0);

    StrList list = list_create();
    if (get_nodes(res, list)) {
        unsigned long long count = list_size(list);
        std::printf("nodes=%llu\n", count);
        for (unsigned long long i = 0; i < count && i < 5; ++i) {
            const void* sb = list_at(list, i);
            const char* name = sb ? buf_get(sb) : nullptr;
            std::printf("  [%llu] %s\n", i, name ? name : "?");
        }
    }
    else {
        std::printf("MaaResourceGetNodeList failed\n");
    }
    list_destroy(list);

    destroy(res);
    return ok ? 0 : 1;
}
