#include "../transport.hpp"
#include "map-scene.hpp"
#include "../../materials/environment.hpp"
#include "../../render/atmosphere.hpp"
#include "bend.hpp"
#include "skinning.hpp"
#include "overlay.hpp"
#include "targets.hpp"
#include <algorithm>
#include <stdexcept>

namespace engine::gpu {
using namespace engine::webgpu;

struct Pipeline::Impl final : MapScene {
    using MapScene::replace;
    using MapScene::selectResident;
    detail::SkinUpload skin;
    webgpu::BendPass bends;
    webgpu::SkinPass skins;
    unsigned resolution;
    Image sunDepth, normals, flux, environment, atmosphere;
    wgpu::Buffer localData, pageTable, pageMatrices;
    std::vector<wgpu::TextureView> pageLayers;
    std::vector<wgpu::BindGroup> pageGroups;
    std::vector<detail::PageFrame> transforms;
    Sides casters;
    bool hasEnvironment = false, reverse = false;
    unsigned samples = 1;
    ViewImages window; // Direct path. Shares its depth with ScenePass.
    wgpu::BindGroup light, shading;
    wgpu::BindGroupLayout postLayout;
    wgpu::Sampler clamp;
    Sides lightStates, solids, blends;
    std::optional<Sides> masked, integrated, alternate, layers, maskedLayers;
    wgpu::RenderPipeline post;
    // One set per host shader, in Quality::shaders order.
    struct Host {
        Sides light, opaque, blended, caster;
        std::optional<Sides> layers;
    };
    std::vector<Host> hosts;
    const render::Scene& scene;

    // Optional post-resolve HUD, created by the first nonempty setHud,
    // render target set or present. Only the direct path draws these quads.
    struct Overlay {
        HudPass pass;
        std::vector<HudQuad> quads;
        std::shared_ptr<const render::GlyphSheet> sheet;
    };
    std::unique_ptr<Overlay> overlay;
    std::filesystem::path shaderDirectory;
    std::vector<wgpu::TextureView> sceneViews;
    std::vector<uint8_t> modes;
    std::vector<MaterialMaps> bound;
    DisplayTargets display;
    bool mapsEnabled = false, deformsOnDevice = false;

    // The textures outlive the caller's CPU bake. Environment and sky
    // share the same single-level RGBA16F upload convention.
    template <class Atlas> Image uploadAtlas(const Atlas* data) {
        const wgpu::Extent3D extent{data ? data->width : 1u, data ? data->height : 1u, 1};
        auto texture = image(extent, HDR, wgpu::TextureUsage::TextureBinding | wgpu::TextureUsage::CopyDst);
        if (data) {
            const wgpu::TexelCopyTextureInfo out{.texture = texture.texture};
            const wgpu::TexelCopyBufferLayout rows{.bytesPerRow = extent.width * 8,
                                                   .rowsPerImage = extent.height};
            queue.WriteTexture(&out, data->rgba16f.data(), data->rgba16f.size() * sizeof(uint16_t), &rows,
                               &extent);
        }
        return texture;
    }

    // Only the sky profiles declare the extra binding. Keep the existing
    // layouts and resource counts for every other shader family.
    template <class... E> wgpu::BindGroupLayout skyLayout(unsigned slot, const E&... entries) const {
        return atmosphere.view ? layout({entries..., sampled(slot)}) : layout({entries...});
    }
    template <class... E>
    wgpu::BindGroup skyGroup(const wgpu::BindGroupLayout& schema, unsigned slot, const E&... entries) const {
        return atmosphere.view ? group(schema, {entries..., bind(slot, atmosphere.view)})
                               : group(schema, {entries...});
    }

