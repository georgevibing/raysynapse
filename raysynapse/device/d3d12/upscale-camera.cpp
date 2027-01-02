#include "upscale-camera.hpp"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <format>
#include <future>
#include <new>
#include <stdexcept>
#include <unordered_map>
#include <utility>

namespace raysynapse::gpu::d3d12 {
namespace {
std::vector<std::byte> copy(D3D12_SHADER_BYTECODE code) {
    if (!code.BytecodeLength) return {};
    const auto* begin = static_cast<const std::byte*>(code.pShaderBytecode);
    return {begin, begin + code.BytecodeLength};
}
// All pointers in the deferred descriptor point into this owned recipe or its
// root signature. Camera programs have no tessellation, stream output or cache
// blob. Vertex input names need their own copies as a host may supply them.
struct Recipe {
    D3D12_GRAPHICS_PIPELINE_STATE_DESC desc;
    ComPtr<ID3D12RootSignature> root;
    std::vector<std::byte> vertex;
    std::vector<D3D12_INPUT_ELEMENT_DESC> inputs;
    std::vector<std::string> semantics;
    std::filesystem::path pixel;

    Recipe(const D3D12_GRAPHICS_PIPELINE_STATE_DESC& value, std::filesystem::path fragment)
        : desc(value), root(value.pRootSignature), vertex(copy(value.VS)), pixel(std::move(fragment)) {
        if (value.InputLayout.NumElements)
            inputs.assign(value.InputLayout.pInputElementDescs,
                          value.InputLayout.pInputElementDescs + value.InputLayout.NumElements);
        semantics.reserve(inputs.size());
        for (const auto& input : inputs) semantics.emplace_back(input.SemanticName);
        for (size_t i = 0; i < inputs.size(); ++i) inputs[i].SemanticName = semantics[i].c_str();
        desc.VS = {vertex.data(), vertex.size()};
        desc.PS = {};
        desc.pRootSignature = root.Get();
        desc.InputLayout = {inputs.data(), static_cast<UINT>(inputs.size())};
        desc.CachedPSO = {};
    }
};
struct Result {
    ID3D12PipelineState* key = nullptr;
    Pipeline program;
    UpscaleReason reason = UpscaleReason::none;
    std::string detail;
};
} // namespace

struct UpscaleCameras::Impl {
    explicit Impl(Context& context) : device(context.gpu) {}
    struct Entry {
        std::shared_ptr<const Recipe> recipe;
        Pipeline program;
        ID3D12PipelineState* fallback = nullptr;
        bool selected = false, requested = false, started = false, failed = false;
        UpscaleReason reason = UpscaleReason::none;
        std::string detail;
    };
    ComPtr<ID3D12Device5> device;
    std::unordered_map<ID3D12PipelineState*, Entry> entries;
    std::shared_ptr<std::atomic_bool> stop = std::make_shared<std::atomic_bool>(false);
    std::future<std::vector<Result>> coming;
    bool active = false, pending = false;
    UpscaleReason refusal = UpscaleReason::none;
    std::string why, firstRefused;

