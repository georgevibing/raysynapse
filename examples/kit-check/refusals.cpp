// SPDX-License-Identifier: MIT
// A graphics card that has no memory left for one moment, on Windows (docs/graphics-failures.md). Every piece of
// memory that a frame asks for is refused once, one at a time and then all together: in the first two frames, and in
// one where bodies, fires and painted pictures arrive. The frame may say what it missed or draw without it. Then a panel
// of the game fails once, after everything else has been recorded. The window keeps the last picture, the next frame
// has to draw, and ten frames later the picture has to be the same byte for byte as without the refusal.
//   kit-check-refusals <new folder> [--debug] [--debug-shaders] [--software] [--only <scene>] [--tell]
// --tell reports what every frame says and holds nothing against it.
#include <raysynapse/device/pipeline.hpp>
#include <raysynapse/materials/environment.hpp>
#include <raysynapse/render/lightning.hpp>
#include <raysynapse/stage/stage.hpp>
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <climits>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <vector>
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#include "upscaling/window-capture.hpp"
#ifdef RAYSYNAPSE_UPSCALE_TESTING
#include "vendor-refusals.hpp"
#endif

namespace {
using namespace raysynapse;
namespace fs = std::filesystem;
using Microsoft::WRL::ComPtr;

// Stands before ID3D12Device::CreateCommittedResource, which every piece of memory of a frame comes from.
struct Card {
    using Create = HRESULT(STDMETHODCALLTYPE*)(ID3D12Device*, const D3D12_HEAP_PROPERTIES*, D3D12_HEAP_FLAGS, const D3D12_RESOURCE_DESC*,
                                               D3D12_RESOURCE_STATES, const D3D12_CLEAR_VALUE*, REFIID, void**);
    static constexpr int NEVER = -1, ALL = -2;
    static inline Create real = nullptr;
    static inline bool open = false; // A frame is being drawn that may be refused something.
    static inline int refuse = NEVER, asked = 0;
    static inline std::vector<ComPtr<ID3D12Resource>> given;
    // Programs that another thread has made: those of the clouds.
    static inline const auto player = std::this_thread::get_id();
    static inline std::atomic<int> programs{0};
    using Compute = HRESULT(STDMETHODCALLTYPE*)(ID3D12Device*, const D3D12_COMPUTE_PIPELINE_STATE_DESC*, REFIID, void**);
    using Graphics = HRESULT(STDMETHODCALLTYPE*)(ID3D12Device*, const D3D12_GRAPHICS_PIPELINE_STATE_DESC*, REFIID, void**);
    static inline Compute compute = nullptr;
    static inline Graphics graphics = nullptr;

    static HRESULT STDMETHODCALLTYPE makeCompute(ID3D12Device* self, const D3D12_COMPUTE_PIPELINE_STATE_DESC* desc, REFIID id, void** out) {
        const auto result = compute(self, desc, id, out);
        programs += std::this_thread::get_id() != player;
        return result;
    }
    static HRESULT STDMETHODCALLTYPE makeGraphics(ID3D12Device* self, const D3D12_GRAPHICS_PIPELINE_STATE_DESC* desc, REFIID id, void** out) {
        const auto result = graphics(self, desc, id, out);
        programs += std::this_thread::get_id() != player;
        return result;
    }
    // Until another thread has made `count` programs, or nothing comes. Returns how many came.
    static int wait(int count) {
        using namespace std::chrono_literals;
        for (int seen = 0, still = 0; seen < count && still < (count < INT_MAX && !seen ? 50 : 400); ++still) {
            std::this_thread::sleep_for(5ms);
            if (const int now = programs; now > seen)
                seen = now, still = 0;
        }
        std::this_thread::sleep_for(50ms); // That thread ends.
        return programs;
    }

    static HRESULT STDMETHODCALLTYPE create(ID3D12Device* self, const D3D12_HEAP_PROPERTIES* heap, D3D12_HEAP_FLAGS flags, const D3D12_RESOURCE_DESC* desc,
                                            D3D12_RESOURCE_STATES state, const D3D12_CLEAR_VALUE* clear, REFIID id, void** out) {
        if (!open)
            return real(self, heap, flags, desc, state, clear, id, out);
        const int turn = asked++;
        if (refuse == ALL || refuse == turn)
            return E_OUTOFMEMORY;
        const auto result = real(self, heap, flags, desc, state, clear, id, out);
        ComPtr<ID3D12Resource> made;
        if (refuse == NEVER && SUCCEEDED(result) && out && SUCCEEDED(static_cast<IUnknown*>(*out)->QueryInterface(IID_PPV_ARGS(&made))))
            given.push_back(std::move(made));
        return result;
    }
    // Every device of the process shares one table of calls, also the one that the renderer has.
    static void watch() {
        if (real)
            return;
        ComPtr<IDXGIFactory6> factory;
        ComPtr<IDXGIAdapter1> adapter;
        ComPtr<ID3D12Device> device;
        if (FAILED(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory))) ||
            FAILED(factory->EnumAdapterByGpuPreference(0, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(&adapter))) ||
            FAILED(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_12_0, IID_PPV_ARGS(&device))))
            throw std::runtime_error("No device to watch");
        const auto stand = [&]<class Call>(int place, Call& was, Call mine) {
            auto* const at = &(*reinterpret_cast<void***>(device.Get()))[place];
            DWORD before = 0;
            if (!VirtualProtect(at, sizeof(void*), PAGE_READWRITE, &before))
                throw std::runtime_error("The calls of the device cannot be watched");
            was = reinterpret_cast<Call>(*at);
            *at = reinterpret_cast<void*>(mine);
            (void)VirtualProtect(at, sizeof(void*), before, &before);
        };
        stand(10, graphics, &makeGraphics); // The place of each in ID3D12Device.
        stand(11, compute, &makeCompute);
        stand(27, real, &create);
    }
    static std::vector<std::string> names() {
        std::vector<std::string> out;
        for (const auto& one : given) {
            wchar_t text[128]{};
            UINT bytes = sizeof(text) - sizeof(wchar_t);
            (void)one->GetPrivateData(WKPDID_D3DDebugObjectNameW, &bytes, text);
            std::string name;
            for (const auto* c = text; *c; ++c)
                name += char(*c);
            out.push_back(std::move(name));
        }
        given.clear();
        return out;
    }
};

