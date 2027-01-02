// SPDX-License-Identifier: MIT
// Windows RTX PC test host for dlss-pc.mjs. Draws the starter scene and shared
// upscaling effect scenes with DLSS, built-in FSR, or native stock rendering
// through a real presentation window so Streamline initializes before DXGI.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <d3d12.h>
#include <d3d12sdklayers.h>
#include <dxgi1_6.h>
#include <wincodec.h> // Before `far` goes away below.
#include <wrl/client.h>

#ifdef RAYSYNAPSE_ENABLE_STREAMLINE
#include <sl.h>
#endif
#undef near
#undef far
#undef small

#include "window-capture.hpp"
#include "host/world.hpp"
#include "effects.hpp"
#include <raysynapse/device/pipeline.hpp>
#include <raysynapse/render/console.hpp>
#include <raysynapse/render/profile.hpp>
#include <glm/glm.hpp>
#include <algorithm>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <type_traits>
#include <vector>

namespace {
using namespace raysynapse;
namespace fs = std::filesystem;
using Microsoft::WRL::ComPtr;

constexpr std::uint64_t memoryLimit = 1024ull * 1024ull * 1024ull;
constexpr unsigned referenceSamples = 64;

void require(bool ok, const std::string& message) {
    if (!ok)
        throw std::runtime_error(message);
}

std::string utf8(std::wstring_view wide) {
    if (wide.empty())
        return {};
    const int size = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide.data(),
                                         static_cast<int>(wide.size()), nullptr, 0, nullptr, nullptr);
    require(size > 0, "Invalid UTF-16 command-line argument");
    std::string out(static_cast<std::size_t>(size), '\0');
    require(WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide.data(),
                                static_cast<int>(wide.size()), out.data(), size, nullptr, nullptr) == size,
            "Cannot convert command-line argument to UTF-8");
    return out;
}

std::string jsonString(std::string_view text) {
    std::string out;
    render::detail::appendQuoted(out, text);
    return out;
}

// Owns the timeout event and watchdog thread together so the thread always joins
// before the handle is closed, even on early exit or exception unwind.
class Watchdog {
  public:
    explicit Watchdog(DWORD limitMs, bool closing = false) : event(CreateEventW(nullptr, TRUE, FALSE, nullptr)) {
        require(event != nullptr, "Cannot create watchdog event");
        try {
            worker = std::thread([this, limitMs, closing] {
                if (WaitForSingleObject(event, limitMs) != WAIT_OBJECT_0) {
                    std::fputs(closing ? "RUN FAIL: dlss-pc pipeline shutdown timed out\n"
                                       : "RUN FAIL: dlss-pc host process watchdog expired\n", stderr);
                    std::fflush(stderr);
                    TerminateProcess(GetCurrentProcess(), closing ? 125 : 124);
                }
            });
        } catch (...) {
            CloseHandle(event);
            throw;
        }
    }
    ~Watchdog() {
        SetEvent(event);
        if (worker.joinable())
            worker.join();
        CloseHandle(event);
    }
    Watchdog(const Watchdog&) = delete;
    Watchdog& operator=(const Watchdog&) = delete;

  private:
    HANDLE event;
    std::thread worker;
};

// Keep the window responsive while the rendering thread initializes and
// shuts down Streamline. Only this thread creates or destroys the HWND.
class PresentationWindow {
    std::promise<upscale_host::HiddenWindow*> ready;
    std::jthread owner;
  public:
    PresentationWindow(unsigned width, unsigned height)
        : owner([this, width, height](std::stop_token stop) {
            try {
                upscale_host::HiddenWindow window(width, height);
                ready.set_value(&window);
                while (!stop.stop_requested()) {
                    MsgWaitForMultipleObjectsEx(0, nullptr, 16, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
                    MSG msg{};
                    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
                        TranslateMessage(&msg);
                        DispatchMessageW(&msg);
                    }
                }
            } catch (...) {
                ready.set_exception(std::current_exception());
            }
        }) {}
    upscale_host::HiddenWindow& get() { return *ready.get_future().get(); }
};

enum class ControlKind { none, wrongJitterSign, wrongMotionScale, wrongDepthDirection };

ControlKind parseControl(std::string_view name) {
    if (name.empty() || name == "none") return ControlKind::none;
    if (name == "wrong-jitter-sign") return ControlKind::wrongJitterSign;
    if (name == "wrong-motion-scale") return ControlKind::wrongMotionScale;
    if (name == "wrong-depth-direction") return ControlKind::wrongDepthDirection;
    throw std::invalid_argument("Unknown --control value: " + std::string(name));
}

const char* controlName(ControlKind kind) {
    switch (kind) {
    case ControlKind::none: return "none";
    case ControlKind::wrongJitterSign: return "wrong-jitter-sign";
    case ControlKind::wrongMotionScale: return "wrong-motion-scale";
    case ControlKind::wrongDepthDirection: return "wrong-depth-direction";
    }
    return "none";
}

// Host-only negative-control interceptor for Streamline slSetConstants. Keeps all
// vendor DLLs untouched on disk and requires no public Config switch in raysynapse/.
class ControlHook {
  public:
    explicit ControlHook(ControlKind kind) : active(kind) {
        intercepts.store(0, std::memory_order_relaxed);
        if (kind == ControlKind::none)
            return;
#ifdef RAYSYNAPSE_ENABLE_STREAMLINE
        currentKind = kind;
        realSetConstants = nullptr;
        realGetProc = &GetProcAddress;
        patchCurrentImage();
        require(!patched.empty(), "Cannot locate GetProcAddress import slot for negative control");
#else
        throw std::runtime_error("Negative controls require RAYSYNAPSE_ENABLE_STREAMLINE=ON");
#endif
    }

    ~ControlHook() {
#ifdef RAYSYNAPSE_ENABLE_STREAMLINE
        for (const auto& entry : patched) {
            DWORD previous = 0;
            if (VirtualProtect(entry.slot, sizeof(ULONG_PTR), PAGE_READWRITE, &previous)) {
                *entry.slot = entry.original;
                DWORD ignored = 0;
                (void)VirtualProtect(entry.slot, sizeof(ULONG_PTR), previous, &ignored);
            }
        }
        patched.clear();
        if (active != ControlKind::none) {
            currentKind = ControlKind::none;
            realSetConstants = nullptr;
        }
#else
        (void)active;
#endif
    }

    ControlHook(const ControlHook&) = delete;
    ControlHook& operator=(const ControlHook&) = delete;

    static unsigned count() noexcept { return intercepts.load(std::memory_order_relaxed); }

