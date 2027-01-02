#include "../transport.hpp"
#include "../passes/forward-device.hpp"
#include "../passes/stream.hpp"
#include "map-scene.hpp"
#include "submission-check.hpp"
#include "cull.hpp"
#include "draws.hpp"
#include "effects.hpp"
#include <algorithm>
#include <stdexcept>

namespace raysynapse::gpu {
using namespace raysynapse::webgpu;
namespace fw = passes::forward;

// WebGPU implementation of gpu::Device. See passes/forward-device.hpp for its interface. Each view
// is one submission, which keeps the writes to the shared frame buffers ordered.
struct ForwardAdapter : MapScene {
    using Gpu = webgpu::EffectContext;
    using Recorder = SceneRecorder;
    static constexpr bool together = false, late = true;
    static constexpr auto numbering = gpu::cull::FIRST_INSTANCE_ID;
    struct Feed {
        wgpu::Texture texture;
        wgpu::TextureView view, albedo; // unorm for the HUD, sRGB for scene materials
        Image depth;
        RenderTarget shape;
        rhi::Image identity{};
    };

    detail::SkinUpload skin;
    SubmissionCheck submitted;
    wgpu::BindGroup resources;
    wgpu::PipelineLayout sceneLayout;
    Sides opaque, transparent;
    // Display inputs kept as handles. The textures are already owned by material groups.
    std::filesystem::path shaderDirectory;
    std::vector<wgpu::TextureView> sceneViews;
    std::vector<render::MaterialMaps> bound;
    const bool editable; // Config::materialMaps.
    std::vector<Feed> feeds;
    std::vector<SurfaceMaterial> monitors;
    // State of the open command encoder.
    wgpu::CommandEncoder encoder;
    wgpu::Texture output;
    std::optional<Submission> maps;    // Publishes a map edit with its first frame.
    std::shared_ptr<fw::Lease> flight; // Resources of the view, held until the GPU has finished it.
    std::uint64_t serial = 0;
    unsigned turns = 0;

    ForwardAdapter(render::Scene& scene, const Config& config)
        : MapScene(scene, config.canvas, sizeof(Uniforms), config.materialMaps, config.forceUncompressedTextures),
          skin(scene), shaderDirectory(config.shaderDirectory), editable(config.materialMaps) {
        const auto frameLayout = layout({uniform(0, BOTH), storage(1, BOTH), sampler(2)});
        resources = group(frameLayout, {bind(0, frame), bind(1, instances), bind(2, wrap)});
        const auto vs = shader(shaderDirectory, "forward-vs"), ps = shader(shaderDirectory, "forward-ps");
        sceneLayout = pipelineLayout({frameLayout, materialLayout});
        Program program{sceneLayout, vs, ps, {{OUTPUT}}};
        opaque = pipelines(program);
        program.targets[0].mix = mixes::over;
        program.depth->writes = false;
        transparent = pipelines(program);
        bound = render::bindMaterials(scene);
        sceneViews = uploadScene(scene, bound);
        if (editable)
            enableMaps(bound, sceneViews);
    }

    [[nodiscard]] Gpu effects() {
        return Gpu(gpu, [this](const char* file) { return shader(shaderDirectory, file); },
                   [this](const Program& program, bool later) { return pipeline(program, later, nullptr, later); });
    }
    [[nodiscard]] cull::Limits cullLimits() const { return CullPass::limits(gpu); }
    [[nodiscard]] static std::uint64_t id(const auto& native) { return reinterpret_cast<std::uintptr_t>(native.Get()); }
    [[nodiscard]] static std::uint64_t number(const Gpu::Buffer& buffer) { return id(buffer.buffer); }

    [[nodiscard]] rhi::Extent size() const { return {MapScene::size.width, MapScene::size.height}; }
    [[nodiscard]] bool mapped() const { return editable; }
    [[nodiscard]] std::size_t materialCount() const { return materials.size(); }
    [[nodiscard]] unsigned limit() const {
        wgpu::Limits limits;
        if (gpu.GetLimits(&limits) != wgpu::Status::Success)
            throw std::runtime_error("WebGPU device limits unavailable");
        return limits.maxTextureDimension2D;
    }
    [[nodiscard]] static std::optional<std::uint64_t> free() { return {}; } // WebGPU does not report free memory.
    [[nodiscard]] unsigned firstSkinned() const { return skin.firstDraw(); }
    [[nodiscard]] fw::Mesh mesh() const {
        return {draws, instanceRuns, {id(vertices), vertices.GetSize()}, {id(indices), indices.GetSize()}, id(sceneLayout)};
    }
    [[nodiscard]] fw::Material<Recorder> material(bool blended, unsigned slot, bool monitored) const {
        const auto& of = (monitored ? monitors : materials).at(slot);
        const auto& prepared = (blended ? transparent : opaque)[of.doubleSided];
        if (!prepared)
            throw std::runtime_error("Missing WebGPU forward program");
        if (prepared.refused())
            return {of.doubleSided, 0, id(of.maps), {}, true};
        const wgpu::RenderPipeline& program = prepared;
        return {of.doubleSided, id(program), id(of.maps), {&program, {&of.maps}}};
    }
    [[nodiscard]] static Gpu::Source picture(const Gpu&, const Feed& feed) { return {.view = feed.view}; }
    [[nodiscard]] Gpu::Source texture(const Gpu&, unsigned index) const { return {.view = sceneViews.at(index)}; }

    void check() const { submitted.check("WebGPU rejected a display submission. Recreate the device and its targets"); }
    void finish() noexcept {}
    void failed() noexcept { maps.reset(), output = {}; }
    bool resize(unsigned width, unsigned height, const glm::vec4&) { // The clear colour belongs to the canvas.
        checkMaps();
        if (!width || !height)
            throw std::invalid_argument("WebGPU requires positive canvas dimensions");
        configure(width, height);
        return true;
    }
    void changeMaps(std::span<const MaterialMap> changed) { MapScene::replace(changed); }