struct Scene {
    const char* name;
    bool bodies = false, pictures = false, fire = false, mirror = false, target = false, beside = false, haze = false, bounce = false, traced = false, all = false;
    bool contact = false; // Contact shade follows rays, from light points and then from every pixel, which takes a larger buffer. Probes bounce the light.
    // Under an open sky with clouds. What changes in the frame that is refused something, for good or for that one frame.
    // `wide`: the window gets larger.
    bool storm = false, dark = false, tier = false, wide = false, once = false;
    int lost = 1;      // Frames in a row that are refused something, the second one from the other end of the list.
    int from = 0;      // The first moment to refuse something.
    int narrow = 0;    // Frames for which the window is smaller. Something is refused in the last of them.
    bool fsr = false, enableFsr = false, resizeFsr = false, temporalFsr = false, samples4 = false;
    bool hasty = false; // Off is asked for in one draw only, which may still wait for the picture before it.
    int until = 7; // Last injection moment; FSR fixtures isolate each allocation boundary.
    // One body stands still. It moves once, in the frame that is refused something, so only that frame knows of it.
    [[nodiscard]] bool still() const { return bounce || traced; }
    [[nodiscard]] bool sky() const { return storm || dark || tier || wide; }
    [[nodiscard]] bool sized() const { return wide || contact || narrow || resizeFsr; }
};
constexpr int GROWS = 7; // The slot of this frame has only ever sent small pictures.
constexpr Scene scenes[]{{.name = "bodies", .bodies = true}, {.name = "pictures", .pictures = true}, {.name = "fire", .fire = true},
                         {.name = "mirror", .mirror = true}, {.name = "target", .bodies = true, .pictures = true, .target = true},
                         {.name = "beside", .bodies = true, .beside = true}, {.name = "haze", .bodies = true, .haze = true},
                         {.name = "bounce", .bounce = true}, {.name = "traced", .traced = true},
                         {.name = "contact", .bounce = true, .contact = true}, {.name = "narrow", .haze = true, .from = GROWS, .narrow = 1},
                         {.name = "back", .haze = true, .from = GROWS, .narrow = 2},
                         {.name = "storm", .fire = true, .mirror = true, .storm = true}, {.name = "flicker", .fire = true, .mirror = true, .storm = true, .once = true},
                         {.name = "dusk", .dark = true}, {.name = "tier", .tier = true, .once = true},
                         {.name = "again", .fire = true, .storm = true, .lost = 2, .from = 2}, {.name = "wider", .wide = true, .from = GROWS},
                         {.name = "peek", .wide = true, .once = true, .from = GROWS}, {.name = "resized", .wide = true, .lost = 2, .from = GROWS},
                         {.name = "all", .bodies = true, .pictures = true, .fire = true, .mirror = true, .all = true},
                         {.name = "fsr-start", .fsr = true, .until = 0},
                         {.name = "fsr-enable", .from = GROWS, .fsr = true, .enableFsr = true},
                         {.name = "fsr-enable-four", .from = GROWS, .fsr = true, .enableFsr = true, .samples4 = true},
                         {.name = "fsr-resize", .from = GROWS, .fsr = true, .resizeFsr = true},
                         {.name = "fsr-target", .target = true, .fsr = true, .until = 0},
                         {.name = "fsr-temporal", .from = GROWS, .fsr = true, .temporalFsr = true},
                         {.name = "fsr-four", .fsr = true, .samples4 = true, .until = 0},
                         {.name = "fsr-four-hasty", .fsr = true, .samples4 = true, .hasty = true, .until = 0}};

bool softwareCard = false; // --software: draw with the processor of Windows, for a computer without a graphics card.

// A panel of the game that fails. By then the renderer has noted everything that a frame does.
struct Panel : gpu::LastPass {
    static constexpr const char* TEXT = "The panel fails";
    void draw(const Frame&) override { throw std::runtime_error(TEXT); }
};

struct Run {
    static constexpr unsigned WIDE = 480, HIGH = 270, SIDE = 256;
    static constexpr int AFTER = 10;
    // `given`: up before the renderer began the frame, where `refuse` and `then` are 0. `anew`: plain, and the targets are set again.
    enum class Way { plain, given, refused, panel, anew };

