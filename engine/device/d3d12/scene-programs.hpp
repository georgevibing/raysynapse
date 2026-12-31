#pragma once
// The programs of the scene as Direct3D 12 has them. passes/scene-programs.hpp says which there are and what is in each.

#include "../passes/scene-programs.hpp"
#include "draws.hpp"
#include "upscale-camera.hpp"

namespace engine::gpu::d3d12 {
class ScenePrograms {
  public:
    using Sides = std::array<Pipeline, 2>; // One-sided and two-sided.
    // One look of a surface: with vertex streams, and with the corners from the clusters of Quality::virtualGeometry.
    struct Set {
        Sides list, clusters;

        // The clusters in colours. Nothing asks for them in a game, so they are made at their first draw.
        struct Later {
            passes::programs::Program entry;
            std::shared_ptr<const Shader> pixel;
            std::string scaled; // The file of the pixel program for an upscaler, or empty.
        };
        std::optional<Later> later;
        mutable Sides layers;
        const Set* fuller = nullptr; // Draws for an upscaler until the program of this one is there.
    };
    // What a view draws a list with.
    struct Chosen {
        const Set* set = nullptr;
        DrawWords words;
    };

    void create(Context& context, const std::filesystem::path& directory, const ComPtr<ID3D12RootSignature>& signature, const passes::programs::Settings& settings);
    // The clusters of a set in colours, made now if this is their first draw. The set has a `later`.
    const Pipeline& layer(Context& context, const std::filesystem::path& directory, const Set& set, size_t side) const;

    ComPtr<ID3D12RootSignature> root;
    std::shared_ptr<const passes::programs::Table<Set>> programs; // Shared with a raster that has as many samples.
    std::shared_ptr<UpscaleCameras> upscaleCameras;
    std::size_t routes = 0; // As many programs as detail::LobeRoute numbers.
    bool ahead = false;     // Some surface has a program that writes its depth alone.
    [[nodiscard]] bool has(passes::programs::Look look, passes::programs::Surface surface = {}) const { return programs->find(look, surface); }
};
} // namespace engine::gpu::d3d12
