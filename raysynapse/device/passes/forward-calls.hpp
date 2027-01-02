// SPDX-License-Identifier: MIT
#pragma once

// The public functions of gpu::Device. Each backend includes this once, after it defines ForwardAdapter.
#include "forward-device.hpp"

namespace raysynapse::gpu {

struct Device::Impl : passes::forward::Frames<ForwardAdapter> {
    using Frames::Frames;
};

Device::Device(render::Scene& scene, const Config& config) {
    initMaps(scene, config.materialMaps); // Validates a scene before a window is opened or its textures change.
    impl_ = std::make_unique<Impl>(scene, config);
}
Device::~Device() = default;
std::string Device::adapter() const {
    return impl_->adapter.adapterName();
}
TextureStats Device::textureStats() const {
    return impl_->adapter.textureStats();
}
unsigned Device::compiling() const noexcept {
    return impl_->adapter.compiling();
}
void Device::resize(unsigned width, unsigned height) {
    impl_->resize(width, height);
}
void Device::resize(unsigned width, unsigned height, glm::vec4 offscreenClear) {
    impl_->resize(width, height, offscreenClear);
}
void Device::setMaterialMaps(std::span<const MaterialMap> maps) {
    impl_->adapter.check();
    prepareMaps(maps);
    impl_->adapter.changeMaps(maps);
}
void Device::render(const render::FramePacket<>& packet, const Lighting& lighting) {
    impl_->render(packet, lighting);
}
void Device::setTargets(std::span<const RenderTarget> targets) {
    impl_->setTargets(targets);
}
void Device::renderTo(unsigned target, const render::FramePacket<>& packet, const Lighting& lighting) {
    impl_->renderTo(target, packet, lighting);
}
void Device::present(const Hud& hud, glm::vec4 clear) {
    impl_->present(hud, clear);
}
DisplayStats Device::displayStats() const {
    return impl_->stats();
}
std::string Device::cullingReason() const {
    return impl_->cullingReason();
}

} // namespace raysynapse::gpu
