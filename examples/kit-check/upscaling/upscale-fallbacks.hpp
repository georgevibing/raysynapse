// SPDX-License-Identifier: MIT
// Software-card fallback proof for the real compiled vendor adapters and
// renderer: missing file, wrong file, foreign card and refused memory each
// fall back with the right reason, draw cleanly, and leak no GPU resource.
#pragma once
#include "window-capture.hpp"
#include <raysynapse/device/d3d12/upscale/transport-owner.hpp>
#include <raysynapse/device/pipeline.hpp>
#include <raysynapse/device/upscaling/plan.hpp>
#include <raysynapse/materials/environment.hpp>
#include <raysynapse/render/mesh.hpp>
#include <raysynapse/render/primitives.hpp>
#include <raysynapse/stage/stage.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <d3d12sdklayers.h>
#include <bcrypt.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <new>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace upscale_fallbacks {

namespace detail {
namespace fs = std::filesystem;
namespace v = raysynapse::gpu::d3d12::upscale::vendor;
using Microsoft::WRL::ComPtr;

constexpr unsigned viewWidth = 240, viewHeight = 144;
constexpr std::uint64_t mib = 1024ull * 1024ull;
constexpr std::uint64_t nativeLimit = 512ull * mib;
constexpr const char* testProjectId = "7ba1e635-941b-4ff0-b84e-cf64b36bd29e";

inline void require(bool ok, const std::string& message) {
    if (!ok)
        throw std::runtime_error(message);
}

inline std::string sha256Hex(std::string_view bytes) {
    struct Hash {
        BCRYPT_ALG_HANDLE alg = nullptr;
        BCRYPT_HASH_HANDLE handle = nullptr;
        std::vector<UCHAR> object;
        ~Hash() {
            if (handle)
                BCryptDestroyHash(handle);
            if (alg)
                BCryptCloseAlgorithmProvider(alg, 0);
        }
    } hash;
    require(BCryptOpenAlgorithmProvider(&hash.alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) >= 0,
            "Cannot open BCrypt SHA-256");
    DWORD objSize = 0, got = 0;
    require(BCryptGetProperty(hash.alg, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&objSize),
                              sizeof(objSize), &got, 0) >= 0 && objSize > 0,
            "Cannot query BCrypt SHA-256 object length");
    hash.object.resize(objSize);
    require(BCryptCreateHash(hash.alg, &hash.handle, hash.object.data(), objSize, nullptr, 0, 0) >= 0,
            "Cannot create BCrypt SHA-256 hash");
    if (!bytes.empty()) {
        require(BCryptHashData(hash.handle,
                               const_cast<PUCHAR>(reinterpret_cast<const UCHAR*>(bytes.data())),
                               static_cast<ULONG>(bytes.size()), 0) >= 0,
                "Cannot hash bytes");
    }
    std::array<UCHAR, 32> digest{};
    require(BCryptFinishHash(hash.handle, digest.data(), static_cast<ULONG>(digest.size()), 0) >= 0,
            "Cannot finish BCrypt SHA-256");
    constexpr char hex[] = "0123456789abcdef";
    std::string out;
    out.reserve(64);
    for (UCHAR b : digest) {
        out.push_back(hex[b >> 4]);
        out.push_back(hex[b & 15]);
    }
    return out;
}

inline void writeText(const fs::path& file, std::string_view content) {
    if (file.has_parent_path())
        fs::create_directories(file.parent_path());
    std::ofstream out(file, std::ios::binary);
    out.write(content.data(), static_cast<std::streamsize>(content.size()));
    require(bool(out), "Cannot write fixture file: " + file.string());
}

// Writes a schema-1 upscale-runtime.json plus the named dummy files.
// `omitFile` removes one required DLL after recording it in the lock so the
// real runtime reader observes a missing file.
inline void writeRuntimeFixture(const fs::path& folder, bool nvidia, std::string_view omitFile = {},
                                std::string_view extraFile = {}) {
    fs::create_directories(folder);
    const std::vector<std::string_view> files = nvidia
        ? std::vector<std::string_view>{"sl.interposer.dll", "sl.common.dll", "sl.dlss.dll", "nvngx_dlss.dll"}
        : std::vector<std::string_view>{"amd_fidelityfx_loader_dx12.dll", "amd_fidelityfx_upscaler_dx12.dll"};
    const std::vector<std::string_view> licences = nvidia
        ? std::vector<std::string_view>{"Streamline-LICENSE.txt", "DLSS-LICENSE.txt"}
        : std::vector<std::string_view>{"AMD-LICENSE.txt"};
    const std::string_view provider = nvidia ? "nvidia" : "amd";
    const std::string_view signer = nvidia ? "NVIDIA Corporation" : "Advanced Micro Devices";

    std::string json = "{\"schema\":1,\"provider\":\"";
    json += provider;
    json += "\",\"signer\":\"";
    json += signer;
    json += "\",\"files\":[";
    for (std::size_t i = 0; i < files.size(); ++i) {
        const std::string body = "unsigned test fixture bytes for " + std::string(files[i]) + "\n";
        const std::string hash = sha256Hex(body);
        if (files[i] != omitFile)
            writeText(folder / std::string(files[i]), body);
        if (i)
            json += ",";
        json += "{\"name\":\"";
        json += files[i];
        json += "\",\"version\":\"1.0.0.0\",\"sha256\":\"";
        json += hash;
        json += "\"}";
    }
    json += "],\"licences\":[";
    for (std::size_t i = 0; i < licences.size(); ++i) {
        const std::string body = "test licence placeholder for " + std::string(licences[i]) + "\n";
        const std::string hash = sha256Hex(body);
        writeText(folder / std::string(licences[i]), body);
        if (i)
            json += ",";
        json += "{\"name\":\"";
        json += licences[i];
        json += "\",\"sha256\":\"";
        json += hash;
        json += "\"}";
    }
    json += "]}\n";
    writeText(folder / "upscale-runtime.json", json);
    if (!extraFile.empty())
        writeText(folder / std::string(extraFile), "unexpected dll fixture\n");
}

