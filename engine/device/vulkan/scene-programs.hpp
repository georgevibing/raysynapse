// SPDX-License-Identifier: MIT
#pragma once

#include "../passes/scene-programs.hpp"
#include "draws.hpp"
#include "graphics.hpp"
#include <functional>
#include <memory>

// The programs of the scene as Vulkan has them. passes/scene-programs.hpp says which there are and what is in each.
namespace engine::gpu::vk {
struct Geometry;

// Which of them this device draws with. `settings` comes without its traits.
[[nodiscard]] std::vector<passes::programs::Program> sceneProgramList(const Context&, const std::filesystem::path& shaders,
                                                                      passes::programs::Settings settings);

// Sets 0 to 2 of a pass that draws the scene: what the pass reads, a material, and what the program of the material adds.
// These are its lobe maps with `lobes`, and otherwise the layers of a terrain or the pictures of the host. The programs of
// collected clusters have clusterCorners() as set 3.
[[nodiscard]] Layout materialLayout(VkDevice, VkDescriptorSetLayout pass, const Geometry&, bool lobes = false, bool clusters = false);
[[nodiscard]] SetLayout clusterCorners(VkDevice);

// One entry of the list in the words of Vulkan. `parts` points into it.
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

// The pipelines of a list, found by look, surface and version. Most are there from the start. With Quality::fixedMaterials,
// and for the clusters, the first draw makes them.
class ScenePrograms {
  public:
    using Entry = passes::programs::Program;
    using Look = rhi::Look;
    using Version = passes::programs::Version;

    // Where the programs of an entry draw. Without a pass the entry belongs to another set of programs.
    struct Place {
        VkRenderPass pass{};
        VkPipelineLayout layout{}; // Of the program.
        VkPipelineLayout sets{};   // Sets 0 and 1 are bound with this one, which other programs of the pass share.
        bool setsDepth = false;    // Each list says whether it writes depth.
    };
    // One look of a surface with one kind of corners.
    class Form {
        friend class ScenePrograms;
        struct Recipe;
        mutable std::array<Program, 2> made; // One-sided and two-sided.
        mutable std::shared_ptr<const Recipe> recipe;

      public:
        Place place{};
        bool maps = false, lobes = false; // Whether set 1 is bound, and whether set 2 holds the lobe maps.
        [[nodiscard]] VkPipeline get(bool both) const;
        [[nodiscard]] explicit operator bool() const { return place.pass; }
    };

    ScenePrograms(const Context&, std::filesystem::path shaders, const Quality&);
    // Makes the entries that `where` has a place for. On failure nothing changes.
    void add(std::span<const Entry>, const std::function<Place(const Entry&)>& where);
    // Quality::fixedMaterials: makes at once what the materials of the scene draw with, as a browser does.
    void warm(const render::Scene&, bool packed, bool captured) const;

    [[nodiscard]] int shaders() const { return hosts; }
    [[nodiscard]] bool has(Look look) const { return looks[unsigned(look)] & 1; }
    // Whether clusters can stand in for draws with this look.
    [[nodiscard]] bool gathers(Look look) const { return looks[unsigned(look)] & 2; }
    // Of a material. A step that ignores its lobes says so. `packed` is how the scene keeps the lobe maps.
    [[nodiscard]] const Form& find(Look, const render::Material&, bool lobes, bool packed, Version) const;
    // That of every material without a host shader and without lobes, for draws that have a list. Null without one.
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

// What the draws of a list have in common.
struct SceneLook {
    const ScenePrograms* from{};
    rhi::Look look{};
    ScenePrograms::Version version{}; // Its corners are those of collected clusters. Other draws have a list.
    bool lobes = false;               // Materials keep their lobes.
    bool prepassed = false;           // Their depth is there, so they do not write it again.
    VkDescriptorSet scene{};          // Set 0, where it is not that of the place.
    // ScenePrograms::stock, where a view asks for it ahead of a list. The draws of a large scene change the material
    // thousands of times, and nearly all of those materials draw with this one.
    const ScenePrograms::Form* stock{};
    [[nodiscard]] const ScenePrograms::Form& form(const render::Material&, bool packed, bool collected) const;
};
// Fills in what a pass binds for a material. `maps` holds set 1 of each. `collected`: clusters stand in for the draws.
void surface(rhi::Surface<SceneRecorder<>>&, const SceneLook&, const Geometry&, std::span<const VkDescriptorSet> maps, unsigned material,
             bool collected);
} // namespace engine::gpu::vk
