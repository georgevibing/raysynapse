// SPDX-License-Identifier: MIT
// Offscreen D3D12 comparison. Every view is drawn with CPU culling and with GPU
// culling, captured as PNG and compared byte for byte. Exit code 0 means identical
// with GPU culling on every view. Code 3 means identical, but a view fell back to the host.
#include "probe.hpp"
#include <windows.h>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string_view>

namespace {
std::filesystem::path executableFolder() {
    std::wstring name(MAX_PATH, L'\0');
    for (;;) {
        const DWORD length = GetModuleFileNameW(nullptr, name.data(), DWORD(name.size()));
        if (!length)
            throw std::runtime_error("Cannot locate the executable");
        if (length < name.size()) {
            name.resize(length);
            return std::filesystem::path(name).parent_path();
        }
        name.resize(name.size() * 2);
    }
}

std::vector<char> bytes(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file)
        throw std::runtime_error("Missing capture " + path.string());
    return {std::istreambuf_iterator<char>(file), {}};
}
} // namespace

int main(int argc, char** argv) {
    try {
        std::filesystem::path folder = "cull-probe-captures";
        bool debug = false;
        for (int i = 1; i < argc; ++i) {
            if (std::string_view(argv[i]) == "--debug")
                debug = true;
            else
                folder = argv[i];
        }
        std::filesystem::create_directories(folder);
        const auto shaders = executableFolder() / "shaders";
        int failures = 0, compared = 0, missed = 0;
        for (const bool runs : {false, true}) {
            const raysynapse::gpu::Config config{
                .width = 960, .height = 540, .shaderDirectory = shaders, .debug = debug, .gpuCulling = true};
            CullProbe::startEmpty(config);
            // D3D12 either creates its culling pipeline or throws. Only capacity can fall back.
            CullProbe probe(config, runs, true);
            if (!runs)
                std::printf("Adapter %s\n", probe.view().adapter().c_str());
            // Visit every frame slot with both views before any comparison.
            for (unsigned i = 0; i < 6; ++i)
                probe.draw(i % 2 == 1, true, 0);
            for (const float time : {0.f, 1.7f})
                for (const bool hidden : {false, true}) {
                    const std::string name = std::string(hidden ? "hidden" : "visible") +
                                             (runs ? "-runs" : "") + (time > 0 ? "-moved" : "");
                    const auto direct = folder / (name + "-cpu.png");
                    const auto cpu = probe.draw(hidden, false, time);
                    probe.view().capture(direct);
                    const auto tested = probe.draw(hidden, true, time);
                    const char* route = CullProbe::describe(tested.route);
                    const auto culled = folder / (name + "-" + route + ".png");
                    probe.view().capture(culled);
                    const bool same = bytes(direct) == bytes(culled);
                    failures += same ? 0 : 1;
                    missed += tested.route == CullProbe::Route::gpu ? 0 : 1;
                    ++compared;
                    std::printf("%-20s path %s. Baseline draws %zu. Tested path should keep %zu of %zu. %s\n",
                                name.c_str(), route, cpu.expected, tested.expected, tested.submitted,
                                same ? "Identical" : "DIFFERENT");
                }
        }
        if (failures)
            std::printf("%d of %d views differ. Inspect %s\n", failures, compared, folder.string().c_str());
        else if (missed)
            std::printf("All %d views match, but %d did not use GPU culling\n", compared, missed);
        else
            std::printf("All %d views match with GPU culling. Captures in %s\n", compared,
                        folder.string().c_str());
        return failures ? 1 : missed ? 3 : 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "cull-probe failed. %s\n", error.what());
        return 2;
    }
}