// Tracks every ID3D12Resource created on the WARP device and optionally
// injects a one-shot E_OUTOFMEMORY on the next DEFAULT-heap allocation.
struct ResourceTracker {
    using CreateFn = HRESULT(STDMETHODCALLTYPE*)(ID3D12Device*, const D3D12_HEAP_PROPERTIES*, D3D12_HEAP_FLAGS,
        const D3D12_RESOURCE_DESC*, D3D12_RESOURCE_STATES, const D3D12_CLEAR_VALUE*, REFIID, void**);
    static inline CreateFn real = nullptr;
    static inline void** slot = nullptr;
    static inline std::atomic<bool> watching{false};
    static inline std::atomic<bool> refuseNextDefault{false};
    static inline std::atomic<unsigned> refusedCount{0};
    static inline std::atomic<std::uint64_t> live{0}, peak{0}, allocations{0};
    static constexpr GUID tag{0x44f5f6ce, 0x3b8c, 0x4b12, {0x9b, 0x41, 0x2f, 0x73, 0x1e, 0x62, 0x89, 0x11}};

    struct Charge final : IUnknown {
        std::atomic<ULONG> refs{1};
        std::uint64_t bytes;
        explicit Charge(std::uint64_t n) : bytes(n) {}
        HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void** out) override {
            if (!out)
                return E_POINTER;
            *out = nullptr;
            if (id != __uuidof(IUnknown))
                return E_NOINTERFACE;
            *out = this;
            AddRef();
            return S_OK;
        }
        ULONG STDMETHODCALLTYPE AddRef() override { return ++refs; }
        ULONG STDMETHODCALLTYPE Release() override {
            const ULONG left = --refs;
            if (!left) {
                live -= bytes;
                delete this;
            }
            return left;
        }
    };

    static HRESULT STDMETHODCALLTYPE create(ID3D12Device* device, const D3D12_HEAP_PROPERTIES* heap,
        D3D12_HEAP_FLAGS flags, const D3D12_RESOURCE_DESC* desc, D3D12_RESOURCE_STATES state,
        const D3D12_CLEAR_VALUE* clear, REFIID iid, void** out) {
        if (!watching.load(std::memory_order_relaxed))
            return real(device, heap, flags, desc, state, clear, iid, out);
        if (heap && heap->Type == D3D12_HEAP_TYPE_DEFAULT &&
            !upscale_host::WindowCapture::inCaptureAlloc.load(std::memory_order_relaxed) &&
            refuseNextDefault.exchange(false, std::memory_order_acq_rel)) {
            ++refusedCount;
            if (out)
                *out = nullptr;
            return E_OUTOFMEMORY;
        }
        const auto bytes = device->GetResourceAllocationInfo(0, 1, desc).SizeInBytes;
        if (bytes == UINT64_MAX || bytes > nativeLimit) {
            if (out)
                *out = nullptr;
            return E_OUTOFMEMORY;
        }
        const HRESULT result = real(device, heap, flags, desc, state, clear, iid, out);
        if (FAILED(result) || !out || !*out)
            return result;
        ++allocations;
        ComPtr<ID3D12Resource> resource;
        if (FAILED(static_cast<IUnknown*>(*out)->QueryInterface(IID_PPV_ARGS(&resource))))
            return result;
        auto* charge = new (std::nothrow) Charge(bytes);
        if (!charge) {
            resource.Reset();
            static_cast<IUnknown*>(*out)->Release();
            *out = nullptr;
            return E_OUTOFMEMORY;
        }
        const auto now = live.fetch_add(bytes) + bytes;
        auto prev = peak.load();
        while (prev < now && !peak.compare_exchange_weak(prev, now)) {}
        const HRESULT tagged = resource->SetPrivateDataInterface(tag, charge);
        charge->Release();
        if (FAILED(tagged)) {
            resource.Reset();
            static_cast<IUnknown*>(*out)->Release();
            *out = nullptr;
            return tagged;
        }
        return result;
    }

    static void install(bool debug, bool software) {
        if (slot)
            return;
        if (debug) {
            ComPtr<ID3D12Debug> layer;
            require(SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&layer))), "D3D12 debug layer unavailable");
            layer->EnableDebugLayer();
        }
        ComPtr<IDXGIFactory6> factory;
        ComPtr<IDXGIAdapter1> adapter;
        ComPtr<ID3D12Device> device;
        require(SUCCEEDED(CreateDXGIFactory2(debug ? DXGI_CREATE_FACTORY_DEBUG : 0U, IID_PPV_ARGS(&factory))),
                "Cannot create DXGI factory for resource watch");
        require(SUCCEEDED(software ? factory->EnumWarpAdapter(IID_PPV_ARGS(&adapter))
                                   : factory->EnumAdapterByGpuPreference(0, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE,
                                                                         IID_PPV_ARGS(&adapter))),
                "Cannot enumerate adapter for resource watch");
        require(SUCCEEDED(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_12_0, IID_PPV_ARGS(&device))),
                "Cannot create probe D3D12 device for resource watch");
        void** const entry = &(*reinterpret_cast<void***>(device.Get()))[27];
        DWORD previous = 0;
        require(VirtualProtect(entry, sizeof(void*), PAGE_READWRITE, &previous) != FALSE,
                "Cannot observe CreateCommittedResource");
        real = reinterpret_cast<CreateFn>(*entry);
        *entry = reinterpret_cast<void*>(&create);
        slot = entry;
        DWORD ignored = 0;
        (void)VirtualProtect(entry, sizeof(void*), previous, &ignored);
    }

    static void begin() {
        refuseNextDefault.store(false);
        refusedCount.store(0);
        live.store(0);
        peak.store(0);
        allocations.store(0);
        watching.store(true);
    }

    static void stop() {
        watching.store(false);
        refuseNextDefault.store(false);
        if (!slot || !real)
            return;
        DWORD previous = 0;
        if (VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &previous)) {
            *slot = reinterpret_cast<void*>(real);
            DWORD ignored = 0;
            (void)VirtualProtect(slot, sizeof(void*), previous, &ignored);
        }
        slot = nullptr;
        real = nullptr;
    }
};

struct DebugCounter {
    raysynapse::render::Log log;
    std::atomic<unsigned> errors{0};