  private:
    ControlKind active = ControlKind::none;
    static inline std::atomic<unsigned> intercepts{0};

#ifdef RAYSYNAPSE_ENABLE_STREAMLINE
    using GetProcFn = FARPROC(WINAPI*)(HMODULE, LPCSTR);
    struct PatchedSlot {
        ULONG_PTR* slot = nullptr;
        ULONG_PTR original = 0;
    };

    static inline ControlKind currentKind = ControlKind::none;
    static inline GetProcFn realGetProc = nullptr;
    static inline PFun_slSetConstants* realSetConstants = nullptr;
    std::vector<PatchedSlot> patched;

    static sl::Result hookedSetConstants(const sl::Constants& values, const sl::FrameToken& frame,
                                         const sl::ViewportHandle& viewport) {
        sl::Constants mutated = values;
        ++intercepts;
        switch (currentKind) {
        case ControlKind::wrongJitterSign:
            mutated.jitterOffset.x = -mutated.jitterOffset.x;
            mutated.jitterOffset.y = -mutated.jitterOffset.y;
            break;
        case ControlKind::wrongMotionScale:
            mutated.mvecScale.x *= 4.f;
            mutated.mvecScale.y *= 4.f;
            break;
        case ControlKind::wrongDepthDirection:
            mutated.depthInverted = (mutated.depthInverted == sl::eTrue) ? sl::eFalse : sl::eTrue;
            break;
        case ControlKind::none:
            break;
        }
        return realSetConstants(mutated, frame, viewport);
    }
    static_assert(std::is_same_v<decltype(&hookedSetConstants), PFun_slSetConstants*>);

    static FARPROC WINAPI hookedGetProcAddress(HMODULE module, LPCSTR procName) {
        FARPROC proc = realGetProc(module, procName);
        const bool byOrdinal = (reinterpret_cast<std::uintptr_t>(procName) >> 16) == 0;
        if (proc && !byOrdinal && std::strcmp(procName, "slSetConstants") == 0) {
            realSetConstants = std::bit_cast<PFun_slSetConstants*>(proc);
            return std::bit_cast<FARPROC>(&hookedSetConstants);
        }
        return proc;
    }

    void patchCurrentImage() {
        auto* const base = reinterpret_cast<std::uint8_t*>(GetModuleHandleW(nullptr));
        if (!base)
            return;
        const auto* const dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
        if (dos->e_magic != IMAGE_DOS_SIGNATURE)
            return;
        const auto* const nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
        if (nt->Signature != IMAGE_NT_SIGNATURE)
            return;
        const auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
        if (!dir.VirtualAddress || !dir.Size)
            return;
        const auto* imp = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR*>(base + dir.VirtualAddress);
        for (; imp->Name != 0; ++imp) {
            if (!imp->OriginalFirstThunk || !imp->FirstThunk)
                continue;
            const auto* orig = reinterpret_cast<const IMAGE_THUNK_DATA*>(base + imp->OriginalFirstThunk);
            auto* thunk = reinterpret_cast<IMAGE_THUNK_DATA*>(base + imp->FirstThunk);
            for (; orig->u1.AddressOfData != 0; ++orig, ++thunk) {
                if (IMAGE_SNAP_BY_ORDINAL(orig->u1.Ordinal))
                    continue;
                const auto* byName = reinterpret_cast<const IMAGE_IMPORT_BY_NAME*>(base + orig->u1.AddressOfData);
                if (std::strcmp(reinterpret_cast<const char*>(byName->Name), "GetProcAddress") != 0)
                    continue;
                auto* const slot = reinterpret_cast<ULONG_PTR*>(&thunk->u1.Function);
                DWORD previous = 0;
                if (VirtualProtect(slot, sizeof(ULONG_PTR), PAGE_READWRITE, &previous)) {
                    const ULONG_PTR original = *slot;
                    *slot = reinterpret_cast<ULONG_PTR>(&hookedGetProcAddress);
                    DWORD ignored = 0;
                    (void)VirtualProtect(slot, sizeof(ULONG_PTR), previous, &ignored);
                    patched.push_back({slot, original});
                }
            }
        }
    }
#endif
};

std::string writeStateJson(const gpu::UpscaleState& s) {
    constexpr const char* activeNames[]{"off", "dlss", "fsr4", "fsr31Runtime", "fsr31", "temporal", "stock", "single"};
    constexpr const char* reasonNames[]{
        "none", "notPrepared", "notBuilt", "backendUnavailable", "filesMissing", "signatureRejected",
        "versionRejected", "identityMissing", "startupTooLate", "driverUnsupported", "hardwareUnsupported",
        "providerUnknown", "providerSelected", "viewLimit", "sessionMismatch", "noPresentChain",
        "programMissing", "limits", "viewSizeUnsupported", "memoryBudget", "memoryRefused",
        "evaluationFailed", "deviceLost", "projectionUnsupported", "jitterDisabled", "samplingUnsupported",
        "combinationUnsupported", "thinForegroundUnsupported", "requiresNativeSize", "inspection",
        "historyUnavailable"};
    const auto avail = [&](const gpu::UpscaleAvailability& a) {
        return "{\"available\":" + std::string(a.available ? "true" : "false") +
               ",\"reason\":" + jsonString(reasonNames[static_cast<unsigned>(a.reason)]) +
               ",\"providerVersion\":" + jsonString(a.providerVersion) +
               ",\"detail\":" + jsonString(a.detail) + "}";
    };
    return "{\"requestedMode\":" + std::to_string(static_cast<unsigned>(s.requested.mode)) +
           ",\"requestedTechnique\":" + std::to_string(static_cast<unsigned>(s.requested.technique)) +
           ",\"active\":" + jsonString(activeNames[static_cast<unsigned>(s.active)]) +
           ",\"providerVersion\":" + jsonString(s.providerVersion) +
           ",\"reason\":" + jsonString(reasonNames[static_cast<unsigned>(s.reason)]) +
           ",\"detail\":" + jsonString(s.detail) +
           ",\"width\":" + std::to_string(s.width) +
           ",\"height\":" + std::to_string(s.height) +
           ",\"outputWidth\":" + std::to_string(s.outputWidth) +
           ",\"outputHeight\":" + std::to_string(s.outputHeight) +
           ",\"sceneSamples\":" + std::to_string(s.sceneSamples) +
           ",\"requestedSamples\":" + std::to_string(s.requestedSamples) +
           ",\"formatTier\":" + std::to_string(static_cast<unsigned>(s.formatTier)) +
           ",\"historyFrames\":" + std::to_string(s.historyFrames) +
           ",\"reset\":" + (s.reset ? "true" : "false") +
           ",\"preparing\":" + (s.preparing ? "true" : "false") +
           ",\"heldLastPicture\":" + (s.heldLastPicture ? "true" : "false") +
           ",\"gpuBytes\":" + std::to_string(s.gpuBytes) +
           ",\"support\":{\"dlss\":" + avail(s.support.dlss) +
           ",\"fsrRuntime\":" + avail(s.support.fsrRuntime) +
           ",\"fsr\":" + avail(s.support.fsr) +
           ",\"temporal\":" + avail(s.support.temporal) + "}}";
}

