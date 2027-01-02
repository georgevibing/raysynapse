// SPDX-License-Identifier: MIT
// The calls of Pipeline that are identical for every graphics API. The transport.cpp of each API includes this file
// once, after its Pipeline::Impl. No other file may, because these are definitions. An Impl provides:
//   run(work)           executes the work, and records a device loss that is not reported otherwise.
//   requireUsable()     throws once this pipeline can no longer draw or change.
//   stopped()           whether this pipeline has recorded a device loss. Does not query the device.
//   adapterName(), lostDevice(), lose(), memory(), allocated(), headroom(), largest(), programs(), compiling(), textureStats(),
//   formats(), outputState(), traces(), raysReady(), coatMapsLimited(), clouds(), thinDraws(), shownHistory(), reading()
//                       queries of the adapter, its driver and the last view.
//   edit(), replaceMaps(), configureViews(), presentTargets(), evaluate(output)
//                       change the resources of the pipeline, after validating their arguments.
//   terrain(), hostPictures(), clusters(), fieldToRead(), openFieldRead(), ensureHud(), hud, skins, hiding, farthest
//                       access the shared effects, and shared() their context. MORE_COPIES is the number of
//                       further copies of the data that a frame writes, one for each other frame in flight.
#pragma once

namespace raysynapse::gpu {
Pipeline::~Pipeline() = default;

// Adapter and driver.
std::string Pipeline::adapter() const { return impl_->adapterName(); }
std::optional<LostDevice> Pipeline::lost() const { return impl_->lostDevice(); }
void Pipeline::loseDevice() { impl_->lose(); }
double Pipeline::graphicsBytes() const { return impl_->allocated(); }
render::MemoryReport Pipeline::memory() const { return impl_->memory(); }
std::optional<std::uint64_t> Pipeline::localMemoryHeadroom() const noexcept { return impl_->headroom(); }
DeviceLimits Pipeline::limits() const noexcept { return impl_->largest(); }
ProgramState Pipeline::programState() const { return impl_->programs(); }
unsigned Pipeline::compiling() const noexcept {
    try { return impl_->compiling(); } catch (...) { return 0; }
}
bool Pipeline::tracing() const { return impl_->traces(); }
bool Pipeline::raysReady() const { return impl_->raysReady(); }
void Pipeline::requireHistory() const { impl_->requireUsable(); }
void Pipeline::requireDrawable() const {
    if (impl_->stopped())
        if (auto about = lost())
            throw DeviceLost(std::move(*about));
    try {
        impl_->requireUsable();
    } catch (const std::exception& issue) {
        const std::string words = "Recreate the pipeline after a failed submission", why = issue.what();
        throw std::logic_error(why == words ? words : words + ". " + why);
    }
}

// The scene and its images.
SceneStorage Pipeline::store(const render::SceneEdit& change) { return impl_->edit(change); }
TextureStats Pipeline::textureStats() const { return impl_->textureStats(); }
bool Pipeline::coatMapsLimited() const noexcept { return impl_->coatMapsLimited(); }
bool Pipeline::directSkinning() const noexcept { return impl_->skins.direct(); }
void Pipeline::setMaterialMaps(std::span<const MaterialMap> maps) {
    requireDrawable();
    prepareMaps(maps);
    impl_->run([&] { impl_->replaceMaps(maps); });
    commitMaps(maps);
}
void Pipeline::paintPicture(unsigned picture, const PictureRect& where, std::span<const std::uint8_t> pixels, unsigned stride) {
    impl_->run([&] { impl_->hostPictures().paint(impl_->shared(), picture, where, pixels, stride); });
}
std::uint64_t Pipeline::paintTerrain(unsigned slot, std::uint32_t column, std::uint32_t row, std::uint32_t columns,
                                     std::uint32_t rows, std::span<const std::uint8_t> rgba) {
    return impl_->run([&] { return impl_->terrain().paint(slot, {column, row, columns, rows}, rgba); });
}
bool Pipeline::pollField(std::uint64_t tag, std::span<glm::vec4> destination) {
    return impl_->run([&] {
        impl_->requireUsable();
        auto* const field = impl_->fieldToRead();
        if (!field)
            throw std::invalid_argument("Enable a field program before polling a field copy");
        impl_->openFieldRead();
        return field->poll(impl_->shared(), tag, destination);
    });
}

// Virtual geometry and occlusion culling.
const clusters::Counts& Pipeline::geometryCounts(unsigned slot) const { return impl_->clusters().last(slot); }
std::span<const clusters::Counts> Pipeline::geometryFinished(unsigned slot) const { return impl_->clusters().finished(slot); }
const clusters::Room& Pipeline::geometryRoom() const { return impl_->clusters().room(); }
unsigned Pipeline::geometryHolds(std::size_t objects, unsigned share) { return impl_->clusters().holds(impl_->shared(), objects, share); }
std::uint64_t Pipeline::geometryBytes() const { return impl_->clusters().bytes() + impl_->farthest.bytes(); }
std::span<const unsigned> Pipeline::cullingCounts(unsigned slot) const { return impl_->hiding.last(slot); }
std::uint64_t Pipeline::cullingBytes() const {
    return impl_->hiding.bytes() + Impl::MORE_COPIES * impl_->hiding.written() + impl_->farthest.bytes();
}

// Output.
bool Pipeline::configureViews(const ViewProfile& profile) {
    return impl_->run([&] { return impl_->configureViews(profile); });
}
void Pipeline::storeHud(const Hud& hud, std::span<const std::uint8_t> declared) {
    if (!hud.empty()) {
        detail::checkHud(hud.quads(), impl_->formats(), declared);
        impl_->ensureHud();
    }
    impl_->hud = hud;
}
void Pipeline::presentTargets(const Hud& hud, glm::vec4 clear) { impl_->presentTargets(hud, clear); }
// Offscreen targets keep their size, contents and history. Only the window changes.
void Pipeline::applyOutput(const Output& output) {
    impl_->run([&] { impl_->evaluate(output); });
}
OutputState Pipeline::outputState() const { return impl_->outputState(); }
std::optional<ExposureReading> Pipeline::reading(unsigned slot) const {
    return impl_->run([&] { return impl_->reading(slot); });
}
bool Pipeline::cloudsArrive(unsigned target) const {
    const auto* const sky = impl_->clouds();
    return sky && sky->arrives(target == UINT32_MAX ? 0 : 1 + target);
}
void Pipeline::reportTemporal(TemporalState& state) const noexcept {
    const bool thin = !impl_->thinDraws().features.empty();
    state.splitCoverage &= thin;
    state.radialCoverage &= thin;
    const auto [bytes, supersampled] = impl_->shownHistory();
    state.historyBytes = bytes;
    if (supersampled)
        state.technique = TemporalTechnique::supersampled;
}
} // namespace raysynapse::gpu
