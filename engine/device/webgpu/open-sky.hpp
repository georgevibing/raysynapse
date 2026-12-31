#pragma once
// Quality::openSky of the WebGPU Pipeline: what draws the picture on the far plane, the clouds and lightning. All else is in
// passes/open-sky.hpp. Each view is one submission, so queue writes stay ordered with the passes that read them and the
// views share their tables. See docs/open-sky.md.

#include "compute.hpp"
#include "effects.hpp"
#include "parts.hpp"
#include "scene-pass.hpp"
#include "../hud.hpp"
#include "../passes/open-sky.hpp"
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
        tables.create(shared, side, local, 1 + unsigned(gpu::maxTargets));
        looks.resize(1 + gpu::maxTargets);
        const SamplerDescriptor clamped{.magFilter = FilterMode::Linear, .minFilter = FilterMode::Linear, .mipmapFilter = MipmapFilterMode::Linear};
        smooth = gpu.CreateSampler(&clamped);
        SamplerDescriptor turning = clamped;
        turning.addressModeU = AddressMode::Repeat;
        around = gpu.CreateSampler(&turning);
        // The picture on the far plane, where nothing wrote depth. The stars are added to it.
        constexpr ShaderStage FS = ShaderStage::Fragment, BOTH = ShaderStage::Fragment | ShaderStage::Vertex;
        const std::array sees{constant(0, false, BOTH), filter(1, BOTH), filter(2, FS), picture(3, TextureViewDimension::e2D, BOTH),
                              picture(4, TextureViewDimension::e2D, FS), picture(5, TextureViewDimension::e2D, FS), picture(6, TextureViewDimension::e2D, BOTH),
                              picture(7, TextureViewDimension::e2D, FS), picture(8, TextureViewDimension::e2D, FS), constant(9, false, FS)};
        const BindGroupLayoutDescriptor schema{.entryCount = sees.size(), .entries = sees.data()};
        maps = gpu.CreateBindGroupLayout(&schema);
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
        later = load;
    }
    // The atlas that surfaces read while the sky is on.
    [[nodiscard]] const wgpu::TextureView& atlas() const override { return tables.atlas().view; }
    // The light of the sky for others, in elements of 16 bytes: four values for probes in the unit of the atlas, then
    // the light from everywhere in the unit of the scene, plain and for fog.
    [[nodiscard]] const wgpu::Buffer& shares() const override { return tables.shares().buffer; }
    // The atlas holds light times this.
    [[nodiscard]] float scale() const override { return tables.scale(); }
    [[nodiscard]] std::uint64_t memory() const override { return bytes + tables.memory(); }
    // The light of a flash at this moment around the camera, from everywhere, for drops. Fog, smoke and haze have it in shares().
    [[nodiscard]] glm::vec3 lightning() const override { return tables.lightning(); }
    // A bolt may strike at any moment.
    [[nodiscard]] bool mayFlash() const override { return tables.mayFlash(); }
    // The channel of a bolt below the cloud.
    [[nodiscard]] gpu::detail::FlashHead strike() const override { return tables.strike(); }
    // The map of what the clouds leave of the sun, as fog.slang reads it, or nothing without clouds.
    [[nodiscard]] wgpu::Buffer shadow() const override {
        const auto* map = tables.shadow();
        return map ? map->buffer : wgpu::Buffer{};
    }
    // This view has clouds of its own, which over() draws after its surfaces.
    [[nodiscard]] bool marched() const override { return tables.marched(); }
    [[nodiscard]] glm::vec2 carried() const override { return tables.carried(); }
    // Clouds are in the picture, also those that the game took away a moment ago.
    [[nodiscard]] bool cloudy() const override { return tables.cloudy(); }
    // Clouds are wanted, and what draws them is still on its way.
    [[nodiscard]] bool waits() const override { return tables.waits(); }
    [[nodiscard]] bool arrives(unsigned slot) const override { return recovery.arrives(slot) || tables.arrives(slot); }
    [[nodiscard]] std::string fault() const override { return !waits() ? std::string() : tables.fault().empty() ? overlay.fault() + why : tables.fault(); }
    [[nodiscard]] unsigned age() const override { return recovery.rebuild ? 0 : tables.age(); }
    [[nodiscard]] CloudInputs cloudInputs() const override {
        auto in = tables.moving<CloudInputs>(*effects, [](const EffectContext::Source& source) { return source.view; });
        if (in.active)
            in.sky = place(0, tables.frame(*effects));
        return in;
    }
    // No allocation on the exception path. The next view rebuilds the
    // scattering tables, atlas and cloud histories on the existing device.
    void abandon() noexcept override { recovery.abandon(); }
    void release(unsigned slot) override {
        tables.release(slot);
        if (slot < looks.size())
            looks[slot] = {};
    }

    // What this frame of a view has to do. After it scale() is known, and encode() must follow.
    void plan(unsigned slot, const render::OpenSky& sky, const render::Perspective& camera, Inputs in) override {
        if (recovery.rebuild)
            tables.lost();
        else
            tables.next(*effects);
        current = slot;
        recovery.prepare(slot, tables.work, in, tables.newest, tables.blank);
        tables.plan(slot, sky, camera, in, [&] {
            if (later) { // The browser compiles all of them beside the frames.
                overlay.begin(gpu, true);
                try {
                    covers(overlay, later);
                } catch (const std::exception& e) { // The sky goes on without them and says why.
                    why = e.what();
                }
                later = nullptr;
            }
            const bool made = tables.want(*effects);
            return made && why.empty() && overlay.arrived();
        });
    }
    // First in the frame of a view: whatever else reads the light of the sky comes after it.
    void encode(const wgpu::CommandEncoder& encoder) override {
        tables.prepare(*effects);
        if (tables.mayFlash() && !pieces) { // Before the first bolt, which must not wait.
            const wgpu::BufferDescriptor all{.label = "Lightning", .usage = wgpu::BufferUsage::Storage | wgpu::BufferUsage::CopyDst, .size = gpu::detail::boltMost * sizeof(gpu::detail::BoltPiece)};
            pieces = gpu.CreateBuffer(&all);
            bytes += all.size;
        }
        EffectContext::Recorder recorder(encoder);
        tables.record(*effects, recorder);
    }
    // The clear air of the view that encode() started, behind the froxels of `air`.
    void farAir(const wgpu::CommandEncoder& encoder, const wgpu::Buffer& air, const gpu::detail::AirTable& table) override {
        EffectContext::Recorder recorder(encoder);
        tables.farAir(*effects, recorder, {{.buffer = air}}, table);
    }
    // After the opaque draws, with the scene's group set. Later draws bind their own maps again. `plain`: a view that
    // has no clouds of its own, such as the one in a mirror, shows those of the whole sky.
    void draw(const wgpu::RenderPassEncoder& pass, unsigned samples, bool reversed, bool plain) override {
        const auto& clouds = tables.work.clouds;
        pass.SetPipeline(paints[samples == 4]);
        pass.SetBindGroup(1, seen(plain));
        pass.Draw(3, 1, reversed ? 3 : 0);
        if (const auto count = tables.work.stars) {
            pass.SetPipeline(stars[samples == 4]);
            pass.Draw(3, count, reversed ? 3 : 0);
        }
        if (clouds.on && (plain || !tables.own())) {
            pass.SetPipeline(wholes[samples == 4]);
            pass.SetBindGroup(1, layer(cover[samples == 4], cloud(clouds.whole[0]), cloud(clouds.whole[1]), noDepth[samples == 4]));
            pass.Draw(3, 1, reversed ? 3 : 0);
        }
    }
    // The clouds of this view, once its surfaces have written `depth`. `scene`: the group of the scene.
    void over(const wgpu::CommandEncoder& encoder, const wgpu::BindGroup& scene, const wgpu::TextureView& colour, const wgpu::TextureView& motion,
              const wgpu::TextureView& depth, glm::uvec2 size, unsigned samples, bool reversed) override {
        const auto& clouds = tables.work.clouds;
        EffectContext::Recorder recorder(encoder);
        tables.march(*effects, recorder, {.view = depth});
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
            const std::array bound{place(0, tables.frame(*effects)), wgpu::BindGroupEntry{.binding = 1, .sampler = smooth}, place(2, cloud(clouds.picture[clouds.flashes])), place(3, cloud(clouds.distances[clouds.flashes])),
                                   place(4, {.buffer = pieces}), place(5, tables.over(*effects))};
            const wgpu::BindGroupDescriptor lit{.label = "Lightning", .layout = channels, .entryCount = bound.size(), .entries = bound.data()};
            pass.SetPipeline(flashes[samples == 4]);
            pass.SetBindGroup(1, gpu.CreateBindGroup(&lit));
            pass.Draw(6, unsigned(clouds.bolts.size()));
        }
        pass.End();
    }

  private:
    [[nodiscard]] wgpu::TextureView cloud(std::uint32_t id) const { return tables.cloud(*effects, id).view; }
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
        std::vector bound{place(0, tables.frame(*effects)), wgpu::BindGroupEntry{.binding = 1, .sampler = smooth}, place(2, a), place(3, b), place(4, depth), place(5, tables.over(*effects))};
        bound.insert(bound.end(), more.begin(), more.end());
        const wgpu::BindGroupDescriptor desc{.label = "Clouds", .layout = layout, .entryCount = bound.size(), .entries = bound.data()};
        return gpu.CreateBindGroup(&desc);
    }
    // What the picture reads. One group for each turn of the constants stays until it has to read something else.
    const wgpu::BindGroup& seen(bool plain) {
        auto& look = looks[current][plain][effects->flight()];
        const auto frame = tables.frame(*effects), over = tables.over(*effects);
        const auto pictures = tables.pictures(*effects, plain);
        if (look.group && look.frame == frame && look.pictures == pictures)
            return look.group;
        std::array<wgpu::BindGroupEntry, 10> bound{place(0, frame), {.binding = 1, .sampler = smooth}, {.binding = 2, .sampler = around}};
        for (unsigned i = 0; i < pictures.size(); ++i)
            bound[3 + i] = place(3 + i, pictures[i].view);
        bound[9] = place(9, over);
        const wgpu::BindGroupDescriptor desc{.label = "Open sky", .layout = maps, .entryCount = bound.size(), .entries = bound.data()};
        look = {gpu.CreateBindGroup(&desc), frame, pictures};
        return look.group;
    }
    static wgpu::BindGroupEntry place(unsigned id, const EffectContext::Source& of) { return {.binding = id, .buffer = of.buffer, .offset = of.offset, .size = of.bytes}; }
    static wgpu::BindGroupEntry place(unsigned id, const wgpu::TextureView& view) { return {.binding = id, .textureView = view}; }
    struct Look {
        wgpu::BindGroup group;
        EffectContext::Source frame;
        std::array<EffectContext::Source, 6> pictures;
    };
    Device gpu;
    std::array<wgpu::RenderPipeline, 2> paints, stars, wholes, planes, nears, flashes; // For 1 and 4 samples.
    wgpu::BindGroupLayout channels, layouts; // Of lightning, and of the scene.
    std::vector<unsigned> counts; // Samples of the scene.
    bool reversed_ = false;       // Its direction of depth.
    wgpu::Buffer pieces; // Of a bolt. Made with the first storm.
    std::array<wgpu::BindGroupLayout, 2> cover, rays;
    std::array<wgpu::TextureView, 2> noDepth;
    EffectContext* effects = nullptr;
    gpu::passes::sky::OpenSky<EffectContext> tables;
    ComputePrograms overlay; // What draws the clouds.
    Load later;              // Until something wants those.
    std::string why;         // They never come.
    unsigned current = 0;    // The view of this frame.
    wgpu::BindGroupLayout maps;
    std::vector<std::array<std::array<Look, EffectContext::flights>, 2>> looks; // Of each view, for its own picture and a plain one.
    wgpu::Sampler smooth, around;
    std::uint64_t bytes = 0; // Of the bolts.
    gpu::passes::sky::Recovery<1 + gpu::maxTargets> recovery;
};

} // namespace engine::webgpu
