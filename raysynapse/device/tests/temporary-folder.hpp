// SPDX-License-Identifier: MIT
#pragma once

// Where a test writes its files. The name holds the process, so two runs at the same time never share a folder.

#include <filesystem>
#include <string>
#include <string_view>
#ifdef _WIN32
#include <process.h>
#else
#include <unistd.h>
#endif

namespace raysynapse::gpu::test {
inline std::filesystem::path temporaryFolder(std::string_view name) {
#ifdef _WIN32
    const auto process = _getpid();
#else
    const auto process = getpid();
#endif
    return std::filesystem::temp_directory_path() / (std::string(name) + '-' + std::to_string(process));
}
} // namespace raysynapse::gpu::test
