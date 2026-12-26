#pragma once
// Quality::openSky of the WebGPU Pipeline: the tables of the air, the light that the sky gives to surfaces and the
// picture on the far plane. Mirrors d3d12/open-sky.hpp. Each view is one submission, so queue writes stay ordered with
// the passes that read them and the views share their tables. Everything here exists only with Quality::openSky. See
// docs/open-sky.md.

#include "compute.hpp"
#include "scene-pass.hpp"
#include "../hud.hpp"
#include "../open-sky.hpp"
#include "timing.hpp"
#include <array>
#include <vector>

namespace engine::webgpu {

class OpenSkyPass {
  public:
    using Load = ComputePrograms::Load;

    // `side`: texels along a tile of the atlas. `local`: the lower half of an atlas with a second one from
    // Quality::probeEnvironment, or empty.
    void create(const Device& device, const Load& load, const wgpu::BindGroupLayout& scene, std::initializer_list<unsigned> samples,
                unsigned side, std::span<const std::uint16_t> local) {
        using namespace wgpu;
        gpu = device;
        tile = side;
        programs.begin(device, false);
        bytes = 0;
        const auto constant = [](unsigned id, bool moves = false, ShaderStage stage = ShaderStage::Compute) {
            return BindGroupLayoutEntry{.binding = id, .visibility = stage, .buffer = {.type = BufferBindingType::Uniform, .hasDynamicOffset = moves}};
        };
        const auto data = [](unsigned id, bool writes = false) {
            return BindGroupLayoutEntry{.binding = id, .visibility = ShaderStage::Compute,
                                        .buffer = {.type = writes ? BufferBindingType::Storage : BufferBindingType::ReadOnlyStorage}};
        };
        const auto picture = [](unsigned id, TextureViewDimension shape = TextureViewDimension::e2D, ShaderStage stage = ShaderStage::Compute) {
            return BindGroupLayoutEntry{.binding = id, .visibility = stage, .texture = {.sampleType = TextureSampleType::Float, .viewDimension = shape}};
        };
        const auto writes = [](unsigned id, TextureViewDimension shape = TextureViewDimension::e2D) {
            return BindGroupLayoutEntry{.binding = id, .visibility = ShaderStage::Compute,
                                        .storageTexture = {.access = StorageTextureAccess::WriteOnly, .format = HDR, .viewDimension = shape}};
        };
        const auto filter = [](unsigned id, ShaderStage stage = ShaderStage::Compute) {
            return BindGroupLayoutEntry{.binding = id, .visibility = stage, .sampler = {.type = SamplerBindingType::Filtering}};
        };
        constexpr auto cube = TextureViewDimension::Cube, faces = TextureViewDimension::e2DArray;
        kinds.through = programs.kind({constant(0), writes(8)});
        kinds.again = programs.kind({constant(0), filter(1), picture(3), picture(4), writes(8)});
        kinds.view = programs.kind({constant(0), filter(1), picture(3), picture(4), writes(8), writes(9)});
        kinds.galaxy = programs.kind({constant(0), writes(8)});
        kinds.far = programs.kind({constant(0), filter(1), picture(3), picture(4), constant(7), data(8, true)});
        kinds.whole = programs.kind({constant(0), filter(1), filter(2), picture(3), picture(4), picture(5), writes(8, faces)});
        kinds.smaller = programs.kind({picture(3, faces), writes(8, faces)});
        kinds.tile = programs.kind({constant(1, true), filter(2), picture(3, cube), writes(8)});
        kinds.table = programs.kind({constant(1, true), writes(8)});
        kinds.lobes = programs.kind({constant(1, true), picture(3, faces), data(8, true)});
        kinds.blend = programs.kind({constant(1, true), picture(3), picture(4), writes(8)});
        kinds.shine = programs.kind({constant(1, true), data(3), data(8, true)});
        const auto add = [&](ComputePipeline& to, const char* name, const ComputeKind& of, const char* entry) {
            programs.add(to, name, load(name), of, entry);
        };
        add(runs.through, "open-sky-through", kinds.through, "csThrough");
        add(runs.again, "open-sky-again", kinds.again, "csAgain");
        add(runs.view, "open-sky-view", kinds.view, "csView");
        add(runs.galaxy, "open-sky-galaxy", kinds.galaxy, "csGalaxy");
        add(runs.far, "open-sky-far", kinds.far, "csFar");
        add(runs.whole, "open-sky-whole", kinds.whole, "csWhole");
        add(runs.smaller, "open-sky-smaller", kinds.smaller, "csSmaller");
        add(runs.tile, "open-sky-tile", kinds.tile, "csTile");
        add(runs.table, "open-sky-table", kinds.table, "csTable");
        add(runs.lobes, "open-sky-lobes", kinds.lobes, "csSkyLobes");
        add(runs.blend, "open-sky-blend", kinds.blend, "csBlend");
        add(runs.shine, "open-sky-shine", kinds.shine, "csShine");

        const SamplerDescriptor clamped{.magFilter = FilterMode::Linear, .minFilter = FilterMode::Linear, .mipmapFilter = MipmapFilterMode::Linear};
        smooth = gpu.CreateSampler(&clamped);
        SamplerDescriptor turning = clamped;
        turning.addressModeU = AddressMode::Repeat;
        around = gpu.CreateSampler(&turning);
        const auto table = [&](glm::uvec2 size, const char* name) { return texture({size.x, size.y, 1}, 1, name).CreateView(); };
        through = table(gpu::detail::skyThroughSize, "Sky, light through the air");
        for (auto& each : again)
            each = table(gpu::detail::skyAgainSize, "Sky, repeated scattering");
        galaxy = table(gpu::detail::skyGalaxySize, "Milky way");
        view = table(gpu::detail::skyViewSize, "Sky from the camera");
        haze = table(gpu::detail::skyViewSize, "Sky, haze from the camera");
        const auto sphere = texture({gpu::detail::skyCube, gpu::detail::skyCube, 6}, gpu::detail::skyCubeLevels, "Whole sky");
        for (unsigned level = 0; level < gpu::detail::skyCubeLevels; ++level) {
            const TextureViewDescriptor one{.dimension = faces, .baseMipLevel = level, .mipLevelCount = 1};
            levels[level] = sphere.CreateView(&one);
        }
        const TextureViewDescriptor all{.dimension = cube};
        whole = sphere.CreateView(&all);
        const Extent3D atlas{4 * tile, 3 * tile * (local.empty() ? 1 : 2), 1};
        for (auto& each : atlases)
            each = texture({4 * tile, 3 * tile, 1}, 1, "Sky light, in work").CreateView();
        const auto front = texture(atlas, 1, "Sky light", TextureUsage::CopyDst);
        shown = front.CreateView();
        if (!local.empty()) {
            const TexelCopyTextureInfo out{.texture = front, .origin = {0, 3 * tile, 0}};
            const TexelCopyBufferLayout rows{.bytesPerRow = 4 * tile * 8, .rowsPerImage = 3 * tile};
            const Extent3D half{4 * tile, 3 * tile, 1};
            gpu.GetQueue().WriteTexture(&out, local.data(), local.size_bytes(), &rows, &half);
        }
        fixed = !local.empty();
        const auto buffer = [&](BufferUsage usage, std::uint64_t size, const char* name) {
            bytes += size;
            const BufferDescriptor desc{.label = name, .usage = usage, .size = size};
            return gpu.CreateBuffer(&desc);
        };
        frames = buffer(BufferUsage::Uniform | BufferUsage::CopyDst, sizeof(gpu::detail::SkyFrame), "Sky constants");
        parts = buffer(BufferUsage::Uniform | BufferUsage::CopyDst, sizeof(gpu::detail::AirFarFrame), "Sky far air");
        steps = buffer(BufferUsage::Uniform | BufferUsage::CopyDst, STRIDE * STEPS, "Sky light constants");
        lobes = buffer(BufferUsage::Storage, 12 * 16, "Sky light for probes, in work");
        distant = buffer(BufferUsage::Storage | BufferUsage::CopySrc, 6 * 16, "Sky light for probes");

        // The picture on the far plane, where nothing wrote depth. The stars are added to it.
        constexpr ShaderStage FS = ShaderStage::Fragment, BOTH = ShaderStage::Fragment | ShaderStage::Vertex;
        const std::array sees{constant(0, false, BOTH), filter(1, BOTH), filter(2, FS), picture(3, TextureViewDimension::e2D, BOTH),
                              picture(4, TextureViewDimension::e2D, FS), picture(5, TextureViewDimension::e2D, FS), picture(6, TextureViewDimension::e2D, FS)};
        const BindGroupLayoutDescriptor schema{.entryCount = sees.size(), .entries = sees.data()};
        const auto maps = gpu.CreateBindGroupLayout(&schema);
        const std::array bound{place(0, frames), BindGroupEntry{.binding = 1, .sampler = smooth}, BindGroupEntry{.binding = 2, .sampler = around},
                               place(3, through), place(4, view), place(5, haze), place(6, galaxy)};
        const BindGroupDescriptor desc{.label = "Open sky", .layout = maps, .entryCount = bound.size(), .entries = bound.data()};
        group = gpu.CreateBindGroup(&desc);
        const std::array groups{scene, maps};
        const PipelineLayoutDescriptor layout{.bindGroupLayoutCount = groups.size(), .bindGroupLayouts = groups.data()};
        std::array<ColorTargetState, 2> colors{};
        colors[0].format = colors[1].format = HDR;
        const FragmentState fragment{.module = load("open-sky-ps"), .entryPoint = "psOpenSky", .targetCount = colors.size(), .targets = colors.data()};
        const DepthStencilState equal{.format = DEPTH, .depthWriteEnabled = false, .depthCompare = CompareFunction::Equal};
        RenderPipelineDescriptor draws{.label = "Open sky",
                                       .layout = gpu.CreatePipelineLayout(&layout),
                                       .vertex = {.module = load("open-sky-vs"), .entryPoint = "vsOpenSky"},
                                       .primitive = {.topology = PrimitiveTopology::TriangleList},
                                       .depthStencil = &equal,
                                       .fragment = &fragment};
        for (const unsigned count : samples) {
            draws.multisample.count = count;
            paints[count == 4] = gpu.CreateRenderPipeline(&draws);
        }
        const BlendState adds{.color = {.srcFactor = BlendFactor::One, .dstFactor = BlendFactor::One},
                              .alpha = {.srcFactor = BlendFactor::Zero, .dstFactor = BlendFactor::One}};
        colors[0].blend = &adds;
        colors[1].writeMask = ColorWriteMask::None;
        const FragmentState spots{.module = load("open-sky-stars-ps"), .entryPoint = "psOpenStars", .targetCount = colors.size(), .targets = colors.data()};
        draws.label = "Stars";
        draws.vertex = {.module = load("open-sky-stars-vs"), .entryPoint = "vsOpenStars"};
        draws.fragment = &spots;
        for (const unsigned count : samples) {
            draws.multisample.count = count;
            stars[count == 4] = gpu.CreateRenderPipeline(&draws);
        }
        track = gpu::detail::SkyTrack(1 + unsigned(gpu::maxTargets));
        blank = true;
    }
    [[nodiscard]] bool ready() const { return bool(runs.through); }
    // The atlas that surfaces read while the sky is on.
    [[nodiscard]] const wgpu::TextureView& atlas() const { return shown; }
    // The light of the sky for others, in elements of 16 bytes: four values for probes in the unit of the atlas, then
    // the light from everywhere in the unit of the scene, plain and for fog.
    [[nodiscard]] const wgpu::Buffer& shares() const { return distant; }
    static constexpr std::uint64_t EVERYWHERE = 64, FOG = 80;
    // The atlas holds light times this.
    [[nodiscard]] float scale() const { return stored; }
    [[nodiscard]] std::uint64_t memory() const { return bytes; }
    [[nodiscard]] unsigned age() const { return track.age(); }
    void release(unsigned slot) { track.release(slot); }