    std::vector<std::string> said; // What each frame threw. Empty for one that drew.
    std::vector<std::string> names;
    std::vector<char> before, held, next, last; // What the window shows before that frame and after it, in the next one and in the last.
    std::string state;
    gpu::UpscaleState upscaleMiss, upscaleFinal;
    std::map<std::string, std::uint64_t> sizes; // What each use of graphics memory holds in the end.
    bool again = false; // The targets were set again, because one has no memory for its finer history.
    int asked = 0, came = 0; // Pieces of memory, and programs of the clouds.
    // The programs of the clouds are made in the background. The frame that asks for them waits for all of them, so that
    // clouds come at the same moment in every run.
    static inline int programs = INT_MAX;

    Run(const fs::path& root, const fs::path& out, const Scene& scene, int moment, Way way, int refuse, int then, bool debug, bool shaders) {
        auto light = materials::bakeEnvironment(64, 32, std::vector<glm::vec3>(64 * 32, {.42f, .48f, .58f}), 32, 64);
        stage::Stage place(stage::Budget{}, stage::Skin::gpu);
        const auto load = [&](const char* name) {
            std::ifstream file(root / "bodies" / name, std::ios::binary);
            const std::vector<char> bytes(std::istreambuf_iterator<char>(file), {});
            return place.load(std::as_bytes(std::span(bytes)), name);
        };
        const auto plate = load("plate.pack");
        (void)place.spawn(plate);
        const auto star = load("star.rig");
        const auto body = [&](float side) {
            const auto one = place.spawn(star, glm::translate(glm::mat4(1), {side, 0, 0}));
            if (!scene.still())
                (void)place.play(one, 0, true, 0);
            return one;
        };
        const auto first = body(0);
        if (scene.pictures)
            place.materials(star)[0].shader = 0, place.materials(star)[0].parameters = {0, 0, 0, 0};
        if (scene.mirror)
            place.materials(plate)[0].metallic = 1, place.materials(plate)[0].roughness = .05f;
        gpu::clusters::Worth::from = gpu::clusters::Worth::hold = 0; // So few bodies too.
        gpu::Quality q{.shadowResolution = 128, .photometric = true, .virtualGeometry = scene.all ? 32u : 0u, .occlusionCulling = scene.all, .environment = &light};
        q.temporalScale = gpu::TemporalScale::native;
        q.sunCascades = 3, q.pageSize = 512, q.sunDistance = 40;
        q.outputPass = true;
        q.volumes = scene.fire ? 2 : 0, q.volumeCells = 1u << 15;
        q.diffuseGrid = scene.bounce;
        if (scene.pictures)
            q.shaders = {"painted"}, q.hostPictures = {{SIDE, SIDE, gpu::Picture::rgba8}, {SIDE, SIDE, gpu::Picture::r8}};
        const gpu::ReflectionPlane ground{{0, 0, 0}, {0, 1, 0}, {1, 0, 0}, {12, 12}, .5f};
        if (scene.mirror)
            q.screenReflections = true, q.reflectionPlanes = {&ground, 1};
        if (scene.contact)
            q.ambientOcclusion = true;
        if (scene.haze) // Fog and shade then keep a history that does not begin again with the picture.
            q.ambientOcclusion = true, q.fogTile = 16, q.temporalScale = gpu::TemporalScale::off;
        if (scene.sky())
            q.openSky = q.weather = true, q.fogTile = 16;
        if (scene.all)
            q.ambientOcclusion = q.contactShadows = q.rayShadows = q.bloomPyramid = q.focusBlur = true, q.fogTile = 16, q.outlineSamples = 4;
        if (scene.traced)
            q = {.shadowResolution = 128, .tracing = gpu::Tracing::required};
        q.skinning = place.skinning();
        if(scene.fsr) q.upscale = gpu::Upscale{.mode = scene.enableFsr ? gpu::UpscaleMode::off : gpu::UpscaleMode::quality, .technique = gpu::UpscaleTechnique::fsr};
        if(scene.samples4) q.sceneSamples = 4;
        gpu::Pipeline pipeline(place.scene(), {.width = WIDE, .height = HIGH, .shaderDirectory = root / "shaders", .debug = debug || shaders, .debugShaders = shaders, .trackMemory = scene.fsr, .softwareAdapter = softwareCard, .repeatable = true}, q);
        const gpu::RenderTarget screen{WIDE, HIGH};
        if (scene.target || scene.beside)
            pipeline.setTargets({&screen, 1});
        if(scene.fsr && scene.target) pipeline.setUpscale(0, *q.upscale);
        if (scene.beside) // The window shows the target alone, whose view is never refused anything.
            pipeline.setHud(gpu::Hud().target(0, {0, 0, WIDE, HIGH}));
        const auto letters = std::make_shared<render::GlyphSheet>(render::GlyphSheet{.size = 256, .coverage = std::vector<std::uint8_t>(256 * 256)});
        Panel panel;
        Card::watch();
        Card::programs = 0;
        std::vector<std::uint8_t> texels(std::size_t(SIDE) * SIDE * 4), vents(64 * 64);
        for (std::size_t i = 0; i < vents.size(); ++i)
            vents[i] = i / 8 % 2 ? 255 : 0;
        for (int frame = 0; frame <= moment + AFTER; ++frame) {
            if (frame == GROWS && scene.bodies)
                for (const float side : {-1.4f, 1.4f, -2.6f, 2.6f})
                    (void)body(side);
            if (frame == GROWS && scene.still())
                (void)place.move(first, glm::translate(glm::mat4(1), {.5f, 0, 0}));
            (void)place.update(1 / 60.f);
            const bool now = frame >= moment && frame < moment + scene.lost, opens = frame == moment;
            std::string text;
            // With the debug layer any call can be the one that finds a mistake.
            const auto attempt = [&](auto&& step) {
                try {
                    if (text.empty())
                        step();
                } catch (const std::exception& error) {
                    text = error.what();
                }
            };
            if (!scene.traced) // Its pipeline takes no edits, and there are none.
                attempt([&] { (void)place.sync(pipeline); });
            if (scene.pictures) {
                const unsigned side = frame == GROWS ? SIDE : 16;
                for (std::size_t i = 0; i < texels.size(); ++i)
                    texels[i] = std::uint8_t(i * 7 + std::size_t(frame) * 40);
                (void)pipeline.paint(0, {0, 0, side, side}, std::span(texels).first(std::size_t(side) * side * 4));
                (void)pipeline.paint(1, {0, 0, side, side}, std::span(texels).first(std::size_t(side) * side));
            }
            // Two fires, each under a log that burns where a pattern says so.
            const gpu::VolumeSource sources[]{{.a = {-.8f, .1f, .8f}, .b = {-.6f, .1f, .8f}, .radius = .08f}, {.a = {.6f, .1f, .8f}, .b = {.8f, .1f, .8f}, .radius = .08f}};
            const gpu::VolumeSolid logs[]{{.a = {-1, .3f, .8f}, .b = {-.4f, .3f, .8f}, .radius = .06f, .burn = 2}, {.a = {.4f, .3f, .8f}, .b = {1, .3f, .8f}, .radius = .06f, .burn = 2}};
            std::vector<gpu::Volume> fires(frame < GROWS ? 1 : 2);
            for (std::size_t i = 0; i < fires.size(); ++i) {
                auto& f = fires[i];
                f.id = i + 1, f.lower = {i ? .3f : -1.1f, 0, .4f}, f.upper = {i ? 1.1f : -.3f, 1.6f, 1.2f};
                f.sources = {&sources[i], 1}, f.solids = {&logs[i], 1};
                f.pattern = {.texels = vents, .width = 64, .height = 64};
                f.smoke.density = 1, f.steady = true;
            }
            if (scene.fire)
                pipeline.setVolumes(fires, 1 / 60.);
            gpu::Lighting l;
            l.direction = glm::normalize(glm::vec3(.45f, .62f, .35f));
            l.radiance = {3.4f, 3.1f, 2.7f}, l.ambient = glm::vec3(0), l.clear = {.42f, .48f, .58f, 1};
            gpu::Effects e;
            e.extent = 40, e.indirect = e.bounceRadius = 0, e.samples = 1;
            e.reflections = scene.mirror ? 1.f : 0.f;
            if (scene.bounce)
                e.indirect = 1, e.bounceRadius = 1.5f, e.diffuseLight = gpu::DiffuseLight::enhanced;
            if (scene.contact) {
                e.diffuseLight = gpu::DiffuseLight::probes, e.ambientOcclusion = {.enabled = true, .quality = gpu::OcclusionQuality::traced};
                e.lightPoints = frame < GROWS ? gpu::LightPoints::automatic : gpu::LightPoints::everyPixel;
            }
            if (scene.haze)
                e.ambientOcclusion.enabled = true, e.fog.extinction = .05f;
            if (scene.narrow) // The shade then has buffers of the size of the view.
                e.lightPoints = gpu::LightPoints::everyPixel;
            if (scene.sky()) {
                const bool other = scene.once ? frame == GROWS : frame >= GROWS;
                auto& sky = e.openSky;
                sky.tier = scene.tier && other ? render::SkyTier::medium : render::SkyTier::low;
                sky.clouds.cover = .4f, sky.highClouds.cirrus = .3f;
                sky.time = frame / 60.;
                l.radiance = {}, l.exposure = .35f;
                if (scene.tier || (scene.dark && other)) // The milky way has a picture of its own.
                    sky.sun = {.3f, -.9f, .3f}, sky.moon = {-.3f, -.9f, .3f}, sky.clouds.cover = .2f, l.exposure = 4096;
                e.fog.extinction = .004f;
                if (scene.storm && other) {
                    e.weather = {.temperature = 12, .precipitation = 12, .wind = {4, 0}, .seconds = 20 + frame / 60.};
                    e.groundWater = {.wetness = 1, .puddles = .6f};
                    sky.clouds.storms[0] = {.x = 0, .z = -6000, .radius = 4000, .flashes = 30};
                    if (const auto all = render::flashes(render::skyStorm(sky, 0), 0, 3600); !all.empty())
                        sky.time = all[0].start + .06 + (frame - GROWS) / 60.;
                }
            }
            if (scene.all) {
                e.ambientOcclusion.enabled = e.contactShadows.enabled = true;
                e.rayShadows.enabled = true;
                e.exposure = {.mode = gpu::ExposureMode::automatic, .seconds = 1 / 60.f};
                e.fog.extinction = .02f;
                e.finish.bloom = .3f, e.finish.bloomFilter = gpu::BloomFilter::pyramid, e.finish.defocus = 6, e.finish.focusDistance = 2.5f;
            }
            if (scene.all && (frame == 0 || frame == GROWS)) { // One more letter of a font.
                const unsigned at = frame ? 32 : 0;
                letters->writes.push_back({at, at, 16, 16});
                for (unsigned y = 0; y < 16; ++y)
                    for (unsigned x = 0; x < 16; ++x)
                        letters->coverage[(at + y) * 256 + at + x] = std::uint8_t(x * 16);
                const render::GlyphQuad quads[]{{{0, 0, 16, 16}, {0, 0, .0625f, .0625f}}, {{20, 0, 36, 16}, {.125f, .125f, .1875f, .1875f}}};
                pipeline.setHud(gpu::Hud().glyphs(letters, quads, {8, 8}));
            }
            const bool larger = (scene.resizeFsr && frame >= GROWS) || scene.contact || (scene.wide && (scene.once ? frame == GROWS : frame >= GROWS)), smaller = frame <= GROWS && frame > GROWS - scene.narrow;
            const unsigned across = larger ? WIDE * 3 / 2 : smaller ? WIDE / 2 : WIDE, down = larger ? HIGH * 3 / 2 : smaller ? HIGH / 2 : HIGH;
            if (scene.sized())
                attempt([&] { pipeline.resize(across, down); });
            const glm::vec3 eye(.8f, 1.5f, 4), aim(0, .8f, 0);
            render::ViewInput view{.camera = {eye, glm::normalize(aim - eye), 1.f, float(WIDE) / HIGH, .05f, 200}, .width = across, .height = down,
                                   .time = float(frame) / 60, .sampling = render::Sampling::temporal};
            // Every FSR run, including the control, makes the same off -> Quality
            // recovery. A draw between requests prevents their coalescing. A failed
            // optional graph is latched until this explicit retry boundary.
            if(scene.fsr) {
                const auto set=[&](gpu::UpscaleMode mode) {
                    const gpu::Upscale request{.mode=mode,.technique=scene.temporalFsr && frame>=GROWS ? gpu::UpscaleTechnique::temporal : gpu::UpscaleTechnique::fsr};
                    if(scene.target) pipeline.setUpscale(0,request); else pipeline.setUpscale(request);
                };
                if((scene.enableFsr || scene.temporalFsr) && frame==GROWS) set(gpu::UpscaleMode::quality);
                if(frame==moment+scene.lost) set(gpu::UpscaleMode::off);
                if(frame==moment+scene.lost+1) set(gpu::UpscaleMode::quality);
            }
            // A target without memory for its finer history draws the stock resolve until the targets are set again.
            if (scene.target && !scene.fsr && frame == moment + AFTER - 1 && (way == Way::anew || !pipeline.temporalState().historyBytes))
                attempt([&] { // The same list alone changes nothing.
                    again = true;
                    pipeline.setTargets({});
                    pipeline.setTargets({&screen, 1});
                });
            // The last picture shows what is there and not how it came. Shade and fog go on from the last picture that was drawn
            // when a frame is lost, so nothing begins again after one, except under a sky.
            view.cut = frame == 0 || frame == moment + AFTER || (scene.fsr && (frame == moment + scene.lost || frame == moment + scene.lost + 1)) || (scene.sky() && way == Way::given && frame == moment + scene.lost);
            // A wireframe is refused before the renderer records anything.
            place.scene().materials[0].wireframe = now && way == Way::given && (opens ? refuse : then) == 0;
            e.lastPass = now && way == Way::panel ? &panel : nullptr;
            if (scene.beside)
                attempt([&] { pipeline.renderTo(0, view, l, e, place.policy()); });
            Card::asked = 0, Card::refuse = way != Way::refused ? Card::NEVER : opens ? refuse : then, Card::open = now;
            // The processor builds the programs of a picture as it draws the first one,
            // and a change of the scene samples waits until that picture is there.
            const int patience=softwareCard ? 30 : 5;
            const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(patience);
            unsigned polls=0;
            for(;;) {
                gpu::FrameStats::Totals submitted{};
                attempt([&] {
                    if(scene.target) pipeline.renderTo(0,view,l,e,place.policy(),&submitted);
                    else pipeline.draw(view,l,e,place.policy(),nullptr,&submitted);
                });
                const auto status=scene.target ? pipeline.upscaleState(0) : pipeline.upscaleState();
                // The logical frame has only one allocation-refusal scope. A
                // pending fence may delay its first allocation, so keep its
                // original ordinal armed until the first allocation attempt.
                // Once that draw runs, retries never reopen or reset the scope.
                if(Card::asked || !text.empty() || submitted.views || !status.preparing) Card::open=false;
                if(scene.fsr) {
                    if(now && status.reason==gpu::UpscaleReason::memoryRefused) {
                        upscaleMiss=status; state="memory refused: "+status.detail;
                    }
                    upscaleFinal=status;
                    const auto memory=pipeline.memory();
                    if(!memory.tracked || memory.bytes > (1ull<<30)) text="FSR refusal fixture exceeded 1 GiB";
                }
                const bool frameHeld=!status.preparing && status.heldLastPicture;
                if(!scene.fsr || !text.empty() || submitted.views==1 || frameHeld || (scene.hasty && frame==moment+scene.lost)) break;
                if(++polls>=unsigned(patience)*500 || std::chrono::steady_clock::now()>=deadline) {
                    text="FSR logical frame did not finish preparation within "+std::to_string(patience)+" seconds: "+status.detail; break;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
                // Same time, camera, cut and authored contents. No Stage update,
                // sync, resize, setter or renewed fault accompanies this retry.
            }
            Card::open = false;
            if(scene.temporalFsr && frame==GROWS-1 && text.empty()) {
                const auto memory=pipeline.memory();
                // Impl keeps historyPair(16) as noDetail even when stock history is
                // released. The ledger counts each committed buffer's 64 KiB allocation.
                const auto dummy=std::ranges::find_if(memory.uses,[](const auto& use) { return use.name=="Temporal detail"; });
                const bool dummyPair=dummy!=memory.uses.end() && dummy->kind==render::MemoryKind::buffer &&
                    dummy->count==2 && dummy->bytes==2ull*D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT;
                if(upscaleFinal.active!=gpu::UpscaleActive::fsr31 || !dummyPair ||
                   std::ranges::any_of(memory.uses,[](const auto& use) {
                       return use.name=="Upscale fallback history" || use.name=="Picture history"; // The window's own pair.
                   })) text="Temporal-refusal setup did not establish FSR and release stock histories";
            }
            if (text.empty() && (scene.traced || (scene.bounce && !scene.contact)) && !pipeline.tracing() && pipeline.diffuseLight() != gpu::DiffuseTechnique::rayTraced)
                text = "No rays draw here";
            if (text.empty() && scene.contact && (!pipeline.occlusionTraced() || pipeline.lightPoints().occlusion != (frame < GROWS)))
                text = "Contact is not traced here";
            if (text.empty() && scene.target && !scene.fsr && frame == moment + AFTER && !pipeline.temporalState().historyBytes)
                text = "The target has no finer history after it was set again";
            if (scene.target)
                attempt([&] { pipeline.present(gpu::Hud().target(0, {0, 0, WIDE, HIGH})); });
            if (scene.sky() && (frame == 0 || (frame == 1 && moment == 0 && Card::programs == 0)))
                came = Card::wait(programs);
            place.scene().materials[0].wireframe = false;
            if (opens)
                asked = Card::asked, names = Card::names();
            else if (now)
                (void)Card::names();
            said.push_back(text);
            text.clear();
            auto* const picture = frame + 1 == moment ? &before : now && moment && !scene.sized() ? &held : frame == moment + scene.lost ? &next : frame == moment + AFTER ? &last : nullptr;
            if (picture && (now || said.back().empty()))
                attempt([&] {
                    const auto file = out / "picture.png";
                    pipeline.capture(file);
                    std::ifstream in(file, std::ios::binary);
                    picture->assign(std::istreambuf_iterator<char>(in), {});
                });
            if (!text.empty())
                said.back() = text;
        }
        for (const auto& why : {std::string(pipeline.volumeState().reason), pipeline.virtualGeometry().reason, pipeline.occlusionCulling().reason, std::string(pipeline.openSkyState().reason),
                                std::string(pipeline.rayShadows().drawn ? "" : pipeline.rayShadows().reason)})
            if (why.contains("memory"))
                state += (state.empty() ? "" : ", ") + why;
        // Pieces for what a frame loads stay for many frames. How many there are says how far the graphics card was behind.
        for (const auto memory = pipeline.memory(); const auto& use : memory.uses)
            if (use.name != "What a frame loads")
                sizes[std::string(use.name)] += use.bytes;
        adapter = pipeline.adapter();
    }
    std::string adapter;
};

// How many pixels of two pictures differ, and by how many steps of 255 at most.
struct Difference {
    int pixels = 0, steps = 0;
};
constexpr Difference difference(std::span<const std::uint8_t> a, std::span<const std::uint8_t> b) {
    if (a.size() != b.size() || a.empty())
        return {INT_MAX, 255};
    Difference all;
    for (std::size_t at = 0; at < a.size(); at += 4) {
        int steps = 0;
        for (std::size_t i = at; i < at + 4; ++i)
            steps = (std::max)(steps, a[i] > b[i] ? a[i] - b[i] : b[i] - a[i]);
        all.pixels += steps != 0, all.steps = (std::max)(all.steps, steps);
    }
    return all;
}
// For the frame after a refusal under an open sky, and no other. In 12 of 804 runs one or two of its pixels were one step
// of 255 away. The cause is not known. Whatever a refusal really loses shows in more pixels or in larger steps.
constexpr bool rounding(const Difference& all) { return all.pixels <= 8 && all.steps <= 1; }
constexpr bool allows(int pixels, int step) {
    std::array<std::uint8_t, 40> a{}, b{};
    for (int i = 0; i < pixels; ++i)
        b[std::size_t(i) * 4 + 1] = std::uint8_t(step);
    return rounding(difference(a, b)) && rounding(difference(b, a));
}
static_assert(allows(0, 0) && allows(8, 1) && !allows(9, 1) && !allows(1, 2));

Difference difference(const std::vector<char>& a, const std::vector<char>& b, const fs::path& out) {
    const auto pixels = [&](const std::vector<char>& png) {
        const auto file = out / "compared.png";
        std::ofstream(file, std::ios::binary).write(png.data(), std::streamsize(png.size()));
        return upscale_host::readPngRgba(file);
    };
    return a.empty() || b.empty() ? Difference{INT_MAX, 255} : difference(pixels(a), pixels(b));
}
// The first use of graphics memory with another size, or nothing.
std::string unlike(const std::map<std::string, std::uint64_t>& a, const std::map<std::string, std::uint64_t>& b) {
    auto all = a;
    all.insert(b.begin(), b.end());
    for (const auto& [name, bytes] : all) {
        const auto of = [&](const auto& sizes) { return sizes.contains(name) ? sizes.at(name) : 0; };
        if (of(a) != of(b))
            return name + " " + std::to_string(of(a)) + " instead of " + std::to_string(of(b));
    }
    return {};
}
} // namespace

