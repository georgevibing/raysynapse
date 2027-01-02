// SPDX-License-Identifier: MIT
#pragma once

#include "../passes/scene-programs.hpp"
#include "draws.hpp"
#include "graphics.hpp"
#include <functional>
#include <memory>

// Vulkan pipelines of the scene. passes/scene-programs.hpp lists the variants and their contents.
namespace raysynapse::gpu::vk {
struct Geometry;

// Variants that this device uses. The function sets the traits of `settings`.
[[nodiscard]] std::vector<passes::programs::Program> sceneProgramList(const Context&, const std::filesystem::path& shaders,
                                                                      passes::programs::Settings settings);

// Pipeline layout of a scene pass. Set 0: resources of the pass. Set 1: material. Set 2: lobe maps with `lobes`,
// otherwise terrain layers or host pictures. Set 3: clusterCorners(), only for collected clusters.
[[nodiscard]] Layout materialLayout(VkDevice, VkDescriptorSetLayout pass, const Geometry&, bool lobes = false, bool clusters = false);
[[nodiscard]] SetLayout clusterCorners(VkDevice);

// Pipeline state of one list entry. `parts` references the arrays of this object, so it cannot be copied.
struct SceneState {
    std::array<VkPipelineShaderStageCreateInfo, 2> stages{};
    std::array<VkVertexInputBindingDescription, 5> streams{};
    std::array<VkVertexInputAttributeDescription, 11> attributes{};
    std::array<VkPipelineColorBlendAttachmentState, 4> colours{};
    std::array<std::uint32_t, 2> values{};
    VkSpecializationInfo forCorners{}, forPixels{};
    PipelineParts parts;

    SceneState(const passes::programs::Program&, bool splitLamps, VkShaderModule vertex, VkShaderModule pixel);
    SceneState(const SceneState&) = delete;
    SceneState& operator=(const SceneState&) = delete;
};

// Pipelines by look, surface and version. Created at startup, except with Quality::fixedMaterials and for clusters, where
// the first draw creates them.
class ScenePrograms {
  public:
    using Entry = passes::programs::Program;
    using Look = rhi::Look;
    using Version = passes::programs::Version;

    // Render pass and layouts of an entry. Entries without a pass belong to another set of programs.
    struct Place {
        VkRenderPass pass{};
        VkPipelineLayout layout{}; // Used by the pipeline.
        VkPipelineLayout sets{};   // Used to bind sets 0 and 1. Shared by the programs of the pass.
        bool setsDepth = false;    // Depth write is dynamic and set per list.
    };
    // One look of a surface for one vertex source.
    class Form {
        friend class ScenePrograms;
        struct Recipe;
        mutable std::array<Program, 2> made; // One-sided and two-sided.
        mutable std::shared_ptr<const Recipe> recipe;

      public:
        Place place{};
        bool maps = false, lobes = false; // `maps`: set 1 is bound. `lobes`: set 2 holds the lobe maps.
        [[nodiscard]] VkPipeline get(bool both) const;
        [[nodiscard]] explicit operator bool() const { return place.pass; }
    };

    ScenePrograms(const Context&, std::filesystem::path shaders, const Quality&);
    // Creates the entries for which `where` returns a pass. On failure the programs are unchanged.
    void add(std::span<const Entry>, const std::function<Place(const Entry&)>& where);
    // With Quality::fixedMaterials, compiles the pipelines for the materials of the scene. Matches the startup of the
    // browser backend.
    void warm(const render::Scene&, bool packed, bool captured) const;

    [[nodiscard]] int shaders() const { return hosts; }
    [[nodiscard]] bool has(Look look) const { return looks[unsigned(look)] & 1; }
    // True if clusters can replace the draws of this look.
    [[nodiscard]] bool gathers(Look look) const { return looks[unsigned(look)] & 2; }
    // Program of a material. `lobes` is false for a step that ignores lobes. `packed`: the scene stores packed lobe maps.
    [[nodiscard]] const Form& find(Look, const render::Material&, bool lobes, bool packed, Version) const;
    // Program of materials without a host shader and without lobes, with vertex streams. Null if there is none.
    [[nodiscard]] const Form* stock(Look, Version) const;

  private:
    struct Forms {
        std::array<Form, 6> all;
        [[nodiscard]] const Form& of(Version) const;
    };
    static std::size_t at(Version version) { return 3 * std::size_t(version.scaled) + std::size_t(version.corners); }
    const Context& context;
    std::filesystem::path folder;
    int hosts;
    bool waits;
    passes::programs::Table<Forms> table;
    std::array<std::uint8_t, rhi::looks.size()> looks{};
};

// Settings that all draws of a list share.
struct SceneLook {
    const ScenePrograms* from{};
    rhi::Look look{};
    ScenePrograms::Version version{}; // Its vertex source applies to collected clusters. Other draws use vertex streams.
    bool lobes = false;               // Use the lobes of the materials.
    bool prepassed = false;           // Depth was already written. Disables the depth write.
    VkDescriptorSet scene{};          // Replaces set 0 of the place.
    // ScenePrograms::stock, cached for a list. Large scenes change the material thousands of times per frame, mostly
    // between materials that share this program.
    const ScenePrograms::Form* stock{};
    [[nodiscard]] const ScenePrograms::Form& form(const render::Material&, bool packed, bool collected) const;
};
// Fills in the bindings of a material. `maps` contains set 1 of each material. `collected`: the draws use clusters.
void surface(rhi::Surface<SceneRecorder<>>&, const SceneLook&, const Geometry&, std::span<const VkDescriptorSet> maps, unsigned material,
             bool collected);
} // namespace raysynapse::gpu::vk
