// SPDX-License-Identifier: MIT
// A graphics card without free memory. The driver's answer is replaced here, so the card itself needs no load. Ordinary
// memory, which holds what a frame uploads and reads back, stays there. Every optional feature has to ask once, rest,
// and ask again after the pause or a scene edit, while the game keeps drawing.
#include "cluster-panel.hpp"
#include "../clusters.hpp"
#include "../contact-shadows.hpp"
#include "../passes/rays.hpp"
#include "../passes/visibility.hpp"
#include <atomic>
#include <chrono>
#include <cstdio>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#ifdef ENGINE_VULKAN_MEMORY
#include <vulkan/vulkan.h>
#else
#include <d3d12.h>
#include <dxgi1_6.h>
#endif

namespace {
// `plain` spares the memory of acceleration structures, so that only what reads them is short. `room` lets every
// allocation pass and says that nothing is free, on Direct3D 12.
enum class Full { no, plain, all, room };
std::atomic<Full> full = Full::no;
std::atomic<unsigned> refusals = 0;
std::string step; // Names the place when the renderer throws.
std::atomic<std::uint64_t> taken = 0; // Bytes of graphics memory that the renderer holds now.
} // namespace

#ifdef ENGINE_VULKAN_MEMORY
// The renderer is a static library, so its calls arrive here before the loader.
static VkPhysicalDeviceMemoryProperties kinds{};
static std::map<VkDeviceMemory, VkDeviceSize> sizes;
static std::mutex guard;
extern "C" VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceMemoryProperties(VkPhysicalDevice physical,
                                                                          VkPhysicalDeviceMemoryProperties* found) {
    static const auto loader = reinterpret_cast<PFN_vkGetPhysicalDeviceMemoryProperties>(
        reinterpret_cast<void*>(GetProcAddress(GetModuleHandleA("vulkan-1.dll"), "vkGetPhysicalDeviceMemoryProperties")));
    loader(physical, found);
    kinds = *found;
}
extern "C" VKAPI_ATTR VkResult VKAPI_CALL vkAllocateMemory(VkDevice device, const VkMemoryAllocateInfo* info,
                                                           const VkAllocationCallbacks* callbacks, VkDeviceMemory* memory) {
    bool traced = false;
    for (auto* next = static_cast<const VkBaseInStructure*>(info->pNext); next; next = next->pNext)
        traced |= next->sType == VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO;
    const bool graphics = kinds.memoryTypes[info->memoryTypeIndex].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
    if (graphics && (full == Full::all || (full == Full::plain && !traced)))
        return ++refusals, VK_ERROR_OUT_OF_DEVICE_MEMORY;
    static const auto driver = reinterpret_cast<PFN_vkAllocateMemory>(vkGetDeviceProcAddr(device, "vkAllocateMemory"));
    const auto result = driver(device, info, callbacks, memory);
    if (graphics && result == VK_SUCCESS) {
        const std::scoped_lock lock(guard);
        sizes[*memory] = info->allocationSize, taken += info->allocationSize;
    }
    return result;
}
extern "C" VKAPI_ATTR void VKAPI_CALL vkFreeMemory(VkDevice device, VkDeviceMemory memory, const VkAllocationCallbacks* callbacks) {
    static const auto driver = reinterpret_cast<PFN_vkFreeMemory>(vkGetDeviceProcAddr(device, "vkFreeMemory"));
    {
        const std::scoped_lock lock(guard);
        if (const auto found = sizes.extract(memory))
            taken -= found.mapped();
    }
    driver(device, memory, callbacks);
}
#endif

