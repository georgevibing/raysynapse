#pragma once
// Quality::openSky of the WebGPU Pipeline: the tables of the air, the light that the sky gives to surfaces and the
// picture on the far plane. Mirrors d3d12/open-sky.hpp. Each view is one submission, so queue writes stay ordered with
// the passes that read them and the views share their tables. Everything here exists only with Quality::openSky. See
// docs/open-sky.md.

#include "compute.hpp"
#include "effects.hpp"
#include "parts.hpp"
#include "scene-pass.hpp"
#include "../hud.hpp"
#include "../passes/sky.hpp"
#include "../passes/sky-graph.hpp"
#include "timing.hpp"
#include <array>
#include <vector>

namespace engine::webgpu {

class OpenSkyPass final : public OpenSkyPart {
  public:
    // `side`: texels along a tile of the atlas. `local`: the lower half of an atlas with a second one from
    // Quality::probeEnvironment, or empty. `backwards`: the scene has reversed depth.
    void create(const Device& device, EffectContext& shared, const Load& load, const wgpu::BindGroupLayout& scene, std::initializer_list<unsigned> samples,
                unsigned side, std::span<const std::uint16_t> local, bool backwards) override {
        using namespace wgpu;
        gpu = device;
        effects = &shared;
        work.tile = tile = side;
        programs.begin(device, false);
        bytes = 0;
        const auto data = [](unsigned id, bool writes = false) {
            return BindGroupLayoutEntry{.binding = id, .visibility = ShaderStage::Compute,
                                        .buffer = {.type = writes ? BufferBindingType::Storage : BufferBindingType::ReadOnlyStorage}};
        };
        const auto writes = [](unsigned id, TextureViewDimension shape = TextureViewDimension::e2D, TextureFormat format = HDR) {
            return BindGroupLayoutEntry{.binding = id, .visibility = ShaderStage::Compute,
                                        .storageTexture = {.access = StorageTextureAccess::WriteOnly, .format = format, .viewDimension = shape}};
        };
        constexpr auto cube = TextureViewDimension::Cube, faces = TextureViewDimension::e2DArray;
        kinds.through = programs.kind({constant(0), writes(8)});
        kinds.again = programs.kind({constant(0), filter(1), picture(3), picture(4), writes(8)});
        kinds.view = programs.kind({constant(0), filter(1), picture(3), picture(4), writes(8), writes(9)});
        kinds.galaxy = programs.kind({constant(0), writes(8, TextureViewDimension::e2D, TextureFormat::RGBA8Unorm)});
        kinds.air = programs.kind({constant(0), filter(1), picture(3), picture(4), constant(7), data(8, true)});
        kinds.whole = programs.kind({constant(0), filter(1), filter(2), picture(3), picture(4), picture(5), constant(6, true), picture(7), writes(8, faces), picture(9), picture(10)});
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
        add(runs.air, "open-sky-far", kinds.air, "csFar");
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
        galaxy = none = texture({1, 1, 1}, 1, "No milky way").CreateView();
        galaxySize = {};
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
        work.fixed = !local.empty();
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
                              picture(4, TextureViewDimension::e2D, FS), picture(5, TextureViewDimension::e2D, FS), picture(6, TextureViewDimension::e2D, BOTH),
                              picture(7, TextureViewDimension::e2D, FS), picture(8, TextureViewDimension::e2D, FS), constant(9, false, FS)};
        overs = buffer(BufferUsage::Uniform | BufferUsage::CopyDst, sizeof(gpu::detail::CloudOver), "Clouds over a view");
        const BindGroupLayoutDescriptor schema{.entryCount = sees.size(), .entries = sees.data()};
        maps = gpu.CreateBindGroupLayout(&schema);
        group = seen(none, none);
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
        noDepth[0] = flat(1);
        noDepth[1] = flat(4);
        layouts = scene, counts.assign(samples.begin(), samples.end()), reversed_ = backwards;
        graph.give(gpu::detail::CLOUD_THROUGH, {.view = through});
        graph.give(gpu::detail::CLOUD_VIEW, {.view = view});
        graph.give(gpu::detail::CLOUD_HAZE, {.view = haze});
        later = load;
        work.clouds = gpu::detail::CloudWork(1 + unsigned(gpu::maxTargets));
        work.track = gpu::detail::SkyTrack(1 + unsigned(gpu::maxTargets));
        blank = true;
    }
    // The atlas that surfaces read while the sky is on.
    [[nodiscard]] const wgpu::TextureView& atlas() const override { return shown; }
    // The light of the sky for others, in elements of 16 bytes: four values for probes in the unit of the atlas, then
    // the light from everywhere in the unit of the scene, plain and for fog.
    [[nodiscard]] const wgpu::Buffer& shares() const override { return distant; }
    // The atlas holds light times this.
    [[nodiscard]] float scale() const override { return work.stored; }
    [[nodiscard]] std::uint64_t memory() const override { return bytes + graph.memory(); }
    // The light of a flash at this moment around the camera, from everywhere, for drops. Fog, smoke and haze have it in shares().
    [[nodiscard]] glm::vec3 lightning() const override { return work.lightning(); }
    // A bolt may strike at any moment.
    [[nodiscard]] bool mayFlash() const override { return work.clouds.mayFlash; }
    // The channel of a bolt below the cloud.
    [[nodiscard]] gpu::detail::FlashHead strike() const override { return flashHead(work.clouds.lightning); }
    // The map of what the clouds leave of the sun, as fog.slang reads it, or nothing without clouds.
    [[nodiscard]] wgpu::Buffer shadow() const override { return work.clouds.on ? graph.buffer(gpu::detail::CLOUD_SHADOW).buffer : wgpu::Buffer{}; }
    // This view has clouds of its own, which over() draws after its surfaces.
    [[nodiscard]] bool marched() const override { return work.clouds.marched; }
    [[nodiscard]] glm::vec2 carried() const override { return work.clouds.carried(); }
    // Clouds are in the picture, also those that the game took away a moment ago.
    [[nodiscard]] bool cloudy() const override { return work.clouds.on; }
    // Clouds are wanted, and what draws them is still on its way.
    [[nodiscard]] bool waits() const override { return work.waits(); }
    [[nodiscard]] bool arrives(unsigned slot) const override { return recovery.arrives(slot) || work.clouds.arrives(slot); }
    [[nodiscard]] std::string fault() const override { return !waits() ? std::string() : graph.fault().empty() ? overlay.fault() + why : graph.fault(); }
    [[nodiscard]] unsigned age() const override { return recovery.rebuild ? 0 : work.track.age(); }
    [[nodiscard]] CloudInputs cloudInputs() const override {
        const auto& c = work.clouds;
        CloudInputs in;
        if (!c.on || !c.own || c.high == gpu::detail::CLOUD_NOTHING) return in;
        in.active = true; in.sky = frames; in.high = &c.highConstants; in.used = glm::vec2(c.over.used);
        const std::array<std::uint32_t, CloudInputs::count> ids{c.high, gpu::detail::HIGH_AIR, gpu::detail::HIGH_FIBRES,
            gpu::detail::HIGH_CELLS, gpu::detail::HIGH_WIDE, gpu::detail::HIGH_OPTICS};
        for (unsigned i = 0; i != ids.size(); ++i) in.images[i] = cloud(ids[i]);
        return in;
    }
    // No allocation on the exception path. The next view rebuilds the
    // scattering tables, atlas and cloud histories on the existing device.
    void abandon() noexcept override { recovery.abandon(); }
    void release(unsigned slot) override {
        work.release(slot);
        graph.release(slot);
    }