void writeFile(const fs::path& path, std::string_view text) {
    if (path.has_parent_path())
        fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary);
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
    require(bool(out), "Cannot write " + path.string());
}

// Installed on Pipeline's own ID3D12Device during the first warmup draw, after
// Streamline has finished initializing and binding the device.
struct DeviceObserve {
    using CreateFn = HRESULT(STDMETHODCALLTYPE*)(ID3D12Device*, const D3D12_HEAP_PROPERTIES*, D3D12_HEAP_FLAGS,
        const D3D12_RESOURCE_DESC*, D3D12_RESOURCE_STATES, const D3D12_CLEAR_VALUE*, REFIID, void**);
    using ComputeFn = HRESULT(STDMETHODCALLTYPE*)(ID3D12Device*, const D3D12_COMPUTE_PIPELINE_STATE_DESC*, REFIID, void**);
    using GraphicsFn = HRESULT(STDMETHODCALLTYPE*)(ID3D12Device*, const D3D12_GRAPHICS_PIPELINE_STATE_DESC*, REFIID, void**);
    using RootFn = HRESULT(STDMETHODCALLTYPE*)(ID3D12Device*, UINT, const void*, SIZE_T, REFIID, void**);

    static inline CreateFn realCreate = nullptr;
    static inline ComputeFn realCompute = nullptr;
    static inline GraphicsFn realGraphics = nullptr;
    static inline RootFn realRoot = nullptr;
    static inline void** slotCreate = nullptr;
    static inline void** slotCompute = nullptr;
    static inline void** slotGraphics = nullptr;
    static inline void** slotRoot = nullptr;
    static inline std::atomic<unsigned> allocations{0}, programs{0}, roots{0};
    static inline ComPtr<ID3D12InfoQueue> infoQueue;

    static HRESULT STDMETHODCALLTYPE makeResource(ID3D12Device* self, const D3D12_HEAP_PROPERTIES* heap,
        D3D12_HEAP_FLAGS flags, const D3D12_RESOURCE_DESC* desc, D3D12_RESOURCE_STATES state,
        const D3D12_CLEAR_VALUE* clear, REFIID iid, void** out) {
        if (!upscale_host::WindowCapture::inCaptureAlloc.load(std::memory_order_relaxed))
            ++allocations;
        return realCreate(self, heap, flags, desc, state, clear, iid, out);
    }
    static HRESULT STDMETHODCALLTYPE makeCompute(ID3D12Device* self,
        const D3D12_COMPUTE_PIPELINE_STATE_DESC* desc, REFIID iid, void** out) {
        ++programs;
        return realCompute(self, desc, iid, out);
    }
    static HRESULT STDMETHODCALLTYPE makeGraphics(ID3D12Device* self,
        const D3D12_GRAPHICS_PIPELINE_STATE_DESC* desc, REFIID iid, void** out) {
        ++programs;
        return realGraphics(self, desc, iid, out);
    }
    static HRESULT STDMETHODCALLTYPE makeRoot(ID3D12Device* self, UINT node, const void* bytes,
        SIZE_T length, REFIID iid, void** out) {
        ++roots;
        return realRoot(self, node, bytes, length, iid, out);
    }

    static void attach(void* user, ID3D12Device& device, ID3D12CommandQueue&,
                       const gpu::LastPass::Frame&) {
        const bool wantDebug = *static_cast<const bool*>(user);
        if (wantDebug && !infoQueue)
            (void)device.QueryInterface(IID_PPV_ARGS(&infoQueue));
        if (slotCreate)
            return;
        const auto patch = [&]<class Fn>(unsigned index, void**& slot, Fn& saved, Fn replacement) {
            void** const entry = &(*reinterpret_cast<void***>(&device))[index];
            DWORD previous = 0;
            require(VirtualProtect(entry, sizeof(void*), PAGE_READWRITE, &previous) != FALSE,
                    "Cannot install post-init D3D12 observer");
            saved = reinterpret_cast<Fn>(*entry);
            *entry = reinterpret_cast<void*>(replacement);
            slot = entry;
            DWORD ignored = 0;
            (void)VirtualProtect(entry, sizeof(void*), previous, &ignored);
        };
        patch(10, slotGraphics, realGraphics, &makeGraphics);
        patch(11, slotCompute, realCompute, &makeCompute);
        patch(16, slotRoot, realRoot, &makeRoot);
        patch(27, slotCreate, realCreate, &makeResource);
    }

    static void drainQueue(std::vector<std::string>& out, std::mutex& mutex, std::atomic<unsigned>& count) {
        if (!infoQueue)
            return;
        const UINT64 stored = infoQueue->GetNumStoredMessagesAllowedByRetrievalFilter();
        for (UINT64 i = 0; i < stored; ++i) {
            SIZE_T bytes = 0;
            (void)infoQueue->GetMessage(i, nullptr, &bytes);
            if (!bytes)
                continue;
            std::vector<std::byte> storage(bytes);
            auto* message = reinterpret_cast<D3D12_MESSAGE*>(storage.data());
            if (SUCCEEDED(infoQueue->GetMessage(i, message, &bytes)) &&
                message->Severity <= D3D12_MESSAGE_SEVERITY_WARNING) {
                ++count;
                std::lock_guard lock(mutex);
                out.emplace_back(message->pDescription ? message->pDescription : "D3D12 validation message");
            }
        }
        infoQueue->ClearStoredMessages();
    }

    static void stop() {
        const auto restore = [](void**& slot, void* original) {
            if (!slot || !original)
                return;
            DWORD previous = 0;
            if (VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &previous)) {
                *slot = original;
                DWORD ignored = 0;
                (void)VirtualProtect(slot, sizeof(void*), previous, &ignored);
            }
            slot = nullptr;
        };
        restore(slotGraphics, reinterpret_cast<void*>(realGraphics));
        restore(slotCompute, reinterpret_cast<void*>(realCompute));
        restore(slotRoot, reinterpret_cast<void*>(realRoot));
        restore(slotCreate, reinterpret_cast<void*>(realCreate));
        realGraphics = nullptr;
        realCompute = nullptr;
        realRoot = nullptr;
        realCreate = nullptr;
        infoQueue.Reset();
    }
};

