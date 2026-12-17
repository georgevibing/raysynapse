#pragma once

#include "../render/bindings.hpp"
#include "../render/frame.hpp"
#include <filesystem>
#include <memory>
#include <span>
#include <string>

namespace engine::gpu {
struct Lighting {
    glm::vec4 clear{.025f, .035f, .05f, 1};
    glm::vec3 ambient{.16f};
    float exposure = 1;
    glm::vec3 direction{.4f, .6f, 1}; // World-space direction toward the light.
    glm::vec3 radiance{3.f};
    glm::vec3 pointPosition{0, 0, 1};
    glm::vec3 pointIntensity{0}; // Linear intensity with inverse-square falloff.
    bool operator==(const Lighting&) const = default;
};

struct Config {
    unsigned width, height;
    std::filesystem::path shaderDirectory;
    void* window = nullptr; // A borrowed HWND on Windows. Null selects offscreen rendering.
    std::string canvas = "#view";
    bool debug = false;
    // Optimisation hint for an offscreen Device. Lighting::clear still sets the actual colour.
    glm::vec4 offscreenClear = Lighting{}.clear;
    bool materialMaps = false; // Forward Device only. Pipeline uses Quality::materialMaps.
};

void validateLighting(const Lighting& lighting);

struct alignas(16) Uniforms {
    glm::mat4 viewProjection;
    glm::vec4 eyeTime, ambientExposure, direction, radiance, pointPosition, pointIntensity;
    glm::vec4 reserved[6];
};
static_assert(sizeof(Uniforms) == 256 && offsetof(Uniforms, eyeTime) == 64 &&
              offsetof(Uniforms, pointIntensity) == 144);
Uniforms makeUniforms(const render::FramePacket<>& packet, const Lighting& lighting, unsigned width,
                      unsigned height, size_t drawCount);

// Full set of overlays on the original bindings. Texture bytes are borrowed
// only until setMaterialMaps returns. Omitted maps revert to their originals.
enum class Channel : unsigned { albedo, normal, orm };
struct MaterialMap {
    unsigned material;
    Channel channel;
    const render::Texture* pixels;
};

class Device final {
  public:
    Device(render::Scene& scene, const Config& config);
    ~Device();
    Device(const Device&) = delete;
    Device& operator=(const Device&) = delete;

    [[nodiscard]] std::string adapter() const;
    void resize(unsigned width, unsigned height);
    // Replace the hint when changing extent. Same-size requests keep the current surface.
    void resize(unsigned width, unsigned height, glm::vec4 offscreenClear);
    // Render-thread operation between draws. Supply the entire set of
    // replacements. An empty set restores all initial texture bindings.
    // The scene and its material factors stay unchanged.
    void setMaterialMaps(std::span<const MaterialMap> overrides);
    void render(const render::FramePacket<>& packet, const Lighting& lighting = {});
#ifndef __EMSCRIPTEN__
    void capture(const std::filesystem::path& path) const;
#endif

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    std::vector<uint8_t> mapNormals;
    void initMaps(const render::Scene& scene, bool enabled);
    void prepareMaps(std::span<const MaterialMap> maps) const;
};
} // namespace engine::gpu
