// SPDX-License-Identifier: MIT
#pragma once
#include "graphics.hpp"
#include "../pipeline.hpp"
#include "../camera-names.hpp"
#include <memory>
#include <unordered_map>

namespace engine::gpu::vk {
struct Geometry;
// Scoped to construction of a family of camera or shadow passes. When a
// side can wait, every pass using that stage shares one module. Otherwise
// the temporary shader dies at the same point as an ordinary Module.
class MaterialShaders {
    using Shared = std::shared_ptr<const Module>;
    std::unordered_map<std::string, VkShaderModule> names;
    std::unordered_map<VkShaderModule, Shared> modules;

  public:
    const Context& context;
    const std::filesystem::path& directory;
    const Quality& quality;
    MaterialShaders(const Context& ctx, const std::filesystem::path& folder, const Quality& options)
        : context(ctx), directory(folder), quality(options) {}
    struct Shader {
        Module local;
        VkShaderModule retained{};
        operator VkShaderModule() const { return retained ? retained : local.value; }
    };
    Shader operator()(const std::string& name);
    [[nodiscard]] Shared keep(VkShaderModule module) const { return module ? modules.at(module) : nullptr; }
};

struct MaterialPass {
    struct Sides {
        struct Recipe {
            const Context& context;
            Graphics pass;
            std::shared_ptr<const Module> vertex, pixel;
        };
        mutable std::array<Program, 2> ready;
        mutable std::unique_ptr<Recipe> pending;
        void build(const MaterialShaders&, Graphics);
        [[nodiscard]] bool available() const { return pending || ready[0].value; }
        [[nodiscard]] VkPipeline get(bool both) const;
    };
    Sides stock;
    std::vector<Sides> hosts;
    // Material edits can change the texture packing without changing shader names.
    struct LobeSides {
        Sides independent, packed;
    };
    std::vector<LobeSides> lobes;
    VkPipelineLayout lobeLayout{};
    bool stockDepthOnly = false;
    bool dynamicDepthWrite = false;
    void build(MaterialShaders&, Graphics, const char* stage, const std::string& fragment,
               VkPipelineLayout lobeLayout = VK_NULL_HANDLE);
    void warm(const render::Scene&, bool packed, bool blend, bool captured = false) const;
    [[nodiscard]] const Sides& select(const render::Material&, bool lobed, bool packed) const;
    // Keep indirect geometry on the exact same host, caster and map variants.
    [[nodiscard]] bool usesLobes(const render::Material&) const;
    static detail::CameraVariant camera(const Quality&, bool rays);
    static std::string lobeCamera(const std::string& air, const std::string& prefix, bool packed, bool pages);
    [[nodiscard]] bool needsMaterialMaps(const render::Material& m) const noexcept {
        return depthOnlyNeedsMaps(stockDepthOnly, m.shader);
    }
};
Layout materialLayout(VkDevice, VkDescriptorSetLayout, const Geometry&);
} // namespace engine::gpu::vk
