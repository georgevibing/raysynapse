// SPDX-License-Identifier: MIT
#include "../capture-recorder.hpp"
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif

// Vulkan has no programmatic capture API here. RenderDoc captures if it has started the process.
namespace raysynapse::gpu::detail {
RenderDocEntry renderDocEntry() noexcept {
    constexpr auto name = "RENDERDOC_GetAPI";
#ifdef _WIN32
    const auto library = GetModuleHandleW(L"renderdoc.dll");
    return library ? reinterpret_cast<RenderDocEntry>(reinterpret_cast<void*>(GetProcAddress(library, name))) : nullptr;
#else
    auto entry = reinterpret_cast<RenderDocEntry>(dlsym(RTLD_DEFAULT, name));
#ifdef RTLD_NOLOAD
    // dlsym does not find symbols of a library loaded with RTLD_LOCAL. RTLD_NOLOAD returns the library only if it is
    // already loaded.
    for (const auto* object : {"librenderdoc.so", "libVkLayer_GLES_RenderDoc.so"})
        if (auto* const library = entry ? nullptr : dlopen(object, RTLD_NOLOAD | RTLD_NOW)) {
            entry = reinterpret_cast<RenderDocEntry>(dlsym(library, name));
            dlclose(library);
        }
#endif
    return entry;
#endif
}
const CaptureRecorder* captureRecorder() noexcept { return nullptr; }
void loadCaptureRecorder() {}
std::string captureAdvice() { return "No Vulkan capture session. Start the application from RenderDoc and try again"; }
} // namespace raysynapse::gpu::detail