gpu::UpscaleMode parseMode(std::string_view name) {
    if (name == "off") return gpu::UpscaleMode::off;
    if (name == "native") return gpu::UpscaleMode::native;
    if (name == "quality") return gpu::UpscaleMode::quality;
    if (name == "balanced") return gpu::UpscaleMode::balanced;
    if (name == "performance") return gpu::UpscaleMode::performance;
    if (name == "ultraPerformance") return gpu::UpscaleMode::ultraPerformance;
    throw std::invalid_argument("Unknown upscaling mode: " + std::string(name));
}

std::string modeName(gpu::UpscaleMode mode) {
    switch (mode) {
    case gpu::UpscaleMode::off: return "off";
    case gpu::UpscaleMode::native: return "native";
    case gpu::UpscaleMode::quality: return "quality";
    case gpu::UpscaleMode::balanced: return "balanced";
    case gpu::UpscaleMode::performance: return "performance";
    case gpu::UpscaleMode::ultraPerformance: return "ultraPerformance";
    }
    return "unknown";
}

std::vector<std::string> splitCsv(std::string_view text) {
    std::vector<std::string> out;
    std::size_t start = 0;
    while (start <= text.size()) {
        const std::size_t comma = text.find(',', start);
        const std::size_t end = comma == std::string_view::npos ? text.size() : comma;
        if (end > start)
            out.emplace_back(text.substr(start, end - start));
        if (comma == std::string_view::npos)
            break;
        start = comma + 1;
    }
    return out;
}

struct Options {
    fs::path playerRoot;
    fs::path outDir;
    std::string scene = "starter";
    std::string labelPrefix;
    std::string provider = "dlss";
    std::vector<std::string> modes{"native", "quality", "balanced", "performance", "ultraPerformance"};
    unsigned width = 1920, height = 1080;
    unsigned resizeMidWidth = 0, resizeMidHeight = 0;
    unsigned frames = 40;
    unsigned otherFrames = 0;
    std::vector<unsigned> captures{8, 39, 40};
    std::vector<unsigned> referenceFrames;
    std::string motion = "moving";
    unsigned cutFrame = 0;
    fs::path runtimeDir;
    std::string projectId = "9f4b2c1a-7d3e-4e85-b6a1-2084d9f1c3e7";
    std::string engineVersion = "1.0";
    std::uint32_t applicationId = 0;
    ControlKind control = ControlKind::none;
    bool debug = false;
    bool reversedDepth = false;
    bool hdrOff = false;
    bool checkAutomatic = false;
    bool checkOneSample = false;
    bool memorySoak = false;
    bool allowLargeDxgi = false;
    unsigned timeoutSeconds = 180;
};

Options parseArgs(int argc, wchar_t** argv) {
    require(argc >= 3, "Usage: playtest.exe <player folder> <output folder> --scene <name> --provider <dlss|fsr|native|dlss-fallback> ...");
    Options o;
    o.playerRoot = fs::absolute(argv[1]);
    o.outDir = fs::absolute(argv[2]);
    for (int i = 3; i < argc; ++i) {
        const std::string arg = utf8(argv[i]);
        const auto next = [&](const char* flag) {
            require(i + 1 < argc, std::string("Missing value for ") + flag);
            return utf8(argv[++i]);
        };
        if (arg == "--debug") o.debug = true;
        else if (arg == "--reversed-depth") o.reversedDepth = true;
        else if (arg == "--hdr-off") o.hdrOff = true;
        else if (arg == "--check-automatic") o.checkAutomatic = true;
        else if (arg == "--check-one-sample") o.checkOneSample = true;
        else if (arg == "--memory-soak") o.memorySoak = true;
        else if (arg == "--allow-large-dxgi") o.allowLargeDxgi = true;
        else if (arg == "--scene") o.scene = next("--scene");
        else if (arg == "--label") o.labelPrefix = next("--label");
        else if (arg == "--provider") o.provider = next("--provider");
        else if (arg == "--modes") o.modes = splitCsv(next("--modes"));
        else if (arg == "--motion") o.motion = next("--motion");
        else if (arg == "--control") o.control = parseControl(next("--control"));
        else if (arg == "--width") o.width = static_cast<unsigned>(std::stoul(next("--width")));
        else if (arg == "--height") o.height = static_cast<unsigned>(std::stoul(next("--height")));
        else if (arg == "--resize-mid") {
            const std::string sz = next("--resize-mid");
            const std::size_t x = sz.find_first_of("xX");
            require(x != std::string::npos && x > 0 && x + 1 < sz.size(), "Invalid --resize-mid WxH");
            o.resizeMidWidth = static_cast<unsigned>(std::stoul(sz.substr(0, x)));
            o.resizeMidHeight = static_cast<unsigned>(std::stoul(sz.substr(x + 1)));
        } else if (arg == "--frames") o.frames = static_cast<unsigned>(std::stoul(next("--frames")));
        else if (arg == "--other-frames") o.otherFrames = static_cast<unsigned>(std::stoul(next("--other-frames")));
        else if (arg == "--cut-frame") o.cutFrame = static_cast<unsigned>(std::stoul(next("--cut-frame")));
        else if (arg == "--captures" || arg == "--reference64") {
            auto& frames = arg == "--captures" ? o.captures : o.referenceFrames;
            frames.clear();
            for (const auto& item : splitCsv(next(arg.c_str())))
                frames.push_back(static_cast<unsigned>(std::stoul(item)));
        } else if (arg == "--runtime") {
            require(i + 1 < argc, "Missing value for --runtime");
            o.runtimeDir = fs::absolute(argv[++i]);
        } else if (arg == "--project-id") o.projectId = next("--project-id");
        else if (arg == "--engine-version") o.engineVersion = next("--engine-version");
        else if (arg == "--app-id") o.applicationId = static_cast<std::uint32_t>(std::stoul(next("--app-id")));
        else if (arg == "--timeout") o.timeoutSeconds = static_cast<unsigned>(std::stoul(next("--timeout")));
        else throw std::invalid_argument("Unknown option: " + arg);
    }
    require(o.provider == "dlss" || o.provider == "fsr" || o.provider == "native" || o.provider == "dlss-fallback",
            "Invalid --provider");
    require(o.motion == "moving" || o.motion == "still" || o.motion == "cut", "Invalid --motion");
    require(o.width >= 64 && o.width <= 3840 && o.height >= 64 && o.height <= 2160, "Invalid output size");
    require(o.frames >= 1 && o.frames <= 1000, "Invalid --frames (must be 1..1000)");
    for (unsigned frame : o.referenceFrames)
        require(o.provider == "native" && frame >= 1 && frame <= o.frames,
                "--reference64 requires native frame numbers within the sequence");
    if (o.resizeMidWidth || o.resizeMidHeight) {
        require(o.resizeMidWidth >= 64 && o.resizeMidWidth <= 3840 &&
                o.resizeMidHeight >= 64 && o.resizeMidHeight <= 2160 &&
                (o.resizeMidWidth != o.width || o.resizeMidHeight != o.height),
                "Invalid --resize-mid dimensions");
    }
    if (o.provider == "dlss" || o.provider == "dlss-fallback")
        require(!o.runtimeDir.empty(), "--provider dlss/dlss-fallback requires --runtime <folder>");
    if (o.labelPrefix.empty())
        o.labelPrefix = o.scene;
    if (o.width * o.height > 2560u * 1440u)
        o.allowLargeDxgi = true;
    return o;
}

