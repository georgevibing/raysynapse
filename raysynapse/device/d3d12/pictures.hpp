#pragma once
// Quality::hostPictures on D3D12. The views sit in the reserved prefix of every shader-visible heap, and host surface
// programs read them through one root table (t0 and t1 in space 4).
#include "../passes/pictures.hpp"
#include "effects.hpp"

namespace raysynapse::gpu::d3d12 {

class PictureSet : public passes::Pictures<EffectContext> {
  public:
    static constexpr UINT VIEWS = maxHostPictures;
    UINT base = 0; // First descriptor in the reserved prefix.

    void views(const EffectContext& effects, const Descriptors& table) const {
        for (UINT i = 0; i < VIEWS; ++i)
            effects.show(source(effects, i), table.cpu(base + i));
    }
};
} // namespace raysynapse::gpu::d3d12
