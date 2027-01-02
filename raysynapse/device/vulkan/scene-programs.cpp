// SPDX-License-Identifier: MIT
#include "scene-programs.hpp"
#include "../transport.hpp"
#include "geometry.hpp"
#include "lobes.hpp"
#include "pictures.hpp"
#include "scene-traits.hpp"
#include "terrain.hpp"
#include <unordered_map>

namespace raysynapse::gpu::vk {
namespace pr = passes::programs;
using pr::Corners;

std::vector<pr::Program> sceneProgramList(const Context& context, const std::filesystem::path& shaders, pr::Settings settings) {
    settings.traits = sceneTraits(context.features.independentBlend);
    return pr::list(settings, [&](const std::string& name) { return std::filesystem::exists(shaders / (name.ends_with(".txt") ? name : name + ".spv")); });
}

SetLayout clusterCorners(VkDevice device) {
    constexpr auto storage = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    constexpr auto vs = VK_SHADER_STAGE_VERTEX_BIT;
    return descriptorLayout(device, {{0, storage, vs}, {1, storage, vs}, {2, storage, vs}});
}

Layout materialLayout(VkDevice device, VkDescriptorSetLayout pass, const Geometry& geometry, bool lobes, bool clusters) {
    VkDescriptorSetLayout more = lobes               ? geometry.lobes->layout
                                 : geometry.terrain  ? geometry.terrain->layout
                                 : geometry.pictures ? geometry.pictures->layout
                                                     : VK_NULL_HANDLE;
    if (!clusters)
        return more ? pipelineLayout(device, {pass, geometry.materials, more}) : pipelineLayout(device, {pass, geometry.materials});
    SetLayout empty;
    if (!more)
        empty = descriptorLayout(device, {}), more = empty;
    return pipelineLayout(device, {pass, geometry.materials, more, clusterCorners(device)});
}

namespace {
VkPipelineColorBlendAttachmentState colour(pr::Blend blend, pr::Channels writes) {
    constexpr auto zero = VK_BLEND_FACTOR_ZERO, one = VK_BLEND_FACTOR_ONE, alpha = VK_BLEND_FACTOR_SRC_ALPHA,
                   rest = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    constexpr auto add = VK_BLEND_OP_ADD, most = VK_BLEND_OP_MAX;
    constexpr VkColorComponentFlags red = VK_COLOR_COMPONENT_R_BIT, two = red | VK_COLOR_COMPONENT_G_BIT,
                                    all = two | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    static constexpr std::array<VkPipelineColorBlendAttachmentState, 6> blends{{
        {VK_FALSE, one, zero, add, one, zero, add},  // pr::Blend::off
        {VK_TRUE, alpha, rest, add, one, rest, add}, // over
        {VK_TRUE, one, zero, add, one, rest, add},   // bands
        {VK_TRUE, zero, zero, add, zero, one, add},  // forget
        {VK_TRUE, one, one, add, one, rest, add},    // count
        {VK_TRUE, one, one, most, one, one, most},   // most
    }};
    static constexpr std::array<VkColorComponentFlags, 4> channels{0, red, two, all};
    auto made = blends[std::size_t(blend)];
    made.colorWriteMask = channels[std::size_t(writes)];
    return made;
}
VkCompareOp compare(const pr::State& state, rhi::Look look) {
    switch (state.test) {
    case pr::Test::always:
        return VK_COMPARE_OP_ALWAYS;
    case pr::Test::same:
        return VK_COMPARE_OP_EQUAL;
    default:
        // Shadow pages reject equal depths. See passes/scene-programs.hpp.
        return look == rhi::Look::page ? VK_COMPARE_OP_GREATER
               : state.reversed        ? VK_COMPARE_OP_GREATER_OR_EQUAL
                                       : VK_COMPARE_OP_LESS_OR_EQUAL;
    }
}
} // namespace

SceneState::SceneState(const pr::Program& entry, bool splitLamps, VkShaderModule vertex, VkShaderModule pixel) {
    const auto& state = entry.state;
    // Both stages take the footprint of small blended emitters. The fragment stage also takes the view features as a bit
    // mask.
    static constexpr VkSpecializationMapEntry emits[]{{12, 0, sizeof(VkBool32)}, {14, sizeof(VkBool32), sizeof(std::uint32_t)}},
        layer{15, 0, sizeof(VkBool32)};
    values = {VK_TRUE, entry.parts};
    const bool coloured = entry.version.corners == Corners::clusterLayer;
    const bool parted = entry.parts && entry.parts != unsigned(detail::PART_ALL); // PART_ALL is the default value in the shader.
    forCorners = {1, coloured ? &layer : emits, sizeof(values[0]), values.data()};
    forPixels = {unsigned(state.emits) + unsigned(parted), emits + !state.emits, parted ? sizeof(values) : sizeof(values[0]), values.data()};
    stages = {stage(VK_SHADER_STAGE_VERTEX_BIT, vertex, coloured || state.emits ? &forCorners : nullptr),
              stage(VK_SHADER_STAGE_FRAGMENT_BIT, pixel, forPixels.mapEntryCount ? &forPixels : nullptr)};
    parts.stages = std::span(stages).first(pixel ? 2 : 1);

    if (entry.version.corners == Corners::list) {
        std::uint32_t buffers = 0, inputs = 0;
        const auto stream = [&](std::uint32_t stride, VkVertexInputRate rate = VK_VERTEX_INPUT_RATE_VERTEX) {
            streams[buffers] = {buffers, stride, rate};
            return buffers++;
        };
        const auto input = [&](std::uint32_t location, std::uint32_t from, VkFormat format, std::size_t offset) {
            attributes[inputs++] = {location, from, format, std::uint32_t(offset)};
        };
        streams[buffers++] = meshStream;
        for (const auto& each : meshAttributes)
            attributes[inputs++] = each;
        // Locations follow the order of the inputs in the shader: widths precede baked light. The binding order is
        // independent of that.
        if (state.numbers)
            input(5, stream(sizeof(std::uint32_t), VK_VERTEX_INPUT_RATE_INSTANCE), VK_FORMAT_R32_UINT, 0);
        if (state.baked) {
            using render::BakedLight;
            const std::uint32_t first = state.widths ? 8 : 6;
            // The lamp light can be updated separately and then has its own stream.
            const auto still = stream(splitLamps ? 8 : sizeof(BakedLight)), lamps = splitLamps ? stream(0) : still;
            input(first, still, VK_FORMAT_R32_UINT, offsetof(BakedLight, bounce));
            input(first + 1, lamps, VK_FORMAT_R8G8B8A8_UNORM, splitLamps ? 0 : offsetof(BakedLight, lamps));
            input(first + 2, still, VK_FORMAT_R32_SFLOAT, splitLamps ? 4 : offsetof(BakedLight, sky));
        }
        if (state.widths) {
            const auto widths = stream(sizeof(render::ThinFeature));
            input(6, widths, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(render::ThinFeature, across));
            input(7, widths, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(render::ThinFeature, secondary));
        }
        parts.streams = std::span(streams).first(buffers);
        parts.attributes = std::span(attributes).first(inputs);
    }

    const auto& targets = state.colours;
    for (unsigned i = 0; i < state.targets; ++i)
        colours[i] = colour(targets[i].blend, targets[i].writes);
    parts.colours = std::span(colours).first(state.targets);

    parts.depth.depthTestEnable = VK_TRUE;
    parts.depth.depthWriteEnable = state.writesDepth;
    parts.depth.depthCompareOp = compare(state, entry.look);
    if (state.marks) {
        parts.depth.stencilTestEnable = VK_TRUE;
        parts.depth.front = parts.depth.back = {VK_STENCIL_OP_KEEP, VK_STENCIL_OP_REPLACE, VK_STENCIL_OP_KEEP, VK_COMPARE_OP_ALWAYS, 0xff, 0xff, 0};
    }
    parts.samples = VkSampleCountFlagBits(state.samples);
    parts.mask = state.mask;
    parts.each = state.each;
}

struct ScenePrograms::Form::Recipe {
    const Context& context;
    std::filesystem::path folder;
    Entry entry;
    std::shared_ptr<const Module> vertex, pixel; // Null for a file that is read when it is needed.
};

VkPipeline ScenePrograms::Form::get(bool both) const {
    auto& program = made[both];
    if (program)
        return program;
    if (!recipe)
        throw std::logic_error("No Vulkan program draws a surface with this look");
    const auto& from = *recipe;
    const auto load = [&](const std::shared_ptr<const Module>& kept, const std::string& name) {
        return kept || name.empty() ? kept : std::make_shared<const Module>(shader(from.context.device, from.folder / (name + ".spv")));
    };
    const auto corners = load(from.vertex, from.entry.vertex), pixels = load(from.pixel, from.entry.pixel);
    SceneState state(from.entry, from.context.splitLamps, *corners, pixels ? pixels->value : VK_NULL_HANDLE);
    state.parts.pass = place.pass;
    state.parts.layout = place.layout;
    state.parts.setsDepth = place.setsDepth;
    state.parts.twoSided = both;
    program = graphics(from.context, state.parts); // After a failure the next draw retries.
    if (made[!both])
        recipe.reset();
    return program;
}

const ScenePrograms::Form& ScenePrograms::Forms::of(Version version) const {
    const auto* form = &all[at(version)];
    // Depth and shadow programs have no cluster debug variant, and most others have no upscaler variant.
    if (!*form && version.corners == Corners::clusterLayer)
        version.corners = Corners::clusters, form = &all[at(version)];
    if (!*form && version.scaled)
        version.scaled = false, form = &all[at(version)];
    return *form;
}

ScenePrograms::ScenePrograms(const Context& device, std::filesystem::path shaders, const Quality& quality)
    : context(device), folder(std::move(shaders)), hosts(int(quality.shaders.size())), waits(quality.fixedMaterials), table(quality.shaders.size()) {}

void ScenePrograms::add(std::span<const Entry> entries, const std::function<Place(const Entry&)>& where) {
    std::unordered_map<std::string, std::shared_ptr<const Module>> files; // Several programs share one.
    const auto load = [&](const std::string& name) {
        auto& file = files[name];
        if (!file && !name.empty())
            file = std::make_shared<const Module>(shader(context.device, folder / (name + ".spv")));
        return file;
    };
    std::vector<std::pair<const Entry*, Form>> fresh;
    for (const auto& entry : entries) {
        Form form;
        form.place = where(entry);
        if (!form)
            continue;
        // Cluster programs and their files are loaded at the first draw, because only a draw shows which materials use
        // clusters.
        const bool clusters = entry.version.corners != Corners::list;
        const bool caster = entry.look == Look::sun || entry.look == Look::page || entry.look == Look::marks;
        form.maps = clusters || !entry.pixel.empty();
        form.lobes = entry.surface.lobes != pr::Lobes::none && !caster; // Shadows of transmissive surfaces read no maps.
        form.recipe = std::make_shared<const Form::Recipe>(context, folder, entry, clusters ? nullptr : load(entry.vertex),
                                                           clusters ? nullptr : load(entry.pixel));
        if (!clusters && !waits)
            (void)form.get(false), (void)form.get(true);
        fresh.emplace_back(&entry, std::move(form));
    }
    for (const auto& [entry, form] : fresh)
        (void)table.at(*entry);
    for (auto& [entry, form] : fresh) {
        looks[unsigned(entry->look)] |= entry->version.corners == Corners::list ? 1 : 2;
        table.at(*entry).all[at(entry->version)] = std::move(form);
    }
}

const ScenePrograms::Form& ScenePrograms::find(Look look, const render::Material& material, bool lobes, bool packed, Version version) const {
    const Forms* found = nullptr;
    if (lobes && material.lobes.active()) {
        // Shadow programs are the same for both map layouts, and a host shader may have no lobe variant.
        if (packed)
            found = table.pick(look, {material.shader, pr::Lobes::packed}, version);
        if (!found)
            found = table.pick(look, {material.shader, pr::Lobes::separate}, version);
    }
    if (!found)
        found = table.pick(look, {material.shader}, version);
    if (!found)
        throw std::logic_error("No Vulkan program draws a material with the look " + std::string(name(look)));
    return found->of(version);
}

const ScenePrograms::Form* ScenePrograms::stock(Look look, Version version) const {
    version.corners = Corners::list;
    const Forms* const found = table.pick(look, {}, version);
    return found ? &found->of(version) : nullptr;
}

const ScenePrograms::Form& SceneLook::form(const render::Material& material, bool packed, bool collected) const {
    if (stock && !collected && material.shader < 0 && !(lobes && material.lobes.active()))
        return *stock;
    auto asked = version;
    if (!collected)
        asked.corners = Corners::list;
    return from->find(look, material, lobes, packed, asked);
}

void ScenePrograms::warm(const render::Scene& scene, bool packed, bool captured) const {
    // Match the browser's startup set. A placeholder triangle reveals
    // nothing about the shader or sidedness of the model coming later.
    bool known = false;
    for (const auto& draw : scene.draws) {
        if (draw.indexCount == 3) {
            const auto corner = [&](unsigned i) {
                return scene.vertices.at(scene.indices.at(draw.firstIndex + i)).position;
            };
            if (corner(0) == corner(1) && corner(0) == corner(2))
                continue;
        }
        known = true;
        const auto& m = scene.materials.at(draw.material);
        if (!m.blend || captured)
            (void)find(Look::whole, m, true, packed, {}).get(m.doubleSided);
        if (m.blend)
            (void)find(Look::blended, m, true, packed, {}).get(m.doubleSided);
    }
    if (known)
        return;
    // An empty scene gives no hint, so prepare both sides up front.
    for (const auto look : {Look::whole, Look::blended})
        for (int host = -1; host < hosts; ++host)
            for (const auto lobes : {pr::Lobes::none, pr::Lobes::separate, pr::Lobes::packed})
                if (const auto* const forms = table.find(look, {host, lobes}))
                    (void)forms->of({}).get(false), (void)forms->of({}).get(true);
}

void surface(rhi::Surface<SceneRecorder<>>& bound, const SceneLook& with, const Geometry& geometry, std::span<const VkDescriptorSet> maps,
             unsigned material, bool collected) {
    using DepthWrite = SceneRecorder<>::DepthWrite;
    const auto& m = geometry.source.materials.at(material);
    const auto& form = with.form(m, geometry.lobes && geometry.lobes->plan.packed, collected);
    auto& [program, table] = bound;
    program.pipeline = form.get(m.doubleSided);
    program.layout = form.place.sets;
    program.writes = !form.place.setsDepth ? DepthWrite::fixed : with.prepassed ? DepthWrite::off : DepthWrite::on;
    table.scene = with.scene;
    if (form.maps)
        table.maps = maps[material];
    if (form.lobes)
        table.more = geometry.lobes->sets.at(material), table.moreLayout = form.place.layout;
    else if (m.shader >= 0 && geometry.terrain)
        table.more = geometry.terrain->set(material);
    else if (m.shader >= 0 && geometry.pictures)
        table.more = geometry.pictures->set;
}
} // namespace raysynapse::gpu::vk