const EffectScene* findEffect(std::string_view name) {
    if (name == "starter")
        return nullptr;
    for (const auto& scene : effectScenes())
        if (name == scene.name)
            return &scene;
    throw std::invalid_argument("Unknown scene: " + std::string(name));
}

struct DrawnFrame {
    gpu::FrameStats::Totals draws{};
    gpu::UpscaleState state{};
    bool hasTargetState = false;
    gpu::UpscaleState targetState{};
    double cpuMs = 0.;
    unsigned allocations = 0, compilations = 0, rootSignatures = 0;
};

DrawnFrame drawOne(gpu::Pipeline& pipeline, host::World& world, const EffectScene* effect,
                   const Options& opt, unsigned frameNumber, unsigned width, unsigned height,
                   bool cut, std::uint32_t shot, upscale_host::WindowCapture& capture,
                   bool armCapture, bool synchronize, bool trackTarget, bool fixedTime = false) {
    float turn = .55f;
    float timeSeconds = static_cast<float>(frameNumber) / 60.f;
    if (effect != nullptr) {
        turn = .55f + static_cast<float>(frameNumber) * .002f;
    } else if (opt.motion == "still") {
        turn = .55f;
        timeSeconds = 0.f;
    } else if (opt.motion == "cut") {
        const unsigned cutAt = opt.cutFrame ? opt.cutFrame : (std::max)(2u, opt.frames / 2u);
        const float jump = frameNumber >= cutAt ? 1.8f : 0.f;
        turn = .55f + jump + static_cast<float>(frameNumber) * .015f;
    } else {
        turn = .55f + static_cast<float>(frameNumber) * .015f;
    }

    const glm::vec3 focus(0.f, .8f, 0.f);
    const glm::vec3 eye = focus + glm::vec3(std::sin(turn) * 4.f, 1.3f, std::cos(turn) * 4.f);
    const render::Perspective camera{eye, glm::normalize(focus - eye), .8f,
                                     static_cast<float>(width) / static_cast<float>(height), .05f, 80.f};
    render::ViewInput view{.camera = camera, .width = width, .height = height,
                           .time = timeSeconds,
                           .sampling = render::Sampling::temporal, .jitter = true, .cut = cut, .shot = shot};
    gpu::Lighting light;
    light.clear = glm::vec4(world.sky, 1.f);
    light.direction = glm::normalize(world.sunToward);
    light.radiance = world.sunLight;
    gpu::Effects effects;
    effects.center = {0.f, 0.f, 0.f};
    effects.extent = 12.f;
    effects.environmentScale = .6f;
    effects.packedMotion = true;
    if (fixedTime) {
        // The HUD scene also draws its target inside the frame callback.
        view.period = referenceSamples;
        effects.feedback = 0;
    }
    if (effect && effect->frame) {
        EffectFrame now{frameNumber, view, light, effects, pipeline, world};
        effect->frame(now);
    }
    if (fixedTime) {
        // Only the first sample starts a new shot, even on a scripted cut.
        view.cut = cut;
        effects.exposure.seconds = 0;
    }
    effects.lastPass = &capture;
    if (armCapture)
        capture.arm();
    const unsigned allocBefore = DeviceObserve::allocations.load();
    const unsigned progBefore = DeviceObserve::programs.load();
    const unsigned rootBefore = DeviceObserve::roots.load();
    const auto start = std::chrono::steady_clock::now();
    if (synchronize) {
        pipeline.resize(width, height);
        (void)world.sync(pipeline);
    }
    DrawnFrame out;
    pipeline.draw(view, light, effects, world.stage.policy(), nullptr, &out.draws);
    out.cpuMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    out.state = pipeline.upscaleState();
    if (trackTarget) {
        out.hasTargetState = true;
        out.targetState = pipeline.upscaleState(0);
    }
    out.allocations = DeviceObserve::allocations.load() - allocBefore;
    out.compilations = DeviceObserve::programs.load() - progBefore;
    out.rootSignatures = DeviceObserve::roots.load() - rootBefore;
    return out;
}

// Run after profiling. Hold the scene and camera at the requested time while
// the native rasterizer advances through one full jitter period.
void saveReference(gpu::Pipeline& pipeline, host::World& world, const EffectScene* effect,
                   upscale_host::WindowCapture& capture, const Options& opt, unsigned frame) {
    const unsigned cutAt = opt.cutFrame ? opt.cutFrame : (std::max)(2u, opt.frames / 2u);
    const unsigned shot = opt.motion == "cut" && frame >= cutAt ? 2u : 1u;
    std::vector<std::uint16_t> sums(static_cast<std::size_t>(opt.width) * opt.height * 4);
    pipeline.reset();
    for (unsigned sample = 0; sample < referenceSamples; ++sample) {
        const auto drawn = drawOne(pipeline, world, effect, opt, frame, opt.width, opt.height,
                                   sample == 0, shot, capture, true, true, opt.scene == "hud-feed", true);
        require(drawn.draws.views == 1 && !drawn.state.preparing && !drawn.state.heldLastPicture &&
                    drawn.state.active == gpu::UpscaleActive::off && pipeline.rasterProfile().sceneSamples == 4 &&
                    (!drawn.hasTargetState || (!drawn.targetState.preparing && !drawn.targetState.heldLastPicture)),
                "Expected a new native 4x picture for every reference sample");
        const auto pixels = capture.readPixels();
        require(pixels.size() == sums.size(), "Unexpected reference size");
        upscale_host::requireNonBlankPicture(pixels, "fixed-time reference");
        for (std::size_t i = 0; i < pixels.size(); ++i)
            sums[i] += pixels[i];
    }
    // Keep exact display-code sums. Rounding the mean to PNG bytes changes small errors.
    static_assert(std::endian::native == std::endian::little);
    writeFile(opt.outDir / ("reference64-" + std::to_string(frame) + ".rgba16"),
              {reinterpret_cast<const char*>(sums.data()), sums.size() * sizeof(sums[0])});
}

