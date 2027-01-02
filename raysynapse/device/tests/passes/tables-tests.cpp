// SPDX-License-Identifier: MIT
#include "../../../materials/sky.hpp"
#include "../../hud.hpp"
#include "../../passes/ambient-occlusion.hpp"
#include "../../passes/bend.hpp"
#include "../../passes/bloom.hpp"
#include "../../passes/clusters.hpp"
#include "../../passes/contact-shadows.hpp"
#include "../../passes/cull.hpp"
#include "../../passes/debug-draw.hpp"
#include "../../passes/depth-pyramid.hpp"
#include "../../passes/diffuse-light.hpp"
#include "../../passes/display.hpp"
#include "../../passes/falling.hpp"
#include "../../passes/field-simulation.hpp"
#include "../../passes/focus.hpp"
#include "../../passes/fog-volume.hpp"
#include "../../passes/fsr31.hpp"
#include "../../passes/hidden-objects.hpp"
#include "../../passes/host-resolve.hpp"
#include "../../passes/hud.hpp"
#include "../../passes/light-points.hpp"
#include "../../passes/open-sky.hpp"
#include "../../passes/outline.hpp"
#include "../../passes/particles.hpp"
#include "../../passes/reflection-trace.hpp"
#include "../../passes/resolve.hpp"
#include "../../passes/scatter.hpp"
#include "../../passes/scene-copy.hpp"
#include "../../passes/skinning.hpp"
#include "../../passes/smoke.hpp"
#include "../../passes/upscale.hpp"
#include "recorded.hpp"
#include <cstdio>

// All shared effects at once, in the window and every render target. On Direct3D 12 their tables lie in one heap that cannot
// grow while frames read it, so this adds up what they ask for. A source test fails when an effect with tables is not here.
namespace {
using namespace raysynapse::gpu;
using raysynapse::gpu::test::Recorded;
namespace render = raysynapse::render;
constexpr unsigned cameras = 1 + unsigned(maxTargets);
constexpr rhi::Extent large{7680, 4320};

std::uint64_t total = 0;
void add(const char* name, std::uint64_t places) {
    std::printf("%-20s %7llu places\n", name, static_cast<unsigned long long>(places));
    total += places;
}
void count(const char* name, auto make, bool images = true) {
    Recorded gpu;
    make(gpu);
    if (!gpu.places == images)
        throw std::logic_error(std::string(name) + (images ? " made no tables" : " reads images now"));
    add(name, gpu.places);
}

// One view through many kinds of weather, which is alone in it and so meets all passes of the clouds. The others may do the same.
// Its tables grow with the passes that a frame runs. This is the most that this weather reaches and not a proven limit, which is
// one reason for the fifth that stays free.
void sky(bool many) {
    Recorded gpu;
    passes::sky::OpenSky<Recorded> pass;
    pass.create(gpu, detail::skyTile, {}, 1, {});
    render::OpenSky sky;
    const render::Perspective camera{{0, 1.7f, -60}, {0, 0, -1}, 1.f, 16.f / 9.f, .1f, 1000.f};
    bool cut = true;
    const auto play = [&](unsigned frames, glm::uvec2 size) {
        for (unsigned i = 0; i < frames; ++i, cut = false) {
            sky.time += 1 / 60., sky.driftX += .2;
            pass.plan(gpu, 0, sky, camera, {.size = size, .cut = cut || pass.arrives(0), .many = many}, [] { return true; });
            pass.prepare(gpu);
            Recorded::Recorder recorder(gpu);
            recorder.disjoint = true;
            pass.record(gpu, recorder);
            if (pass.marched())
                pass.march(gpu, recorder, {.id = -5, .texel = rhi::Texel::exact, .samples = many ? 4u : 1u});
            gpu.next(), pass.submitted();
        }
    };
    for (const auto tier : {render::SkyTier::low, render::SkyTier::medium, render::SkyTier::high}) {
        sky.tier = tier, cut = true;
        sky.clouds = {}, sky.highClouds = {};
        sky.clouds.cover = .5f;
        play(300, {1920, 1080});
        sky.highClouds.cirrus = .6f, sky.highClouds.ripples = .5f;
        play(300, {1920, 1080});
        for (std::size_t i = 0; i < sky.clouds.storms.size(); ++i)
            sky.clouds.storms[i] = {.x = 6000.f * float(i + 1), .z = -9000, .radius = 5000, .flashes = 15};
        sky.clouds.cover = .9f;
        play(600, {3840, 2160});
        cut = true;
        play(300, {3840, 2160});
        sky.clouds.cover = .3f;
        play(300, {3840, 2160});
    }
    if (gpu.waits)
        throw std::logic_error("The weather waited for the graphics card");
    add(many ? "Open sky, 4 samples" : "Open sky", cameras * gpu.places);
}
} // namespace

