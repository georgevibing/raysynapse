#pragma once
// D3D12 pipelines of the scene. passes/scene-programs.hpp lists the variants and their contents.

#include "../passes/scene-programs.hpp"
#include "draws.hpp"
#include "upscale-camera.hpp"

namespace raysynapse::gpu::d3d12 {
class ScenePrograms {
  public:
    using Sides = std::array<Pipeline, 2>; // One-sided and two-sided.
    // Pipelines of one look: with vertex streams, and with vertices from the clusters of Quality::virtualGeometry.
    struct Set {
        Sides list, clusters;

        // Rarely used variants that are compiled at their first draw: the cluster debug view, and emitters with a host
        // shader.
        struct Later {
            passes::programs::Program entry;
            std::shared_ptr<const Shader> pixel;
            std::optional<passes::programs::Program> scaled; // Variant for an upscaler.
        };
        std::optional<Later> later;
        mutable Sides layers;
        const Set* fuller = nullptr; // Replaces this set for an upscaler until its own variant is compiled.
    };
    // The pipelines and constants that a view selects for a draw list.
    struct Chosen {
        const Set* set = nullptr;
        DrawWords words;
    };

    void create(Context& context, const std::filesystem::path& directory, const ComPtr<ID3D12RootSignature>& signature, const passes::programs::Settings& settings);
    // A pipeline of Set::later. Compiled at its first draw.
    const Pipeline& layer(Context& context, const std::filesystem::path& directory, const Set& set, size_t side) const;

    ComPtr<ID3D12RootSignature> root;
    std::shared_ptr<const passes::programs::Table<Set>> programs; // Shared with a raster of the same sample count.
    std::shared_ptr<UpscaleCameras> upscaleCameras;
    std::size_t routes = 0; // Number of routes, as in detail::LobeRoute.
    bool ahead = false;     // At least one surface has a depth-only program.
    [[nodiscard]] bool has(passes::programs::Look look, passes::programs::Surface surface = {}) const { return programs->find(look, surface); }
};
} // namespace raysynapse::gpu::d3d12