    [[nodiscard]] Feed feed(const RenderTarget& shape) const {
        constexpr auto decoded = wgpu::TextureFormat::BGRA8UnormSrgb;
        const wgpu::Extent3D extent{shape.width, shape.height, 1};
        const wgpu::TextureDescriptor desc{.label = "Display target",
                                           .usage = ATTACH,
                                           .dimension = wgpu::TextureDimension::e2D,
                                           .size = extent,
                                           .format = OUTPUT,
                                           .viewFormatCount = 1,
                                           .viewFormats = &decoded};
        const auto texture = gpu.CreateTexture(&desc);
        const wgpu::TextureViewDescriptor albedo{.format = decoded};
        return {texture, texture.CreateView(), texture.CreateView(&albedo), image(extent, DEPTH, wgpu::TextureUsage::RenderAttachment, "Camera depth"), shape};
    }
    void replace(std::vector<Feed> next, bool monitored) {
        if (!next.empty()) {
            // Opaque black until the first view, so monitors never read undefined alpha.
            const auto clears = gpu.CreateCommandEncoder();
            for (const auto& target : next) {
                auto color = attachment(target.view);
                color.clearValue = {0, 0, 0, 1};
                const wgpu::RenderPassDescriptor clear{.label = "Display target clear", .colorAttachmentCount = 1, .colorAttachments = &color};
                clears.BeginRenderPass(&clear).End();
            }
            submitted.submit(gpu, [&] { ScenePass::submit(clears); });
        }
        std::vector<SurfaceMaterial> tables;
        if (monitored) {
            tables = materials;
            for (const auto& target : next)
                if (const auto m = target.shape.material; m != UINT32_MAX)
                    tables[m].maps = group(materialLayout, {bind(0, target.albedo), bind(1, sceneViews[bound[m][1]]), bind(2, sceneViews[bound[m][2]])});
        }
        for (const auto& old : std::exchange(feeds, std::move(next)))
            gpu.retire(old.texture), gpu.retire(old.depth.texture);
        monitors = std::move(tables);
    }

    bool turn(Gpu& effects, bool window) {
        flight.reset();
        if (window) {
            checkMaps();
            output = acquire();
            if (!output)
                return false;
            maps.emplace(*this);
        }
        effects.begin(turns);
        return true;
    }
    void open(Gpu& effects) {
        encoder = gpu.CreateCommandEncoder();
        effects.open();
    }
    [[nodiscard]] fw::Upload<Gpu> write(Gpu& effects, const fw::View& view) {
        const passes::stream::Frame upload(skin, view.instances, draws.size(), vertices.GetSize(), instances.GetSize());
        for (const auto& range : upload.skin)
            queue.WriteBuffer(vertices, range.offset, range.bytes.data(), range.bytes.size());
        writeFrame(std::as_bytes(std::span(&view.uniforms, 1)), upload.instances);
        flight = std::make_shared<fw::Lease>();
        open(effects);
        return {{id(frame), frame.GetSize()}, {id(instances), instances.GetSize()}, {.buffer = instances}};
    }
    [[nodiscard]] Gpu::Recorder recorder(Gpu&, render::ProfileName) const { return Gpu::Recorder(encoder); }
    [[nodiscard]] Gpu::Target canvas(const glm::vec4& clear) const {
        return {.view = output.CreateView(), .keeps = false, .background = {clear.r, clear.g, clear.b, clear.a}};
    }
    template<class Record>
    void pass(const Feed* feed, const fw::View& view, const Gpu::Buffer* arguments, Record record) {
        auto color = attachment(feed ? feed->view : output.CreateView());
        const auto& clear = view.clear;
        color.clearValue = {clear.r, clear.g, clear.b, clear.a};
        const wgpu::RenderPassDepthStencilAttachment z{.view = feed ? feed->depth.view : depth.view,
                                                       .depthLoadOp = wgpu::LoadOp::Clear,
                                                       .depthStoreOp = wgpu::StoreOp::Discard,
                                                       .depthClearValue = 1};
        const wgpu::RenderPassDescriptor desc{.label = feed ? "Display target" : "Forward",
                                              .colorAttachmentCount = 1,
                                              .colorAttachments = &color,
                                              .depthStencilAttachment = &z};
        const auto pass = encoder.BeginRenderPass(&desc);
        pass.SetBindGroup(0, resources);
        const DrawSources sources{.vertices = &vertices, .triangles = &indices, .numbers = nullptr, .tested = arguments ? &arguments->buffer : nullptr};
        SceneRecorder to(pass, sources);
        record(to);
        pass.End();
    }

    [[nodiscard]] fw::Lease& lease() { return *flight; }
    [[nodiscard]] std::span<fw::Lease> leases() { return {flight.get(), std::size_t(flight != nullptr)}; }
    template<class Accepted>
    bool send(bool, Accepted accepted) {
        submitted.submit(gpu, [&] { ScenePass::submit(encoder); });
        const auto ticket = accepted(++serial);
        turns ^= 1u;
        if (const auto view = std::exchange(flight, {})) {
            queue.OnSubmittedWorkDone(wgpu::CallbackMode::AllowSpontaneous,
                [view, ticket](wgpu::QueueWorkDoneStatus status, wgpu::StringView) {
                    if (status != wgpu::QueueWorkDoneStatus::Success || !view->complete(ticket))
                        view->quarantine();
                });
            skin.committed();
        }
        if (maps)
            maps->submitted(), maps.reset();
        output = {};
        return true;
    }
};
} // namespace raysynapse::gpu

#include "../passes/forward-calls.hpp"