int main() {
    try {
        count("Ambient occlusion", [](auto& gpu) {
            passes::occlusion::FieldPass<Recorded> pass;
            pass.create(gpu, cameras, 4, true, "sky-", true);
            pass.addQuery(gpu);
        });
        count("Bend", [](auto& gpu) {
            const std::array<render::Vertex, 3> pose{};
            passes::deform::BendPass<Recorded> pass;
            pass.create(gpu, pose, pose.size(), {.slots = cameras});
        }, false);
        count("Bloom", [](auto& gpu) {
            passes::output::BloomPyramid<Recorded> pass;
            pass.create(gpu, cameras);
            for (unsigned view = 0; view < cameras; ++view)
                (void)pass.prepare(gpu, view, large);
        });
        count("Clusters", [](auto& gpu) {
            passes::selection::ClusterPass<Recorded> pass;
            pass.open({}, cameras);
            pass.add(gpu, false);
        }, false);
        count("Contact shadows", [](auto& gpu) {
            passes::mixed::ContactPass<Recorded> pass;
            pass.add(gpu, cameras, 1), pass.add(gpu, cameras, 4);
        });
        count("Depth pyramid", [](auto& gpu) {
            passes::visibility::DepthPyramid<Recorded> pass;
            pass.add(gpu, cameras, 1, false), pass.add(gpu, cameras, 4, false);
        });
        count("Bounce light", [](auto& gpu) {
            passes::lighting::BouncePass<Recorded> pass;
            pass.create(gpu, "sky-", true);
            for (const bool probes : {false, true})
                pass.add(gpu, probes), pass.addTraced(gpu, probes);
        }, false);
        count("Display", [](auto& gpu) {
            passes::output::DisplayPass<Recorded> pass;
            pass.create(gpu, cameras, "display-ps", true);
        });
        count("Field", [](auto& gpu) { passes::field::Simulation<Recorded> pass(gpu, {1, 64}), graph(gpu, {1, 64, true}); }, false);
        count("Particle batch", [](auto& gpu) {
            passes::particles::Batch<Recorded> pass(gpu, {64, .1f, 1, true, true}, [&](const rhi::KernelDesc& desc) { return gpu.kernel(desc); });
        }, false);
        count("Focus", [](auto& gpu) {
            passes::focus::FocusPass<Recorded> pass;
            pass.create(gpu, cameras);
            for (unsigned view = 0; view < cameras; ++view)
                pass.prepare(gpu, view, {large.width, large.height});
        });
        count("Falling rain", [](auto& gpu) {
            passes::weather::Falling<Recorded> pass;
            const Recorded::SceneLayout scene{.samples = 4};
            pass.create(gpu, {&scene, 1}, cameras, true);
        });
        count("Fog", [](auto& gpu) {
            passes::fog::VolumePass<Recorded> pass;
            pass.create(gpu, {.samples = 4}, cameras, "sky-", true, 8, 64);
        });
        count("FSR 3.1", [](auto& gpu) {
            passes::reconstruction::Programs<Recorded> programs;
            programs.create(gpu, UpscaleFormatTier::wide);
            for (unsigned view = 0; view < cameras; ++view)
                (void)passes::reconstruction::View<Recorded>().prepare(gpu, programs, {1280, 720}, {2560, 1440});
        });
        count("Hidden objects", [](auto& gpu) {
            passes::visibility::HiddenObjects<Recorded> pass;
            pass.add(gpu, cameras, false);
        }, false);
        count("Culling", [](auto& gpu) {
            render::Scene scene;
            scene.draws.resize(1);
            passes::CullPass<Recorded> pass;
            pass.create(gpu, scene, cull::ROOT_ID, {});
        }, false);
        count("Debug shapes", [](auto& gpu) {
            passes::output::DebugPass<Recorded> pass;
            pass.create(gpu, cameras);
        });
        count("Host resolve", [](auto& gpu) { // One of the two, in the window alone.
            const std::vector<std::uint8_t> texel(4);
            const std::vector<ResolveTexture> textures(ResolveProgram::maxTextures, {.width = 1, .height = 1, .rgba8 = texel});
            const std::array<ResolveSampler, ResolveProgram::maxSamplers> samplers{};
            const ResolveProgram program{textures, samplers};
            passes::resolve::HostResolve<Recorded> pass(gpu, &program, 4);
        });
        count("HUD", [](auto& gpu) { // With 200 different pictures at once.
            passes::output::HudPass<Recorded> pass;
            pass.create(gpu, 2);
            Hud hud;
            for (unsigned i = 0; i < 200; ++i)
                hud.sprite(i, {0, 0, 8, 8});
            pass.prepare(gpu, 0, hud, large, false, 0, std::vector(200, render::Format::rgba8), [](unsigned key) { return Recorded::Source{.id = -1 - int(key)}; });
        });
        count("Light points", [](auto& gpu) {
            passes::lighting::PointPass<Recorded> pass;
            pass.add(gpu, cameras, 1, true, true), pass.add(gpu, cameras, 4, true, true);
        });
        count("Outlines", [](auto& gpu) {
            passes::output::OutlinePass<Recorded> pass;
            pass.create(gpu, cameras, 4);
        });
        count("Reflections", [](auto& gpu) {
            passes::reflection::TracePass<Recorded> pass;
            pass.create(gpu, {.samples = 4, .blends = true, .wet = true});
            for (unsigned view = 0; view < cameras; ++view) {
                auto made = pass.view(gpu, large);
                pass.addMirror(gpu, made, large);
            }
        });
        count("Resolve", [](auto& gpu) {
            for (const unsigned samples : {1u, 4u}) { // A pipeline can hold both kinds of camera.
                passes::resolve::ResolvePass<Recorded> pass;
                pass.create(gpu, cameras, {.light = "atmosphere-", .samples = samples, .atmosphere = true, .temporal = true}, true, true);
            }
        });
        count("Scene copy", [](auto& gpu) {
            using Copy = passes::transparency::SceneCopy<Recorded>;
            Copy pass;
            pass.add(gpu, cameras, 1, true, true, true);
            const auto picture = Copy::picture(gpu, large, true);
            const passes::transparency::Pyramid chain(large, large, picture.levels, {});
            for (unsigned view = 0; view < cameras; ++view) {
                Recorded::Recorder recorder(gpu);
                pass.record(gpu, recorder, view, 1, picture, chain,
                            {.frame = {-1}, .colour = {{-2}}, .motion = {{-3}}, .depth = {{.id = -4, .texel = rhi::Texel::exact}}}, true);
            }
        });
        count("Skinning", [](auto& gpu) {
            render::Scene scene;
            scene.draws.resize(1);
            scene.deform = {0, 0, 0};
            const render::Skinning setup(scene);
            passes::deform::Skins<Recorded> pass;
            pass.create(gpu, setup, scene, cameras, {});
        }, false);
        count("Skin light", [](auto& gpu) {
            passes::scatter::ScatterPass<Recorded> pass;
            pass.create(gpu, cameras, 4);
            for (unsigned view = 0; view < cameras; ++view)
                pass.reserve(gpu, view, {large.width, large.height});
        });
        count("Smoke", [](auto& gpu) {
            passes::volume::SmokePass<Recorded> pass;
            pass.create(gpu, cameras, maxVolumes, "sky-", true, 4);
        });
        count("Upscaling", [](auto& gpu) {
            passes::upscale::Programs<Recorded> programs;
            for (const auto& step : passes::upscale::steps)
                programs.add(gpu, std::span(&step.program, 1));
            std::vector<std::unique_ptr<passes::upscale::View<Recorded>>> views(cameras);
            for (auto& view : views)
                view = std::make_unique<passes::upscale::View<Recorded>>(gpu, programs), view->create(true);
        });
        const auto others = total;
        sky(false);
        const auto one = total - others;
        total = others;
        sky(true); // A scene has one of the two.
        total = others + std::max(one, total - others);
        std::printf("%llu of %u places\n", static_cast<unsigned long long>(total), rhi::heapPlaces);
        if (total * 5 > rhi::heapPlaces * 4ull)
            throw std::length_error("Every effect at once in every view leaves less than a fifth of the heap. Make rhi::heapPlaces larger");
        return 0;
    } catch (const std::exception& issue) {
        std::printf("%s\n", issue.what());
        return 1;
    }
}