    void collect() {
        if (!coming.valid() || coming.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
        std::vector<Result> results;
        try { results = coming.get(); }
        catch (const std::exception& failure) {
            refusal = UpscaleReason::memoryRefused;
            why = std::string("Upscaling camera compiler stopped: ") + failure.what();
            failPending();
            return;
        }
        for (auto& made : results) {
            auto& entry = entries.at(made.key);
            entry.program = std::move(made.program);
            entry.failed = made.reason != UpscaleReason::none;
            entry.reason = made.reason;
            entry.detail = std::move(made.detail);
            if (entry.failed && firstRefused.empty()) firstRefused = entry.detail;
        }
    }
    void failPending() {
        for (auto& [key, entry] : entries) {
            (void)key;
            if (entry.requested && !entry.program) entry.failed = true;
        }
    }
    void launch() {
        if (coming.valid() || !why.empty()) return;
        using Job = std::pair<ID3D12PipelineState*, std::shared_ptr<const Recipe>>;
        std::vector<Job> jobs;
        for (auto& [key, entry] : entries)
            if (entry.requested && !entry.started) jobs.emplace_back(key, entry.recipe);
        if (jobs.empty()) return;
        // One compiler worker per active profile, as for the native sky graph.
        // The worker owns its device, roots and bytecode until it finishes.
        auto future = std::async(std::launch::async,
            [gpu = device, halt = stop, work = jobs] {
                std::vector<Result> results;
                results.reserve(work.size());
                for (const auto& [key, recipe] : work) {
                    if (halt->load()) break;
                    Result result{.key = key};
                    try {
                        const Shader pixel(recipe->pixel);
                        auto desc = recipe->desc;
                        desc.PS = pixel.code();
                        const HRESULT hr = gpu->CreateGraphicsPipelineState(&desc, IID_PPV_ARGS(&result.program));
                        if (FAILED(hr)) {
                            result.reason = hr == E_OUTOFMEMORY ? UpscaleReason::memoryRefused
                                          : hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET || hr == DXGI_ERROR_DEVICE_HUNG
                                              ? UpscaleReason::deviceLost : UpscaleReason::evaluationFailed;
                            result.detail = std::format("Upscaling camera {}: 0x{:08X}",
                                                        recipe->pixel.filename().string(), unsigned(hr));
                        }
                    } catch (const std::bad_alloc&) {
                        result.reason = UpscaleReason::memoryRefused;
                        result.detail = "Upscaling camera program memory was refused";
                    } catch (const std::exception& failure) {
                        result.reason = UpscaleReason::programMissing;
                        result.detail = failure.what();
                    }
                    results.push_back(std::move(result));
                }
                return results;
            });
        for (const auto& job : jobs) entries.at(job.first).started = true;
        coming = std::move(future);
    }
    void launchSafe() {
        try { launch(); }
        catch (const std::exception& failure) {
            refusal = UpscaleReason::memoryRefused;
            why = std::string("Upscaling camera compiler could not start: ") + failure.what();
            failPending();
        }
    }
    ID3D12PipelineState* choose(ID3D12PipelineState* ordinary) {
        const auto found = entries.find(ordinary);
        if (found == entries.end()) return ordinary;
        auto& entry = found->second;
        if (entry.program) return entry.program.Get();
        entry.requested = true;
        if (entry.fallback) return choose(entry.fallback);
        if (entry.failed && why.empty()) {
            refusal = entry.reason;
            why = entry.detail;
        }
        pending = true;
        return ordinary;
    }
    bool ready(ID3D12PipelineState* ordinary) const {
        const auto found = entries.find(ordinary);
        if (found == entries.end()) return true;
        const auto& entry = found->second;
        return entry.program || (entry.fallback && ready(entry.fallback));
    }
};

UpscaleCameras::UpscaleCameras(Context& context) : impl(std::make_unique<Impl>(context)) {}
UpscaleCameras::~UpscaleCameras() {
    impl->stop->store(true);
    // A worker can be inside the driver. Its future joins before our device,
    // root signatures or owned recipes are released.
    if (impl->coming.valid()) impl->coming.wait();
}
void UpscaleCameras::remember(const Pipeline& ordinary, const D3D12_GRAPHICS_PIPELINE_STATE_DESC& desc, std::filesystem::path fragment) {
    if (desc.DS.BytecodeLength || desc.HS.BytecodeLength || desc.GS.BytecodeLength || desc.StreamOutput.NumEntries)
        throw std::logic_error("Upscaling camera recipe has unsupported shader stages");
    impl->entries.try_emplace(ordinary.Get(), Impl::Entry{.recipe = std::make_shared<Recipe>(desc, std::move(fragment))});
}
void UpscaleCameras::retryFailed() {
    impl->collect();
    for (auto& [key, entry] : impl->entries) {
        (void)key;
        if (!entry.failed) continue;
        // Demand it again only when a view uses this route. Clearing selected
        // too avoids waiting on a refused route whose demand was just removed.
        entry.selected = entry.requested = entry.started = entry.failed = false;
        entry.reason = UpscaleReason::none;
        entry.detail.clear();
    }
    impl->refusal = UpscaleReason::none;
    impl->why.clear();
    impl->firstRefused.clear();
}
void UpscaleCameras::begin(bool active) {
    impl->collect();
    impl->active = active;
    impl->pending = false;
    // A view can discover another route while a previous batch is running.
    // Start that queued demand before waiting() can hold the next view.
    if (active) impl->launchSafe();
}
bool UpscaleCameras::waiting() const {
    if (!impl->active || !impl->why.empty()) return false;
    return std::ranges::any_of(impl->entries, [&](const auto& item) {
        return item.second.selected && !item.second.failed && !impl->ready(item.first);
    });
}
void UpscaleCameras::fallback(const Pipeline& shortProgram, const Pipeline& fullProgram) {
    const auto found = impl->entries.find(shortProgram.Get());
    if (found != impl->entries.end() && shortProgram.Get() != fullProgram.Get() && impl->entries.contains(fullProgram.Get()))
        found->second.fallback = fullProgram.Get();
}
ID3D12PipelineState* UpscaleCameras::pick(const Pipeline& ordinary) {
    if (!impl->active) return ordinary.Get();
    if (const auto found = impl->entries.find(ordinary.Get()); found != impl->entries.end()) found->second.selected = true;
    return impl->choose(ordinary.Get()); // finish() forbids submitting a provisional list.
}
bool UpscaleCameras::finish() {
    if (!impl->active) return true;
    impl->launchSafe();
    return !impl->pending && impl->why.empty();
}
UpscaleReason UpscaleCameras::reason() const { return impl->refusal; }
const std::string& UpscaleCameras::detail() const { return impl->why.empty() ? impl->firstRefused : impl->why; }
UpscaleCameras::Stats UpscaleCameras::stats() const {
    // Loading UIs may draw once, then poll Pipeline::compiling without another
    // draw. Complete ready batches here as well as at the next view's begin.
    impl->collect();
    impl->launchSafe();
    Stats stats;
    for (const auto& [key, entry] : impl->entries) {
        (void)key;
        stats.requested += unsigned(entry.requested);
        stats.ready += unsigned(bool(entry.program));
        stats.failed += unsigned(entry.failed);
    }
    return stats;
}
} // namespace raysynapse::gpu::d3d12