int main(int argc, char** argv) try {
    std::vector<std::string_view> args(argv + 1, argv + argc);
    const bool debug = std::erase(args, "--debug") > 0, shaders = std::erase(args, "--debug-shaders") > 0, tell = std::erase(args, "--tell") > 0;
    softwareCard = std::erase(args, "--software") > 0;
    std::string_view only;
    if (const auto at = std::ranges::find(args, "--only"); at != args.end() && at + 1 != args.end())
        only = *(at + 1), args.erase(at, at + 2);
    if (args.size() != 1 || args[0].starts_with("--"))
        throw std::runtime_error("Usage: kit-check-refusals <new folder> [--debug] [--debug-shaders] [--software] [--only <scene>] [--tell]");
    const fs::path out(args[0]), root = fs::absolute(argv[0]).parent_path();
    if (!fs::create_directories(out))
        throw std::runtime_error("Choose a fresh folder");
#ifdef RAYSYNAPSE_UPSCALE_TESTING
    if (only.starts_with("vendor-"))
        return vendorRefusals(root, out, only, debug, shaders, softwareCard);
#endif
    int bad = 0, runs = 0;
    std::string adapter;
    for (const auto& scene : scenes) {
        if (!only.empty() && only != scene.name)
            continue;
        if (scene.sky() && Run::programs == INT_MAX) {
            Run::programs = Run(root, out, scene, GROWS, Run::Way::plain, Card::NEVER, Card::NEVER, debug, shaders).came;
            if (!Run::programs)
                throw std::runtime_error("No clouds come");
        }
        for (const int moment : {0, 1, 2, GROWS}) { // A history gets its memory in the second frame, and clouds come in the third.
            if (moment < scene.from || moment > scene.until || (moment == 2 && !scene.sky()))
                continue;
            const std::string where = std::string(scene.name) + (moment > 2 ? " while it grows" : moment > 1 ? " with the first clouds" : moment ? " in the second frame" : " at the start");
            const auto play = [&](Run::Way way, int refuse = Card::NEVER, int other = Card::NEVER) { return Run(root, out, scene, moment, way, refuse, other, debug, shaders); };
            const Run plain = play(Run::Way::plain);
            for (const auto& text : plain.said)
                if (!text.empty())
                    throw std::runtime_error(where + ", without a refusal: " + text);
            const auto expectedUpscale=scene.temporalFsr ? gpu::UpscaleActive::temporal : gpu::UpscaleActive::fsr31;
            if(scene.fsr && plain.upscaleFinal.active != expectedUpscale)
                throw std::runtime_error(where+": the control drew technique "+std::to_string(int(plain.upscaleFinal.active))+", reason "+std::to_string(int(plain.upscaleFinal.reason))+": "+std::string(plain.upscaleFinal.detail));
            if(scene.fsr && std::ranges::none_of(plain.names,[&](const auto& name){return name.starts_with(scene.temporalFsr ? "Upscale fallback history" : "FSR ");}))
                {
                std::string asked;
                for(const auto& name : plain.names) asked+=(asked.empty() ? "" : ", ")+name;
                throw std::runtime_error(where+": no upscaling allocation was observed at its preparation boundary, only: "+asked);
            }
            if(scene.temporalFsr && (std::ranges::count(plain.names,std::string("Upscale fallback history"))!=2 ||
                                    std::ranges::count(plain.names,std::string("Temporal detail"))!=2))
                throw std::runtime_error(where+": fresh temporal fallback did not allocate both colour and detail pairs");
            // Runs that give the same frames up, whatever was missing there. Bit 0 is the first of them.
            struct Control {
                Run given, late;
            };
            std::map<int, Control> controls;
            std::optional<Run> anew;
            const auto control = [&](int up) -> const Control& {
                const int a = up & 1 ? 0 : Card::NEVER, b = up & 2 ? 0 : Card::NEVER;
                const auto at = controls.find(up);
                if (at != controls.end())
                    return at->second;
                auto given = play(Run::Way::given, a, b);
                for (int k = 0; k < scene.lost; ++k)
                    if (given.said[std::size_t(moment + k)].empty() == bool(up >> k & 1))
                        throw std::runtime_error(where + ": the frame to compare with was not given up");
                // Under a sky a lost frame may have asked for the clouds first, and it has seen where the rain falls.
                auto late = !scene.sky() ? given : moment ? play(Run::Way::refused, a, b) : play(Run::Way::panel);
                return controls.emplace(up, Control{std::move(given), std::move(late)}).first->second;
            };
            adapter = plain.adapter;
            std::cout << where << ": asks for " << plain.asked << " pieces\n";
            for (int i = 0; i <= plain.asked + !scene.target; ++i) { // A view in a target has no panel.
                const bool all = i == plain.asked, panel = i > plain.asked;
                const Run run = panel ? play(Run::Way::panel) : all ? play(Run::Way::refused, Card::ALL, Card::ALL) : play(Run::Way::refused, i, (std::max)(0, plain.asked - 1 - i));
                ++runs;
                const auto& now = run.said[std::size_t(moment)];
                int up = 0; // The frames that threw.
                for (int k = 0; k < scene.lost; ++k)
                    up |= !run.said[std::size_t(moment + k)].empty() << k;
                const bool draws = !up || scene.beside;
                // The gas starts again after a frame that did not draw, and the light of a sky is a frame behind.
                bool apart = false;
                // The renderer frees what it can and asks again. A request that then succeeds does not count as refused.
                const bool given = !all && now.empty() && run.upscaleMiss.reason == gpu::UpscaleReason::none && run.asked > plain.asked;
                const auto same = [&](std::vector<char> Run::* picture, bool begins, bool mayRound = false) {
                    const auto like = [&](const Run& other) {
                        return run.*picture == other.*picture || (mayRound && rounding(difference(run.*picture, other.*picture, out)) && (apart = true));
                    };
                    if (run.again && !anew)
                        anew.emplace(play(Run::Way::anew));
                    return like(run.again ? *anew : draws || !begins ? plain : control(up).given) || (!draws && begins && like(control(up).late));
                };
                const std::string what = panel ? Panel::TEXT : all ? "everything" : plain.names[std::size_t(i)];
                std::vector<std::string> wrong;
                const auto after = run.said.begin() + moment + scene.lost;
                const auto lost = std::count_if(after, run.said.end(), [](const auto& s) { return !s.empty(); });
                if (lost)
                    wrong.push_back(std::to_string(lost) + " of the next ten frames do not draw, first: " + *std::find_if(after, run.said.end(), [](const auto& s) { return !s.empty(); }));
                if(scene.fsr) {
                    const bool optional=what.starts_with("FSR ") || what.starts_with("Upscale ") || what=="Temporal detail";
                    if(optional && !given) {
                        if(!now.empty()) wrong.push_back("optional upscaling refusal escaped into the game");
                        if(run.upscaleMiss.reason!=gpu::UpscaleReason::memoryRefused || !run.upscaleMiss.detail.contains(what))
                            wrong.push_back("upscaleState does not name its refused allocation");
                        const auto active=run.upscaleMiss.active;
                        if(active!=gpu::UpscaleActive::temporal && active!=gpu::UpscaleActive::stock && active!=gpu::UpscaleActive::single && !run.upscaleMiss.heldLastPicture)
                            wrong.push_back("upscaling refusal has no fallback or held picture");
                    }
                    if(run.upscaleFinal.active!=expectedUpscale) wrong.push_back("FSR did not recover after off then Quality");
                    if(run.upscaleFinal.gpuBytes!=plain.upscaleFinal.gpuBytes || run.sizes!=plain.sizes)
                        wrong.push_back("refused graph left GPU memory or a noted size behind: "+unlike(run.sizes,plain.sizes));
                    if(!lost && run.last!=plain.last) wrong.push_back("FSR recovery differs after the same reset");
                }
                if (!now.empty() && !all && !now.contains(what))
                    wrong.push_back("does not name what it missed");
                if (up == (1 << scene.lost) - 1 && !scene.sized() && run.held != run.before) // Another size has nothing to keep.
                    wrong.push_back("the window does not keep the last picture");
                if (!lost && run.state.empty() && !same(&Run::last, scene.fire || scene.sky()))
                    wrong.push_back("still another picture after ten frames");
                else if (!lost && run.state.empty() && !run.again && !(scene.all && moment < GROWS) && !same(&Run::next, true, scene.sky())) // There trees and clusters come a frame apart.
                    wrong.push_back("another picture in the next frame");
                // Shade and fog could tear in the same way in the run to compare with. So the picture also stays near that of a run
                // that lost nothing. Edges differ, because the history of the picture begins again: 21,454 pixels where four bodies
                // come, and 4,883 before. A fog history that was made wrong on purpose changed 31,712.
                if (const int differing = scene.haze && !lost ? difference(run.next, plain.next, out).pixels : 0; differing > 25'000)
                    wrong.push_back("in the next frame " + std::to_string(differing) + " pixels differ from a run that lost nothing");
                std::cout << "  " << what << ": " << (now.empty() ? run.state.empty() ? "draws" : "draws, " + run.state : now)
                          << (given ? ", with memory at the second request" : "") << (run.again ? ", stock resolve until the targets are set again" : "")
                          << (apart ? ", a few pixels one step apart" : "");
                for (const auto& each : wrong)
                    std::cout << " | " << each;
                std::cout << std::endl;
                bad += !wrong.empty();
            }
        }
    }
    std::cout << "refusals " << runs << " runs, " << bad << " wrong, " << adapter << '\n';
    return bad && !tell;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
