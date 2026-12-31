// SPDX-License-Identifier: MIT
#pragma once

#include "capture-tool.hpp"
#include <filesystem>
#include <string>

// What an adapter adds to the requests for a recording. The calls of RenderDoc are the same for all of them, and it is asked first.
namespace engine::gpu::detail {
// A tool that only one graphics API has. Each call throws when the tool refuses.
struct CaptureRecorder {
    CaptureTool tool;
    const wchar_t* extension;
    void (*frames)(const std::filesystem::path& file, unsigned count);
    void (*begin)(const std::filesystem::path& file);
    void (*end)();
};
// Where RenderDoc hands out its functions, or null while it is not in the program that runs. Its makers ask not to load it from
// here: https://renderdoc.org/docs/in_application_api.html
using RenderDocEntry = int (*)(int version, void** functions);
[[nodiscard]] RenderDocEntry renderDocEntry() noexcept;
[[nodiscard]] const CaptureRecorder* captureRecorder() noexcept; // Null while none is loaded.
void loadCaptureRecorder();                                      // Before the first device.
[[nodiscard]] std::string captureAdvice();                       // For a person, when nothing can record.
} // namespace engine::gpu::detail