    struct Inputs {
        glm::uvec2 size{0};
        glm::vec2 jitter{0};         // Pixels.
        float gain = 1, dim = 1;     // Pre-exposure, Effects::environmentScale.
        glm::vec3 ambient{0};        // Lighting::ambient, which fog and smoke scatter too.
        float fog = 1;               // Fog::ambientScale.
        bool cut = false;
    };
    // What this frame of a view has to do. After it scale() is known, and encode() must follow.
    void plan(unsigned slot, const render::OpenSky& sky, const render::Perspective& camera, const Inputs& in) {
        now = track.step(slot, sky, camera, in.size, in.jitter, in.gain, in.cut);
        count = gpu::detail::skyStarCount(now.frame, sky.tier);
        if (fixed)
            stored = 1; // The other half of the atlas came from the game.
        else if (now.shine.blend)
            stored = now.shine.scale;
        light = gpu::detail::skyLightSteps(now.shine, tile, stored, in.dim, in.ambient, in.fog);
    }
    // First in the frame of a view: whatever else reads the light of the sky comes after it.
    void encode(const wgpu::Queue& queue, const wgpu::CommandEncoder& encoder) {
        queue.WriteBuffer(frames, 0, &now.frame, sizeof(now.frame));
        const auto& shine = now.shine;
        auto pass = beginPass(encoder, wgpu::ComputePassDescriptor{.label = "Open sky"});
        const auto run = [&](const wgpu::ComputePipeline& program, const wgpu::BindGroup& bindings, glm::uvec3 groups) {
            pass.SetPipeline(program);
            pass.SetBindGroup(0, bindings);
            pass.DispatchWorkgroups(groups.x, groups.y, groups.z);
        };
        const auto cells = [](glm::uvec2 size) { return glm::uvec3((size.x + 7) / 8, (size.y + 7) / 8, 1); };
        const wgpu::BindGroupEntry smoothly{.binding = 1, .sampler = smooth}, turning{.binding = 2, .sampler = around};
        if (now.air)
            run(runs.through, programs.group(kinds.through, {place(0, frames), place(8, through)}), cells(gpu::detail::skyThroughSize));
        for (unsigned i = 0; i < now.turns; ++i) {
            const auto& last = again[newest];
            newest = 1 - newest;
            // One dispatch writes all blocks of a column.
            run(runs.again, programs.group(kinds.again, {place(0, frames), smoothly, place(3, through), place(4, last), place(8, again[newest])}),
                cells(glm::uvec2(gpu::detail::skyAgainSize.x)));
        }
        if (now.strips)
            run(runs.galaxy, programs.group(kinds.galaxy, {place(0, frames), place(8, galaxy)}),
                cells({gpu::detail::skyGalaxySize.x, now.strips * gpu::detail::skyGalaxyStrip}));
        run(runs.view, programs.group(kinds.view, {place(0, frames), smoothly, place(3, through), place(4, again[newest]), place(8, view), place(9, haze)}),
            cells(gpu::detail::skyViewSize));
        std::array<std::byte, STRIDE * STEPS> blocks{};
        for (unsigned i = 0; i < STEPS; ++i)
            std::memcpy(blocks.data() + std::size_t(i) * STRIDE, &light[i], sizeof(light[i]));
        queue.WriteBuffer(steps, 0, blocks.data(), blocks.size());
        const auto constants = wgpu::BindGroupEntry{.binding = 1, .buffer = steps, .size = sizeof(gpu::detail::SkyLightStep)};
        const auto step = [&](const wgpu::ComputePipeline& program, const wgpu::BindGroup& bindings, unsigned which, glm::uvec3 groups) {
            const std::uint32_t offset = which * STRIDE;
            pass.SetPipeline(program);
            pass.SetBindGroup(0, bindings, 1, &offset);
            pass.DispatchWorkgroups(groups.x, groups.y, groups.z);
        };
        constexpr unsigned REST = gpu::detail::skyTiles;
        if (blank) {
            for (const auto& each : atlases)
                step(runs.table, programs.group(kinds.table, {constants, place(8, each)}), REST, cells(glm::uvec2(tile)));
            blank = false;
        }
        if (shine.whole) {
            const auto edge = gpu::detail::skyCube;
            run(runs.whole, programs.group(kinds.whole, {place(0, frames), smoothly, turning, place(3, view), place(4, haze), place(5, through), place(8, levels[0])}),
                {edge / 8, edge / 8, 6});
            for (unsigned level = 1; level < gpu::detail::skyCubeLevels; ++level)
                run(runs.smaller, programs.group(kinds.smaller, {place(3, levels[level - 1]), place(8, levels[level])}),
                    {((edge >> level) + 7) / 8, ((edge >> level) + 7) / 8, 6});
        }
        if (shine.count) {
            const auto bindings = programs.group(kinds.tile, {constants, {.binding = 2, .sampler = smooth}, place(3, whole), place(8, atlases[shine.next])});
            for (unsigned i = shine.first; i < shine.first + shine.count; ++i)
                step(runs.tile, bindings, i, cells(glm::uvec2(tile)));
        }
        if (shine.whole)
            step(runs.lobes, programs.group(kinds.lobes, {constants, place(3, levels[4]), place(8, lobes)}), REST, {1, 1, 1});
        if (shine.blend)
            step(runs.blend, programs.group(kinds.blend, {constants, place(3, atlases[shine.older]), place(4, atlases[shine.newer]), place(8, shown)}),
                 REST, {(4 * tile + 7) / 8, (3 * tile + 7) / 8, 1});
        step(runs.shine, programs.group(kinds.shine, {constants, place(3, lobes), place(8, distant)}), REST, {1, 1, 1});
        pass.End();
    }
    // The clear air of the view that begin() started, behind the froxels of `air`.
    void far(const wgpu::Queue& queue, const wgpu::CommandEncoder& encoder, const wgpu::Buffer& air, const gpu::detail::AirTable& table) {
        const auto frame = gpu::detail::airFarFrame(table);
        queue.WriteBuffer(parts, 0, &frame, sizeof(frame));
        auto pass = beginPass(encoder, wgpu::ComputePassDescriptor{.label = "Far air"});
        pass.SetPipeline(runs.far);
        pass.SetBindGroup(0, programs.group(kinds.far, {place(0, frames), {.binding = 1, .sampler = smooth}, place(3, through), place(4, again[newest]),
                                                        place(7, parts), place(8, air)}));
        pass.DispatchWorkgroups(gpu::detail::airAcross / 8, gpu::detail::airAcross / 8, 1);
        pass.End();
    }
    // After the opaque draws, with the scene's group set. Later draws bind their own maps again.
    void draw(const wgpu::RenderPassEncoder& pass, unsigned samples, bool reversed) const {
        pass.SetPipeline(paints[samples == 4]);
        pass.SetBindGroup(1, group);
        pass.Draw(3, 1, reversed ? 3 : 0);
        if (count) {
            pass.SetPipeline(stars[samples == 4]);
            pass.Draw(6, count, reversed ? 6 : 0);
        }
    }