std::string runMode(gpu::Pipeline& pipeline, host::World& world, const EffectScene* effect,
                    upscale_host::HiddenWindow& window, upscale_host::WindowCapture& capture,
                    const Options& opt, const std::string& label, unsigned count,
                    const std::vector<unsigned>& captureFrames, bool expectUpscaling,
                    gpu::UpscaleActive expectedActive, bool allowFallbackMode,
                    std::vector<std::string>& validationMessages, std::mutex& validationMutex,
                    std::atomic<unsigned>& validationCount) {
    const bool trackTarget = opt.scene == "hud-feed";
    const auto began = std::chrono::steady_clock::now();
    constexpr unsigned quietTarget = 12;
    unsigned quiet = 0, known = DeviceObserve::programs.load(), warm = 0;
    const auto warmLimit = std::chrono::steady_clock::now() + std::chrono::seconds(45);
    for (; warm < 200 && quiet < quietTarget && std::chrono::steady_clock::now() < warmLimit; ++warm) {
        const auto drawn = drawOne(pipeline, world, effect, opt, 1, opt.width, opt.height, warm == 0, 1,
                                   capture, false, warm == 0, trackTarget);
        const unsigned now = DeviceObserve::programs.load();
        const bool activeMatch = !expectUpscaling || (effect && effect->fallback) || allowFallbackMode ||
                                 drawn.state.active == expectedActive;
        const bool fallbackMatch = !allowFallbackMode || drawn.state.active == gpu::UpscaleActive::fsr31;
        const bool targetReady = !trackTarget ||
                                 (!drawn.targetState.preparing &&
                                  (!expectUpscaling || (effect && effect->fallback) || allowFallbackMode ||
                                   drawn.targetState.active == expectedActive));
        const bool ready = drawn.draws.views == 1 && !drawn.state.preparing && !drawn.state.heldLastPicture &&
                           targetReady && !pipeline.compiling() && !pipeline.openSkyState().cloudsComing &&
                           now == known && activeMatch && fallbackMatch;
        quiet = ready ? quiet + 1 : 0;
        known = now;
        // Give the shader worker time to finish within the existing poll and time limits.
        if (!ready) {
            const bool preparing = drawn.state.preparing || pipeline.compiling() ||
                                   (trackTarget && drawn.targetState.preparing);
            std::this_thread::sleep_for(std::chrono::milliseconds(preparing ? 25 : 1));
        }
    }

    render::Profiler profiler;
    pipeline.reset();
    profiler.start();

    std::string framesJson = "[";
    std::string lastStateJson;
    std::string lastTargetStateJson;
    std::string lastMemoryJson;
    unsigned held = 0;
    bool resizeMidObserved = false;
    bool resizeBackObserved = false;
    bool cutObserved = false;
    const bool doResize = opt.resizeMidWidth != 0 && opt.resizeMidHeight != 0;
    const unsigned resizeToMidFrame = doResize ? (std::max)(4u, count / 3u) : 0u;
    const unsigned resizeBackFrame = doResize ? (std::max)(resizeToMidFrame + 4u, (2u * count) / 3u) : 0u;
    const unsigned cutAt = (opt.motion == "cut") ? (opt.cutFrame ? opt.cutFrame : (std::max)(2u, count / 2u)) : 0u;
    unsigned curW = opt.width, curH = opt.height;
    std::vector<std::string> savedPictures;

    for (unsigned i = 1; i <= count; ++i) {
        profiler.frame();
        if (doResize && i == resizeToMidFrame) {
            curW = opt.resizeMidWidth;
            curH = opt.resizeMidHeight;
            SetWindowPos(window.handle, nullptr, 0, 0, static_cast<int>(curW), static_cast<int>(curH),
                         SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
            pipeline.resize(curW, curH);
        } else if (doResize && i == resizeBackFrame) {
            curW = opt.width;
            curH = opt.height;
            SetWindowPos(window.handle, nullptr, 0, 0, static_cast<int>(curW), static_cast<int>(curH),
                         SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
            pipeline.resize(curW, curH);
        }
        const bool isCutFrame = (i == 1) || (cutAt != 0 && i == cutAt);
        const std::uint32_t shot = (cutAt != 0 && i >= cutAt) ? 2u : 1u;
        const bool wantPng = std::ranges::find(captureFrames, i) != captureFrames.end() || i == count;
        const auto drawn = drawOne(pipeline, world, effect, opt, i, curW, curH, isCutFrame, shot,
                                   capture, wantPng, true, trackTarget);
        if (cutAt != 0 && i == cutAt && drawn.draws.views == 1)
            cutObserved = true;
        if (doResize && i >= resizeToMidFrame && i < resizeBackFrame && !drawn.state.preparing &&
            ((!expectUpscaling && drawn.draws.views == 1) ||
             (drawn.state.outputWidth == opt.resizeMidWidth && drawn.state.outputHeight == opt.resizeMidHeight &&
              drawn.state.active == expectedActive)))
            resizeMidObserved = true;
        if (doResize && i >= resizeBackFrame && !drawn.state.preparing &&
            ((!expectUpscaling && drawn.draws.views == 1) ||
             (drawn.state.outputWidth == opt.width && drawn.state.outputHeight == opt.height &&
              drawn.state.active == expectedActive)))
            resizeBackObserved = true;
        if (wantPng) {
            const std::string fileName = label + "-" + (i < 10 ? "0" : "") + std::to_string(i) + ".png";
            const auto pixels = capture.save(opt.outDir / "pictures" / fileName);
            upscale_host::requireNonBlankPicture(pixels, fileName.c_str());
            savedPictures.push_back(fileName);
        }
        DeviceObserve::drainQueue(validationMessages, validationMutex, validationCount);
        const auto mem = pipeline.memory();
        require(mem.tracked, label + ": Pipeline::memory() tracking unavailable");
        if (!opt.allowLargeDxgi) {
            require(mem.bytes <= memoryLimit && mem.peak <= memoryLimit,
                    label + ": tracked GPU memory exceeded 1 GiB");
            if (mem.used)
                require(*mem.used <= memoryLimit, label + ": DXGI process GPU memory exceeded 1 GiB");
        }
        if (drawn.state.heldLastPicture)
            ++held;
        lastStateJson = writeStateJson(drawn.state);
        if (drawn.hasTargetState)
            lastTargetStateJson = writeStateJson(drawn.targetState);
        lastMemoryJson = mem.json();
        if (i > 1)
            framesJson += ",";
        framesJson += "{\"frame\":" + std::to_string(i) +
                      ",\"views\":" + std::to_string(drawn.draws.views) +
                      ",\"cpuMs\":" + std::to_string(drawn.cpuMs) +
                      ",\"allocations\":" + std::to_string(drawn.allocations) +
                      ",\"compilations\":" + std::to_string(drawn.compilations) +
                      ",\"rootSignatures\":" + std::to_string(drawn.rootSignatures) +
                      ",\"rasterSamples\":" + std::to_string(pipeline.rasterProfile().sceneSamples) +
                      ",\"cloudsComing\":" + (pipeline.openSkyState().cloudsComing ? "true" : "false") +
                      ",\"state\":" + lastStateJson +
                      (drawn.hasTargetState ? ",\"targetState\":" + lastTargetStateJson : std::string{}) +
                      ",\"memory\":" + lastMemoryJson + "}";
    }
    framesJson += "]";
    // Flush GPU timestamp query slots from the last measured frames without
    // polluting Profiler::summary() or trace().
    for (unsigned flush = 0; flush < 4; ++flush) {
        profiler.frame();
        profiler.skip();
        (void)drawOne(pipeline, world, effect, opt, count, curW, curH, false,
                      (cutAt != 0 && count >= cutAt) ? 2u : 1u, capture, false, false, trackTarget);
        std::this_thread::sleep_for(std::chrono::milliseconds(4));
    }
    DeviceObserve::drainQueue(validationMessages, validationMutex, validationCount);
    const std::string traceJson = profiler.trace();
    const std::string profileJson = profiler.json();
    profiler.stop();

    writeFile(opt.outDir / (label + "-frames.json"), framesJson);
    writeFile(opt.outDir / (label + "-trace.json"), traceJson);
    writeFile(opt.outDir / (label + "-profile.json"), profileJson);

    const double elapsedMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - began).count();
    std::string picturesJson = "[";
    for (std::size_t i = 0; i < savedPictures.size(); ++i) {
        if (i)
            picturesJson += ",";
        picturesJson += jsonString(savedPictures[i]);
    }
    picturesJson += "]";
    std::string summary = "{\"label\":" + jsonString(label) +
                          ",\"frames\":" + std::to_string(count) +
                          ",\"warm\":" + std::to_string(warm) +
                          ",\"settled\":" + (quiet == quietTarget ? "true" : "false") +
                          ",\"held\":" + std::to_string(held) +
                          ",\"elapsedMs\":" + std::to_string(elapsedMs) +
                          ",\"cutObserved\":" + (cutObserved ? "true" : "false") +
                          ",\"resizeMidObserved\":" + (resizeMidObserved ? "true" : "false") +
                          ",\"resizeBackObserved\":" + (resizeBackObserved ? "true" : "false") +
                          ",\"pictures\":" + picturesJson +
                          ",\"state\":" + lastStateJson +
                          (!lastTargetStateJson.empty() ? ",\"targetState\":" + lastTargetStateJson : std::string{}) +
                          ",\"memory\":" + lastMemoryJson + "}";
    writeFile(opt.outDir / (label + "-summary.json"), summary);
    std::cout << "DONE " << label << " warm=" << warm << " frames=" << count
              << " elapsedMs=" << static_cast<unsigned>(elapsedMs) << std::endl;
    return summary;
}

} // namespace

