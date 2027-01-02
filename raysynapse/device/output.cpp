// SPDX-License-Identifier: MIT
#include "transport.hpp"
#include "passes/output.hpp"
#include "passes/focus.hpp"

namespace raysynapse::gpu::detail {

Constants fieldResolve(Constants frame, const FieldFrame& field, FieldProgram program, glm::vec3 ambient) {
    // Only the resolve copy sees these values. The scene keeps all shadow data.
    frame.reserved[2] = {float(program.inputs), float(program.states),
                         program.graph ? float(field.passes.size()) : float(field.steps),
                         field.inputs.empty() ? 0.f : 1.f};
    frame.ambientExposure = {ambient, frame.ambientExposure.w};
    return frame;
}

Constants customResolve(Constants frame, const ResolveFrame& request, glm::vec3 ambient) {
    // Pack the public arguments into the resolve-only copy. Shadow and
    // scene passes retain their original transforms and option words.
    frame.reserved[3].w = request.enabled ? 1.f : 0.f;
    if (request.enabled) {
        frame.ambientExposure = {ambient, frame.ambientExposure.w};
        for (int i = 0; i < 4; ++i) {
            frame.sun[i] = request.parameters[i];
            frame.inverseSun[i] = request.parameters[i + 4];
        }
        frame.reserved[2] = request.parameters[8];
    }
    return frame;
}

void revealLayer(render::ViewInput& input, Effects& effects) {
    auto& finish = effects.finish;
    if (finish.layer != PictureLayer::finished)
        finish.debug = int(finish.layer);
    if (finish.debug == 0)
        return;
    finish.sharpen = finish.bloom = finish.defocus = finish.shutter = 0;
    if (finish.debug < Finish::shadedNormals)
        return; // These layers show the finished light.
    // Temporal accumulation and footprint filters would average values of different surfaces.
    effects.filterNormals = false;
    effects.jointFiltering = false;
    if (PictureLayer(finish.debug) != PictureLayer::light && input.sampling == render::Sampling::temporal)
        input.sampling = render::Sampling::single;
}

bool pyramidBloom(const Finish& finish) noexcept {
    return finish.bloomFilter == BloomFilter::pyramid && finish.bloom > 0 && finish.debug == 0;
}
bool sharpens(const Finish& finish) noexcept {
    return finish.sharpen > 0 && finish.debug == 0;
}
bool finishEnabled(const Finish& finish) noexcept {
    return finish.filmic || finish.luminanceShoulder || finish.temperature != 0.f ||
           finish.contrast != 1.f ||
           finish.saturation != 1.f || finish.bloom != 0.f || finish.debug != 0 || finish.defocus > 0 || finish.shutter > 0;
}

} // namespace raysynapse::gpu::detail

namespace raysynapse::gpu::passes::output {

detail::Constants resolveFrame(const detail::Constants& frame, glm::vec3 ambient, const ResolveFrame& custom,
                               const FieldFrame& field, FieldProgram program) {
    return resolve(program.enabled(), custom.enabled) == Resolve::field
               ? detail::fieldResolve(frame, field, program, ambient)
               : detail::customResolve(frame, custom, ambient);
}

Mapping::Mapping(const Effects& request, unsigned slot, bool high, bool drops, bool layers)
    : effects(request), hdr(!slot && high), rain(drops),
      automatic(request.exposure.mode == ExposureMode::automatic), pyramid(detail::pyramidBloom(request.finish)),
      defocused(focus::select(detail::defocuses(request), layers) == FocusTechnique::layered),
      sharpen(detail::sharpens(request.finish)) {}

bool Mapping::plain() const {
    const auto& f = effects.finish;
    return !linear(true) && detail::finishEnabled(f) && f.debug == 0 && f.layer == PictureLayer::finished &&
           f.bloom == 0 && f.sharpen == 0 && f.defocus == 0 && f.shutter == 0;
}

detail::OutputFrame Mapping::frame(detail::Constants& camera, float pre, float historyScale,
                                   bool cut, unsigned stateSlot, rhi::Extent view, float headroom,
                                   float scale, std::uint64_t number, bool depthInAlpha) const {
    // Positive while adapting. The resolve then extracts bloom at the displayed gain.
    camera.temporal.w = automatic && !cut ? historyScale : -historyScale;
    const auto& f = effects.finish;
    return detail::outputFrame(effects.exposure,
                               {camera.finishTone, detail::finishEnabled(f), pyramid ? .25f * f.bloom : 0.f, f.sharpen},
                               pre, cut, stateSlot, view.width, view.height, hdr, hdr ? headroom : 1.f, scale,
                               number, depthInAlpha);
}

} // namespace raysynapse::gpu::passes::output
