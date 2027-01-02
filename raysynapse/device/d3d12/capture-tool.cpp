// SPDX-License-Identifier: MIT
// PIX programmatic capture. The library is found in the installation folder:
//   https://devblogs.microsoft.com/pix/programmatic-capture/
#include "../capture-recorder.hpp"
#include "context.hpp"
#include <array>
#include <cstdint>
#include <format>
#include <memory>
#include <shlobj.h>
#include <stdexcept>
#include <string>
#include <system_error>

namespace raysynapse::gpu::detail {
namespace {
namespace fs = std::filesystem;

HMODULE pix() noexcept { return GetModuleHandleW(L"WinPixGpuCapturer.dll"); }

// The capture library of the newest installed version.
fs::path installedPix() {
    PWSTR programs = nullptr;
    const auto found = SHGetKnownFolderPath(FOLDERID_ProgramFiles, KF_FLAG_DEFAULT, nullptr, &programs);
    const std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> owner(programs, &CoTaskMemFree);
    if (FAILED(found))
        return {};
    fs::path newest;
    std::error_code none;
    for (const auto& version : fs::directory_iterator(fs::path(programs) / L"Microsoft PIX", none))
        if (const auto file = version.path() / L"WinPixGpuCapturer.dll"; fs::is_regular_file(file, none) && (newest.empty() || newest < file))
            newest = file;
    return newest;
}

template <class... Args> void ask(const char* name, Args... args) {
    const auto found = reinterpret_cast<HRESULT(WINAPI*)(Args...)>(reinterpret_cast<void*>(GetProcAddress(pix(), name)));
    if (!found)
        throw std::runtime_error(std::string("This version of PIX has no ") + name + ". Install a newer one");
    if (const auto result = found(args...); FAILED(result))
        throw std::runtime_error(std::format("PIX could not record (HRESULT 0x{:08X})", static_cast<unsigned>(result)));
}
} // namespace

RenderDocEntry renderDocEntry() noexcept {
    const auto library = GetModuleHandleW(L"renderdoc.dll");
    return library ? reinterpret_cast<RenderDocEntry>(reinterpret_cast<void*>(GetProcAddress(library, "RENDERDOC_GetAPI"))) : nullptr;
}

const CaptureRecorder* captureRecorder() noexcept {
    static constexpr CaptureRecorder recorder{
        .tool = CaptureTool::pix,
        .extension = L".wpix",
        .frames = [](const fs::path& file, unsigned count) { ask<PCWSTR, UINT32>("CaptureNextFrame", file.c_str(), count); },
        .begin = [](const fs::path& file) {
            // GPU captures use only the file name. The other fields belong to timing captures.
            struct {
                PCWSTR file;
                std::array<std::uint64_t, 15> others{};
            } parameters{file.c_str()};
            ask<void*>("BeginProgrammaticGpuCapture", &parameters);
        },
        .end = [] { ask("EndProgrammaticGpuCapture"); },
    };
    return pix() ? &recorder : nullptr;
}

void loadCaptureRecorder() {
    if (d3d12::Context::any())
        throw std::logic_error("prepareCapture must come before the first Pipeline or Device");
    if (const auto file = installedPix(); !file.empty())
        (void)LoadLibraryExW(file.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DEFAULT_DIRS | LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR);
}

std::string captureAdvice() {
    return installedPix().empty() ? "No capture tool is available. Start the game from RenderDoc, or install PIX"
                                  : "No capture tool is available. Start the game from RenderDoc, or call prepareCapture() before the first Pipeline for PIX";
}
} // namespace raysynapse::gpu::detail
