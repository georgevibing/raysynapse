#pragma once
// The programs of the scene as Direct3D 12 has them. passes/scene-programs.hpp says which there are and what is in each.

#include "../passes/scene-programs.hpp"
#include "upscale-camera.hpp"
#include <unordered_map>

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

    void create(Context& context, const std::filesystem::path& directory, const ComPtr<ID3D12RootSignature>& signature, const passes::programs::Settings& settings);
    // The clusters of a set in colours, made now if this is their first draw. The set has a `later`.
    const Pipeline& layer(Context& context, const std::filesystem::path& directory, const Set& set, size_t side) const;

    ComPtr<ID3D12RootSignature> mesh;
    std::shared_ptr<const passes::programs::Table<Set>> programs; // Shared with a raster that has as many samples.
    std::shared_ptr<UpscaleCameras> upscaleCameras;

    // The same programs by the names that the recording of a view uses.
    struct Camera {
        Sides opaque, shaded; // shaded follows a depth draw and writes none.
    };
    // One for each host shader, in Quality::shaders order. With Quality::lobes the program of lobed stock materials
    // comes next, and then one for the lobed materials of each host shader. See detail::LobeRoute.
    struct Host {
        Sides light, opaque, blended, caster;
        std::optional<Sides> layers, cutDepth, solidDepth;
        Sides shaded;
        std::optional<Camera> records; // As the stock one. shaded is empty without cutDepth.
        struct Plain {
            Sides opaque, blended, shaded;
        };
        std::optional<Plain> plain;

        const Sides& colour(bool reflecting, bool inspect, bool blend) const {
            if (inspect)
                return layers.value();
            if (!reflecting && plain)
                return blend ? plain->blended : plain->opaque;
            return blend ? blended : opaque;
        }
        const Sides& behindDepth(bool reflecting) const {
            return !reflecting && plain ? plain->shaded : shaded;
        }
    };
    Sides light, opaque, blended, caster;
    std::optional<Sides> masked, integrated, alternate, layers, maskedLayers, thin;
    std::optional<Sides> scattering; // Quality::scatterBlur: lobed surfaces that keep their light apart.
    std::optional<Sides> emitters;   // Blended draws that drop the history of what is behind them.
    std::optional<Sides> cutDepth, solidDepth;
    std::optional<Camera> paged, bare; // bare: only the sun casts a shadow and no body shades.
    std::optional<Sides> solidCaster;  // Stock shadow pages without an alpha test.
    std::optional<Sides> frontPoints;  // Stock, uncoated, lit by the sun and the grid alone.
    std::optional<Camera> records;     // The reflection pass: ends with the surface, before the light.
    std::vector<Host> hosts;
    // The same with corners from the clusters, by the program that each stands for.
    std::unordered_map<ID3D12PipelineState*, Pipeline> clustered;
    [[nodiscard]] bool hasClusterLayer(ID3D12PipelineState* base) const {
        const auto found = places.find(base);
        return found != places.end() && found->second.first->later;
    }
    const Pipeline& clusterLayer(Context& context, const std::filesystem::path& directory, ID3D12PipelineState* base) const {
        const auto [set, side] = places.at(base);
        return layer(context, directory, *set, side);
    }

  private:
    void name(const Quality& quality);
    std::unordered_map<ID3D12PipelineState*, std::pair<const Set*, size_t>> places;
};
} // namespace engine::gpu::d3d12