    Impl(render::Scene& scene, const Config& cfg, Quality quality)
        : MapScene(scene, cfg.canvas, sizeof(detail::Constants), quality.materialMaps), scene(scene), skin(scene),
          resolution(quality.shadowResolution) {
        detail::validateQuality(quality);
        if (quality.tracing == Tracing::required)
            throw std::invalid_argument("Inline ray queries are unavailable on WebGPU");
        const auto maps = render::bindMaterials(scene);
        const auto views = uploadScene(scene, maps);
        if (quality.materialMaps)
            enableMaps(maps, views);
        // HUD sources are the initial scene textures, unaffected by map overlays.
        shaderDirectory = cfg.shaderDirectory;
        sceneViews = views;
        bound = maps;
        mapsEnabled = quality.materialMaps;
        deformsOnDevice = quality.computeBend || quality.skinning;
        modes.reserve(scene.textures.size());
        for (const auto& texture : scene.textures)
            modes.push_back(detail::hudMode(texture.format));
        if (quality.computeBend) {
            const auto pose = skin.bindPose();
            bends.create(gpu, queue, shader(cfg.shaderDirectory, "bend"), pose, pose.size(), 1);
        }
        if (quality.skinning) {
            if (quality.computeBend)
                throw std::invalid_argument("GPU skinning and bends cannot share the deformation tail");
            (void)skin.bindPose();
            skins.create(gpu, queue, shader(cfg.shaderDirectory, "skin"), *quality.skinning, scene);
        }
        const wgpu::Extent3D sunSize{resolution, resolution, 1};
        sunDepth = image(sunSize, DEPTH, ATTACH);
        normals = image(sunSize, HDR, ATTACH);
        flux = image(sunSize, HDR, ATTACH);
        if (quality.atmosphere)
            atmosphere = uploadAtlas(quality.atmosphere);
        const auto lightLayout = skyLayout(11, uniform(0, BOTH), storage(1, BOTH), sampler(2));
        light = skyGroup(lightLayout, 11, bind(0, frame), bind(1, instances), bind(2, wrap));
        wgpu::BindGroupLayout sceneLayout;
        if (quality.photometric) {
            localData = buffer(wgpu::BufferUsage::Storage, render::lights::MAX_BYTES);
            hasEnvironment = quality.environment != nullptr;
            environment = uploadAtlas(quality.environment);
            if (quality.shadowPages) {
                makePages(cfg, quality);
                const wgpu::SamplerDescriptor depthFilter{.magFilter = wgpu::FilterMode::Linear,
                                                          .minFilter = wgpu::FilterMode::Linear,
                                                          .compare = wgpu::CompareFunction::GreaterEqual};
                const auto compare = gpu.CreateSampler(&depthFilter);
                const wgpu::SamplerDescriptor point{};
                const auto nearest = gpu.CreateSampler(&point);
                auto gather = sampler(10);
                gather.sampler.type = wgpu::SamplerBindingType::NonFiltering;
                const wgpu::TextureViewDescriptor array{.dimension = wgpu::TextureViewDimension::e2DArray};
                sceneLayout = skyLayout(11, uniform(0, BOTH), storage(1, BOTH), sampler(2), sampled(3),
                                        sampled(4), storage(5, FRAGMENT), sampled(6), storage(7, FRAGMENT),
                                        sampled(8, true, true), sampler(9, true), gather);
                shading = skyGroup(
                    sceneLayout, 11, bind(0, frame), bind(1, instances), bind(2, wrap), bind(3, normals.view),
                    bind(4, flux.view), bind(5, localData), bind(6, environment.view), bind(7, pageTable),
                    bind(8, pageDepth.texture.CreateView(&array)), bind(9, compare), bind(10, nearest));
            } else {
                sceneLayout = skyLayout(11, uniform(0, BOTH), storage(1, BOTH), sampler(2), sampled(3),
                                        sampled(4), storage(5, FRAGMENT), sampled(6));
                shading = skyGroup(sceneLayout, 11, bind(0, frame), bind(1, instances), bind(2, wrap),
                                   bind(3, normals.view), bind(4, flux.view), bind(5, localData),
                                   bind(6, environment.view));
            }
        } else {
            sceneLayout = layout({uniform(0, BOTH), storage(1, BOTH), sampler(2), sampled(3), sampled(4)});
            shading = group(sceneLayout, {bind(0, frame), bind(1, instances), bind(2, wrap),
                                          bind(3, normals.view), bind(4, flux.view)});
        }
        samples = quality.sceneSamples;
        auto colorInput = [this](unsigned binding) {
            auto entry = sampled(binding);
            if (samples > 1) {
                entry.texture.multisampled = true;
                entry.texture.sampleType = wgpu::TextureSampleType::UnfilterableFloat;
            }
            return entry;
        };
        postLayout = skyLayout(5, uniform(0, FRAGMENT), colorInput(1), colorInput(2), sampled(3), sampler(4));
        const wgpu::SamplerDescriptor sampling{.magFilter = wgpu::FilterMode::Linear,
                                               .minFilter = wgpu::FilterMode::Linear};
        clamp = gpu.CreateSampler(&sampling);
        const auto load = [&](std::string name) {
            if (quality.photometric && name.ends_with("-ps"))
                name.insert(0, quality.atmosphere ? "atmosphere-" : "physical-");
            return shader(cfg.shaderDirectory, name.c_str());
        };
        constexpr std::array outputs{HDR, HDR};
        lightStates = pipelines({pipelineLayout({lightLayout, materialLayout}), load("light-vs"),
                                 load("light-ps"), outputs, "vsLight", "psLight"});
        const auto shaders = pipelineLayout({sceneLayout, materialLayout});
        const std::string scenePass =
            quality.shadowPages ? std::string(detail::pageProgram(quality)) + "-ps"
                                : "scene-ps";
        // load adds the physical prefix only for fragment programs.
        const auto vertex = quality.differentialMotion      ? "physical-motion-scene-vs"
                            : quality.directionalRefinement ? "pages-scene-vs"
                                                            : "scene-vs";
        const auto vs = load(vertex), ps = load(quality.differentialMotion ? "motion-scene-ps" : scenePass);
        Program program{shaders, vs, ps, outputs, "vsScene", "psScene"};
        program.samples = samples;
        reverse = quality.reversedDepth;
        program.reversed = reverse;
        solids = pipelines(program);
        if (quality.layerInspection) {
            auto count = program;
            count.countLayers = true;
            layers = pipelines(count);
        }
        if (quality.jointFiltering) {
            const auto shaderModule = load("joint-ps");
            Program joint{shaders, vs, shaderModule, outputs, "vsScene", "psScene"};
            joint.samples = samples;
            joint.reversed = reverse;
            integrated = pipelines(joint);
        }
        if (quality.sampleCutouts) {
            const auto coverage = load("coverage-" + scenePass);
            Program cutouts{shaders, vs, coverage, outputs, "vsScene", "psScene"};
            cutouts.samples = samples;
            cutouts.reversed = reverse;
            masked = pipelines(cutouts);
            if (quality.layerInspection) {
                cutouts.countLayers = true;
                maskedLayers = pipelines(cutouts);
            }
        }
        program.invalidateMotion = true;
        program.emitterPass = quality.photometric;
        if (quality.separateCoverage) {
            program.mask = 0xau;
            alternate = pipelines(program, true);
            program.mask = 0x5u;
        }
        blends = pipelines(program, true);
        for (const auto& name : quality.shaders) {
            const auto host = [&](const std::string& pass) {
                return shader(cfg.shaderDirectory, detail::materialProgram(name, pass.c_str()).c_str());
            };
            auto& set = hosts.emplace_back();
            set.light = pipelines({pipelineLayout({lightLayout, materialLayout}), load("light-vs"), host("light"),
                                   outputs, "vsLight", "psLight"});
            const auto surface = host(quality.shadowPages ? detail::pageProgram(quality) : "scene");
            Program colour{shaders, vs, surface, outputs, "vsScene", "psScene"};
            colour.samples = samples;
            colour.reversed = reverse;
            set.opaque = pipelines(colour);
            if (quality.layerInspection) {
                auto count = colour;
                count.countLayers = true;
                set.layers = pipelines(count);
            }
            colour.invalidateMotion = true;
            colour.emitterPass = true; // Host shaders are always photometric.
            set.blended = pipelines(colour, true);
            if (quality.shadowPages) {
                const auto pageVs = shader(cfg.shaderDirectory, "page-vs");
                const auto pagePs = host("page");
                Program depth{pageLayout, pageVs, pagePs, {}, "vsPage", "psPage"};
                depth.reversed = true;
                set.caster = pipelines(depth);
            }
        }
        constexpr std::array targets{OUTPUT, HDR};
        post = pipeline({pipelineLayout({postLayout}), load("resolve-vs"),
                         load(samples == 4 ? "resolve4-ps" : "resolve-ps"), targets, "vsResolve", "psResolve",
                         true});
        resize(cfg.width, cfg.height);
    }