  private:
    static wgpu::BindGroupEntry place(unsigned id, const wgpu::Buffer& buffer) { return {.binding = id, .buffer = buffer}; }
    static wgpu::BindGroupEntry place(unsigned id, const wgpu::TextureView& view) { return {.binding = id, .textureView = view}; }
    wgpu::Texture texture(wgpu::Extent3D size, unsigned count, const char* name, wgpu::TextureUsage more = wgpu::TextureUsage::None) {
        const wgpu::TextureDescriptor desc{.label = name,
                                           .usage = wgpu::TextureUsage::TextureBinding | wgpu::TextureUsage::StorageBinding | more,
                                           .size = size,
                                           .format = HDR,
                                           .mipLevelCount = count};
        for (unsigned level = 0; level < count; ++level)
            bytes += 8ull * std::max(1u, size.width >> level) * std::max(1u, size.height >> level) * size.depthOrArrayLayers;
        return gpu.CreateTexture(&desc);
    }
    static constexpr unsigned STRIDE = 256, STEPS = gpu::detail::skyTiles + 1;
    Device gpu;
    ComputePrograms programs;
    struct {
        ComputeKind through, again, view, galaxy, far, whole, smaller, tile, table, lobes, blend, shine;
    } kinds;
    struct {
        wgpu::ComputePipeline through, again, view, galaxy, far, whole, smaller, tile, table, lobes, blend, shine;
    } runs;
    std::array<wgpu::RenderPipeline, 2> paints, stars; // For 1 and 4 samples.
    wgpu::BindGroup group;                      // What the picture reads.
    wgpu::Sampler smooth, around;
    wgpu::TextureView through, view, haze, whole, shown, galaxy;
    std::array<wgpu::TextureView, 2> again; // Each comes from the other.
    std::array<wgpu::TextureView, gpu::detail::skyCubeLevels> levels;
    std::array<wgpu::TextureView, 3> atlases;
    wgpu::Buffer frames, parts, steps, lobes, distant;
    gpu::detail::SkyTrack track;
    gpu::detail::SkyTrack::Step now; // Of the view being recorded.
    std::array<gpu::detail::SkyLightStep, STEPS> light{};
    std::uint64_t bytes = 0;
    unsigned tile = 0, newest = 0, count = 0;
    float stored = 1;
    bool fixed = false, blank = false;
};

} // namespace engine::webgpu
