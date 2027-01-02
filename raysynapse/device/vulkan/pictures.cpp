// SPDX-License-Identifier: MIT
#include "pictures.hpp"

namespace raysynapse::gpu::vk {
Pictures::Pictures(Context& context, EffectContext& effects, std::span<const HostPicture> shapes) {
    constexpr auto texture = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
    constexpr auto fragment = VK_SHADER_STAGE_FRAGMENT_BIT;
    create(effects, shapes);
    layout = descriptorLayout(context.device, {{FIRST, texture, fragment}, {FIRST + 1, texture, fragment}});
    pool = descriptorPool(context.device, 1, {{texture, maxHostPictures}});
    set = allocate(context.device, pool, layout);
    for (unsigned i = 0; i < maxHostPictures; ++i)
        bindTexture(context.device, set, FIRST + i, source(effects, i).view);
}
} // namespace raysynapse::gpu::vk