    void createOverlay() {
        auto next = std::make_unique<Overlay>();
        next->pass.create(gpu, queue, shader(shaderDirectory, "hud-vs"), shader(shaderDirectory, "hud-ps"));
        overlay = std::move(next);
    }

    Image pageDepth;
    wgpu::PipelineLayout pageLayout;
    void makePages(const Config& cfg, const Quality& quality) {
        const auto count = quality.shadowPages;
        const auto side = quality.pageSize;
        pageDepth = image({side, side, count}, DEPTH, ATTACH);
        pageTable = buffer(wgpu::BufferUsage::Storage, render::shadows::MAX_BYTES);
        pageMatrices = buffer(wgpu::BufferUsage::Uniform, sizeof(detail::PageFrame) * count);
        transforms.resize(count);
        const auto bindings = layout({uniform(0, BOTH), storage(1, BOTH), sampler(2)});
        for (unsigned i = 0; i < count; ++i) {
            const wgpu::TextureViewDescriptor layer{
                .dimension = wgpu::TextureViewDimension::e2D, .baseArrayLayer = i, .arrayLayerCount = 1};
            pageLayers.push_back(pageDepth.texture.CreateView(&layer));
            auto range = bind(0, pageMatrices);
            range.offset = sizeof(detail::PageFrame) * i;
            range.size = sizeof(detail::PageFrame);
            pageGroups.push_back(group(bindings, {range, bind(1, instances), bind(2, wrap)}));
        }
        pageLayout = pipelineLayout({bindings, materialLayout});
        const auto vs = shader(cfg.shaderDirectory, "page-vs"), ps = shader(cfg.shaderDirectory, "page-ps");
        Program program{pageLayout, vs, ps, {}, "vsPage", "psPage"};
        program.reversed = true;
        casters = pipelines(program);
    }

