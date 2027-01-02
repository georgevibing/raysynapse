#pragma once

#include "../map-set.hpp"
#include "../transcode.hpp"
#include "map-copy.hpp"
#include "scene-pass.hpp"
#include <emscripten/emscripten.h>
#include <optional>
#include <utility>

namespace raysynapse::webgpu {

#ifdef RAYSYNAPSE_MATERIAL_MAPS
// One browser device can be shared by multiple renderers and Wasm modules.
// The JS reservation outlives C++ if the queue still owns submitted data.
class MapScene : public ScenePass {
    struct Pending {
        std::vector<render::Texture> images;
        std::vector<unsigned> table;
    };
    std::optional<Pending> pending;
    std::vector<std::array<wgpu::TextureView, 3>> originals;
    std::vector<SurfaceMaterial> groups;
    int owner = 0;
    bool hidden = false;
    bool unsent = false; // Published, but not yet used by a submitted frame.

    static int cost(const gpu::detail::MapSet& plan, uint64_t resolvedBytes) {
        // Reserve three padded copies (using resolved GPU bytes, not compressed source
        // bytes), plus one table and an allowance per new texture/view and changed
        // material group. Never count handles as if they were measurements of driver memory.
        uint64_t changed = 0;
        for (size_t i = 0; i < plan.table.size(); i += 3)
            changed += plan.table[i] != UINT32_MAX || plan.table[i + 1] != UINT32_MAX ||
                       plan.table[i + 2] != UINT32_MAX;
        const uint64_t metadata = 64ull * (plan.table.size() / 3) + 1024ull * (changed + plan.images.size());
        const uint64_t charge = 3 * resolvedBytes + ((metadata + 65535) / 65536) * 65536;
        gpu::detail::requireMaps(charge, gpu::detail::mapBudget);
        return static_cast<int>(charge);
    }

    void publish() {
        auto next = hidden ? materials : groups;
        if (!pending->images.empty()) {
            std::vector<wgpu::TextureView> uploads;
            uploads.reserve(pending->images.size());
            for (const auto& source : pending->images)
                uploads.push_back(uploadMap(source));
            for (size_t i = 0; i < next.size(); ++i) {
                const auto* ids = pending->table.data() + 3 * i;
                if (ids[0] == UINT32_MAX && ids[1] == UINT32_MAX && ids[2] == UINT32_MAX)
                    continue;
                const auto map = [&](unsigned j) -> const wgpu::TextureView& {
                    return ids[j] == UINT32_MAX ? originals[i][j] : uploads[ids[j]];
                };
                next[i].maps = group(materialLayout, {bind(0, map(0)), bind(1, map(1)), bind(2, map(2))});
            }
        }
        if (hidden) {
            materials.swap(groups);
            hidden = false;
        }
        materials.swap(next);
        pending.reset();
        unsent = true;
    }

    static const render::Scene& checked(const render::Scene& scene, bool enabled) {
        if (enabled && !EM_ASM_INT({ return Module.mapRetirement.available(); }))
            throw std::runtime_error("WebGPU map queue failed");
        return scene;
    }

  protected:
    MapScene(const render::Scene& scene, std::string_view canvas, size_t frameBytes, bool enabled,
             bool forceUncompressed = false, unsigned anisotropy = 16)
        : ScenePass(checked(scene, enabled), canvas, frameBytes, 0, forceUncompressed, anisotropy) {
        if (enabled) {
            owner = EM_ASM_INT({ return Module.mapRetirement.init(); });
            if (!owner)
                throw std::runtime_error("WebGPU map queue failed");
        }
    }
    ~MapScene() {
        if (owner)
            EM_ASM({ Module.mapRetirement.close($0); }, owner);
    }
    void enableMaps(std::span<const MaterialMaps> maps, std::span<const wgpu::TextureView> views) {
        originals.reserve(maps.size());
        for (const auto& map : maps)
            originals.push_back({views[map[0]], views[map[1]], views[map[2]]});
        groups = materials;
    }
    void checkMaps() const {
        if (owner && !EM_ASM_INT({ return Module.mapRetirement.valid($0); }, owner))
            throw std::runtime_error("WebGPU map queue failed");
    }