    DebugCounter() {
        log.show(raysynapse::render::LogLevel::detail);
        log.pass([this](const raysynapse::render::LogLine& line) {
            if (line.text.starts_with("D3D12 [") && line.level >= raysynapse::render::LogLevel::warning)
                ++errors;
            if (line.level >= raysynapse::render::LogLevel::warning)
                std::cerr << line.text << '\n';
        });
        log.start();
    }
};

struct SimpleScene {
    raysynapse::materials::Environment light;
    raysynapse::stage::Stage place{raysynapse::stage::Budget{}, raysynapse::stage::Skin::cpu};

    SimpleScene()
        : light(raysynapse::materials::bakeEnvironment(
              64, 32, std::vector<glm::vec3>(64 * 32, {.42f, .48f, .58f}), 32, 64)) {
        const auto add = [&](raysynapse::render::Geometry shape, raysynapse::render::Material material, glm::vec3 pos) {
            const auto name = material.name;
            raysynapse::render::MeshBuilder builder;
            const auto surface = builder.material(std::move(material));
            builder.mesh(std::move(shape), surface);
            (void)place.spawn(place.load(builder.finish(), name), glm::translate(glm::mat4(1), pos));
        };
        add(raysynapse::render::plane(8.f, 8.f),
            {.name = "Floor", .base = {.32f, .36f, .42f, 1.f}, .roughness = .7f}, {0.f, 0.f, 0.f});
        add(raysynapse::render::box(.8f, 1.2f, .8f),
            {.name = "Red pillar", .base = {.85f, .18f, .14f, 1.f}, .roughness = .45f}, {-.7f, .6f, 0.f});
        add(raysynapse::render::sphere(.55f, 20, 12),
            {.name = "Blue sphere", .base = {.14f, .35f, .88f, 1.f}, .roughness = .35f}, {.7f, .55f, .2f});
    }
};

