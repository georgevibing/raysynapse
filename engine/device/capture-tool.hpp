#pragma once

#include <filesystem>
#include <string>

namespace engine::gpu {
// A program that records all that the graphics card is asked to do, to look at it later step by step.
enum class CaptureTool { none, renderDoc, pix };
[[nodiscard]] constexpr const char* captureToolName(CaptureTool tool) noexcept {
    return tool == CaptureTool::renderDoc ? "RenderDoc" : tool == CaptureTool::pix ? "PIX" : "none";
}
// What became of a request. True if a tool took it.
struct CaptureAnswer {
    CaptureTool tool = CaptureTool::none;
    std::string text;           // For a person.
    std::filesystem::path file; // Where it goes. RenderDoc puts the number of the frame in the name.
    explicit operator bool() const noexcept { return tool != CaptureTool::none; }
};

#ifdef _WIN32
// Gets PIX ready if it is installed. Call it before the first Pipeline or Device. RenderDoc needs no call: start
// the game from it. Returns the tool that can record from now on.
CaptureTool prepareCapture();
[[nodiscard]] CaptureTool captureTool() noexcept;
// Records the next frames that the window shows. The file is ready a few frames later.
CaptureAnswer captureFrames(const std::filesystem::path& file, unsigned frames = 1);
// Records all that is drawn between the two, for a program without a window. Not in a frame of captureFrames.
CaptureAnswer beginCapture(const std::filesystem::path& file);
CaptureAnswer endCapture();
#else
namespace detail {
inline CaptureAnswer noCapture() {
    return {.text = "A page cannot ask for a recording of the graphics card. Start the browser from PIX, or use the profiler and the layers"};
}
} // namespace detail
inline CaptureTool prepareCapture() { return CaptureTool::none; }
[[nodiscard]] inline CaptureTool captureTool() noexcept { return CaptureTool::none; }
inline CaptureAnswer captureFrames(const std::filesystem::path&, unsigned = 1) { return detail::noCapture(); }
inline CaptureAnswer beginCapture(const std::filesystem::path&) { return detail::noCapture(); }
inline CaptureAnswer endCapture() { return detail::noCapture(); }
#endif
} // namespace engine::gpu
