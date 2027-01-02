// SPDX-License-Identifier: MIT
// Kernels that a host dispatches itself: depth levels and box tests, passive transport and, on Direct3D 12,
// the visibility pass without the renderer. Each check has a refused input and goes on after it.
#include "occlusion.hpp"
#include "flow.hpp"
#if !defined(RAYSYNAPSE_VULKAN)
#include "visibility.hpp"
#endif
#include <string_view>

int main(int argc, char** argv) try {
    const bool debug = argc == 4 && std::string_view(argv[3]) == "--debug";
    if (argc != 3 && !debug)
        throw std::invalid_argument("Supply the shader folder and an output folder, optionally --debug");
    const kernels::Path shaders(argv[1]), output(argv[2]);
    std::filesystem::create_directories(output);
    kernels::Host host(shaders, debug);
    std::printf("Host kernels on %s\n", host.adapter().c_str());
    for (uint32_t samples : {1u, 4u})
        kernels::HostDepth(host, output, samples).check();
    kernels::HostFlow(host, output).check();
#if !defined(RAYSYNAPSE_VULKAN)
    kernels::AloneVisibility(host, shaders, output).check();
#endif
    std::puts("Host kernels passed");
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr, "Host kernels failed: %s\n", error.what());
    return 1;
}