inline raysynapse::gpu::UpscaleState drawSettled(raysynapse::gpu::Pipeline& pipeline, SimpleScene& world, unsigned frameIndex,
                                             bool cut, upscale_host::WindowCapture* capture = nullptr,
                                             bool keepRefusalArmed = false, bool* sawMemoryRefused = nullptr,
                                             bool requireLiveDraw = false) {
    (void)world.place.update(1.f / 60.f);
    (void)world.place.sync(pipeline);
    const glm::vec3 eye(.4f, 1.5f, 3.8f), aim(0.f, .6f, 0.f);
    raysynapse::render::ViewInput view{
        .camera = {eye, glm::normalize(aim - eye), 1.f, float(viewWidth) / float(viewHeight), .05f, 100.f},
        .width = viewWidth, .height = viewHeight,
        .time = float(frameIndex) / 60.f,
        .sampling = raysynapse::render::Sampling::temporal,
        .cut = cut};
    raysynapse::gpu::Lighting lighting;
    lighting.direction = glm::normalize(glm::vec3(.45f, .68f, .38f));
    lighting.radiance = {3.4f, 3.1f, 2.7f};
    lighting.ambient = {0.f, 0.f, 0.f};
    lighting.clear = {.42f, .48f, .58f, 1.f};
    raysynapse::gpu::Effects effects;
    effects.extent = 40.f;
    effects.indirect = effects.bounceRadius = 0.f;
    effects.samples = 1;
    effects.lastPass = capture;

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(45);
    raysynapse::gpu::UpscaleState state{};
    for (unsigned poll = 0;; ++poll) {
        if (capture)
            capture->arm();
        raysynapse::gpu::FrameStats::Totals submitted{};
        pipeline.draw(view, lighting, effects, world.place.policy(), nullptr, &submitted);
        state = pipeline.upscaleState();
        if (sawMemoryRefused && state.reason == raysynapse::gpu::UpscaleReason::memoryRefused)
            *sawMemoryRefused = true;
        if (!keepRefusalArmed)
            ResourceTracker::refuseNextDefault.store(false);
        const bool ready = !state.preparing && (requireLiveDraw ? (submitted.views == 1 && !state.heldLastPicture)
                                                                : (submitted.views == 1 || state.heldLastPicture));
        if (ready)
            return state;
        require(poll < 22500 && std::chrono::steady_clock::now() < deadline,
                "Fallback check exceeded 45-second preparation deadline: " + state.detail);
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
}

#ifdef RAYSYNAPSE_UPSCALE_TESTING
// Minimal stub adapter for foreign-card (bind returns false / hardwareUnsupported)
// and vendor memory refusal (prepare returns false / memoryRefused).
struct RefusingAdapter final : v::Adapter {
    v::Reason refusal;
    std::string message;
    unsigned* prepareCount = nullptr;
    bool stopped = false;
    bool attempted = false;

    RefusingAdapter(v::Reason why, std::string text, unsigned* prepares = nullptr)
        : refusal(why), message(std::move(text)), prepareCount(prepares) {}

    v::Support query(v::Size output) override {
        v::Support s;
        s.provider = raysynapse::gpu::UpscaleActive::dlss;
        s.providerVersion = "fallback-check";
        const bool available = refusal == v::Reason::memoryRefused;
        s.available = available;
        s.reason = available ? v::Reason::none : refusal;
        s.detail = available ? "" : message;
        for (unsigned i = 0; i < s.modes.size(); ++i) {
            const auto render = raysynapse::gpu::upscaling::renderSize(
                {output.width, output.height}, static_cast<v::Mode>(i));
            s.modes[i] = {available, available ? v::Reason::none : refusal, render.width, render.height, 65536};
        }
        return s;
    }
    bool prepare(v::View, const v::Settings&) override {
        attempted = true;
        if (prepareCount)
            ++(*prepareCount);
        return false;
    }
    bool encode(v::View, ID3D12GraphicsCommandList&, const v::Frame&) override { return false; }
    void submitted(v::View) override {}
    void discarded(v::View) override {}
    void reset(v::View) override {}
    void release(v::View) override {}
    v::Selection selected(v::View) const override { return {}; }
    std::uint64_t bytes() const override { return 0; }
    v::Reason reason() const override {
        if (stopped)
            return v::Reason::notPrepared;
        if (refusal == v::Reason::memoryRefused && !attempted)
            return v::Reason::none;
        return refusal;
    }
    std::string_view detail() const override { return message; }
    void shutdown() override { stopped = true; }
};
#endif

inline void caseMissingFile(const fs::path& shaders, const fs::path& out, bool debug, bool software) {
#if !defined(RAYSYNAPSE_ENABLE_STREAMLINE) || !defined(RAYSYNAPSE_ENABLE_FSR_SIGNED)
    (void)shaders; (void)out; (void)debug; (void)software;
    throw std::runtime_error("missing-file proof requires RAYSYNAPSE_ENABLE_STREAMLINE=ON and RAYSYNAPSE_ENABLE_FSR_SIGNED=ON");
#else
    DebugCounter messages;
    ResourceTracker::install(debug, software);
    ResourceTracker::begin();
    const auto nvDir = fs::absolute(out / "fixtures/missing-nvidia");
    const auto amdDir = fs::absolute(out / "fixtures/missing-amd");
    writeRuntimeFixture(nvDir, true, "nvngx_dlss.dll");
    writeRuntimeFixture(amdDir, false, "amd_fidelityfx_upscaler_dx12.dll");
    {
        upscale_host::HiddenWindow window(viewWidth, viewHeight);
        upscale_host::WindowCapture capture;
        SimpleScene world;
        raysynapse::gpu::Quality quality{.shadowResolution = 128, .photometric = true, .virtualGeometry = 0, .occlusionCulling = false, .environment = &world.light};
        quality.temporalScale = raysynapse::gpu::TemporalScale::native;
        quality.sunCascades = 3;
        quality.pageSize = 512;
        quality.sunDistance = 40.f;
        quality.outputPass = true;
        quality.upscale = raysynapse::gpu::Upscale{.mode = raysynapse::gpu::UpscaleMode::quality,
                                               .technique = raysynapse::gpu::UpscaleTechnique::dlss};
        raysynapse::gpu::Config config{.width = viewWidth, .height = viewHeight, .shaderDirectory = shaders,
                                   .window = window.handle, .debug = debug, .trackMemory = true,
                                   .softwareAdapter = software, .repeatable = true};
        config.vendorUpscaling = {.projectId = testProjectId, .engineVersion = "1.0",
                                  .nvidiaRuntime = nvDir, .amdRuntime = amdDir};
        raysynapse::gpu::Pipeline pipeline(world.place.scene(), config, quality);
        std::cout << "ADAPTER " << pipeline.adapter() << '\n';

        auto state = drawSettled(pipeline, world, 0, true, &capture);
        require(state.active == raysynapse::gpu::UpscaleActive::fsr31,
                "missing-file (dlss) did not fall back to built-in FSR");
        require(state.reason == raysynapse::gpu::UpscaleReason::filesMissing &&
                state.support.dlss.reason == raysynapse::gpu::UpscaleReason::filesMissing,
                "missing-file (dlss) did not report filesMissing: " + state.detail);
        require(state.support.dlss.detail.find("nvngx_dlss.dll") != std::string::npos,
                "missing-file (dlss) detail did not name nvngx_dlss.dll: " + state.support.dlss.detail);
        upscale_host::requireNonBlankPicture(capture.save(out / "missing-dlss.png"), "missing-dlss");

        pipeline.setUpscale({.mode = raysynapse::gpu::UpscaleMode::quality,
                             .technique = raysynapse::gpu::UpscaleTechnique::fsrRuntime});
        state = drawSettled(pipeline, world, 1, false, &capture);
        require(state.active == raysynapse::gpu::UpscaleActive::fsr31,
                "missing-file (amd) did not fall back to built-in FSR");
        require(state.reason == raysynapse::gpu::UpscaleReason::filesMissing &&
                state.support.fsrRuntime.reason == raysynapse::gpu::UpscaleReason::filesMissing,
                "missing-file (amd) did not report filesMissing: " + state.detail);
        require(state.support.fsrRuntime.detail.find("amd_fidelityfx_upscaler_dx12.dll") != std::string::npos,
                "missing-file (amd) detail did not name amd_fidelityfx_upscaler_dx12.dll: " +
                    state.support.fsrRuntime.detail);
        upscale_host::requireNonBlankPicture(capture.save(out / "missing-amd.png"), "missing-amd");

        pipeline.setUpscale({.mode = raysynapse::gpu::UpscaleMode::quality,
                             .technique = raysynapse::gpu::UpscaleTechnique::automatic});
        state = drawSettled(pipeline, world, 2, false);
        require(state.active == raysynapse::gpu::UpscaleActive::fsr31,
                "missing-file (automatic) did not fall back to built-in FSR");
        capture.stop();
    }
    require(messages.errors.load() == 0, "D3D12 debug layer reported warnings/errors in missing-file");
    require(ResourceTracker::allocations.load() > 0, "Resource tracker did not observe allocations in missing-file");
    require(ResourceTracker::live.load() == 0, "missing-file leaked D3D12 resources across teardown");
    ResourceTracker::stop();
    std::cout << "PASS fallback missing-file (dlss=filesMissing amd=filesMissing active=fsr31 leaks=0)\n";
#endif
}

inline void caseWrongFile(const fs::path& shaders, const fs::path& out, bool debug, bool software) {
#if !defined(RAYSYNAPSE_ENABLE_STREAMLINE) || !defined(RAYSYNAPSE_ENABLE_FSR_SIGNED)
    (void)shaders; (void)out; (void)debug; (void)software;
    throw std::runtime_error("wrong-file proof requires RAYSYNAPSE_ENABLE_STREAMLINE=ON and RAYSYNAPSE_ENABLE_FSR_SIGNED=ON");
#else
    DebugCounter messages;
    ResourceTracker::install(debug, software);
    ResourceTracker::begin();
    const auto nvDir = fs::absolute(out / "fixtures/wrong-nvidia");
    const auto amdDir = fs::absolute(out / "fixtures/wrong-amd");
    // Valid JSON locks matching unsigned dummy files exercise real RuntimeLease::verify().
    writeRuntimeFixture(nvDir, true);
    writeRuntimeFixture(amdDir, false);
    {
        upscale_host::HiddenWindow window(viewWidth, viewHeight);
        upscale_host::WindowCapture capture;
        SimpleScene world;
        raysynapse::gpu::Quality quality{.shadowResolution = 128, .photometric = true, .virtualGeometry = 0, .occlusionCulling = false, .environment = &world.light};
        quality.temporalScale = raysynapse::gpu::TemporalScale::native;
        quality.sunCascades = 3;
        quality.pageSize = 512;
        quality.sunDistance = 40.f;
        quality.outputPass = true;
        quality.upscale = raysynapse::gpu::Upscale{.mode = raysynapse::gpu::UpscaleMode::quality,
                                               .technique = raysynapse::gpu::UpscaleTechnique::dlss};
        raysynapse::gpu::Config config{.width = viewWidth, .height = viewHeight, .shaderDirectory = shaders,
                                   .window = window.handle, .debug = debug, .trackMemory = true,
                                   .softwareAdapter = software, .repeatable = true};
        config.vendorUpscaling = {.projectId = testProjectId, .engineVersion = "1.0",
                                  .nvidiaRuntime = nvDir, .amdRuntime = amdDir};
        raysynapse::gpu::Pipeline pipeline(world.place.scene(), config, quality);
        std::cout << "ADAPTER " << pipeline.adapter() << '\n';

        auto state = drawSettled(pipeline, world, 0, true, &capture);
        require(state.active == raysynapse::gpu::UpscaleActive::fsr31,
                "wrong-file (dlss) did not fall back to built-in FSR");
        require(state.reason == raysynapse::gpu::UpscaleReason::signatureRejected &&
                state.support.dlss.reason == raysynapse::gpu::UpscaleReason::signatureRejected,
                "wrong-file (dlss) did not report signatureRejected: " + state.detail);
        require(state.support.dlss.detail.find("sl.interposer.dll") != std::string::npos,
                "wrong-file (dlss) detail did not name sl.interposer.dll: " + state.support.dlss.detail);
        upscale_host::requireNonBlankPicture(capture.save(out / "wrong-dlss.png"), "wrong-dlss");

        pipeline.setUpscale({.mode = raysynapse::gpu::UpscaleMode::quality,
                             .technique = raysynapse::gpu::UpscaleTechnique::fsrRuntime});
        state = drawSettled(pipeline, world, 1, false, &capture);
        require(state.active == raysynapse::gpu::UpscaleActive::fsr31,
                "wrong-file (amd) did not fall back to built-in FSR");
        require(state.reason == raysynapse::gpu::UpscaleReason::signatureRejected &&
                state.support.fsrRuntime.reason == raysynapse::gpu::UpscaleReason::signatureRejected,
                "wrong-file (amd) did not report signatureRejected: " + state.detail);
        require(state.support.fsrRuntime.detail.find("amd_fidelityfx_loader_dx12.dll") != std::string::npos,
                "wrong-file (amd) detail did not name amd_fidelityfx_loader_dx12.dll: " +
                    state.support.fsrRuntime.detail);
        upscale_host::requireNonBlankPicture(capture.save(out / "wrong-amd.png"), "wrong-amd");
        capture.stop();
    }
    require(messages.errors.load() == 0, "D3D12 debug layer reported warnings/errors in wrong-file");
    require(ResourceTracker::allocations.load() > 0, "Resource tracker did not observe allocations in wrong-file");
    require(ResourceTracker::live.load() == 0, "wrong-file leaked D3D12 resources across teardown");
    ResourceTracker::stop();
    std::cout << "PASS fallback wrong-file (dlss=signatureRejected amd=signatureRejected active=fsr31 leaks=0)\n";
#endif
}

// Draws with the signed runtime of one vendor on the hardware adapter, hands
// over to the built-in FSR and returns to the vendor on the same pipeline.
inline void caseSigned(const fs::path& shaders, const fs::path& out, bool nvidia, const fs::path& runtime, bool debug) {
    const std::string vendor = nvidia ? "nvidia" : "amd";
    DebugCounter messages;
    ResourceTracker::install(debug, false);
    ResourceTracker::begin();
    {
        upscale_host::HiddenWindow window(viewWidth, viewHeight);
        upscale_host::WindowCapture capture;
        SimpleScene world;
        raysynapse::gpu::Quality quality{.shadowResolution = 128, .photometric = true, .virtualGeometry = 0, .occlusionCulling = false, .environment = &world.light};
        quality.temporalScale = raysynapse::gpu::TemporalScale::native;
        quality.sunCascades = 3;
        quality.pageSize = 512;
        quality.sunDistance = 40.f;
        quality.outputPass = true;
        const raysynapse::gpu::Upscale signedRuntime{.mode = raysynapse::gpu::UpscaleMode::quality,
                                                 .technique = nvidia ? raysynapse::gpu::UpscaleTechnique::dlss
                                                                     : raysynapse::gpu::UpscaleTechnique::fsrRuntime};
        quality.upscale = signedRuntime;
        raysynapse::gpu::Config config{.width = viewWidth, .height = viewHeight, .shaderDirectory = shaders,
                                   .window = window.handle, .debug = debug, .trackMemory = true, .repeatable = true};
        if (nvidia)
            config.vendorUpscaling = {.projectId = testProjectId, .engineVersion = "1.0", .nvidiaRuntime = fs::absolute(runtime)};
        else
            config.vendorUpscaling.amdRuntime = fs::absolute(runtime);
        raysynapse::gpu::Pipeline pipeline(world.place.scene(), config, quality);
        std::cout << "ADAPTER " << pipeline.adapter() << '\n';

        const auto signedDraw = [&](unsigned frame, bool cut, const std::string& picture) {
            const auto state = drawSettled(pipeline, world, frame, cut, &capture);
            const auto& support = nvidia ? state.support.dlss : state.support.fsrRuntime;
            require(nvidia ? state.active == raysynapse::gpu::UpscaleActive::dlss
                           : state.active == raysynapse::gpu::UpscaleActive::fsr31Runtime || state.active == raysynapse::gpu::UpscaleActive::fsr4,
                    "The signed " + vendor + " runtime did not draw: " + support.detail);
            upscale_host::requireNonBlankPicture(capture.save(out / picture), picture.c_str());
            return state;
        };
        const auto first = signedDraw(0, true, "signed.png");
        std::cout << "SIGNED " << vendor << " active="
                  << (nvidia ? "dlss" : first.active == raysynapse::gpu::UpscaleActive::fsr4 ? "fsr4" : "fsr31Runtime") << " version="
                  << (nvidia ? first.support.dlss : first.support.fsrRuntime).providerVersion << " size=" << first.width << 'x'
                  << first.height << '\n';
        pipeline.setUpscale({.mode = raysynapse::gpu::UpscaleMode::quality, .technique = raysynapse::gpu::UpscaleTechnique::fsr});
        const auto off = drawSettled(pipeline, world, 1, false, &capture);
        require(off.active == raysynapse::gpu::UpscaleActive::fsr31, "The signed " + vendor + " runtime did not hand over to built-in FSR");
        upscale_host::requireNonBlankPicture(capture.save(out / "built-in.png"), "built-in");
        pipeline.setUpscale(signedRuntime);
        (void)signedDraw(2, false, "signed-again.png");
        capture.stop();
    }
    require(messages.errors.load() == 0, "D3D12 debug layer reported warnings/errors with the signed " + vendor + " runtime");
    require(ResourceTracker::live.load() == 0, "The signed " + vendor + " runtime leaked D3D12 resources across teardown");
    ResourceTracker::stop();
    std::cout << "PASS signed " << vendor << " (signed, built-in, signed again; leaks=0)\n";
}

inline void caseForeignCard(const fs::path& shaders, const fs::path& out, bool debug, bool software) {
#ifndef RAYSYNAPSE_UPSCALE_TESTING
    (void)shaders; (void)out; (void)debug; (void)software;
    throw std::runtime_error("foreign-card proof requires RAYSYNAPSE_UPSCALE_TESTING=ON");
#else
    DebugCounter messages;
    ResourceTracker::install(debug, software);
    ResourceTracker::begin();
    struct State {
        unsigned bindCalls = 0;
        unsigned attachCalls = 0;
    } hookState;
    v::TestFactory factory{
        &hookState,
        [](void*, bool nvidia) -> std::unique_ptr<v::Adapter> {
            return nvidia
                ? std::make_unique<RefusingAdapter>(v::Reason::hardwareUnsupported,
                                                    "Adapter is not an NVIDIA RTX device")
                : nullptr;
        },
        [](void* user, v::Adapter&, ID3D12Device&) -> bool {
            ++static_cast<State*>(user)->bindCalls;
            return false; // Mirrors Session::bind returning Status::deviceUnsupported on a foreign card.
        },
        [](void* user, v::Adapter&, IDXGISwapChain3*&) -> bool {
            ++static_cast<State*>(user)->attachCalls;
            return false;
        },
        nullptr,
    };
    v::installTestFactory(&factory);
    struct ClearFactory {
        ~ClearFactory() { v::installTestFactory(nullptr); }
    } clearFactory;
    {
        upscale_host::HiddenWindow window(viewWidth, viewHeight);
        upscale_host::WindowCapture capture;
        SimpleScene world;
        raysynapse::gpu::Quality quality{.shadowResolution = 128, .photometric = true, .virtualGeometry = 0, .occlusionCulling = false, .environment = &world.light};
        quality.temporalScale = raysynapse::gpu::TemporalScale::native;
        quality.sunCascades = 3;
        quality.pageSize = 512;
        quality.sunDistance = 40.f;
        quality.outputPass = true;
        quality.upscale = raysynapse::gpu::Upscale{.mode = raysynapse::gpu::UpscaleMode::quality,
                                               .technique = raysynapse::gpu::UpscaleTechnique::dlss};
        raysynapse::gpu::Config config{.width = viewWidth, .height = viewHeight, .shaderDirectory = shaders,
                                   .window = window.handle, .debug = debug, .trackMemory = true,
                                   .softwareAdapter = software, .repeatable = true};
        config.vendorUpscaling = {.projectId = testProjectId, .engineVersion = "1.0",
                                  .nvidiaRuntime = fs::absolute(out / "fixtures/foreign-nvidia")};
        raysynapse::gpu::Pipeline pipeline(world.place.scene(), config, quality);
        std::cout << "ADAPTER " << pipeline.adapter() << '\n';

        auto state = drawSettled(pipeline, world, 0, true, &capture);
        require(hookState.bindCalls == 1, "foreign-card did not invoke vendor device bind");
        require(hookState.attachCalls == 0, "foreign-card must not attach swap-chain proxy after bind refusal");
        require(state.active == raysynapse::gpu::UpscaleActive::fsr31,
                "foreign-card (dlss) did not fall back to built-in FSR");
        require(state.reason == raysynapse::gpu::UpscaleReason::hardwareUnsupported &&
                state.support.dlss.reason == raysynapse::gpu::UpscaleReason::hardwareUnsupported,
                "foreign-card (dlss) did not report hardwareUnsupported: " + state.detail);
        upscale_host::requireNonBlankPicture(capture.save(out / "foreign-card.png"), "foreign-card");

        pipeline.setUpscale({.mode = raysynapse::gpu::UpscaleMode::quality,
                             .technique = raysynapse::gpu::UpscaleTechnique::automatic});
        state = drawSettled(pipeline, world, 1, false);
        require(state.active == raysynapse::gpu::UpscaleActive::fsr31,
                "foreign-card (automatic) did not fall back to built-in FSR");
        require(state.support.dlss.reason == raysynapse::gpu::UpscaleReason::hardwareUnsupported,
                "foreign-card (automatic) lost support.dlss.reason");
        capture.stop();
    }
    require(messages.errors.load() == 0, "D3D12 debug layer reported warnings/errors in foreign-card");
    require(ResourceTracker::allocations.load() > 0, "Resource tracker did not observe allocations in foreign-card");
    require(ResourceTracker::live.load() == 0, "foreign-card leaked D3D12 resources across teardown");
    ResourceTracker::stop();
    std::cout << "PASS fallback foreign-card (dlss=hardwareUnsupported active=fsr31 attach=0 leaks=0)\n";
#endif
}

inline void caseMemoryRefused(const fs::path& shaders, const fs::path& out, bool debug, bool software) {
#ifndef RAYSYNAPSE_UPSCALE_TESTING
    (void)shaders; (void)out; (void)debug; (void)software;
    throw std::runtime_error("memory-refused proof requires RAYSYNAPSE_UPSCALE_TESTING=ON");
#else
    DebugCounter messages;
    ResourceTracker::install(debug, software);

    // Part A: vendor prepare refuses memory -> automatic fallback to built-in FSR, zero steady retries, zero leaks.
    ResourceTracker::begin();
    {
        unsigned prepareCalls = 0;
        v::TestFactory factory{
            &prepareCalls,
            [](void* user, bool nvidia) -> std::unique_ptr<v::Adapter> {
                return nvidia
                    ? std::make_unique<RefusingAdapter>(v::Reason::memoryRefused,
                                                        "DLSS allocation refused by memory budget",
                                                        static_cast<unsigned*>(user))
                    : nullptr;
            },
            [](void*, v::Adapter&, ID3D12Device&) -> bool { return true; },
            [](void*, v::Adapter&, IDXGISwapChain3*&) -> bool { return true; },
            nullptr,
        };
        v::installTestFactory(&factory);
        struct ClearFactory {
            ~ClearFactory() { v::installTestFactory(nullptr); }
        } clearFactory;
        {
            upscale_host::HiddenWindow window(viewWidth, viewHeight);
            upscale_host::WindowCapture capture;
            SimpleScene world;
            raysynapse::gpu::Quality quality{.shadowResolution = 128, .photometric = true, .virtualGeometry = 0, .occlusionCulling = false, .environment = &world.light};
            quality.temporalScale = raysynapse::gpu::TemporalScale::native;
            quality.sunCascades = 3;
            quality.pageSize = 512;
            quality.sunDistance = 40.f;
            quality.outputPass = true;
            quality.upscale = raysynapse::gpu::Upscale{.mode = raysynapse::gpu::UpscaleMode::quality,
                                                   .technique = raysynapse::gpu::UpscaleTechnique::dlss};
            raysynapse::gpu::Config config{.width = viewWidth, .height = viewHeight, .shaderDirectory = shaders,
                                       .window = window.handle, .debug = debug, .trackMemory = true,
                                       .softwareAdapter = software, .repeatable = true};
            config.vendorUpscaling = {.projectId = testProjectId, .engineVersion = "1.0",
                                      .nvidiaRuntime = fs::absolute(out / "fixtures/oom-nvidia")};
            raysynapse::gpu::Pipeline pipeline(world.place.scene(), config, quality);
            std::cout << "ADAPTER " << pipeline.adapter() << '\n';

            auto state = drawSettled(pipeline, world, 0, true, &capture);
            require(state.active == raysynapse::gpu::UpscaleActive::fsr31,
                    "memory-refused (vendor) did not fall back to built-in FSR");
            require(state.reason == raysynapse::gpu::UpscaleReason::memoryRefused &&
                    state.support.dlss.reason == raysynapse::gpu::UpscaleReason::memoryRefused,
                    "memory-refused (vendor) did not report memoryRefused: " + state.detail);
            upscale_host::requireNonBlankPicture(capture.save(out / "memory-refused-vendor.png"),
                                                 "memory-refused-vendor");
            const unsigned attempts = prepareCalls;
            require(attempts > 0, "memory-refused (vendor) did not attempt prepare");
            for (unsigned i = 1; i <= 3; ++i)
                state = drawSettled(pipeline, world, i, false);
            require(prepareCalls == attempts, "memory-refused (vendor) retried prepare in steady frames");
            capture.stop();
        }
        require(ResourceTracker::allocations.load() > 0 && ResourceTracker::live.load() == 0,
                "memory-refused (vendor) leaked D3D12 resources across teardown");
    }

    // Part B: real D3D12 E_OUTOFMEMORY during FSR preparation -> fallback without throw, then Off -> Quality recovery.
    ResourceTracker::begin();
    {
        SimpleScene world;
        raysynapse::gpu::Quality quality{.shadowResolution = 128, .photometric = true, .virtualGeometry = 0, .occlusionCulling = false, .environment = &world.light};
        quality.temporalScale = raysynapse::gpu::TemporalScale::native;
        quality.sunCascades = 3;
        quality.pageSize = 512;
        quality.sunDistance = 40.f;
        quality.outputPass = true;
        quality.upscale = raysynapse::gpu::Upscale{.mode = raysynapse::gpu::UpscaleMode::off,
                                               .technique = raysynapse::gpu::UpscaleTechnique::fsr};
        raysynapse::gpu::Config config{.width = viewWidth, .height = viewHeight, .shaderDirectory = shaders,
                                   .debug = debug, .trackMemory = true,
                                   .softwareAdapter = software, .repeatable = true};
        raysynapse::gpu::Pipeline pipeline(world.place.scene(), config, quality);
        std::cout << "ADAPTER " << pipeline.adapter() << '\n';

        (void)drawSettled(pipeline, world, 0, true);
        (void)drawSettled(pipeline, world, 1, false);
        pipeline.setUpscale({.mode = raysynapse::gpu::UpscaleMode::quality,
                             .technique = raysynapse::gpu::UpscaleTechnique::fsr});
        ResourceTracker::refuseNextDefault.store(true, std::memory_order_release);
        bool sawMemoryRefused = false;
        auto state = drawSettled(pipeline, world, 2, false, nullptr, true, &sawMemoryRefused);
        ResourceTracker::refuseNextDefault.store(false, std::memory_order_release);
        require(ResourceTracker::refusedCount.load() == 1,
                "memory-refused (fsr) E_OUTOFMEMORY did not reach a DEFAULT allocation");
        require(sawMemoryRefused || state.reason == raysynapse::gpu::UpscaleReason::memoryRefused,
                "memory-refused (fsr) did not report memoryRefused: " + state.detail);
        // Require a live non-held fallback draw and non-blank captured frame (not a frozen held picture).
        state = drawSettled(pipeline, world, 3, false, nullptr, false, &sawMemoryRefused, true);
        require(!state.heldLastPicture, "memory-refused (fsr) stayed stuck holding the previous frame");
        require(state.reason == raysynapse::gpu::UpscaleReason::memoryRefused,
                "memory-refused (fsr) live fallback lost memoryRefused reason: " + state.detail);
        require(state.active == raysynapse::gpu::UpscaleActive::temporal ||
                state.active == raysynapse::gpu::UpscaleActive::stock ||
                state.active == raysynapse::gpu::UpscaleActive::single,
                "memory-refused (fsr) did not draw a live fallback technique");
        const auto refusedPng = out / "memory-refused-fsr.png";
        pipeline.capture(refusedPng);
        upscale_host::requireNonBlankPicture(upscale_host::readPngRgba(refusedPng), "memory-refused-fsr");

        // Off and back again retries the refusal cleanly.
        pipeline.setUpscale({.mode = raysynapse::gpu::UpscaleMode::off,
                             .technique = raysynapse::gpu::UpscaleTechnique::fsr});
        (void)drawSettled(pipeline, world, 4, true, nullptr, false, nullptr, true);
        pipeline.setUpscale({.mode = raysynapse::gpu::UpscaleMode::quality,
                             .technique = raysynapse::gpu::UpscaleTechnique::fsr});
        state = drawSettled(pipeline, world, 5, true, nullptr, false, nullptr, true);
        require(!state.heldLastPicture && state.active == raysynapse::gpu::UpscaleActive::fsr31,
                "memory-refused (fsr) did not recover to built-in FSR after Off -> Quality");
        const auto recoveredPng = out / "memory-recovered-fsr.png";
        pipeline.capture(recoveredPng);
        upscale_host::requireNonBlankPicture(upscale_host::readPngRgba(recoveredPng), "memory-recovered-fsr");
    }
    require(messages.errors.load() == 0, "D3D12 debug layer reported warnings/errors in memory-refused");
    require(ResourceTracker::allocations.load() > 0 && ResourceTracker::live.load() == 0,
            "memory-refused (fsr) leaked D3D12 resources across teardown");
    ResourceTracker::stop();
    std::cout << "PASS fallback memory-refused (vendor=memoryRefused fsr=memoryRefused recovered=fsr31 leaks=0)\n";
#endif
}

inline int spawnSelfCase(std::string_view caseName, const fs::path& out, bool debug, bool software,
                         const std::wstring& extraPrefixArgs = {}) {
    std::array<wchar_t, 32768> exe{};
    const DWORD len = GetModuleFileNameW(nullptr, exe.data(), static_cast<DWORD>(exe.size()));
    require(len > 0 && len < exe.size(), "Cannot query current executable path");
    const auto wide = [](std::string_view s) {
        return std::wstring(s.begin(), s.end());
    };
    const fs::path childOut = out / std::string(caseName);
    std::wstring cmd = L"\"" + std::wstring(exe.data(), len) + L"\" \"" + childOut.wstring() + L"\"";
    if (!extraPrefixArgs.empty())
        cmd += L" " + extraPrefixArgs;
    if (software)
        cmd += L" --software";
    if (debug)
        cmd += L" --debug";
    cmd += L" --case " + wide(caseName);

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    std::vector<wchar_t> mutableCmd(cmd.begin(), cmd.end());
    mutableCmd.push_back(L'\0');
    require(CreateProcessW(exe.data(), mutableCmd.data(), nullptr, nullptr, TRUE, 0, nullptr, nullptr, &si, &pi) != FALSE,
            "Cannot spawn fallback check child process for " + std::string(caseName));
    struct Close {
        PROCESS_INFORMATION info;
        ~Close() {
            if (info.hThread)
                CloseHandle(info.hThread);
            if (info.hProcess)
                CloseHandle(info.hProcess);
        }
    } close{pi};
    const DWORD waited = WaitForSingleObject(pi.hProcess, 120000);
    if (waited != WAIT_OBJECT_0) {
        TerminateProcess(pi.hProcess, 124);
        WaitForSingleObject(pi.hProcess, 5000);
        throw std::runtime_error("Fallback check timed out in case " + std::string(caseName));
    }
    DWORD exitCode = 1;
    require(GetExitCodeProcess(pi.hProcess, &exitCode) != FALSE, "Cannot read child exit code");
    return static_cast<int>(exitCode);
}

} // namespace detail

