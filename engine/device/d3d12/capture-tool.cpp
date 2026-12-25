// Asks RenderDoc or PIX to record frames. Neither is needed to build or to run: both are looked for in the program
// that runs, and called as their makers describe.
//   https://renderdoc.org/docs/in_application_api.html
//   https://devblogs.microsoft.com/pix/programmatic-capture/
#include "../capture-tool.hpp"
#include "context.hpp"
#include <algorithm>
#include <array>
#include <cstdint>
#include <format>
#include <memory>
#include <shlobj.h>
#include <stdexcept>
#include <string>
#include <system_error>
#include <utility>

namespace engine::gpu {
namespace {
namespace fs = std::filesystem;

// The functions of RenderDoc from version 1.1.2 on, in their order. It only ever adds some at the end.
struct RenderDoc {
    std::array<void*, 11> others;
    void(__cdecl* setFile)(const char* path); // Without an extension, in UTF-8.
    const char*(__cdecl* file)();
    std::uint32_t(__cdecl* count)();
    std::uint32_t(__cdecl* get)(std::uint32_t index, char* path, std::uint32_t* length, std::uint64_t* time);
    std::array<void*, 4> more;
    void(__cdecl* begin)(void* device, void* window);
    std::uint32_t(__cdecl* running)();
    std::uint32_t(__cdecl* end)(void* device, void* window);
    void(__cdecl* next)(std::uint32_t frames);
};
template <class F> F function(HMODULE from, const char* name) {
    return reinterpret_cast<F>(reinterpret_cast<void*>(GetProcAddress(from, name)));
}
const RenderDoc* renderDoc() noexcept {
    static const RenderDoc* found = nullptr;
    if (found)
        return found;
    // It is there only if it started the game. Its makers ask not to load it from here.
    const auto library = GetModuleHandleW(L"renderdoc.dll");
    const auto open = library ? function<int(__cdecl*)(int, void**)>(library, "RENDERDOC_GetAPI") : nullptr;
    void* functions = nullptr;
    if (open && open(10102, &functions) == 1)
        found = static_cast<const RenderDoc*>(functions);
    return found;
}
HMODULE pix() noexcept { return GetModuleHandleW(L"WinPixGpuCapturer.dll"); }

// The library in the newest version that is installed.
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

fs::path target(const fs::path& asked, const wchar_t* extension) {
    if (asked.empty())
        throw std::invalid_argument("A capture needs the name of a file");
    auto file = fs::absolute(asked).lexically_normal();
    file.replace_extension(extension);
    fs::create_directories(file.parent_path());
    return file;
}
std::string words(const fs::path& path) {
    const auto text = path.u8string();
    return {text.begin(), text.end()};
}
std::string plain(fs::path file) { return words(file.replace_extension()); }

CaptureAnswer nobody() {
    return {.text = installedPix().empty() ? "No tool can record. Start the game from RenderDoc, or install PIX"
                                           : "No tool can record. Start the game from RenderDoc, or call prepareCapture() before the first Pipeline for PIX"};
}
void took(HRESULT result) {
    if (FAILED(result))
        throw std::runtime_error(std::format("PIX could not record (HRESULT 0x{:08X})", static_cast<unsigned>(result)));
}
template <class F> F pixFunction(const char* name) {
    const auto found = function<F>(pix(), name);
    if (!found)
        throw std::runtime_error(std::string("This version of PIX has no ") + name + ". Install a newer one");
    return found;
}
fs::path opened; // The file between beginCapture and endCapture.
} // namespace

CaptureTool captureTool() noexcept { return renderDoc() ? CaptureTool::renderDoc : pix() ? CaptureTool::pix : CaptureTool::none; }

CaptureTool prepareCapture() {
    if (const auto ready = captureTool(); ready != CaptureTool::none)
        return ready;
    if (d3d12::Context::any())
        throw std::logic_error("prepareCapture must come before the first Pipeline or Device");
    if (const auto file = installedPix(); !file.empty())
        (void)LoadLibraryExW(file.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DEFAULT_DIRS | LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR);
    return captureTool();
}

CaptureAnswer captureFrames(const fs::path& asked, unsigned frames) {
    if (!frames || frames > 100)
        throw std::invalid_argument("captureFrames records 1 to 100 frames");
    const std::string what = frames == 1 ? "the next frame" : "the next " + std::to_string(frames) + " frames";
    if (const auto* const tool = renderDoc()) {
        const auto file = target(asked, L".rdc");
        tool->setFile(plain(file).c_str());
        tool->next(frames);
        return {CaptureTool::renderDoc, "RenderDoc records " + what + " to " + plain(file) + "_frame*.rdc", file};
    }
    if (pix()) {
        const auto file = target(asked, L".wpix");
        took(pixFunction<HRESULT(WINAPI*)(PCWSTR, UINT32)>("CaptureNextFrame")(file.c_str(), frames));
        return {CaptureTool::pix, "PIX records " + what + " to " + words(file), file};
    }
    return nobody();
}

CaptureAnswer beginCapture(const fs::path& asked) {
    if (!opened.empty())
        throw std::logic_error("beginCapture came twice without endCapture");
    if (const auto* const tool = renderDoc()) {
        const auto file = target(asked, L".rdc");
        tool->setFile(plain(file).c_str());
        tool->begin(nullptr, nullptr);
        opened = file;
        return {CaptureTool::renderDoc, "RenderDoc records", file};
    }
    if (pix()) {
        const auto file = target(asked, L".wpix");
        // Only the name counts for the graphics card. The rest is for other kinds of recording.
        struct {
            PCWSTR file;
            std::array<std::uint64_t, 15> others{};
        } parameters{file.c_str()};
        took(pixFunction<HRESULT(WINAPI*)(void*)>("BeginProgrammaticGpuCapture")(&parameters));
        opened = file;
        return {CaptureTool::pix, "PIX records", file};
    }
    return nobody();
}

CaptureAnswer endCapture() {
    if (opened.empty())
        return captureTool() == CaptureTool::none ? nobody() : throw std::logic_error("endCapture came without beginCapture");
    const auto file = std::exchange(opened, {});
    if (const auto* const tool = renderDoc()) {
        if (!tool->end(nullptr, nullptr))
            throw std::runtime_error("RenderDoc could not record. Its log says why");
        std::uint32_t length = 0;
        const auto newest = tool->count() - 1;
        if (!tool->get(newest, nullptr, &length, nullptr) || !length)
            return {CaptureTool::renderDoc, "RenderDoc recorded to " + plain(file) + "*.rdc", file};
        std::string name(length, '\0');
        (void)tool->get(newest, name.data(), &length, nullptr);
        while (!name.empty() && !name.back())
            name.pop_back();
        return {CaptureTool::renderDoc, "RenderDoc recorded to " + name, fs::path(std::u8string(name.begin(), name.end()))};
    }
    took(pixFunction<HRESULT(WINAPI*)()>("EndProgrammaticGpuCapture")());
    return {CaptureTool::pix, "PIX recorded to " + words(file), file};
}
} // namespace engine::gpu