    void updatePages(const wgpu::CommandEncoder& encoder, const Packet& packet, float packed) {
        queue.WriteBuffer(pageTable, 0, packet.shadowWords.data(), packet.shadowWords.size_bytes());
        if (packet.changes.empty())
            return;
        // Submit all page constants together. Only the changed slices are cleared.
        unsigned index = 0;
        for (const auto& page : packet.changes) {
            transforms[index].matrix = page.matrix;
            transforms[index++].motion = {packed, 0, 0, 0};
        }
        queue.WriteBuffer(pageMatrices, 0, transforms.data(), index * sizeof(detail::PageFrame));
        index = 0;
        for (const auto& page : packet.changes) {
            const wgpu::RenderPassDepthStencilAttachment z{.view = pageLayers.at(page.slot),
                                                           .depthLoadOp = wgpu::LoadOp::Clear,
                                                           .depthStoreOp = wgpu::StoreOp::Store,
                                                           .depthClearValue = 0};
            const wgpu::RenderPassDescriptor desc{.label = "Shadow page", .depthStencilAttachment = &z};
            auto pass = encoder.BeginRenderPass(&desc);
            pass.SetBindGroup(0, pageGroups[index++]);
            detail::splitShaders(page.draws, scene, !hosts.empty(), [&](auto ids, int shader) {
                draw(pass, ids, shader < 0 ? casters : hosts[size_t(shader)].caster);
            });
            pass.End();
        }
    }

    void resize(unsigned w, unsigned h) {
        checkMaps();
        if (!w || !h)
            throw std::invalid_argument("Invalid pipeline extent");
        // Render targets keep their own size, images and history.
        if (!configure(w, h, samples))
            return;
        window = {};
        window = viewImages(size, depth);
    }

    ViewImages viewImages(wgpu::Extent3D extent, const Image& sceneDepth) const {
        ViewImages v;
        v.hdr = image(extent, HDR, ATTACH, 1, samples);
        v.motion = image(extent, HDR, ATTACH, 1, samples);
        v.depth = sceneDepth;
        for (auto& buffer : v.history)
            buffer = image(extent, HDR, ATTACH);
        for (unsigned i = 0; i < 2; ++i)
            v.resolve[i] = skyGroup(postLayout, 5, bind(0, frame), bind(1, v.hdr.view),
                                    bind(2, v.motion.view), bind(3, v.history[1 - i].view), bind(4, clamp));
        return v;
    }

    void requireFixedMaps() const {
        if (mapsEnabled)
            throw std::logic_error("Display targets require Quality::materialMaps = false");
    }

