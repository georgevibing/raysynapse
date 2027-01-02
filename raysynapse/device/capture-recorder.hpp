// SPDX-License-Identifier: MIT
#pragma once

#include "capture-tool.hpp"
#include <filesystem>
#include <string>

// Backend-specific part of frame capture. RenderDoc is shared by all backends and is tried first.
namespace raysynapse::gpu::detail {
// A capture tool that supports only one graphics API. Each call throws when the tool fails.
struct CaptureRecorder {
    CaptureTool tool;
    const wchar_t* extension;
    void (*frames)(const std::filesystem::path& file, unsigned count);
    void (*begin)(const std::filesystem::path& file);
    void (*end)();
};
// RenderDoc's API entry point, or null when RenderDoc is not loaded in this process. The RenderDoc
// documentation advises against loading its library from the application:
// https://renderdoc.org/docs/in_application_api.html
using RenderDocEntry = int (*)(int version, void** functions);
[[nodiscard]] RenderDocEntry renderDocEntry() noexcept;
[[nodiscard]] const CaptureRecorder* captureRecorder() noexcept; // Null while no tool is loaded.
void loadCaptureRecorder();                                      // Call before the first device is created.
[[nodiscard]] std::string captureAdvice();                       // Message shown when no tool is available.
} // namespace raysynapse::gpu::detail