namespace {
namespace gpu = engine::gpu;
namespace render = engine::render;
constexpr unsigned pause = gpu::passes::visibility::MemoryWait::pause;

void require(bool ok, const std::string& message) {
    if (!ok)
        throw std::runtime_error(message);
}

#ifdef ENGINE_VULKAN_MEMORY
void intercept() {}
#else
using Create = HRESULT(STDMETHODCALLTYPE*)(ID3D12Device*, const D3D12_HEAP_PROPERTIES*, D3D12_HEAP_FLAGS, const D3D12_RESOURCE_DESC*,
                                           D3D12_RESOURCE_STATES, const D3D12_CLEAR_VALUE*, REFIID, void**);
Create driver = nullptr;
// Goes with the resource that it lies in, once nothing holds on to that.
struct Watch final : IUnknown {
    explicit Watch(std::uint64_t size) : bytes(size) { taken += bytes; }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID type, void** result) override {
        *result = type == __uuidof(IUnknown) ? this : nullptr;
        return *result ? (AddRef(), S_OK) : E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++users; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG left = --users;
        if (!left)
            taken -= bytes, delete this;
        return left;
    }
    std::uint64_t bytes;
    std::atomic<ULONG> users = 1;
};
constexpr GUID watched{0x6f1d3b52, 0x2c0e, 0x4d7a, {0x9b, 0x41, 0x5e, 0x0c, 0x77, 0x21, 0xd8, 0x36}};
HRESULT STDMETHODCALLTYPE create(ID3D12Device* device, const D3D12_HEAP_PROPERTIES* heap, D3D12_HEAP_FLAGS flags,
                                 const D3D12_RESOURCE_DESC* desc, D3D12_RESOURCE_STATES state, const D3D12_CLEAR_VALUE* clear,
                                 REFIID type, void** result) {
    if ((full == Full::all || full == Full::plain) && heap->Type == D3D12_HEAP_TYPE_DEFAULT)
        return ++refusals, E_OUTOFMEMORY;
    const auto made = driver(device, heap, flags, desc, state, clear, type, result);
    if (SUCCEEDED(made) && result && *result && heap->Type == D3D12_HEAP_TYPE_DEFAULT) {
        auto* const watch = new Watch(device->GetResourceAllocationInfo(0, 1, desc).SizeInBytes);
        static_cast<ID3D12Object*>(*result)->SetPrivateDataInterface(watched, watch);
        watch->Release();
    }
    return made;
}
using Query = HRESULT(STDMETHODCALLTYPE*)(IDXGIAdapter3*, UINT, DXGI_MEMORY_SEGMENT_GROUP, DXGI_QUERY_VIDEO_MEMORY_INFO*);
Query budget = nullptr;
HRESULT STDMETHODCALLTYPE query(IDXGIAdapter3* adapter, UINT node, DXGI_MEMORY_SEGMENT_GROUP group, DXGI_QUERY_VIDEO_MEMORY_INFO* info) {
    const auto result = budget(adapter, node, group, info);
    if (full == Full::room && SUCCEEDED(result) && group == DXGI_MEMORY_SEGMENT_GROUP_LOCAL)
        ++refusals, info->Budget = info->CurrentUsage;
    return result;
}
template<class Function> Function replace(void* object, unsigned index, Function with) {
    auto** const slot = *reinterpret_cast<void***>(object) + index;
    DWORD before = 0;
    require(VirtualProtect(slot, sizeof(*slot), PAGE_READWRITE, &before), "Cannot replace the driver's answer");
    const auto old = reinterpret_cast<Function>(std::exchange(*slot, reinterpret_cast<void*>(with)));
    VirtualProtect(slot, sizeof(*slot), before, &before);
    return old;
}
// All devices of an adapter share one table of functions. This process alone sees the change.
void intercept() {
    IDXGIFactory6* factory = nullptr;
    IDXGIAdapter3* adapter = nullptr;
    ID3D12Device* device = nullptr;
    require(SUCCEEDED(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory))) &&
                SUCCEEDED(factory->EnumAdapterByGpuPreference(0, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(&adapter))) &&
                SUCCEEDED(D3D12CreateDevice(adapter, D3D_FEATURE_LEVEL_12_0, IID_PPV_ARGS(&device))),
            "Cannot open the hardware adapter");
    driver = replace(device, 27, &create); // ID3D12Device::CreateCommittedResource
    budget = replace(adapter, 14, &query); // IDXGIAdapter3::QueryVideoMemoryInfo
}
#endif