    void configureTargets(std::span<const RenderTarget> list) {
        requireFixedMaps();
        wgpu::Limits supported;
        if (gpu.GetLimits(&supported) != wgpu::Status::Success)
            throw std::runtime_error("WebGPU device limits unavailable");
        detail::validateTargets(list, materials.size(), supported.maxTextureDimension2D);
        validateTargetMemory(list, samples);
        if (display.recorded > 0)
            throw std::logic_error("Present the recorded views before changing targets");
        if (!list.empty() && deformsOnDevice)
            throw std::logic_error("Display targets require CPU deformation. Disable Quality::computeBend "
                                   "and Quality::skinning");
        if (std::ranges::equal(list, display.items, {}, {}, &DisplayTarget::shape))
            return;

        // Build the replacement first, so a missing shader keeps the current set.
        DisplayTargets next;
        std::vector<wgpu::TextureView> feeds;
        if (!list.empty()) {
            if (!overlay)
                createOverlay();
            const wgpu::TextureFormat decoded = wgpu::TextureFormat::BGRA8UnormSrgb;
            auto encoder = gpu.CreateCommandEncoder();
            for (const auto& shape : list) {
                const wgpu::Extent3D extent{shape.width, shape.height, 1};
                const wgpu::TextureDescriptor desc{.label = "HDR display target",
                                                   .usage = ATTACH,
                                                   .dimension = wgpu::TextureDimension::e2D,
                                                   .size = extent,
                                                   .format = OUTPUT,
                                                   .viewFormatCount = 1,
                                                   .viewFormats = &decoded};
                DisplayTarget target;
                target.shape = shape;
                target.texture = gpu.CreateTexture(&desc);
                target.view = target.texture.CreateView();
                const wgpu::TextureViewDescriptor albedo{.format = decoded};
                target.albedo = target.texture.CreateView(&albedo);
                target.scene = viewImages(extent, image(extent, DEPTH, ATTACH, 1, samples));
                // Opaque black until the first view, so monitors never read undefined alpha.
                auto color = attachment(target.view);
                color.clearValue = {0, 0, 0, 1};
                const wgpu::RenderPassDescriptor clear{.label = "HDR display target clear",
                                                       .colorAttachmentCount = 1,
                                                       .colorAttachments = &color};
                encoder.BeginRenderPass(&clear).End();
                feeds.push_back(target.view);
                next.items.push_back(std::move(target));
            }
            ScenePass::submit(encoder);
            next.rendered.assign(list.size(), 0);
            if (std::ranges::any_of(list, [](const auto& t) { return t.material != UINT32_MAX; })) {
                next.monitor = materials;
                for (const auto& target : next.items) {
                    const auto m = target.shape.material;
                    if (m != UINT32_MAX)
                        next.monitor[m].maps = group(
                            materialLayout, {bind(0, target.albedo), bind(1, sceneViews[bound[m][1]]),
                                             bind(2, sceneViews[bound[m][2]])});
                }
            }
        }
        if (overlay)
            overlay->pass.setFeeds(feeds);
        std::swap(display, next);
        // Release large attachments now instead of at the next garbage collection.
        for (const auto& old : next.items)
            old.destroy();
    }

    void presentTargets(const Hud& hud, glm::vec4 clear) {
        validateLighting({.clear = clear});
        requireFixedMaps();
        if (!overlay)
            createOverlay();
        // A rejected HUD leaves the recorded views ready for another present.
        detail::checkHud(hud.quads(), modes, display.rendered);
        const auto output = acquire();
        if (!output) {
            display.recorded = 0;
            return;
        }
        auto encoder = gpu.CreateCommandEncoder();
        const wgpu::Color background{clear.r, clear.g, clear.b, clear.a};
        overlay->pass.encode(queue, encoder, output.CreateView(), size, hud.quads(), modes, sceneViews,
                             &background, hud.glyphSheet());
        ScenePass::submit(encoder);
        display.recorded = 0;
    }

    // Null selects the window. Rejects before any queue write.
    DisplayTarget* select(const Packet& packet) {
        if (packet.target == UINT32_MAX) {
            if (display.recorded > 0)
                throw std::logic_error("Present the recorded views before drawing to the window");
            return nullptr;
        }
        if (packet.target >= display.items.size())
            throw std::invalid_argument("Render target out of range");
        auto& target = display.items[packet.target];
        if (packet.view.screen.x != float(target.shape.width) ||
            packet.view.screen.y != float(target.shape.height))
            throw std::invalid_argument("Prepare the view at its render target size");
        if (display.recorded >= 4 * maxTargets)
            throw std::logic_error("Present before recording more views");
        return &target;
    }