inline int runOne(const std::filesystem::path& shaders, const std::filesystem::path& out,
                  std::string_view caseName, bool debug, bool software) {
    if (caseName == "missing-file") {
        detail::caseMissingFile(shaders, out, debug, software);
        return 0;
    }
    if (caseName == "wrong-file") {
        detail::caseWrongFile(shaders, out, debug, software);
        return 0;
    }
    if (caseName == "foreign-card") {
        detail::caseForeignCard(shaders, out, debug, software);
        return 0;
    }
    if (caseName == "memory-refused") {
        detail::caseMemoryRefused(shaders, out, debug, software);
        return 0;
    }
    throw std::invalid_argument("Unknown fallback case: " + std::string(caseName));
}

// Runs every fallback case in its own fresh process so Context's process-wide
// graphics-startup guard never turns a second real-DLSS case into startupTooLate.
inline int runAll(const std::filesystem::path& out, bool debug, bool software,
                  const std::wstring& extraPrefixArgs = {}) {
    constexpr std::array<std::string_view, 4> cases{"missing-file", "wrong-file", "foreign-card", "memory-refused"};
    int failures = 0;
    for (const auto name : cases) {
        const int code = detail::spawnSelfCase(name, out, debug, software, extraPrefixArgs);
        if (code != 0) {
            std::cerr << "FAIL fallback " << name << " (exit " << code << ")\n";
            ++failures;
        }
    }
    if (!failures)
        std::cout << "PASS fallback all (missing-file, wrong-file, foreign-card, memory-refused; leaks=0)\n";
    return failures ? 1 : 0;
}

} // namespace upscale_fallbacks
