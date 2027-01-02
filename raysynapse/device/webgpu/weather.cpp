// Linked only where stage.cmake names `raysynapse_weather`. See parts.hpp.
#include "parts.hpp"

namespace raysynapse::webgpu {
namespace {
class WeatherPass final : public WeatherPart {
    Shared falling;

    void lost() noexcept override { falling.lost(); }
    void create(EffectContext& effects, std::span<const EffectContext::SceneLayout> scenes, unsigned views, bool pages) override { falling.create(effects, scenes, views, pages); }
    std::uint64_t memory() const override { return falling.memory(); }
    Shared::Mapped roof(EffectContext& effects, EffectContext::Recorder& recorder, unsigned slot, const gpu::detail::ShelterPlan::View& plan,
                        const gpu::detail::FlashHead& strike, glm::vec3 eye, glm::vec2 motion, const Draws& draws) override {
        return falling.roof(effects, recorder, slot, plan, strike, eye, motion, draws);
    }
    void share(EffectContext& effects, Volume& air, unsigned slot, const gpu::detail::AirTable& table, const gpu::detail::WeatherWork& now,
               const EffectContext::Source* sky, Shared::Mapped roof) override {
        falling.share(effects, air, slot, table, now, sky, roof);
    }
    void drops(EffectContext& effects, EffectContext::Recorder& recorder, unsigned slot, unsigned turn, const gpu::detail::DropPlan& plan,
               const Shared::Loans& loans, const EffectContext::Lent& scene, const EffectContext::Target& target, gpu::rhi::Extent size) override {
        falling.drops(effects, recorder, slot, turn, plan, loans, scene, target, size);
    }
    void background(EffectContext::Scene scene, unsigned samples, bool reversed) const override { falling.background(std::move(scene), samples, reversed); }
    void release(unsigned slot) override { falling.release(slot); }
};
} // namespace
} // namespace raysynapse::webgpu

extern "C" {
extern const int raysynapse_weather;
}
[[gnu::used]] const int raysynapse_weather = [] { // Referenced by the linker, so that the static initialization in this file is kept.
    raysynapse::webgpu::makeWeather = []() -> std::unique_ptr<raysynapse::webgpu::WeatherPart> { return std::make_unique<raysynapse::webgpu::WeatherPass>(); };
    return 1;
}();