// `draw` draws one view with the feature on and says why it is missing, or nothing when it draws. The program is warm
// without the feature. `edit` changes the scene.
template <class Draw, class Edit>
void starve(const char* name, Full level, std::string_view reason, const Draw& draw, const Edit& edit) {
    unsigned views = 0, asked = 0, last = 0;
    std::string wrong; // The first other reason. How often it asks comes first.
    const auto view = [&](bool may) {
        const unsigned before = refusals;
        step = std::string(name) + ", view " + std::to_string(views);
        const std::string why = draw();
        ++views;
        if (refusals != before) {
            require(may, std::string(name) + " asked again after " + std::to_string(views - last) + " views");
            ++asked, last = views;
        }
        if (why != reason && wrong.empty())
            wrong = why.empty() ? "nothing" : why;
        return refusals != before;
    };
    full = level;
    // The trees may take some views before anything needs the rest.
    while (!view(true))
        require(views < 16, std::string(name) + " never asked for memory");
    for (unsigned i = 1; i <= 2 * pause; ++i)
        require(view(i % pause == 0) == (i % pause == 0), std::string(name) + " did not ask after the pause");
    for (unsigned i = 0; i < 10; ++i)
        view(false);
    step = std::string(name) + ", an edit";
    edit();
    require(view(true), std::string(name) + " did not ask after an edit");
    view(false);
    require(wrong.empty(), std::string(name) + " says \"" + wrong + "\" on a full card");
    full = Full::no;
    step = std::string(name) + ", the return";
    edit();
    std::string why;
    for (unsigned i = 0; i < 16; ++i)
        if (why = draw(); why.empty())
            break;
    require(why.empty(), std::string(name) + " did not return: " + why);
    std::printf("%s: %u views on a full card, %u asked for memory, back after an edit\n", name, views, asked);
}

void clusters(const gpu::Config& config) {
    auto scene = gpu::test::receiverAndBlocker();
    scene.nodes.resize(1);
    scene.draws.resize(1);
    scene.materials = {{.name = "panel", .base = glm::vec4(1), .unlit = true}};
    scene.updateWorld();
    gpu::Pipeline pipeline(scene, config,
                           {.shadowResolution = 128,
                            .photometric = true,
                            .shadowPages = 1,
                            .pageSize = 256,
                            .virtualGeometry = 8,
                            .occlusionCulling = false,
                            .sunCache = false});
    pipeline.setSunCascades(1, 5);
    const auto draw = [&](float error) -> std::string {
        pipeline.draw(gpu::test::camera(config), {.clear = {0, 0, 0, 1}}, {.feedback = 0, .reflections = 0}, gpu::test::PanelCut{.error = error});
        const auto g = pipeline.virtualGeometry();
        return g.technique == gpu::GeometryTechnique::clusters && g.draws ? std::string() : g.reason;
    };
    for (unsigned i = 0; i < 4; ++i)
        (void)draw(0);
    // The model arrives during play, so that its clusters are all that is short.
    scene.clusters.meshes = {gpu::test::clusterPanel()};
    scene.clusters.draws = {0};
    starve("Clusters", Full::all, gpu::clusters::SHORT, [&] { return draw(1); }, [&] {
        const render::SceneEdit::Range panel{0, 1};
        pipeline.edit({.draws = {&panel, 1}});
    });
}

