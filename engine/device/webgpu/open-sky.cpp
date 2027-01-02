// Linked only where stage.cmake names `raysynapse_sky`. See parts.hpp.
#include "open-sky.hpp"

extern "C" {
extern const int raysynapse_sky;
}
[[gnu::used]] const int raysynapse_sky = [] { // Referenced by the linker, so that the static initialization in this file is kept.
    engine::webgpu::makeOpenSky = []() -> std::unique_ptr<engine::webgpu::OpenSkyPart> { return std::make_unique<engine::webgpu::OpenSkyPass>(); };
    return 1;
}();
