#pragma once

#include <filesystem>
#include <string>

namespace raysynapse::gpu {
// External GPU frame capture tool.
enum class CaptureTool { none, renderDoc, pix };
[[nodiscard]] constexpr const char* captureToolName(CaptureTool tool) noexcept {
    return tool == CaptureTool::renderDoc ? "RenderDoc" : tool == CaptureTool::pix ? "PIX" : "none";
}
// Result of a capture request. Converts to true when a tool accepted it.
struct CaptureAnswer {
    CaptureTool tool = CaptureTool::none;
    std::string text;           // Human-readable status.
    std::filesystem::path file; // Capture destination. RenderDoc adds the frame number to the name.
    explicit operator bool() const noexcept { return tool != CaptureTool::none; }
};

#if defined(_WIN32) || defined(RAYSYNAPSE_VULKAN) || defined(RAYSYNAPSE_EXPERIMENTAL_VULKAN)
// Direct3D can start PIX before the first Pipeline or Device. For RenderDoc,
// launch the game through the tool. Vulkan only uses an existing RenderDoc session.
CaptureTool prepareCapture();
[[nodiscard]] CaptureTool captureTool() noexcept;
// Captures the next presented frames. The file is complete a few frames later.
CaptureAnswer captureFrames(const std::filesystem::path& file, unsigned frames = 1);
// Captures all work submitted between the two calls, for a program without a window. Do not overlap with
// captureFrames.
CaptureAnswer beginCapture(const std::filesystem::path& file);
CaptureAnswer endCapture();
#else
namespace detail {
inline CaptureAnswer noCapture() {
    return {.text = "A web page cannot start a GPU capture. Start the browser from PIX, or use the profiler and Finish::layers"};
}
} // namespace detail
inline CaptureTool prepareCapture() { return CaptureTool::none; }
[[nodiscard]] inline CaptureTool captureTool() noexcept { return CaptureTool::none; }
inline CaptureAnswer captureFrames(const std::filesystem::path&, unsigned = 1) { return detail::noCapture(); }
inline CaptureAnswer beginCapture(const std::filesystem::path&) { return detail::noCapture(); }
inline CaptureAnswer endCapture() { return detail::noCapture(); }
#endif
} // namespace raysynapse::gpu
