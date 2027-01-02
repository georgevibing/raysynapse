#pragma once
#include "../upscale-part.hpp"
namespace raysynapse::gpu::d3d12::upscale::vendor {
std::shared_ptr<const UpscaleShared> wrapShared(std::shared_ptr<const UpscaleShared>, Context&, EffectContext&,
                                               const std::filesystem::path&, bool photometric);
}