// A fine tile behind nothing. The view that the card refuses has to say so itself, not only the views after it.
void culling(const gpu::Config& config) {
    auto scene = gpu::test::receiverAndBlocker();
    constexpr unsigned copies = gpu::hidden::LEAST;
    scene.draws[1].firstIndex = unsigned(scene.indices.size());
    scene.draws[1].indexCount = 6 * copies;
    for (unsigned i = 0; i < copies; ++i)
        scene.indices.insert(scene.indices.end(), {0, 1, 2, 0, 2, 3});
    gpu::Pipeline pipeline(scene, config,
                           {.shadowResolution = 128,
                            .photometric = true,
                            .shadowPages = 1,
                            .pageSize = 256,
                            .virtualGeometry = 0,
                            .occlusionCulling = true,
                            .sunCache = false});
    pipeline.setSunCascades(1, 5);
    const auto draw = [&] {
        pipeline.draw(gpu::test::camera(config), {.clear = {0, 0, 0, 1}}, {.feedback = 0, .reflections = 0});
        return pipeline.occlusionCulling().reason;
    };
    scene.nodes[1].visible = false;
    for (unsigned i = 0; i < 4; ++i)
        (void)draw();
    scene.nodes[1].visible = true;
    starve("Occlusion culling", Full::all, gpu::passes::visibility::MemoryWait::noMemory, draw, [&] {
        const render::SceneEdit::Range tile{1, 1};
        pipeline.edit({.draws = {&tile, 1}});
    });
}

struct Casters : render::ScenePolicy {
    void configure(unsigned id, const render::Material&, render::DrawStyle& style) const {
        style.castsShadow = id == 1;
        style.moves = id == 1;
    }
};
void rays(const gpu::Config& config, const char* name, bool cutout, Full level) {
    auto scene = gpu::test::receiverAndBlocker();
    if (cutout) {
        scene.textures = {{"coverage", 2, 1, 1, render::Format::srgb8, {255, 255, 255, 255, 255, 255, 255, 0}}};
        scene.materials[1].cutoff = .5f;
        scene.materials[1].albedo = 0;
    }
    gpu::Pipeline pipeline(scene, config,
                           {.shadowResolution = 128,
                            .photometric = true,
                            .shadowPages = 1,
                            .pageSize = 256,
                            .virtualGeometry = 0,
                            .occlusionCulling = false,
                            .rayShadows = true,
                            .sunCache = false});
    pipeline.setShadowPages(render::shadows::Options::sun(1, 5));
    const auto draw = [&](bool traced) -> std::string {
        gpu::Effects effects{.extent = 3, .indirect = 0, .reflections = 0};
        effects.rayShadows = {.enabled = traced, .lamps = 0, .rays = 8};
        pipeline.draw(gpu::test::camera(config), {.ambient = glm::vec3(.08f), .direction = {1, .25f, 1}}, effects, Casters{});
        const auto state = pipeline.rayShadows();
        // The trees that the scene still builds are no refusal.
        return state.drawn ? std::string() : std::string(state.reason);
    };
    for (unsigned i = 0; i < 4; ++i)
        (void)draw(false);
    starve(name, level, gpu::passes::rays::noMemory, [&] {
        auto why = draw(true);
        return why == gpu::passes::rays::building && full != Full::no ? std::string(gpu::passes::rays::noMemory) : why;
    }, [&] {
        const render::SceneEdit::Range blocker{1, 1};
        pipeline.edit({.draws = {&blocker, 1}});
    });
}

// The light buffer grows for a large target, while the window has stopped to use an effect that read the old one. The old
// one has to go. It holds the lights and the bounce light as well, so it takes more than what the growth adds.
void growth(const gpu::Config& config) {
    auto scene = gpu::test::receiverAndBlocker();
    gpu::Pipeline pipeline(scene, config,
                           {.shadowResolution = 128,
                            .photometric = true,
                            .shadowPages = 1,
                            .pageSize = 256,
                            .virtualGeometry = 0,
                            .occlusionCulling = false,
                            .contactShadows = true,
                            .sunCache = false});
    pipeline.setSunCascades(1, 5);
    const gpu::RenderTarget feed{1536, 1024};
    pipeline.setTargets({&feed, 1});
    const auto window = gpu::test::camera(config);
    auto large = window;
    large.width = feed.width, large.height = feed.height;
    const gpu::Lighting light{.ambient = glm::vec3(.08f), .direction = {1, .15f, .65f}, .radiance = glm::vec3(4)};
    const auto frames = [&](bool contact, bool target) {
        gpu::Effects effects{.indirect = 0, .reflections = 0};
        effects.contactShadows = {.enabled = contact, .thickness = .015f, .lamps = 0};
        for (unsigned i = 0; i < 8; ++i) {
            if (target)
                pipeline.renderTo(0, large, light, effects);
            pipeline.draw(window, light, target ? gpu::Effects{.indirect = 0, .reflections = 0} : effects);
        }
    };
    step = "Growth, warm";
    frames(false, true), frames(true, false);
    require(pipeline.contactShadows(), "The window has no contact shadows");
    const std::uint64_t before = taken, more = gpu::detail::contactBytes(feed.width, feed.height);
    step = "Growth, a large target";
    frames(true, true);
    const auto added = std::int64_t(taken - before);
    std::printf("Growth of the light buffer: %.2f MB for the target, %.2f MB more in use after it\n", double(more) / 1e6, double(added) / 1e6);
    require(added > 0 && added < std::int64_t(2 * more), "The old light buffer stays after a larger one took its place");
}

