#pragma once
// What the Pipeline asks of the open sky and of the weather. Their bodies are files of their own in the library, and a
// linker takes them only for a player that names them: engine_stage_open_sky and engine_stage_weather do. So a game without
// a sky does not download their code. See open-sky.cpp and weather.cpp.

#include "air.hpp"
#include "compute.hpp"
#include "../open-sky-bolt.hpp"
#include "../shelter.hpp"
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

class EffectContext;

struct OpenSkyPart {
    using Load = ComputePrograms::Load;
    using Inputs = gpu::detail::SkyWork::Inputs;
    using CloudInputs = gpu::upscaling::CloudInputs<wgpu::TextureView, wgpu::Buffer>;
    // Where shares() has the light from everywhere: in the unit of the scene, plain and for fog.
    static constexpr std::uint64_t EVERYWHERE = 64, FOG = 80;

    virtual ~OpenSkyPart() = default;
    virtual void abandon() noexcept = 0;
    virtual void create(const Device& device, EffectContext& effects, const Load& load, const wgpu::BindGroupLayout& scene, std::initializer_list<unsigned> samples,
                        unsigned side, std::span<const std::uint16_t> local, bool backwards) = 0;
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
    virtual void encode(const wgpu::Queue& queue, const wgpu::CommandEncoder& encoder) = 0;
    virtual void farAir(const wgpu::Queue& queue, const wgpu::CommandEncoder& encoder, const wgpu::Buffer& air, const gpu::detail::AirTable& table) = 0;
    virtual void draw(const wgpu::RenderPassEncoder& pass, unsigned samples, bool reversed, bool plain) = 0;
    virtual void over(const wgpu::CommandEncoder& encoder, const wgpu::BindGroup& scene, const wgpu::TextureView& colour, const wgpu::TextureView& motion,
                      const wgpu::TextureView& depth, glm::uvec2 size, unsigned samples, bool reversed) = 0;
};

struct WeatherPart {
    struct Lights {
        wgpu::Buffer frame, lights, pageTable, air; // `air` holds the map of shelter and that of clouds.
        wgpu::TextureView normals, pageAtlas;
        wgpu::Sampler pageCompare;
        wgpu::Buffer around; // Takes the light from all around from 64 bytes of this buffer, unless empty.
    };
    using Draws = std::function<void(const wgpu::RenderPassEncoder&)>;

    virtual ~WeatherPart() = default;
    virtual void abandon() noexcept = 0;
    virtual void create(const Device& device, const ComputePrograms::Load& load, bool pages, const wgpu::BindGroupLayout& scene, unsigned samples) = 0;
    [[nodiscard]] virtual std::uint64_t memory() const = 0;
    [[nodiscard]] virtual const wgpu::Buffer& constants() const = 0;
    virtual void shelter(const wgpu::Queue& queue, const wgpu::CommandEncoder& encoder, unsigned slot, const gpu::detail::ShelterPlan::View& plan, float packed,
                         float time, const Draws& draws) = 0;
    virtual void shade(const wgpu::Queue& queue, const wgpu::CommandEncoder& encoder, unsigned slot, const std::array<std::uint32_t, 12>& header) = 0;
    virtual void share(const wgpu::Queue& queue, const wgpu::CommandEncoder& encoder, unsigned slot, const AirVolume& volume, const gpu::detail::AirTable& table,
                       const gpu::detail::WeatherWork& work, const wgpu::Buffer& around, std::uint64_t aroundAt) = 0;
    virtual void drops(const wgpu::Queue& queue, const wgpu::CommandEncoder& encoder, const gpu::detail::DropPlan& plan, const Lights& in,
                       const wgpu::TextureView& scene, const wgpu::TextureView& target) = 0;
    virtual void background(const wgpu::RenderPassEncoder& pass, bool reversed) const = 0;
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
