#pragma once
// What the Pipeline asks of the open sky and of the weather. Their bodies are files of their own in the library, and a
// linker takes them only for a player that names them: engine_stage_open_sky and engine_stage_weather do. So a game without
// a sky does not download their code. See open-sky.cpp and weather.cpp.

#include "effects.hpp"
#include "../open-sky-bolt.hpp"
#include "../passes/falling.hpp"
#include "../sky-work.hpp"
#include "../weather.hpp"
#include "../upscaling/cloud-inputs.hpp"
#include <array>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>

namespace engine::webgpu {

struct OpenSkyPart {
    using Inputs = gpu::detail::SkyWork::Inputs;
    using CloudInputs = gpu::upscaling::CloudInputs<EffectContext::Source, EffectContext::Source>;

    virtual ~OpenSkyPart() = default;
    virtual void submitted() noexcept = 0;
    virtual void lost() noexcept = 0;
    virtual void create(EffectContext& effects, const wgpu::BindGroupLayout& scene, std::initializer_list<unsigned> samples, unsigned side,
                        std::span<const std::uint16_t> local, bool backwards) = 0;
    [[nodiscard]] virtual const wgpu::TextureView& atlas() const = 0;
    [[nodiscard]] virtual const wgpu::Buffer& shares() const = 0;
    [[nodiscard]] virtual float scale() const = 0;
    [[nodiscard]] virtual glm::vec2 carried() const = 0;
    [[nodiscard]] virtual std::uint64_t memory() const = 0;
    [[nodiscard]] virtual wgpu::Buffer shadow() const = 0;
    [[nodiscard]] virtual bool marched() const = 0;
    [[nodiscard]] virtual bool cloudy() const = 0;
    [[nodiscard]] virtual bool waits() const = 0;
    [[nodiscard]] virtual bool arrives(unsigned slot) const = 0;
    [[nodiscard]] virtual std::string fault() const = 0;
    [[nodiscard]] virtual unsigned age() const = 0;
    [[nodiscard]] virtual CloudInputs cloudInputs() const = 0;
    [[nodiscard]] virtual glm::vec3 lightning() const = 0;
    [[nodiscard]] virtual bool mayFlash() const = 0;
    [[nodiscard]] virtual gpu::detail::FlashHead strike() const = 0;
    virtual void release(unsigned slot) = 0;
    virtual void plan(unsigned slot, const render::OpenSky& sky, const render::Perspective& camera, Inputs in) = 0;
    virtual void prepare(EffectContext& effects) = 0;
    virtual void record(EffectContext& effects, EffectContext::Recorder& recorder) = 0;
    virtual void farAir(EffectContext& effects, EffectContext::Recorder& recorder, const EffectContext::Lent& air, const gpu::detail::AirTable& table) = 0;
    virtual void draw(const wgpu::RenderPassEncoder& pass, unsigned samples, bool reversed, bool plain) = 0;
    virtual void over(const wgpu::CommandEncoder& encoder, const wgpu::BindGroup& scene, const wgpu::TextureView& colour, const wgpu::TextureView& motion,
                      const wgpu::TextureView& depth, glm::uvec2 size, unsigned samples, bool reversed) = 0;
};

struct WeatherPart {
    using Shared = gpu::passes::weather::Falling<EffectContext>;
    using Loans = Shared::Loans;
    using Volume = gpu::passes::weather::AirVolume<EffectContext>;
    using Draws = std::function<void(const EffectContext::Marks&, const EffectContext::Source&)>;

    virtual ~WeatherPart() = default;
    virtual void lost() noexcept = 0;
    virtual void create(EffectContext& effects, std::span<const EffectContext::SceneLayout> scenes, unsigned views, bool pages) = 0;
    [[nodiscard]] virtual std::uint64_t memory() const = 0;
    virtual Shared::Mapped roof(EffectContext& effects, EffectContext::Recorder& recorder, unsigned slot, const gpu::detail::ShelterPlan::View& plan,
                                const gpu::detail::FlashHead& strike, glm::vec3 eye, glm::vec2 motion, const Draws& draws) = 0;
    virtual void share(EffectContext& effects, Volume& air, unsigned slot, const gpu::detail::AirTable& table, const gpu::detail::WeatherWork& now,
                       const EffectContext::Source* sky, Shared::Mapped roof) = 0;
    virtual void drops(EffectContext& effects, EffectContext::Recorder& recorder, unsigned slot, unsigned turn, const gpu::detail::DropPlan& plan,
                       const Loans& loans, const EffectContext::Lent& scene, const EffectContext::Target& target, gpu::rhi::Extent size) = 0;
    virtual void background(EffectContext::Scene scene, unsigned samples, bool reversed) const = 0;
    virtual void release(unsigned slot) = 0;
};

// Set before main() by the files that are linked.
inline std::unique_ptr<OpenSkyPart> (*makeOpenSky)() = nullptr;
inline std::unique_ptr<WeatherPart> (*makeWeather)() = nullptr;
template <class Part>
std::unique_ptr<Part> part(std::unique_ptr<Part> (*make)(), const char* quality, const char* stage) {
    if (!make)
        throw std::runtime_error(std::string(quality) + " needs code that this player was linked without. Call " + stage + "(game) in CMakeLists.txt and link it again");
    return make();
}

} // namespace engine::webgpu