// Fog, rain and smoke read the shadow pages and then rest, so no view binds others for them. The pool gets another size, and all
// memory of the old one has to go.
void pagePool(const gpu::Config& config) {
    auto scene = gpu::test::receiverAndBlocker();
    constexpr unsigned pages = 4, side = 1024, smaller = 256;
    gpu::Pipeline pipeline(scene, config,
                           {.shadowResolution = 128,
                            .photometric = true,
                            .shadowPages = pages,
                            .pageSize = side,
                            .virtualGeometry = 0,
                            .occlusionCulling = false,
                            .weather = true,
                            .outputPass = true,
                            .fogTile = 16,
                            .volumes = 1,
                            .volumeCells = 16384,
                            .sunCache = false});
    pipeline.setSunCascades(1, 5);
    const auto view = gpu::test::camera(config);
    const gpu::Lighting light{.ambient = glm::vec3(.08f), .direction = {1, .15f, .65f}, .radiance = glm::vec3(4)};
    const gpu::VolumeSource source{
        .a = {-.18f, -.21f, .6f}, .b = {.18f, -.21f, .6f}, .radius = .2f, .strength = 2, .fuel = 0, .heat = .6f, .soot = 1};
    const gpu::Volume smoke{.id = 3, .lower = {-.4f, -.48f, .2f}, .upper = {.4f, 1.12f, 1}, .sources = std::span(&source, 1), .steady = true};
    const auto frames = [&](bool air) {
        gpu::Effects effects{.extent = 5, .indirect = 0, .reflections = 0};
        if (air) {
            effects.fog = {.extinction = .05f, .distance = 12};
            effects.weather = {.precipitation = 18, .seconds = 2};
        }
        for (unsigned i = 0; i < 8; ++i) {
            pipeline.setVolumes(std::span(&smoke, air), 1. / 60);
            pipeline.draw(view, light, effects);
        }
        const auto drops = pipeline.weatherState().drops, drawn = pipeline.volumeState().drawn;
        require(air ? drops && drawn == 1 : !drops && !drawn,
                "The view has " + std::to_string(drops) + " drops and " + std::to_string(drawn) + " volumes. " + pipeline.weatherState().reason +
                    ' ' + std::string(pipeline.volumeState().reason));
    };
    step = "Shadow pages, fog, rain and smoke";
    frames(true);
    step = "Shadow pages, clear air";
    frames(false);
    const std::uint64_t before = taken, old = 4ull * pages * side * side;
    step = "Shadow pages, a smaller pool";
    pipeline.selectRaster(pipeline.rasterProfile(), 1, 5, smaller);
    frames(false);
    const auto freed = std::int64_t(before - taken);
    std::printf("Pool of shadow pages: %.2f MB before, %.2f MB given back by one with %.2f MB\n", double(old) / 1e6, double(freed) / 1e6,
                4. * pages * smaller * smaller / 1e6);
    require(freed > std::int64_t(old / 2), "The old shadow pages stay after a smaller pool took their place");
}