int wmain(int argc, wchar_t** argv) try {
    const Options opt = parseArgs(argc, argv);
    fs::create_directories(opt.outDir);
    fs::create_directories(opt.outDir / "pictures");
    const EffectScene* const effect = findEffect(opt.scene);

    const Watchdog watchdog(opt.timeoutSeconds * 1000u);
    const ControlHook controlHook(opt.control);

    std::atomic<unsigned> validationCount{0};
    std::mutex validationMutex;
    std::vector<std::string> validationMessages;
    render::Log diagnostics;
    diagnostics.show(render::LogLevel::detail);
    diagnostics.pass([&](const render::LogLine& line) {
        if (line.topic == "gpu" && line.text.starts_with("D3D12 [") &&
            line.level >= render::LogLevel::warning) {
            ++validationCount;
            std::lock_guard lock(validationMutex);
            validationMessages.push_back(line.text);
            std::cerr << line.text << '\n';
        }
    });
    diagnostics.start();

    std::string adapterName;
    bool observedOutputHdr = false;
    std::vector<std::string> runSummaries;

    const auto writeReport = [&](const char* name) {
        std::string messagesJson = "[";
        {
            std::lock_guard lock(validationMutex);
            for (std::size_t i = 0; i < validationMessages.size(); ++i) {
                if (i)
                    messagesJson += ",";
                messagesJson += jsonString(validationMessages[i]);
            }
        }
        messagesJson += "]";

        std::string runsJson = "[";
        for (std::size_t i = 0; i < runSummaries.size(); ++i) {
            if (i)
                runsJson += ",";
            runsJson += runSummaries[i];
        }
        runsJson += "]";

        const std::string report = "{\"scene\":" + jsonString(opt.scene) +
                                   ",\"labelPrefix\":" + jsonString(opt.labelPrefix) +
                                   ",\"provider\":" + jsonString(opt.provider) +
                                   ",\"motion\":" + jsonString(opt.motion) +
                                   ",\"reversedDepth\":" + (opt.reversedDepth ? "true" : "false") +
                                   ",\"outputHdr\":" + (observedOutputHdr ? "true" : "false") +
                                   ",\"control\":" + jsonString(controlName(opt.control)) +
                                   ",\"controlIntercepts\":" + std::to_string(ControlHook::count()) +
                                   ",\"fallback\":" + (effect && effect->fallback ? jsonString(effect->fallback) : "null") +
                                   ",\"adapter\":" + jsonString(adapterName) +
                                   ",\"width\":" + std::to_string(opt.width) +
                                   ",\"height\":" + std::to_string(opt.height) +
                                   ",\"debug\":" + (opt.debug ? "true" : "false") +
                                   ",\"debugMessages\":" + std::to_string(validationCount.load()) +
                                   ",\"messages\":" + messagesJson +
                                   ",\"runs\":" + runsJson + "}";
        writeFile(opt.outDir / name, report);
    };

    const auto executePipeline = [&](bool oneSampleStock, bool useUpscaling,
                                     gpu::UpscaleTechnique tech,
                                     const std::vector<gpu::UpscaleMode>& modeList,
                                     bool includeAutoAndOff, bool allowFallbackMode) {
        PresentationWindow presentation(opt.width, opt.height);
        auto& window = presentation.get();
        upscale_host::WindowCapture capture;
        bool wantDebug = opt.debug;
        capture.observer = &DeviceObserve::attach;
        capture.observerUser = &wantDebug;

        host::World world(opt.playerRoot / "content");
        materials::Environment sky = host::makeSky();
        if (effect && effect->build)
            effect->build(world);

        gpu::Config config{.width = opt.width, .height = opt.height,
                           .shaderDirectory = opt.playerRoot / "shaders",
                           .window = window.handle,
                           .debug = opt.debug,
                           .trackMemory = true,
                           .vsync = false,
                           .repeatable = true};
        if (tech == gpu::UpscaleTechnique::dlss && useUpscaling) {
            config.vendorUpscaling = {.projectId = opt.applicationId ? std::string{} : opt.projectId,
                                      .engineVersion = opt.engineVersion,
                                      .applicationId = opt.applicationId,
                                      .nvidiaRuntime = opt.runtimeDir};
        }

        gpu::Quality quality{.shadowResolution = 512,
                             .sceneSamples = oneSampleStock ? 1u : 4u,
                             .photometric = true,
                             .reversedDepth = opt.reversedDepth,
                             .virtualGeometry = 0,
                             .environment = &sky};
        quality.temporalScale = gpu::TemporalScale::native;
        quality.temporalHistory = gpu::TemporalHistory::output;
        if (useUpscaling)
            quality.upscale = gpu::Upscale{.mode = modeList.front(), .technique = tech};
        if (effect && effect->quality)
            effect->quality(quality);

        std::unique_ptr<Watchdog> shutdownWatch;
        gpu::Pipeline pipeline(world.stage.scene(), config, quality);
        struct StopHooks {
            upscale_host::WindowCapture& cap;
            ~StopHooks() {
                cap.stop();
                DeviceObserve::stop();
            }
        } stopHooks{capture};
        adapterName = pipeline.adapter();
        if (effect && effect->ready)
            effect->ready(pipeline, world);
        if (useUpscaling && opt.scene == "hud-feed")
            pipeline.setUpscale(0, {.mode = modeList.front(), .technique = tech});
        if (opt.hdrOff && opt.scene != "hdr-output")
            pipeline.setOutput({.hdr = gpu::Hdr::off});
        observedOutputHdr = pipeline.output().hdr;

        const auto setViewUpscale = [&](gpu::Upscale request) {
            pipeline.setUpscale(request);
            if (opt.scene == "hud-feed")
                pipeline.setUpscale(0, request);
        };

        if (!useUpscaling) {
            const std::string label = opt.labelPrefix + (oneSampleStock ? "-native-1x" : "-native-4x");
            runSummaries.push_back(runMode(pipeline, world, effect, window, capture, opt, label, opt.frames,
                                           opt.captures, false, gpu::UpscaleActive::off, false,
                                           validationMessages, validationMutex, validationCount));
            if (!oneSampleStock)
                for (unsigned frame : opt.referenceFrames)
                    saveReference(pipeline, world, effect, capture, opt, frame);
        } else {
            const gpu::UpscaleActive expected = tech == gpu::UpscaleTechnique::dlss
                ? gpu::UpscaleActive::dlss : gpu::UpscaleActive::fsr31;
            const std::string providerTag = allowFallbackMode ? "dlss-fallback"
                                          : (tech == gpu::UpscaleTechnique::dlss ? "dlss" : "fsr");
            for (std::size_t idx = 0; idx < modeList.size(); ++idx) {
                const auto mode = modeList[idx];
                if (idx > 0)
                    setViewUpscale({.mode = mode, .technique = tech});
                const bool fullLength = !opt.otherFrames || mode == gpu::UpscaleMode::quality || opt.scene == "starter";
                const unsigned count = fullLength ? opt.frames : opt.otherFrames;
                const auto caps = fullLength ? opt.captures : std::vector<unsigned>{count > 1 ? count - 1 : count, count};
                const std::string label = opt.labelPrefix + "-" + providerTag + "-" + modeName(mode);
                runSummaries.push_back(runMode(pipeline, world, effect, window, capture, opt, label, count, caps,
                                               true, expected, allowFallbackMode,
                                               validationMessages, validationMutex, validationCount));
            }
            if (includeAutoAndOff) {
                setViewUpscale({.mode = gpu::UpscaleMode::quality, .technique = gpu::UpscaleTechnique::automatic});
                runSummaries.push_back(runMode(pipeline, world, effect, window, capture, opt,
                                               opt.labelPrefix + "-dlss-automatic-quality", 8, {8},
                                               true, gpu::UpscaleActive::dlss, false,
                                               validationMessages, validationMutex, validationCount));
                setViewUpscale({.mode = gpu::UpscaleMode::off, .technique = gpu::UpscaleTechnique::automatic});
                runSummaries.push_back(runMode(pipeline, world, effect, window, capture, opt,
                                               opt.labelPrefix + "-dlss-off", 8, {8},
                                               false, gpu::UpscaleActive::off, false,
                                               validationMessages, validationMutex, validationCount));
                // Switch back to DLSS after Off to prove clean recovery.
                setViewUpscale({.mode = gpu::UpscaleMode::quality, .technique = gpu::UpscaleTechnique::dlss});
                runSummaries.push_back(runMode(pipeline, world, effect, window, capture, opt,
                                               opt.labelPrefix + "-dlss-back", 16, {15, 16},
                                               true, gpu::UpscaleActive::dlss, false,
                                               validationMessages, validationMutex, validationCount));
            }
        }
        DeviceObserve::drainQueue(validationMessages, validationMutex, validationCount);
        capture.stop();
        DeviceObserve::stop();
        if (opt.provider == "dlss") {
            // Preserve the pictures and diagnostics if the driver stalls during teardown.
            // Only a clean exit produces run.json. A timeout always fails the proof.
            writeReport("captured.json");
            shutdownWatch = std::make_unique<Watchdog>(2000u, true);
        }
    };

    if (opt.provider == "native") {
        executePipeline(false, false, gpu::UpscaleTechnique::automatic, {}, false, false);
        if (opt.checkOneSample)
            executePipeline(true, false, gpu::UpscaleTechnique::automatic, {}, false, false);
    } else if (opt.provider == "dlss-fallback") {
        executePipeline(false, true, gpu::UpscaleTechnique::dlss, {gpu::UpscaleMode::quality}, false, true);
    } else {
        std::vector<gpu::UpscaleMode> parsed;
        for (const auto& name : opt.modes)
            parsed.push_back(parseMode(name));
        require(!parsed.empty(), "At least one upscaling mode is required");
        const gpu::UpscaleTechnique tech = opt.provider == "dlss"
            ? gpu::UpscaleTechnique::dlss : gpu::UpscaleTechnique::fsr;
        executePipeline(false, true, tech, parsed, opt.provider == "dlss" && opt.checkAutomatic, false);
    }

    writeReport("run.json");
    std::cout << "RUN OK scene=" << opt.labelPrefix << " provider=" << opt.provider
              << " adapter=" << adapterName << " debugMessages=" << validationCount.load() << '\n';
    return 0;
} catch (const std::exception& error) {
    std::cerr << "RUN FAIL: " << error.what() << '\n';
    return 1;
}
