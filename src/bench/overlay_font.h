// The overlay font (Noto Sans, SIL Open Font License 1.1), embedded in the DLL as a resource.
#pragma once

#include <windows.h>

namespace bench::overlay {

struct FontData {
    const void* data = nullptr;
    int size = 0;
};

inline FontData overlay_font() {
    HMODULE module = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&overlay_font), &module);
    const HRSRC resource = FindResourceW(module, L"BENCH_FONT", MAKEINTRESOURCEW(10) /* RT_RCDATA */);
    const HGLOBAL loaded = resource ? LoadResource(module, resource) : nullptr;
    if (!loaded) return {};  // ImGui's default font is then used
    return {LockResource(loaded), static_cast<int>(SizeofResource(module, resource))};
}

}  // namespace bench::overlay
