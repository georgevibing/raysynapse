// SPDX-License-Identifier: MIT
// Requests frame captures from RenderDoc or a tool of the graphics API. Neither is needed to build or
// to run.
#include "capture-recorder.hpp"
#include <array>
#include <cstdint>
#include <mutex>
#include <stdexcept>
#include <string>
#include <utility>

namespace raysynapse::gpu {
namespace {
namespace fs = std::filesystem;

// RenderDoc API function table from version 1.1.2 on, in declaration order. Later versions only append
// entries.
struct RenderDoc {
    std::array<void*, 11> others;
    void (*setFile)(const char* path); // UTF-8, without an extension.
    const char* (*file)();
    std::uint32_t (*count)();
    std::uint32_t (*get)(std::uint32_t index, char* path, std::uint32_t* length, std::uint64_t* time);
    std::array<void*, 4> more;
    void (*begin)(void* device, void* window);
    std::uint32_t (*running)();
    std::uint32_t (*end)(void* device, void* window);
    void (*next)(std::uint32_t frames);
};
const RenderDoc* renderDoc() noexcept {
    const auto open = detail::renderDocEntry();
    void* functions = nullptr;
    return open && open(10102, &functions) == 1 ? static_cast<const RenderDoc*>(functions) : nullptr;
}

std::string words(const fs::path& path) {
    const auto text = path.u8string();
    return {text.begin(), text.end()};
}
std::string plain(fs::path file) { return words(file.replace_extension()); }

fs::path target(const fs::path& asked, const wchar_t* extension) {
    if (asked.empty())
        throw std::invalid_argument("The path of the capture file is empty");
    auto file = fs::absolute(asked).lexically_normal();
    file.replace_extension(extension);
    fs::create_directories(file.parent_path());
    return file;
}
fs::path target(const fs::path& asked, const RenderDoc& tool) {
    if (tool.running())
        throw std::logic_error("A RenderDoc capture is already in progress");
    auto file = target(asked, L".rdc");
    tool.setFile(plain(file).c_str());
    return file;
}
CaptureAnswer nobody() { return {CaptureTool::none, detail::captureAdvice(), {}}; }

std::mutex guard;
fs::path opened; // Destination of the capture started by beginCapture.
} // namespace

CaptureTool captureTool() noexcept {
    const auto* const own = detail::captureRecorder();
    return renderDoc() ? CaptureTool::renderDoc : own ? own->tool : CaptureTool::none;
}

CaptureTool prepareCapture() {
    if (captureTool() == CaptureTool::none)
        detail::loadCaptureRecorder();
    return captureTool();
}

CaptureAnswer captureFrames(const fs::path& asked, unsigned frames) {
    if (!frames || frames > 100)
        throw std::invalid_argument("captureFrames records 1 to 100 frames");
    const std::string what = frames == 1 ? "the next frame" : "the next " + std::to_string(frames) + " frames";
    const std::lock_guard lock(guard);
    if (const auto* const tool = renderDoc()) {
        const auto file = target(asked, *tool);
        tool->next(frames);
        return {CaptureTool::renderDoc, "RenderDoc records " + what + " to " + plain(file) + "_frame*.rdc", file};
    }
    if (const auto* const own = detail::captureRecorder()) {
        const auto file = target(asked, own->extension);
        own->frames(file, frames);
        return {own->tool, std::string(captureToolName(own->tool)) + " records " + what + " to " + words(file), file};
    }
    return nobody();
}

CaptureAnswer beginCapture(const fs::path& asked) {
    const std::lock_guard lock(guard);
    if (!opened.empty())
        throw std::logic_error("beginCapture was called again before endCapture");
    if (const auto* const tool = renderDoc()) {
        auto file = target(asked, *tool);
        tool->begin(nullptr, nullptr);
        if (!tool->running())
            throw std::runtime_error("RenderDoc could not begin a capture. See the RenderDoc log for the cause");
        opened = std::move(file);
        return {CaptureTool::renderDoc, "RenderDoc records", opened};
    }
    if (const auto* const own = detail::captureRecorder()) {
        auto file = target(asked, own->extension);
        own->begin(file);
        opened = std::move(file);
        return {own->tool, std::string(captureToolName(own->tool)) + " records", opened};
    }
    return nobody();
}

CaptureAnswer endCapture() {
    const std::lock_guard lock(guard);
    const auto file = std::exchange(opened, {});
    const auto* const tool = renderDoc();
    const auto* const own = detail::captureRecorder();
    if (!tool && !own)
        return nobody();
    if (file.empty())
        throw std::logic_error("endCapture was called without beginCapture");
    if (!tool) {
        own->end();
        return {own->tool, std::string(captureToolName(own->tool)) + " recorded to " + words(file), file};
    }
    const auto before = tool->count();
    if (!tool->end(nullptr, nullptr))
        throw std::runtime_error("RenderDoc could not complete the capture. See the RenderDoc log for the cause");
    const auto after = tool->count();
    std::uint32_t length = 0;
    if (after > before && tool->get(after - 1, nullptr, &length, nullptr) && length && length <= 65536) {
        std::string name(length, '\0');
        if (tool->get(after - 1, name.data(), &length, nullptr))
            name.resize(name.find_last_not_of('\0') + 1); // The length includes the terminating zero.
        else
            name.clear();
        if (!name.empty())
            return {CaptureTool::renderDoc, "RenderDoc recorded to " + name, fs::path(std::u8string(name.begin(), name.end()))};
    }
    return {CaptureTool::renderDoc, "RenderDoc recorded to " + plain(file) + "*.rdc", file};
}
} // namespace raysynapse::gpu