    // What this frame of a view has to do. After it scale() is known, and encode() must follow.
    void plan(unsigned slot, const render::OpenSky& sky, const render::Perspective& camera, Inputs in) override {
        if (recovery.rebuild)
            graph.lost();
        else
            graph.next(*effects);
        current = slot;
        recovery.prepare(slot, work, in, newest, blank);
        schedule.plan(work, slot, sky, camera, in, newest, blank, [&] {
            if (later) { // The browser compiles all of them beside the frames.
                overlay.begin(gpu, true);
                try {
                    covers(overlay, later);
                } catch (const std::exception& e) { // The sky goes on without them and says why.
                    why = e.what();
                }
                later = nullptr;
            }
            const bool made = graph.want(*effects);
            return made && why.empty() && overlay.arrived();
        });
    }
    // First in the frame of a view: whatever else reads the light of the sky comes after it.
    void encode(const wgpu::Queue& queue, const wgpu::CommandEncoder& encoder) override {
        const auto& now = work.now;
        queue.WriteBuffer(frames, 0, &now.frame, sizeof(now.frame));
        const auto& shine = now.shine;
        auto pass = beginPass(encoder, wgpu::ComputePassDescriptor{.label = "Open sky"});
        const auto run = [&](const wgpu::ComputePipeline& program, const wgpu::BindGroup& bindings, glm::uvec3 groups) {
            pass.SetPipeline(program);
            pass.SetBindGroup(0, bindings);
            pass.DispatchWorkgroups(groups.x, groups.y, groups.z);
        };
        const wgpu::BindGroupEntry smoothly{.binding = 1, .sampler = smooth}, turning{.binding = 2, .sampler = around};
        using gpu::passes::sky::Air;
        using gpu::passes::sky::Light;
        for (const auto& op : schedule.atmosphere()) {
            switch (op.pass) {
            case Air::through:
                run(runs.through, programs.group(kinds.through, {place(0, frames), place(8, through)}), op.groups);
                break;
            case Air::scatter:
                run(runs.again, programs.group(kinds.again, {place(0, frames), smoothly, place(3, through), place(4, again[op.source]), place(8, again[op.target])}), op.groups);
                break;
            case Air::galaxy:
                if (galaxySize != now.galaxy) {
                    bytes -= 4ull * galaxySize.x * galaxySize.y;
                    galaxySize = now.galaxy;
                    galaxy = texture({galaxySize.x, galaxySize.y, 1}, 1, "Milky way", wgpu::TextureUsage::None, wgpu::TextureFormat::RGBA8Unorm).CreateView();
                    group = seen(none, none);
                }
                run(runs.galaxy, programs.group(kinds.galaxy, {place(0, frames), place(8, galaxy)}), op.groups);
                break;
            case Air::view:
                run(runs.view, programs.group(kinds.view, {place(0, frames), smoothly, place(3, through), place(4, again[op.source]), place(8, view), place(9, haze)}), op.groups);
                break;
            }
        }
        newest = schedule.newest();
        const auto& clouds = work.clouds;
        graph.give(gpu::detail::CLOUD_AGAIN, {.view = again[newest]});
        graph.begin(*effects, current, clouds.items, clouds.list);
        if (clouds.on)
            queue.WriteBuffer(overs, 0, &clouds.over, sizeof(clouds.over));
        if (clouds.mayFlash && !pieces) { // Before the first bolt, which must not wait.
            const wgpu::BufferDescriptor all{.label = "Lightning", .usage = wgpu::BufferUsage::Storage | wgpu::BufferUsage::CopyDst, .size = gpu::detail::boltMost * sizeof(gpu::detail::BoltPiece)};
            pieces = gpu.CreateBuffer(&all);
            bytes += all.size;
        }
        if (!clouds.list.before.empty()) { // The maps are made before there is anything to show.
            pass.End();
            EffectContext::Recorder recorder(encoder);
            graph.run(*effects, recorder, clouds.list.before, "Clouds and their light");
            pass = beginPass(encoder, wgpu::ComputePassDescriptor{.label = "Light of the open sky"});
        }
        std::array<std::byte, STRIDE * STEPS> blocks{};
        for (unsigned i = 0; i < STEPS; ++i)
            std::memcpy(blocks.data() + std::size_t(i) * STRIDE, &work.light[i], sizeof(work.light[i]));
        queue.WriteBuffer(steps, 0, blocks.data(), blocks.size());
        const auto constants = wgpu::BindGroupEntry{.binding = 1, .buffer = steps, .size = sizeof(gpu::detail::SkyLightStep)};
        const auto step = [&](const wgpu::ComputePipeline& program, const wgpu::BindGroup& bindings, unsigned which, glm::uvec3 groups) {
            const std::uint32_t offset = which * STRIDE;
            pass.SetPipeline(program);
            pass.SetBindGroup(0, bindings, 1, &offset);
            pass.DispatchWorkgroups(groups.x, groups.y, groups.z);
        };
        wgpu::BindGroup tiles;
        for (const auto& op : schedule.lighting()) {
            switch (op.pass) {
            case Light::table:
                step(runs.table, programs.group(kinds.table, {constants, place(8, atlases[op.output])}), op.snapshot, op.groups);
                blank = false;
                break;
            case Light::whole: {
                const wgpu::BindGroupEntry rest{.binding = 6, .buffer = steps, .size = sizeof(gpu::detail::SkyLightStep)};
                step(runs.whole, programs.group(kinds.whole, {place(0, frames), smoothly, turning, place(3, view), place(4, haze), place(5, through), rest,
                                                              place(7, clouds.on ? cloud(clouds.whole[1]) : none), place(8, levels[0]),
                                                              place(9, clouds.on ? cloud(clouds.whole[0]) : none), place(10, galaxy)}),
                     op.snapshot, op.groups);
                break;
            }
            case Light::smaller:
                run(runs.smaller, programs.group(kinds.smaller, {place(3, levels[op.input]), place(8, levels[op.output])}), op.groups);
                break;
            case Light::tile:
                if (op.first)
                    tiles = programs.group(kinds.tile, {constants, {.binding = 2, .sampler = smooth}, place(3, whole), place(8, atlases[op.output])});
                step(runs.tile, tiles, op.snapshot, op.groups);
                break;
            case Light::lobes:
                step(runs.lobes, programs.group(kinds.lobes, {constants, place(3, levels[4]), place(8, lobes)}), op.snapshot, op.groups);
                break;
            case Light::blend:
                step(runs.blend, programs.group(kinds.blend, {constants, place(3, atlases[shine.older]), place(4, atlases[shine.newer]), place(8, shown)}),
                     op.snapshot, op.groups);
                break;
            case Light::shine:
                step(runs.shine, programs.group(kinds.shine, {constants, place(3, lobes), place(8, distant)}), op.snapshot, op.groups);
                break;
            }
        }
        pass.End();
    }
    // The clear air of the view that begin() started, behind the froxels of `air`.
    void farAir(const wgpu::Queue& queue, const wgpu::CommandEncoder& encoder, const wgpu::Buffer& air, const gpu::detail::AirTable& table) override {
        const auto frame = gpu::detail::airFarFrame(table);
        queue.WriteBuffer(parts, 0, &frame, sizeof(frame));
        auto pass = beginPass(encoder, wgpu::ComputePassDescriptor{.label = "Far air"});
        pass.SetPipeline(runs.air);
        pass.SetBindGroup(0, programs.group(kinds.air, {place(0, frames), {.binding = 1, .sampler = smooth}, place(3, through), place(4, again[newest]),
                                                        place(7, parts), place(8, air)}));
        pass.DispatchWorkgroups(gpu::detail::airAcross / 8, gpu::detail::airAcross / 8, 1);
        pass.End();
    }
    // After the opaque draws, with the scene's group set. Later draws bind their own maps again. `plain`: a view that
    // has no clouds of its own, such as the one in a mirror, shows those of the whole sky.
    void draw(const wgpu::RenderPassEncoder& pass, unsigned samples, bool reversed, bool plain) override {
        const auto& clouds = work.clouds;
        const bool own = clouds.on && clouds.own && !plain;
        pass.SetPipeline(paints[samples == 4]);
        pass.SetBindGroup(1, own ? seen(cloud(clouds.high), cloud(clouds.shafts)) : group);
        pass.Draw(3, 1, reversed ? 3 : 0);
        if (work.stars) {
            pass.SetPipeline(stars[samples == 4]);
            pass.Draw(3, work.stars, reversed ? 3 : 0);
        }
        if (clouds.on && !own) {
            pass.SetPipeline(wholes[samples == 4]);
            pass.SetBindGroup(1, layer(cover[samples == 4], cloud(clouds.whole[0]), cloud(clouds.whole[1]), noDepth[samples == 4]));
            pass.Draw(3, 1, reversed ? 3 : 0);
        }
    }
    // The clouds of this view, once its surfaces have written `depth`. `scene`: the group of the scene.
    void over(const wgpu::CommandEncoder& encoder, const wgpu::BindGroup& scene, const wgpu::TextureView& colour, const wgpu::TextureView& motion,
              const wgpu::TextureView& depth, glm::uvec2 size, unsigned samples, bool reversed) override {
        const auto& clouds = work.clouds;
        graph.give(gpu::detail::CLOUD_DEPTH, {.view = depth});
        EffectContext::Recorder recorder(encoder);
        graph.run(*effects, recorder, clouds.list.after, "Clouds");
        std::array colors{attachment(colour, true), attachment(motion, true)};
        const wgpu::RenderPassDepthStencilAttachment surfaces{.view = depth, .depthClearValue = 0, .depthReadOnly = true}; // The value is unused, but must be finite.
        const wgpu::RenderPassDescriptor desc{.label = "Clouds over the view", .colorAttachmentCount = colors.size(), .colorAttachments = colors.data(),
                                              .depthStencilAttachment = &surfaces};
        auto pass = beginPass(encoder, desc);
        pass.SetViewport(0, 0, float(size.x), float(size.y), 0, 1);
        pass.SetBindGroup(0, scene);
        const std::array next{place(6, cloud(clouds.picture[1])), place(7, cloud(clouds.distances[1]))};
        pass.SetBindGroup(1, layer(rays[samples == 4], cloud(clouds.picture[0]), cloud(clouds.distances[0]), depth, next));
        for (const auto* program : {&planes, &nears}) {
            pass.SetPipeline((*program)[samples == 4]);
            pass.Draw(3, 1, reversed ? 3 : 0);
        }
        if (!clouds.bolts.empty()) {
            const auto held = std::as_bytes(std::span(clouds.bolts));
            gpu.GetQueue().WriteBuffer(pieces, 0, held.data(), held.size());
            const std::array bound{place(0, frames), wgpu::BindGroupEntry{.binding = 1, .sampler = smooth}, place(2, cloud(clouds.picture[clouds.flashes])), place(3, cloud(clouds.distances[clouds.flashes])),
                                   place(4, pieces), place(5, overs)};
            const wgpu::BindGroupDescriptor lit{.label = "Lightning", .layout = channels, .entryCount = bound.size(), .entries = bound.data()};
            pass.SetPipeline(flashes[samples == 4]);
            pass.SetBindGroup(1, gpu.CreateBindGroup(&lit));
            pass.Draw(6, unsigned(clouds.bolts.size()));
        }
        pass.End();
    }