// An upscaler ends after the bloom pyramid, the exposure and the display have read its picture. All of its memory has to go.
void upscaler(const gpu::Config& config) {
    auto scene = gpu::test::receiverAndBlocker();
    constexpr gpu::Upscale off{gpu::UpscaleMode::off, gpu::UpscaleTechnique::fsr}, on{gpu::UpscaleMode::quality, gpu::UpscaleTechnique::fsr};
    gpu::Pipeline pipeline(scene, config,
                           {.shadowResolution = 128,
                            .photometric = true,
                            .virtualGeometry = 0,
                            .occlusionCulling = false,
                            .outputPass = true,
                            .bloomPyramid = true,
                            .upscale = off});
    auto view = gpu::test::camera(config);
    view.sampling = render::Sampling::temporal;
    const gpu::Lighting light{.ambient = glm::vec3(.08f), .direction = {1, .15f, .65f}, .radiance = glm::vec3(4)};
    gpu::Effects effects{.indirect = 0, .reflections = 0};
    effects.exposure.mode = gpu::ExposureMode::automatic;
    effects.finish.bloom = .4f, effects.finish.bloomFilter = gpu::BloomFilter::pyramid;
    std::uint64_t own = 0; // Of the upscaler, as it reports them.
    const auto frames = [&](bool scaled) {
        pipeline.setUpscale(scaled ? on : off);
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
        for (unsigned drawn = 0; drawn < 8;) {
            gpu::FrameStats::Totals stats{};
            pipeline.draw(view, light, effects, render::ScenePolicy{}, nullptr, &stats);
            const auto state = pipeline.upscaleState();
            if (!state.preparing && stats.views) {
                require(state.active == (scaled ? gpu::UpscaleActive::fsr31 : gpu::UpscaleActive::off), "Another upscaler. " + state.detail);
                own = std::max(own, state.gpuBytes), ++drawn;
                continue;
            }
            require(std::chrono::steady_clock::now() < deadline, "The upscaler does not get ready. " + state.detail);
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
    };
    step = "Upscaler, before it";
    frames(false);
    const std::uint64_t before = taken, picture = std::uint64_t(view.width) * view.height * 8;
    step = "Upscaler, on";
    frames(true);
    const std::uint64_t during = taken;
    step = "Upscaler, after it";
    frames(false);
    const auto left = std::int64_t(taken - before);
    std::printf("Upscaler: %.2f MB more in use with it, %.2f MB reported, %.2f MB left after it. A picture has %.2f MB\n",
                double(std::int64_t(during - before)) / 1e6, double(own) / 1e6, double(left) / 1e6, double(picture) / 1e6);
    require(own && left < std::int64_t(picture), "Something keeps a picture of an upscaler that ended");
}
} // namespace

int main(int argc, char** argv) try {
    const auto config = gpu::test::captureConfig(argc, argv);
    intercept();
    unsigned failed = 0;
    const auto check = [&](const auto& run) { // Each feature has a verdict of its own.
        try {
            run();
        } catch (const std::exception& error) {
            std::printf("FAILED %s. Last step: %s\n", error.what(), step.c_str());
            ++failed;
        }
        full = Full::no;
    };
    check([&] { growth(config); });
    check([&] { pagePool(config); });
    check([&] { upscaler(config); });
    check([&] { clusters(config); });
    check([&] { culling(config); });
    check([&] { rays(config, "Trees of traced shadows", false, Full::all); });
#ifdef ENGINE_VULKAN_MEMORY
    check([&] { rays(config, "Samples of traced shadows", false, Full::plain); });
    check([&] { rays(config, "Cutout masks of traced shadows", true, Full::plain); });
#else
    check([&] { rays(config, "Room for the trees of traced shadows", false, Full::room); });
#endif
    if (failed)
        return 1;
    std::puts("A full card is asked once for each pause");
} catch (const std::exception& error) {
    std::fprintf(stderr, "Memory test failed. %s\n", error.what());
    return 1;
}
