// SPDX-License-Identifier: MIT
// A graphics card without free memory. The driver's answer is replaced here, so the card itself needs no load. Ordinary
// memory, which holds what a frame uploads and reads back, stays there. Every optional feature has to ask once, rest,
// and ask again after the pause or a scene edit, while the game keeps drawing.
#include "cluster-panel.hpp"
#include "../../clusters.hpp"
#include "../../contact-shadows.hpp"
#include "../../passes/rays.hpp"
#include "../../passes/visibility.hpp"
#include <atomic>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#ifdef RAYSYNAPSE_VULKAN_MEMORY
#include <vulkan/vulkan.h>
#else
#include <d3d12.h>
#include <dxgi1_6.h>
#endif

namespace {
// `plain` spares the memory of acceleration structures, so that only what reads them is short. `room` lets every
// allocation pass and says that nothing is free. `soon` lets `spare` more of them pass.
enum class Full { no, plain, all, room, soon };
std::atomic<Full> full = Full::no;
std::atomic<int> spare = 0;
std::atomic<unsigned> refusals = 0;
bool refuses([[maybe_unused]] bool traced = false) {
    const Full now = full;
    if (!(now == Full::all || (now == Full::plain && !traced) || (now == Full::soon && spare-- <= 0)))
        return false;
    return ++refusals, true;
}
std::string step; // Names the place when the renderer throws.
std::atomic<std::uint64_t> taken = 0; // Bytes of graphics memory that the renderer holds now.
} // namespace

#ifdef RAYSYNAPSE_VULKAN_MEMORY
// The renderer is a static library, so its calls arrive here before the loader. Its own entry points serve every device.
template<class Function> static Function exported(const char* name) {
    return reinterpret_cast<Function>(reinterpret_cast<void*>(GetProcAddress(GetModuleHandleA("vulkan-1.dll"), name)));
}
static VkPhysicalDeviceMemoryProperties kinds{};
static std::map<VkDeviceMemory, VkDeviceSize> sizes;
static std::mutex guard;
extern "C" VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceMemoryProperties(VkPhysicalDevice physical,
                                                                          VkPhysicalDeviceMemoryProperties* found) {
    static const auto loader = exported<PFN_vkGetPhysicalDeviceMemoryProperties>("vkGetPhysicalDeviceMemoryProperties");
    loader(physical, found);
    kinds = *found;
}
extern "C" VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceMemoryProperties2(VkPhysicalDevice physical,
                                                                           VkPhysicalDeviceMemoryProperties2* found) {
    static const auto loader = reinterpret_cast<PFN_vkGetPhysicalDeviceMemoryProperties2>(
        reinterpret_cast<void*>(GetProcAddress(GetModuleHandleA("vulkan-1.dll"), "vkGetPhysicalDeviceMemoryProperties2")));
    loader(physical, found);
    for (auto* next = static_cast<VkBaseOutStructure*>(found->pNext); full == Full::room && next; next = next->pNext)
        if (next->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_BUDGET_PROPERTIES_EXT) {
            auto& budget = *reinterpret_cast<VkPhysicalDeviceMemoryBudgetPropertiesEXT*>(next);
            ++refusals;
            for (unsigned i = 0; i < VK_MAX_MEMORY_HEAPS; ++i)
                budget.heapUsage[i] = (std::max)(budget.heapUsage[i], budget.heapBudget[i]);
        }
}
extern "C" VKAPI_ATTR VkResult VKAPI_CALL vkAllocateMemory(VkDevice device, const VkMemoryAllocateInfo* info,
                                                           const VkAllocationCallbacks* callbacks, VkDeviceMemory* memory) {
    bool traced = false;
    for (auto* next = static_cast<const VkBaseInStructure*>(info->pNext); next; next = next->pNext)
        traced |= next->sType == VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO;
    const bool graphics = kinds.memoryTypes[info->memoryTypeIndex].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
    if (graphics && refuses(traced))
        return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    static const auto loader = exported<PFN_vkAllocateMemory>("vkAllocateMemory");
    const auto result = loader(device, info, callbacks, memory);
    if (graphics && result == VK_SUCCESS) {
        const std::scoped_lock lock(guard);
        sizes[*memory] = info->allocationSize, taken += info->allocationSize;
    }
    return result;
}
extern "C" VKAPI_ATTR void VKAPI_CALL vkFreeMemory(VkDevice device, VkDeviceMemory memory, const VkAllocationCallbacks* callbacks) {
    static const auto loader = exported<PFN_vkFreeMemory>("vkFreeMemory");
    {
        const std::scoped_lock lock(guard);
        if (const auto found = sizes.extract(memory))
            taken -= found.mapped();
    }
    loader(device, memory, callbacks);
}
#endif

