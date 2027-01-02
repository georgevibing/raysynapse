// SPDX-License-Identifier: MIT
#include "scene-programs.hpp"
#include "../transport.hpp"
#include <iostream>
#include <set>
#include <stdexcept>

// What an entry of the shared list means in Vulkan. It needs no graphics card, because nothing is made of it here.
namespace {
using namespace raysynapse;
using namespace gpu;
namespace pr = passes::programs;
using rhi::Look;

void require(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}
const auto vertex = reinterpret_cast<VkShaderModule>(std::uint64_t(1)), pixel = reinterpret_cast<VkShaderModule>(std::uint64_t(2));

struct Fixture {
    Quality quality;
    pr::Settings settings{.quality = quality, .depth = true};
    Fixture() {
        quality.photometric = quality.reversedDepth = true;
        quality.shadowPages = 1024;
        settings.traits = {.points = pr::Points::parts, .setsDepth = true, .holes = true, .lobedEmitters = true};
    }
    [[nodiscard]] pr::Program entry(Look look, pr::Version version = {}) const {
        for (auto& one : pr::list(settings, [](const std::string&) { return false; }))
            if (one.look == look && one.surface == pr::Surface{} && one.version == version)
                return one;
        throw std::runtime_error("The list has no such program");
    }
};
std::uint32_t value(const VkSpecializationInfo* info, std::uint32_t id) {
    for (std::uint32_t i = 0; info && i < info->mapEntryCount; ++i)
        if (const auto& at = info->pMapEntries[i]; at.constantID == id) {
            require(at.offset + at.size <= info->dataSize, "A constant lies outside its data");
            return static_cast<const std::uint32_t*>(info->pData)[at.offset / 4];
        }
    return ~0u;
}

void streamsStandWhereProgramsReadThem() {
    Fixture f;
    f.quality.bakedLight = f.settings.thin = true;
    for (const bool split : {false, true}) {
        const vk::SceneState thin(f.entry(Look::thin), split, vertex, pixel);
        require(thin.parts.streams.size() == (split ? 5 : 4) && thin.parts.attributes.size() == 11, "Thin parts with baked light read other streams");
        std::set<std::uint32_t> places;
        for (const auto& one : thin.parts.attributes) {
            require(places.insert(one.location).second, "Two inputs have one place");
            require(one.binding < thin.parts.streams.size() && thin.parts.streams[one.binding].binding == one.binding, "An input reads a stream that is not there");
            const auto stride = thin.parts.streams[one.binding].stride;
            require(!stride || one.offset < stride, "An input reads the next element of its stream");
        }
        require(thin.parts.attributes.back().location == 7 && thin.parts.attributes.back().binding == thin.parts.streams.size() - 1,
                "The widths come after the baked light in the buffers and before it in the program");
        require(thin.parts.streams[3].stride == (split ? 0 : sizeof(render::ThinFeature)), "The light of the lamps is a stream of its own only where it can be bound alone");
    }
    require(vk::SceneState(f.entry(Look::page), false, vertex, pixel).parts.streams.size() == 1, "A shadow reads the mesh alone");
    f.settings.thin = false, f.settings.clusters = true;
    require(vk::SceneState(f.entry(Look::whole, {.corners = pr::Corners::clusters}), false, vertex, pixel).parts.streams.empty(), "Clusters read no stream");
}

void constantsTellWhatAProgramHolds() {
    Fixture f;
    f.quality.diffuseGrid = f.settings.clusters = true;
    const vk::SceneState whole(f.entry(Look::whole), false, vertex, pixel), front(f.entry(Look::whole, {.points = true}), false, vertex, pixel),
        layer(f.entry(Look::whole, {.corners = pr::Corners::clusterLayer}), false, vertex, pixel), blended(f.entry(Look::blended), false, vertex, pixel);
    const auto of = [](const vk::SceneState& state, int stage) { return state.parts.stages[stage].pSpecializationInfo; };
    require(!of(whole, 0) && !of(whole, 1), "A program with all parts says nothing, because that is what its file has");
    require(value(of(front, 1), 14) == (detail::PART_ALL & ~unsigned(detail::PART_PROBES)) && !of(front, 0), "On light points a pixel program leaves out the probes");
    require(value(of(layer, 0), 15) == VK_TRUE && value(of(layer, 1), 14) & detail::PART_CLUSTERS, "Both programs know that clusters show their colours");
    require(value(of(blended, 0), 12) == VK_TRUE && value(of(blended, 1), 12) == VK_TRUE && value(of(blended, 1), 14) == ~0u, "Both programs of a blended surface know the size of an emitter");
    f.quality.weather = true;
    const vk::SceneState air(f.entry(Look::blended), false, vertex, pixel);
    require(value(of(air, 1), 12) == VK_TRUE && value(of(air, 1), 14) == air.values[1] && air.values[1] != unsigned(detail::PART_ALL), "Weather is a part of its own");
}

void depthAndColourFollowTheEntry() {
    Fixture f;
    f.settings.marks = true;
    f.quality.outlineSamples = 4;
    const vk::SceneState depth(f.entry(Look::depth), false, vertex, VK_NULL_HANDLE), page(f.entry(Look::page), false, vertex, pixel),
        marks(f.entry(Look::marks), false, vertex, pixel), blended(f.entry(Look::blended), false, vertex, pixel), emitter(f.entry(Look::emitter), false, vertex, pixel);
    require(depth.parts.stages.size() == 1 && depth.parts.colours.empty() && depth.parts.depth.depthWriteEnable, "The depth of a solid surface needs no pixel program and no colour");
    require(depth.parts.depth.depthCompareOp == VK_COMPARE_OP_GREATER_OR_EQUAL && page.parts.depth.depthCompareOp == VK_COMPARE_OP_GREATER, "Only a page leaves equal depths out");
    require(marks.parts.depth.stencilTestEnable && marks.parts.depth.front.passOp == VK_STENCIL_OP_REPLACE && marks.parts.samples == VK_SAMPLE_COUNT_4_BIT &&
                !page.parts.depth.stencilTestEnable,
            "A shape leaves its number in the stencil");
    require(!blended.parts.depth.depthWriteEnable && blended.parts.colours[0].blendEnable && !blended.parts.colours[1].blendEnable &&
                blended.parts.colours[1].colorWriteMask == 0, "A blended surface leaves depth and motion alone");
    const auto& motion = emitter.parts.colours[1];
    require(motion.blendEnable && motion.colorWriteMask == 0xf && motion.srcColorBlendFactor == VK_BLEND_FACTOR_ZERO && motion.dstColorBlendFactor == VK_BLEND_FACTOR_ZERO &&
                motion.dstAlphaBlendFactor == VK_BLEND_FACTOR_ONE,
            "An emitter drops the motion behind it and keeps the depth beside that");
    f.quality.upscale = Upscale{UpscaleMode::quality};
    const vk::SceneState scaled(f.entry(Look::blended, {.scaled = true}), false, vertex, pixel), light(f.entry(Look::emitter, {.scaled = true}), false, vertex, pixel);
    require(light.parts.colours[1].colorWriteMask == 0, "An emitter leaves the motion behind it to an upscaler");
    require(scaled.parts.colours.size() == 3 && scaled.parts.colours[2].colorBlendOp == VK_BLEND_OP_MAX && scaled.parts.colours[2].colorWriteMask == 3, "The larger mark of an upscaler stays");
}

// A view asks once for the program that most materials of a list have. Each material has to end up where it would without that.
void aListKnowsTheProgramOfMostMaterials() {
    Fixture f;
    f.quality.lobes = f.quality.diffuseGrid = f.quality.fixedMaterials = f.settings.clusters = true;
    f.quality.shaders = {"host"};
    f.quality.upscale = Upscale{UpscaleMode::quality};
    auto entries = pr::list(f.settings, [](const std::string&) { return false; });
    for (auto& one : entries)
        one.vertex.clear(), one.pixel.clear(); // Without a file nothing asks the device, so there is none.
    alignas(vk::Context) static std::byte none[sizeof(vk::Context)];
    vk::ScenePrograms programs(reinterpret_cast<const vk::Context&>(none), {}, f.quality);
    programs.add(entries, [](const auto&) { return vk::ScenePrograms::Place{.pass = reinterpret_cast<VkRenderPass>(std::uint64_t(1))}; });

    std::array<render::Material, 4> materials;
    materials[1].lobes.sheenColour = glm::vec3(1);
    materials[2].shader = 0;
    materials[3] = materials[1], materials[3].shader = 0;
    using Form = vk::ScenePrograms::Form;
    const auto of = [](const vk::SceneLook& look, const render::Material& material, bool packed, bool collected) -> const Form* {
        try {
            return &look.form(material, packed, collected);
        } catch (const std::logic_error&) {
            return nullptr;
        }
    };
    unsigned shared = 0, own = 0;
    for (std::size_t number = 0; number < rhi::looks.size(); ++number)
        for (unsigned some = 0; some < 96; ++some) {
            const auto look = Look(number);
            const bool lobes = some & 1, packed = some & 2, collected = some & 4;
            const vk::SceneLook alone{&programs, look, {.points = (some & 8) != 0, .scaled = (some & 16) != 0, .corners = pr::Corners(some / 32)}, lobes};
            auto asked = alone;
            asked.stock = programs.stock(look, alone.version);
            for (const auto& material : materials) {
                const auto* const form = of(asked, material, packed, collected);
                require(form == of(alone, material, packed, collected), "A list draws a material with the program of another");
                if (form && asked.stock)
                    ++(form == asked.stock ? shared : own);
            }
        }
    require(shared && own, "Some materials share the program of their list, and others have their own");
}
} // namespace

int main() {
    try {
        streamsStandWhereProgramsReadThem();
        constantsTellWhatAProgramHolds();
        depthAndColourFollowTheEntry();
        aListKnowsTheProgramOfMostMaterials();
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
    std::cout << "Vulkan scene programs: ok\n";
}