    bool selectResident(bool enabled) {
        checkMaps();
        if (pending || unsent)
            return false;
        // Keep the submitted ticket and validation scopes attached to this set.
        // Only a new submission or close may retire it after its final use.
        if (hidden == enabled) {
            materials.swap(groups);
            hidden = !enabled;
        }
        return true;
    }

    void replace(std::span<const gpu::MaterialMap> maps) {
        if (!owner)
            throw std::runtime_error("WebGPU map queue failed");
        checkMaps();
        std::optional<gpu::detail::MapSet> plan;
        uint64_t resolvedBytes = 0;
        if (!maps.empty()) {
            plan.emplace(originals.size(), maps);
            for (const auto* source : plan->images)
                validateMap(*source);
            resolvedBytes =
                gpu::detail::measureResolvedMapSet(*plan, compressionSupport(), "WebGPU setMaterialMaps");
        }
        const int bytes = plan ? cost(*plan, resolvedBytes) : 0;
        const int result = EM_ASM_INT({ return Module.mapRetirement.reserve($0, $1); }, owner, bytes);
        if (!result) // Other sets of this GPUDevice hold the rest.
            gpu::detail::requireMaps(bytes, EM_ASM_INT({ return Module.mapRetirement.room(); }));
        if (result < 0)
            throw std::runtime_error("WebGPU map queue failed");
        try {
            Pending next;
            if (plan) {
                next.images.reserve(plan->images.size());
                for (const auto* source : plan->images) {
                    next.images.push_back(
                        {{}, source->width, source->height, source->levels, source->format, {}});
                    auto& bytes = next.images.back().bytes;
                    bytes.resize(source->bytes.size());
                    copyMapBytes(bytes.data(), source->bytes.data(), bytes.size());
                }
                next.table = std::move(plan->table);
            }
            pending = std::move(next);
        } catch (...) {
            EM_ASM({ Module.mapRetirement.commit($0, false); }, owner);
            throw;
        }
        EM_ASM({ Module.mapRetirement.commit($0, true); }, owner);
    }

    // Only the first draw of a newly published generation owns scopes.
    // Stable draws are covered by the retirement marker at the last use.
    // A frame that throws before submitted() leaves the maps to the next one, as on Direct3D 12.
    class Submission {
        MapScene* scene = nullptr;

        void finish(bool sent) noexcept {
            if (auto* const from = std::exchange(scene, nullptr)) {
                from->unsent &= !sent;
                EM_ASM({ Module.mapRetirement.finish($0, $1); }, from->owner, sent);
            }
        }

      public:
        explicit Submission(MapScene& from) {
            if (!from.pending && !from.unsent)
                return;
            if (!EM_ASM_INT({ return Module.mapRetirement.begin($0); }, from.owner))
                throw std::runtime_error("WebGPU map queue failed");
            scene = &from;
            try {
                if (from.pending)
                    from.publish();
            } catch (...) {
                finish(false);
                throw;
            }
        }
        Submission(const Submission&) = delete;
        Submission& operator=(const Submission&) = delete;
        ~Submission() { finish(false); }
        void submitted() { finish(true); }
    };
};
#else
// A default build does not link the JavaScript reservation registry.
class MapScene : public ScenePass {
  protected:
    MapScene(const render::Scene& scene, std::string_view canvas, size_t frameBytes, bool enabled,
             bool forceUncompressed = false, unsigned anisotropy = 16)
        : ScenePass(scene, canvas, frameBytes, 0, forceUncompressed, anisotropy) {
        if (enabled)
            throw std::invalid_argument("Build with RAYSYNAPSE_MATERIAL_MAPS to enable map replacement");
    }
    void checkMaps() const {}
    void enableMaps(std::span<const MaterialMaps>, std::span<const wgpu::TextureView>) {}
    void replace(std::span<const gpu::MaterialMap>) { throw std::logic_error("Material maps disabled"); }
    bool selectResident(bool) { return false; }
    struct Submission {
        explicit Submission(MapScene&) {}
        void submitted() {}
    };
};
#endif
} // namespace raysynapse::webgpu