namespace {
namespace gpu = raysynapse::gpu;
namespace render = raysynapse::render;
constexpr unsigned pause = gpu::passes::visibility::MemoryWait::pause;

void require(bool ok, const std::string& message) {
    if (!ok)
        throw std::runtime_error(message);
}

#ifdef RAYSYNAPSE_VULKAN_MEMORY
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
    if (heap->Type == D3D12_HEAP_TYPE_DEFAULT && refuses())
        return E_OUTOFMEMORY;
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

// A wall of small panels, of which the first ones draw from clusters.
struct Wall : render::ScenePolicy {
    unsigned clustered = 0;
    void configure(unsigned id, const render::Material&, render::DrawStyle& style) const {
        style.clusters = id < clustered ? 0u : render::clusters::NONE;
        style.clusterError = 1;
    }
};
// The card fills up before each buffer in turn: first those that a view needs to draw any clusters, then the longer ones for
// more objects in play. What finds no room draws triangles, and in the end the picture is that of a card with enough memory.
void parts(const gpu::Config& config, const std::filesystem::path& output) {
    constexpr unsigned across = 100, all = across * across, few = 100; // The first lists have room for 4096.
    auto scene = gpu::test::receiverAndBlocker();
    for (auto& v : scene.vertices)
        v.color = {0, 0, 1, 1}; // Clusters have other colours.
    scene.materials = {{.name = "panel", .base = glm::vec4(1), .unlit = true}};
    scene.nodes = std::vector(all, scene.nodes[1]);
    scene.draws = std::vector(all, scene.draws[0]);
    for (unsigned i = 0; i < all; ++i) {
        auto& place = scene.nodes[i].local = glm::mat4(1);
        place[0][0] = place[1][1] = .012f;
        place[3] = {(float(i % across) - 49.5f) * .04f, (float(i / across) - 49.5f) * .028f, 0, 1};
        scene.draws[i].node = i;
    }
    scene.updateWorld();
    const auto play = [&](const char* name, const auto& run) {
        step = std::string(name) + ", warm";
        scene.clusters = {};
        gpu::Pipeline pipeline(scene, config,
                               {.shadowResolution = 128,
                                .photometric = true,
                                .shadowPages = 1,
                                .pageSize = 256,
                                .virtualGeometry = 8,
                                .occlusionCulling = false,
                                .sunCache = false});
        pipeline.setSunCascades(1, 5);
        const auto draw = [&](unsigned clustered) {
            Wall wall;
            wall.clustered = clustered;
            pipeline.draw(gpu::test::camera(config), {.clear = {0, 0, 0, 1}}, {.feedback = 0, .reflections = 0}, wall);
            return pipeline.virtualGeometry();
        };
        const auto edit = [&] {
            const render::SceneEdit::Range panel{0, 1};
            pipeline.edit({.draws = {&panel, 1}});
        };
        const auto picture = [&] {
            const auto path = output / (std::string(name) + ".png");
            pipeline.capture(path);
            std::ifstream file(path, std::ios::binary);
            std::string bytes{std::istreambuf_iterator<char>(file), {}};
            require(!bytes.empty(), "Cannot read a picture");
            return bytes;
        };
        for (unsigned i = 0; i < 4; ++i)
            (void)draw(0);
        edit();
        (void)draw(0);
        scene.clusters.meshes = {gpu::test::clusterPanel()};
        scene.clusters.draws.assign(all, 0);
        run(pipeline, draw, edit, picture);
        full = Full::no;
    };
    const auto whole = [](const gpu::GeometryState& g, unsigned draws) {
        return g.technique == gpu::GeometryTechnique::clusters && g.draws == draws && g.reason.empty();
    };
    // Without the first buffers all draw their triangles. Without longer ones those do for which the lists have no room.
    const auto less = [](const gpu::GeometryState& g, unsigned draws) {
        return draws == few ? g.technique != gpu::GeometryTechnique::clusters && g.reason == gpu::clusters::SHORT
                            : g.technique == gpu::GeometryTechnique::clusters && g.draws && g.draws < draws &&
                                  g.reason.find("more draws with clusters") != std::string::npos;
    };
    std::array<std::string, 2> right; // With `few` and with `all`.
    play("Clusters, enough memory", [&](gpu::Pipeline&, const auto& draw, const auto&, const auto& picture) {
        for (const unsigned draws : {few, all}) {
            const auto g = draw(draws);
            require(whole(g, draws), "Some panels do not draw from clusters. " + g.reason);
            right[draws == all] = picture();
        }
        require(right[0] != right[1], "Clusters look like triangles");
    });
    // Two views share the lists, and neither waits for the other. The small one starts, so the lists grow between them.
    play("Clusters, two views", [&](gpu::Pipeline& pipeline, const auto& draw, const auto&, const auto& picture) {
        const gpu::RenderTarget beside{config.width, config.height};
        pipeline.setTargets({&beside, 1});
        Wall wall;
        wall.clustered = few;
        for (unsigned i = 0; i < 24; ++i) {
            step = "Clusters, two views, frame " + std::to_string(i);
            pipeline.renderTo(0, gpu::test::camera(config), {.clear = {0, 0, 0, 1}}, {.feedback = 0, .reflections = 0}, wall);
            const auto g = draw(all);
            require(whole(g, all) && whole(pipeline.virtualGeometry(0), few), "Some panels do not draw from clusters. " + g.reason);
            require(i % 8 != 7 || picture() == right[1], "Another view changes the picture"); // It waits, so not in each frame.
        }
    });
    play("Clusters, each buffer", [&](gpu::Pipeline&, const auto& draw, const auto& edit, const auto& picture) {
        std::array<unsigned, 2> times{};
        for (const unsigned draws : {few, all}) {
            const std::uint64_t before = taken;
            for (unsigned turn = 0;; ++turn) { // Twice each, because the depth pyramid is kept after the rest is refused.
                step = "Clusters, " + std::to_string(draws) + " panels, room for " + std::to_string(turn / 2) + " more buffers";
                require(turn < 64, "The clusters never have all of their buffers");
                full = Full::no;
                edit();
                spare = int(turn / 2), full = Full::soon;
                const unsigned asked = refusals;
                auto g = draw(draws);
                if (refusals == asked) {
                    require(whole(g, draws), "Some panels do not draw from clusters. " + g.reason);
                    break;
                }
                ++times[draws == all];
                require(less(g, draws), "A full card has another result. " + std::to_string(g.draws) + " draws. " + g.reason);
                const unsigned after = refusals;
                for (unsigned i = 0; i < 4; ++i)
                    g = draw(draws);
                require(less(g, draws) && refusals == after, "A full card is asked in every frame, or draws something else. " + g.reason);
                require(draws != few || std::uint64_t(taken) < before + (1 << 20), "Buffers of use only together stay without the rest");
            }
            require(picture() == right[draws == all], "The picture has changed after a full card");
        }
        std::printf("Clusters: %u times no to the first buffers, %u times to longer ones\n", times[0], times[1]);
        require(times[0] >= 16 && times[1] >= 6, "Some buffers were never refused");
    });
    // Memory stays exhausted while the panels with clusters and the light change in each frame. The views request each
    // length once.
    play("Clusters, a full card in play", [&](gpu::Pipeline& pipeline, const auto& draw, const auto&, const auto&) {
        require(whole(draw(few), few), "Some panels do not draw from clusters");
        full = Full::all;
        const unsigned before = refusals;
        unsigned last = 0;
        for (unsigned view = 1; view < pause; ++view) {
            step = "Clusters, a full card in play, view " + std::to_string(view);
            const unsigned asked = refusals;
            Wall wall;
            wall.clustered = all - 700 * (view % 7);
            const glm::vec3 sun = glm::normalize(glm::vec3(.3f + .05f * float(view % 5), 1, .4f));
            pipeline.draw(gpu::test::camera(config), {.clear = {0, 0, 0, 1}, .direction = sun}, {.feedback = 0, .reflections = 0}, wall);
            const auto g = pipeline.virtualGeometry();
            require(less(g, wall.clustered), "A full card has another result. " + std::to_string(g.draws) + " draws. " + g.reason);
            if (refusals != asked)
                last = view;
        }
        std::printf("Clusters: %u times no in %u views on a full card in play, the last in view %u\n", unsigned(refusals) - before, pause - 1, last);
        require(last && last <= 8, "A card that stays full is asked again and again");
    });
    play("Clusters, after the rest", [&](gpu::Pipeline&, const auto& draw, const auto&, const auto& picture) {
        for (const unsigned draws : {few, all}) {
            step = "Clusters, " + std::to_string(draws) + " panels, the rest";
            spare = draws == few ? 4 : 1, full = Full::soon;
            require(less(draw(draws), draws), "A full card has another result");
            full = Full::no; // The renderer is not notified.
            const unsigned rest = pause + (draws == all); // The no to longer lists comes late in a view, so the next one begins the rest.
            unsigned views = 1;
            while (!whole(draw(draws), draws))
                require(++views <= rest, "The clusters did not come back after the rest");
            require(views == rest, "The clusters came back after " + std::to_string(views) + " views");
            require(picture() == right[draws == all], "The picture has changed after the rest");
        }
    });
}

// A finely divided tile that nothing occludes. The view whose allocation is refused has to report it, not only later
// views.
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

// A monitor culls, and then memory runs out before the window has anything to test. Only the window draws without
// culling.
void cullingViews(const gpu::Config& config) {
    auto scene = gpu::test::receiverAndBlocker();
    constexpr unsigned copies = gpu::hidden::LEAST;
    scene.draws[1].firstIndex = unsigned(scene.indices.size());
    scene.draws[1].indexCount = 6 * copies;
    for (unsigned i = 0; i < copies; ++i)
        scene.indices.insert(scene.indices.end(), {0, 1, 2, 0, 2, 3});
    gpu::Pipeline pipeline(scene, config,
                           {.shadowResolution = 128, .photometric = true, .shadowPages = 1, .pageSize = 256, .virtualGeometry = 0, .occlusionCulling = true, .sunCache = false});
    pipeline.setSunCascades(1, 5);
    const gpu::RenderTarget monitor{config.width, config.height};
    pipeline.setTargets({&monitor, 1});
    const auto frame = [&](const char* name) { // Why the window does not test, and then the monitor.
        step = std::string("Culling of two views, ") + name;
        const gpu::Lighting light{.clear = {0, 0, 0, 1}};
        const gpu::Effects effects{.feedback = 0, .reflections = 0};
        scene.nodes[1].visible = true;
        pipeline.renderTo(0, gpu::test::camera(config), light, effects);
        scene.nodes[1].visible = name != std::string_view("warm");
        pipeline.draw(gpu::test::camera(config), light, effects);
        return std::pair(pipeline.occlusionCulling().reason, pipeline.occlusionCulling(0).reason);
    };
    for (unsigned i = 0; i < 6; ++i)
        (void)frame("warm");
    full = Full::all;
    for (unsigned i = 0; i < pause + 2; ++i) {
        const unsigned before = refusals;
        const auto [window, beside] = frame("full");
        require(window == gpu::passes::visibility::MemoryWait::noMemory, "The window says \"" + window + "\" on a full card");
        require(beside.empty(), "A refusal of the window stopped the monitor: " + beside);
        require((refusals != before) == (i % pause == 0), "The window asked at the wrong time beside a monitor");
    }
    full = Full::no;
    const render::SceneEdit::Range tile{1, 1};
    pipeline.edit({.draws = {&tile, 1}});
    const auto [window, beside] = frame("the return");
    require(window.empty() && beside.empty(), "Culling did not return: " + window + beside);
    std::puts("Occlusion culling of two views: a refusal stays with its own view");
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

// A second body comes into view on a full card. The trees of the first one stay meanwhile, so rays are back in the same view
// in which nothing is missing any more, also without any free memory.
void treesStay(const gpu::Config& config) {
    constexpr unsigned across = 100, body = 2 * across * across;
    auto scene = gpu::test::receiverAndBlocker();
    const auto corner = unsigned(scene.vertices.size());
    for (unsigned i = 0; i <= across; ++i)
        for (unsigned k = 0; k <= across; ++k) {
            auto& v = scene.vertices.emplace_back(scene.vertices[0]);
            v.position = glm::vec3(2.f * float(k) / across - 1, 2.f * float(i) / across - 1, .05f * float((i * 7 + k * 3) % 5));
        }
    for (unsigned copy = 0; copy < 2; ++copy) {
        if (copy)
            scene.draws.push_back(scene.draws[1]), scene.nodes.push_back(scene.nodes[1]);
        auto& draw = scene.draws[1 + copy];
        draw.node = 1 + copy, draw.firstIndex = unsigned(scene.indices.size()), draw.indexCount = 3 * body;
        for (unsigned i = 0; i < across; ++i)
            for (unsigned k = 0; k < across; ++k) {
                const unsigned a = corner + i * (across + 1) + k, b = a + across + 1;
                scene.indices.insert(scene.indices.end(), {a, a + 1, b + 1, a, b + 1, b});
            }
    }
    scene.updateWorld();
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
    struct Bodies : render::ScenePolicy {
        void configure(unsigned id, const render::Material&, render::DrawStyle& style) const { style.castsShadow = style.moves = id > 0; }
    };
    const auto draw = [&](const char* name) {
        step = std::string("Trees stay, ") + name;
        gpu::Effects effects{.extent = 3, .indirect = 0, .reflections = 0};
        effects.rayShadows = {.enabled = true, .lamps = 0, .rays = 8};
        pipeline.draw(gpu::test::camera(config), {.ambient = glm::vec3(.08f), .direction = {1, .25f, 1}}, effects, Bodies{});
        return pipeline.rayShadows();
    };
    const auto arrive = [&](const char* name, unsigned triangles) {
        for (unsigned i = 0; i < 16; ++i)
            if (const auto state = draw(name); state.drawn) {
                require(state.triangles == triangles, std::string(name) + " has the wrong trees");
                return;
            }
        throw std::runtime_error(std::string(name) + " has no traced shadow");
    };
    const auto edit = [&] { // Of the second body alone. It ends the rest.
        const render::SceneEdit::Range second{2, 1};
        pipeline.edit({.draws = {&second, 1}});
    };
    scene.nodes[2].visible = false;
    arrive("the first body", body);
    full = Full::room;
    scene.nodes[2].visible = true;
    for (unsigned i = 0; i < 4; ++i) {
        const auto state = draw("a second body on a full card");
        require(!state.drawn && state.reason == gpu::passes::rays::noMemory, "A full card took new trees: " + std::string(state.reason));
        require(state.triangles == body && state.bytes, "A refusal dropped the trees of the first body");
    }
    scene.nodes[2].visible = false;
    edit();
    require(draw("the first body alone").drawn, "Rays did not return at once with the trees that stayed");
    full = Full::no;
    scene.nodes[2].visible = true;
    edit();
    arrive("both bodies", 2 * body);
    const auto state = draw("the end");
    std::printf("Trees stay on a full card: %llu triangles, %.1f bytes each\n", static_cast<unsigned long long>(state.triangles), double(state.bytes) / double(state.triangles));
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
        effects.contactShadows = {.enabled = contact, .thickness = .015f, .length = .25f, .lamps = 0};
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
    check([&] { parts(config, argv[2]); });
    check([&] { culling(config); });
    check([&] { cullingViews(config); });
    check([&] { rays(config, "Trees of traced shadows", false, Full::all); });
#ifdef RAYSYNAPSE_VULKAN_MEMORY
    check([&] { rays(config, "Samples of traced shadows", false, Full::plain); });
    check([&] { rays(config, "Cutout masks of traced shadows", true, Full::plain); });
#endif
    check([&] { rays(config, "Room for the trees of traced shadows", false, Full::room); });
    check([&] { treesStay(config); });
    if (failed)
        return 1;
    std::puts("A full card is asked once for each pause");
} catch (const std::exception& error) {
    std::fprintf(stderr, "Memory test failed. %s\n", error.what());
    return 1;
}