  private:
    [[nodiscard]] wgpu::TextureView cloud(std::uint32_t id) const { return graph.source(*effects, id).view; }
    static wgpu::BindGroupLayoutEntry constant(unsigned id, bool moves = false, wgpu::ShaderStage stage = wgpu::ShaderStage::Compute) {
        return wgpu::BindGroupLayoutEntry{.binding = id, .visibility = stage, .buffer = {.type = wgpu::BufferBindingType::Uniform, .hasDynamicOffset = moves}};
    }
    static wgpu::BindGroupLayoutEntry picture(unsigned id, wgpu::TextureViewDimension shape = wgpu::TextureViewDimension::e2D, wgpu::ShaderStage stage = wgpu::ShaderStage::Compute) {
        return wgpu::BindGroupLayoutEntry{.binding = id, .visibility = stage, .texture = {.sampleType = wgpu::TextureSampleType::Float, .viewDimension = shape}};
    }
    static wgpu::BindGroupLayoutEntry filter(unsigned id, wgpu::ShaderStage stage = wgpu::ShaderStage::Compute) {
        return wgpu::BindGroupLayoutEntry{.binding = id, .visibility = stage, .sampler = {.type = wgpu::SamplerBindingType::Filtering}};
    }
    // What draws the clouds and lightning over a picture. Only a sky with clouds needs it, so it comes with their programs.
    void covers(ComputePrograms& to, const Load& load) {
        using namespace wgpu;
        constexpr ShaderStage FS = ShaderStage::Fragment, VS = ShaderStage::Vertex;
        const auto exact = [&](unsigned id, bool many) {
            return BindGroupLayoutEntry{.binding = id, .visibility = FS, .texture = {.sampleType = TextureSampleType::UnfilterableFloat, .multisampled = many}};
        };
        const auto with = [&](const BindGroupLayout& second) {
            const std::array both{layouts, second};
            const PipelineLayoutDescriptor joined{.bindGroupLayoutCount = both.size(), .bindGroupLayouts = both.data()};
            return gpu.CreatePipelineLayout(&joined);
        };
        // What is there already counts by their alpha. Lightning is light on top.
        const BlendState over{.color = {.srcFactor = BlendFactor::One, .dstFactor = BlendFactor::SrcAlpha}, .alpha = {.srcFactor = BlendFactor::Zero, .dstFactor = BlendFactor::One}},
            adds{.color = {.srcFactor = BlendFactor::One, .dstFactor = BlendFactor::One}, .alpha = {.srcFactor = BlendFactor::Zero, .dstFactor = BlendFactor::One}};
        std::array<ColorTargetState, 2> colors{};
        colors[0].format = colors[1].format = HDR;
        const DepthStencilState equal{.format = DEPTH, .depthWriteEnabled = false, .depthCompare = CompareFunction::Equal},
            surfaces{.format = DEPTH, .depthWriteEnabled = false, .depthCompare = CompareFunction::NotEqual},
            tested{.format = DEPTH, .depthWriteEnabled = false, .depthCompare = reversed_ ? CompareFunction::GreaterEqual : CompareFunction::LessEqual};
        RenderPipelineDescriptor draws{.primitive = {.topology = PrimitiveTopology::TriangleList}};
        const auto lay = [&](RenderPipeline& made, const char* label, const char* file, const char* entry, const DepthStencilState& where, bool moves) {
            colors[1].writeMask = moves ? ColorWriteMask::All : ColorWriteMask::None;
            const FragmentState paint{.module = load(file), .entryPoint = entry, .targetCount = colors.size(), .targets = colors.data()};
            draws.label = label;
            draws.fragment = &paint;
            draws.depthStencil = &where;
            to.add(made, draws);
        };
        const std::array lines{constant(0, false, VS | FS), filter(1, FS), BindGroupLayoutEntry{.binding = 2, .visibility = FS, .texture = {.sampleType = TextureSampleType::Uint}},
                               picture(3, TextureViewDimension::e2D, FS), BindGroupLayoutEntry{.binding = 4, .visibility = VS, .buffer = {.type = BufferBindingType::ReadOnlyStorage}},
                               constant(5, false, FS)};
        const BindGroupLayoutDescriptor shines{.entryCount = lines.size(), .entries = lines.data()};
        channels = gpu.CreateBindGroupLayout(&shines);
        for (const unsigned count : counts) {
            const bool many = count == 4;
            // The whole sky is a picture. The clouds of a view are packed rays, and two more for the weather that comes.
            std::array layers{constant(0, false, FS), filter(1, FS), picture(2, TextureViewDimension::e2D, FS), picture(3, TextureViewDimension::e2D, FS),
                              exact(4, many), constant(5, false, FS), picture(6, TextureViewDimension::e2D, FS), picture(7, TextureViewDimension::e2D, FS)};
            const BindGroupLayoutDescriptor inputs{.entryCount = 6, .entries = layers.data()};
            cover[many] = gpu.CreateBindGroupLayout(&inputs);
            layers[2].texture.sampleType = layers[6].texture.sampleType = TextureSampleType::Uint;
            const BindGroupLayoutDescriptor more{.entryCount = layers.size(), .entries = layers.data()};
            rays[many] = gpu.CreateBindGroupLayout(&more);
            draws.multisample.count = count;
            colors[0].blend = &over;
            draws.vertex = {.module = load("open-sky-vs"), .entryPoint = "vsOpenSky"};
            draws.layout = with(cover[many]);
            lay(wholes[many], "Clouds of the whole sky", "open-sky-over-whole", "psCloudsWhole", equal, false);
            draws.layout = with(rays[many]);
            lay(planes[many], "Clouds", "open-sky-over-plane", "psCloudsPlane", equal, true);
            lay(nears[many], "Clouds before surfaces", many ? "open-sky-over-near-many" : "open-sky-over-near", "psCloudsNear", surfaces, false);
            // Lines of light, tested against the scene.
            colors[0].blend = &adds;
            draws.vertex = {.module = load("open-sky-bolts-vs"), .entryPoint = "vsOpenBolts"};
            draws.layout = with(channels);
            lay(flashes[many], "Lightning", "open-sky-bolts-ps", "psOpenBolts", tested, false);
        }
    }
    wgpu::TextureView flat(unsigned samples) const {
        const wgpu::TextureDescriptor desc{.label = "No depth", .usage = wgpu::TextureUsage::TextureBinding | wgpu::TextureUsage::RenderAttachment, .size = {1, 1, 1},
                                           .format = DEPTH, .sampleCount = samples};
        return gpu.CreateTexture(&desc).CreateView();
    }
    wgpu::BindGroup layer(const wgpu::BindGroupLayout& layout, const wgpu::TextureView& a, const wgpu::TextureView& b, const wgpu::TextureView& depth,
                          std::span<const wgpu::BindGroupEntry> more = {}) const {
        std::vector bound{place(0, frames), wgpu::BindGroupEntry{.binding = 1, .sampler = smooth}, place(2, a), place(3, b), place(4, depth), place(5, overs)};
        bound.insert(bound.end(), more.begin(), more.end());
        const wgpu::BindGroupDescriptor desc{.label = "Clouds", .layout = layout, .entryCount = bound.size(), .entries = bound.data()};
        return gpu.CreateBindGroup(&desc);
    }
    // What the picture reads: with these high clouds and shafts of light.
    wgpu::BindGroup seen(const wgpu::TextureView& high, const wgpu::TextureView& shafts) const {
        const std::array bound{place(0, frames), wgpu::BindGroupEntry{.binding = 1, .sampler = smooth}, wgpu::BindGroupEntry{.binding = 2, .sampler = around},
                               place(3, through), place(4, view), place(5, haze), place(6, galaxy), place(7, high), place(8, shafts), place(9, overs)};
        const wgpu::BindGroupDescriptor desc{.label = "Open sky", .layout = maps, .entryCount = bound.size(), .entries = bound.data()};
        return gpu.CreateBindGroup(&desc);
    }
    static wgpu::BindGroupEntry place(unsigned id, const wgpu::Buffer& buffer) { return {.binding = id, .buffer = buffer}; }
    static wgpu::BindGroupEntry place(unsigned id, const wgpu::TextureView& view) { return {.binding = id, .textureView = view}; }
    wgpu::Texture texture(wgpu::Extent3D size, unsigned count, const char* name, wgpu::TextureUsage more = wgpu::TextureUsage::None,
                          wgpu::TextureFormat format = HDR) {
        const wgpu::TextureDescriptor desc{.label = name,
                                           .usage = wgpu::TextureUsage::TextureBinding | wgpu::TextureUsage::StorageBinding | more,
                                           .size = size,
                                           .format = format,
                                           .mipLevelCount = count};
        for (unsigned level = 0; level < count; ++level)
            bytes += (format == HDR ? 8ull : 4ull) * std::max(1u, size.width >> level) * std::max(1u, size.height >> level) * size.depthOrArrayLayers;
        return gpu.CreateTexture(&desc);
    }
    static constexpr unsigned STRIDE = 256, STEPS = gpu::detail::SkyWork::STEPS;
    Device gpu;
    ComputePrograms programs;
    struct {
        ComputeKind through, again, view, galaxy, air, whole, smaller, tile, table, lobes, blend, shine;
    } kinds;
    struct {
        wgpu::ComputePipeline through, again, view, galaxy, air, whole, smaller, tile, table, lobes, blend, shine;
    } runs;
    std::array<wgpu::RenderPipeline, 2> paints, stars, wholes, planes, nears, flashes; // For 1 and 4 samples.
    wgpu::BindGroupLayout channels, layouts; // Of lightning, and of the scene.
    std::vector<unsigned> counts; // Samples of the scene.
    bool reversed_ = false;       // Its direction of depth.
    wgpu::Buffer pieces; // Of a bolt. Made with the first storm.
    std::array<wgpu::BindGroupLayout, 2> cover, rays;
    std::array<wgpu::TextureView, 2> noDepth;
    EffectContext* effects = nullptr;
    gpu::passes::sky::Graph<EffectContext> graph{gpu::detail::clouds::programs, gpu::detail::CLOUD_GIVEN};
    ComputePrograms overlay; // What draws the clouds.
    Load later;              // Until something wants those.
    std::string why;         // They never come.
    unsigned current = 0;    // The view of this frame.
    wgpu::BindGroupLayout maps;
    wgpu::BindGroup group; // What the picture reads without clouds.
    wgpu::Sampler smooth, around;
    wgpu::TextureView through, view, haze, whole, shown, galaxy, none;
    std::array<wgpu::TextureView, 2> again; // Each comes from the other.
    std::array<wgpu::TextureView, gpu::detail::skyCubeLevels> levels;
    std::array<wgpu::TextureView, 3> atlases;
    wgpu::Buffer frames, parts, steps, lobes, distant, overs;
    gpu::detail::SkyWork work;
    gpu::passes::sky::Schedule schedule;
    std::uint64_t bytes = 0;
    unsigned tile = 0, newest = 0;
    gpu::passes::sky::Recovery<1 + gpu::maxTargets> recovery;
    bool blank = false; // The atlases have no table yet.
    glm::uvec2 galaxySize{0}; // Texels of the milky way, once it has its texture.
};

} // namespace engine::webgpu