    // Each view is one submission. Queue writes to the shared frame, instance
    // and light buffers stay ordered with it, so views need no extra copies.
    bool record(const Packet& packet, const Lighting& lights, const Effects& effects, FrameStats::Totals* stats) {
        auto* const target = select(packet);
        auto& images = target ? target->scene : window;
        auto uniforms = detail::constants(packet, lights, effects, resolution, skin.firstDraw());
        checkMaps();
        // Reject CPU tail revisions and unsupported packing before acquiring.
        const auto skinning = skins.profile(effects.packedMotion, effects.firstPackedDraw);
        if (skinning.count)
            (void)skin.bindPose();
        wgpu::TextureView output;
        if (target) {
            output = target->view;
        } else {
            const auto surfaceImage = acquire();
            if (!surfaceImage)
                return false;
            output = surfaceImage.CreateView();
        }
        Submission submission(*this);
        if (localData) {
            detail::configurePhotometry(uniforms, effects, hasEnvironment, packet.lightWords.size() > 4,
                                        packet.reconstructSpots);
            if (packet.plainSpots)
                uniforms.reserved[0].x = 2;
            if (alternate)
                uniforms.reserved[3].w = 1;
            if (atmosphere.view)
                detail::configureAtmosphere(uniforms, effects);
            queue.WriteBuffer(localData, 0, packet.lightWords.data(), packet.lightWords.size_bytes());
        }
        if (packet.bend.count)
            (void)skin.bindPose();
        for (const auto& range : skin.ranges())
            queue.WriteBuffer(vertices, range.offset, range.bytes.data(), range.bytes.size());
        if (reverse)
            detail::reverseDepth(uniforms, packet.clipPlanes);
        if (pageTable)
            uniforms.reserved[2].x = 1;
        writeFrame(std::as_bytes(std::span(&uniforms, 1)), packet.instances);
        auto encoder = gpu.CreateCommandEncoder();
        if (skinning.count) // an unchanged still pose records nothing
            (void)skins.encode(queue, encoder, vertices, skin.offset(), skinning, packet.view.reset);
        else if (packet.bend.count)
            bends.encode(queue, encoder, vertices, 0, skin.offset(), packet.bend);
        if (pageTable)
            updatePages(encoder, packet, uniforms.temporal.z);
        // Cached shadow pages above always use the original materials. A target
        // with a material does too and never samples its own attachment.
        const FeedScope feeds(materials, display.monitor, target && target->shape.material == UINT32_MAX);
        const auto pass = [&](const char* label, const wgpu::BindGroup& bindings, const wgpu::TextureView& a,
                              const wgpu::TextureView& b, const wgpu::TextureView& z, auto emit,
                              wgpu::Color clear) {
            std::array colors{attachment(a), attachment(b)};
            colors[0].clearValue = clear;
            colors[1].clearValue = {0, 0, 0, 0};
            const wgpu::RenderPassDepthStencilAttachment depthTarget{
                .view = z,
                .depthLoadOp = wgpu::LoadOp::Clear,
                .depthStoreOp = wgpu::StoreOp::Discard,
                .depthClearValue = reverse && z.Get() == images.depth.view.Get() ? 0.f : 1.f};
            const wgpu::RenderPassDescriptor desc{.label = label,
                                                  .colorAttachmentCount = colors.size(),
                                                  .colorAttachments = colors.data(),
                                                  .depthStencilAttachment = z ? &depthTarget : nullptr};
            auto commands = encoder.BeginRenderPass(&desc);
            commands.SetBindGroup(0, bindings);
            emit(commands);
            commands.End();
        };
        const bool custom = !hosts.empty();
        pass("Reflective shadow map", light, normals.view, flux.view, sunDepth.view,
             [&](auto& cmds) {
                 detail::splitShaders(packet.shadows[0], scene, custom, [&](auto ids, int shader) {
                     draw(cmds, ids, shader < 0 ? lightStates : hosts[size_t(shader)].light);
                 });
             },
             {0, 0, 0, 0});
        pass("Opaque and transparent", shading, images.hdr.view, images.motion.view, images.depth.view,
             [&](auto& cmds) {
                 const bool inspect = effects.finish.debug == Finish::layers;
                 const auto& solid = inspect ? layers.value() : solids;
                 const auto& cutouts = inspect ? maskedLayers : masked;
                 auto* const opaqueStats = stats ? &stats->opaque : nullptr;
                 auto* const transparentStats = stats ? &stats->transparent : nullptr;
                 detail::splitShaders(packet.opaque, scene, custom, [&](auto run, int shader) {
                     if (shader >= 0) {
                         const auto& host = hosts[size_t(shader)];
                         draw(cmds, run, inspect ? host.layers.value() : host.opaque, nullptr, opaqueStats);
                         return;
                     }
                     detail::drawOpaque(
                         run, packet.instances, solid, cutouts,
                         [&](auto ids, const Sides& states) { draw(cmds, ids, states, nullptr, opaqueStats); },
                         effects.jointFiltering ? &integrated.value() : nullptr);
                 });
                 if (!packet.transparent.empty()) {
                     detail::splitShaders(packet.transparent, scene, custom, [&](auto run, int shader) {
                         if (shader >= 0) {
                             const auto& host = hosts[size_t(shader)];
                             draw(cmds, run, inspect ? host.layers.value() : host.blended, nullptr, transparentStats);
                         } else {
                             draw(cmds, run, inspect ? solid : blends, nullptr, transparentStats);
                         }
                     });
                     if (alternate)
                         draw(cmds, packet.transparent, *alternate, nullptr, stats ? &stats->transparent : nullptr);
                 }
             },
             {0, 0, 0, 0});
        pass("Temporal resolve", images.resolve[images.write], output, images.history[images.write].view, {},
             [&](auto& cmds) {
                 cmds.SetPipeline(post);
                 cmds.Draw(3);
             },
             {0, 0, 0, 0});
        if (!target && overlay && !overlay->quads.empty())
            overlay->pass.encode(queue, encoder, output, size, overlay->quads, modes, sceneViews, nullptr,
                                 overlay->sheet);
        ScenePass::submit(encoder);
        submission.submitted();
        skin.committed();
        skins.committed();
        images.write = 1 - images.write;
        if (target) {
            display.rendered[packet.target] = 1;
            ++display.recorded;
        }
        return true;
    }
};

Pipeline::Pipeline(render::Scene& scene, const Config& config, Quality quality)
    : impl_(std::make_unique<Impl>(scene, config, quality)), renderer(scene), width(config.width),
      height(config.height), bendSize(quality.computeBend ? impl_->skin.bindPose().size() : 0),
      photometric(quality.photometric), jointFiltering(quality.jointFiltering) {
    initShadows(scene, quality);
}
Pipeline::~Pipeline() = default;
std::string Pipeline::adapter() const {
    return impl_->adapterName();
}
bool Pipeline::tracing() const {
    return false;
}
void Pipeline::setMaterialMaps(std::span<const MaterialMap> maps) {
    prepareMaps(maps);
    impl_->replace(maps);
    commitMaps(maps);
}
bool Pipeline::selectResidentMaps(bool enabled) {
    return impl_->selectResident(enabled);
}
void Pipeline::setHud(const Hud& hud) {
    auto& impl = *impl_;
    if (hud.empty()) {
        if (impl.overlay)
            impl.overlay->quads.clear();
        return;
    }
    // The direct path shows no render targets. Sprites, text and rectangles only.
    detail::checkHud(hud.quads(), impl.modes, {});
    if (!impl.overlay)
        impl.createOverlay();
    impl.overlay->quads.assign(hud.quads().begin(), hud.quads().end());
    impl.overlay->sheet = hud.glyphSheet();
}
void Pipeline::configureTargets(std::span<const RenderTarget> list) {
    impl_->configureTargets(list);
}
std::uint64_t Pipeline::targetStorage(unsigned index) const noexcept {
    const auto& items = impl_->display.items;
    return index < items.size() ? webgpu::targetBytes(items[index].shape, impl_->samples) : 0;
}
void Pipeline::presentTargets(const Hud& hud, glm::vec4 clear) {
    impl_->presentTargets(hud, clear);
}
void Pipeline::resize(unsigned w, unsigned h) {
    impl_->resize(w, h);
    if (w != width || h != height)
        reset();
    width = w;
    height = h;
}
bool Pipeline::submit(const Packet& packet, const Lighting& light, const Effects& effects,
                      FrameStats::Totals* stats) {
    return impl_->record(packet, light, effects, stats);
}
} // namespace engine::gpu
