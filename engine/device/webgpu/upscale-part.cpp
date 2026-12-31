#include "upscale-part.hpp"
#include "../passes/upscale-bridge.hpp"
#include "upscale-load.hpp"
#include "compute.hpp"
#include "upscale-async.hpp"
#include "timing.hpp"
#include <algorithm>
#include <atomic>
#include <mutex>
#include <stdexcept>
#include <utility>

namespace engine::webgpu {
namespace {
namespace sr = gpu::upscaling;
using Reason = gpu::UpscaleReason;
using State = UpscalePart::Status::State;
using Allocation = sr::Allocation;
using BridgeConstants = gpu::passes::bridge::Constants;
struct Check {
    std::mutex mutex;
    unsigned remaining = 3;
    Reason reason = Reason::none;
    std::string detail;
    State read(Reason& why, std::string& text) {
        std::lock_guard lock(mutex);
        why = reason; text = detail;
        return remaining ? State::preparing : reason == Reason::none ? State::ready : State::failed;
    }
};
struct Scope {
    Device gpu;
    std::shared_ptr<Check> check = std::make_shared<Check>();
    explicit Scope(Device device) : gpu(std::move(device)) {
        for (auto filter : {wgpu::ErrorFilter::Internal, wgpu::ErrorFilter::OutOfMemory, wgpu::ErrorFilter::Validation}) gpu.PushErrorScope(filter);
    }
    ~Scope() {
        for (unsigned i = 0; i != 3; ++i)
            gpu.PopErrorScope(wgpu::CallbackMode::AllowSpontaneous,
                [state = check](wgpu::PopErrorScopeStatus status, wgpu::ErrorType type, wgpu::StringView why) {
                    std::lock_guard lock(state->mutex);
                    if (status != wgpu::PopErrorScopeStatus::Success || type != wgpu::ErrorType::NoError) {
                        if (state->reason == Reason::none || type == wgpu::ErrorType::OutOfMemory) {
                            state->reason = type == wgpu::ErrorType::OutOfMemory ? Reason::memoryRefused : Reason::evaluationFailed;
                            state->detail = std::string(std::string_view(why).substr(0, 2000));
                            if (state->detail.empty()) state->detail = "WebGPU rejected upscaling preparation";
                        }
                    }
                    --state->remaining;
                });
    }
};
struct Budget {
    std::atomic<std::uint64_t> bytes = 0;
    std::uint64_t limit = sr::viewBudget;
};
struct BudgetRefusal : std::runtime_error { using std::runtime_error::runtime_error; };
struct Charge {
    Device gpu;
    std::shared_ptr<Budget> budget;
    wgpu::Texture texture;
    wgpu::Buffer buffer;
    std::uint64_t bytes = 0;
    ~Charge() {
        gpu.retire(texture); gpu.retire(buffer);
        // Keep retiring payload charged until the same queue has completed the
        // work which could reference it. Replacements cannot hide overlap.
        gpu.GetQueue().OnSubmittedWorkDone(wgpu::CallbackMode::AllowSpontaneous,
            [hold = budget, amount = bytes](wgpu::QueueWorkDoneStatus, wgpu::StringView) { hold->bytes.fetch_sub(amount); });
    }
};
bool same(const UpscalePart::Inputs& a, const UpscalePart::Inputs& b) {
    return a.color.Get() == b.color.Get() && a.motion.Get() == b.motion.Get() && a.depth.Get() == b.depth.Get() &&
           a.frames[0].Get() == b.frames[0].Get() && a.frames[1].Get() == b.frames[1].Get() && a.reflection.Get() == b.reflection.Get();
}
struct BridgePrograms final : UpscalePart::Programs {
    Device device;
    UpscalePart::Load load;
    std::filesystem::path directory;
    gpu::UpscaleFormatTier tier;
    wgpu::TextureFormat displayFormat;
    bool started = false, ready = false, fsrAttempted = false, fsrReady = false;
    ComputePrograms programs;
    std::shared_ptr<UpscaleAsync> async;
    ComputeKind composeKind, finishKind, cloudPictureKind, cloudMaskKind;
    wgpu::ComputePipeline composeProgram, snapshotProgram, cloudPictureProgram;
    wgpu::RenderPipeline displayProgram, linearProgram, compositeProgram, reactiveProgram, reflectionMaskProgram, reflectionSnapshotProgram,
                         cloudMaskProgram;
    wgpu::Sampler cloudSmooth, cloudWrap;
    std::shared_ptr<Check> programCheck;
    sr::Fsr31::SharedPrograms fsr;
    Reason failure = Reason::none, fsrFailure = Reason::none;
    std::string detail, fsrDetail;
    ~BridgePrograms() override { if (async) async->alive = false; }
    bool retire() const override {
        if (failure == Reason::none && fsrFailure == Reason::none) return false;
        forgetUpscaleGroup(directory);
        return true;
    }
    BridgePrograms(const Device& from, const UpscalePart::Load& loader, gpu::UpscaleFormatTier formats,
                   wgpu::TextureFormat output, const std::filesystem::path& path)
        : device(from), load(loader), directory(path), tier(formats), displayFormat(output),
          async(std::make_shared<UpscaleAsync>(from)) {}
    static Reason exceptionReason(const std::string& text) {
        return text.find("issing") != std::string::npos ? Reason::programMissing : Reason::evaluationFailed;
    }
    void fail(Reason why, std::string text) { failure = why; detail = std::move(text); }
    void prepareFsr() {
        if (fsr || fsrAttempted || tier == gpu::UpscaleFormatTier::none) return;
        fsrAttempted = true;
        try {
            fsr = sr::Fsr31::preparePrograms(device, load, tier);
        } catch (const std::bad_alloc&) { fsrFailure = Reason::memoryRefused; fsrDetail = "FSR program preparation"; }
          catch (const std::exception& error) { fsrDetail = error.what(); fsrFailure = exceptionReason(fsrDetail); }
    }
    void initialize() {
        if (started || failure != Reason::none) return;
        std::string error;
        const auto group = upscaleGroup(directory, error);
        if (group == UpscaleGroupStatus::loading) return;
        if (group == UpscaleGroupStatus::failed) { fail(Reason::programMissing, std::move(error)); return; }
        started = true;
        Scope scope(device); programCheck = scope.check;
        programs.begin(device, false);
        const auto constant = [](unsigned binding, wgpu::ShaderStage stage, unsigned size) {
            return wgpu::BindGroupLayoutEntry{.binding = binding, .visibility = stage,
                .buffer = {.type = wgpu::BufferBindingType::Uniform, .minBindingSize = size}};
        };
        const auto texture = [](unsigned binding, wgpu::ShaderStage stage) {
            return wgpu::BindGroupLayoutEntry{.binding = binding, .visibility = stage,
                .texture = {.sampleType = wgpu::TextureSampleType::UnfilterableFloat, .viewDimension = wgpu::TextureViewDimension::e2D}};
        };
        const auto cs = wgpu::ShaderStage::Compute, ps = wgpu::ShaderStage::Fragment;
        composeKind = programs.kind({constant(0, cs, 1024), texture(1, cs), texture(2, cs),
            {.binding = 3, .visibility = cs, .storageTexture = {.access = wgpu::StorageTextureAccess::WriteOnly,
                .format = wgpu::TextureFormat::RGBA16Float, .viewDimension = wgpu::TextureViewDimension::e2D}},
            constant(4, cs, sizeof(BridgeConstants))});
        finishKind = programs.kind({constant(0, ps, 1024), texture(1, ps), texture(2, ps), texture(3, ps), constant(4, ps, sizeof(BridgeConstants))});
        UpscaleAsync::addCompute(async, composeProgram, "Upscale compose", load("upscale-compose"), composeKind, "main");
        UpscaleAsync::addCompute(async, snapshotProgram, "Upscale composite snapshot", load("upscale-snapshot"), composeKind, "snapshot");
        const auto vertex = load("upscale-bridge-vs");
        // Compatible with OutputPass::viewState: the preceding GPU adaptation,
        // borrowed per view. Direct display never reads exposure storage.
        const wgpu::BindGroupLayoutEntry state{.binding = 0, .visibility = ps,
            .buffer = {.type = wgpu::BufferBindingType::ReadOnlyStorage}};
        const wgpu::BindGroupLayoutDescriptor stateShape{.entryCount = 1, .entries = &state};
        const std::array linearGroups{finishKind.layout, device.CreateBindGroupLayout(&stateShape)};
        const wgpu::PipelineLayoutDescriptor linearShape{.bindGroupLayoutCount = linearGroups.size(), .bindGroupLayouts = linearGroups.data()};
        const auto linearLayout = device.CreatePipelineLayout(&linearShape);
        const wgpu::ColorTargetState displayTarget{.format = displayFormat};
        const wgpu::ColorTargetState linearTarget{.format = wgpu::TextureFormat::RGBA16Float};
        UpscaleAsync::addRender(async, displayProgram, finishKind.pipeline, vertex, load("upscale-finish-ps"),
            "upscale-finish-ps", "psDisplay", displayTarget);
        UpscaleAsync::addRender(async, linearProgram, linearLayout, vertex, load("upscale-finish-linear-ps"),
            "upscale-finish-linear-ps", "psLinear", linearTarget);
        const wgpu::ColorTargetState reflectedColor{.format = wgpu::TextureFormat::RGBA16Float,
            .writeMask = wgpu::ColorWriteMask::Red | wgpu::ColorWriteMask::Green | wgpu::ColorWriteMask::Blue};
        UpscaleAsync::addRender(async, reflectionSnapshotProgram, finishKind.pipeline, vertex, load("upscale-reflection-snapshot"),
            "upscale-reflection-snapshot", "reflectionSnapshot", reflectedColor);
        const wgpu::BlendComponent maximum{.operation = wgpu::BlendOperation::Max,
            .srcFactor = wgpu::BlendFactor::One, .dstFactor = wgpu::BlendFactor::One};
        const wgpu::BlendState blend{.color = maximum, .alpha = maximum};
        const wgpu::ColorTargetState mask{.format = wgpu::TextureFormat::RG8Unorm, .blend = &blend};
        for (unsigned kind = 0; kind != 3; ++kind) {
            const auto stem = kind == 2 ? "upscale-reflection-mask" : kind == 1 ? "upscale-reactive" : "upscale-composite";
            UpscaleAsync::addRender(async, kind == 2 ? reflectionMaskProgram : kind == 1 ? reactiveProgram : compositeProgram,
                finishKind.pipeline, vertex, load(stem), stem, kind == 2 ? "reflectionMask" : kind == 1 ? "reactive" : "composite", mask);
        }
        const auto filtered = [](unsigned binding, wgpu::ShaderStage stage) {
            return wgpu::BindGroupLayoutEntry{.binding = binding, .visibility = stage,
                .texture = {.sampleType = wgpu::TextureSampleType::Float, .viewDimension = wgpu::TextureViewDimension::e2D}};
        };
        const auto sampler = [](unsigned binding, wgpu::ShaderStage stage) {
            return wgpu::BindGroupLayoutEntry{.binding = binding, .visibility = stage,
                .sampler = {.type = wgpu::SamplerBindingType::Filtering}};
        };
        cloudPictureKind = programs.kind({constant(0, cs, sizeof(gpu::detail::SkyFrame)), constant(1, cs, sizeof(gpu::detail::HighFrame)),
            sampler(2, cs), sampler(4, cs), filtered(5, cs), filtered(6, cs), filtered(7, cs), filtered(8, cs), filtered(9, cs),
            {.binding = 10, .visibility = cs, .storageTexture = {.access = wgpu::StorageTextureAccess::WriteOnly,
                .format = wgpu::TextureFormat::RGBA16Float, .viewDimension = wgpu::TextureViewDimension::e2D}}});
        cloudMaskKind = programs.kind({constant(0, ps, sizeof(gpu::detail::SkyFrame)), constant(1, ps, sizeof(sr::CloudConstants)),
            sampler(2, ps), filtered(5, ps), filtered(6, ps), texture(7, ps)});
        wgpu::SamplerDescriptor sampling{.magFilter = wgpu::FilterMode::Linear, .minFilter = wgpu::FilterMode::Linear,
            .mipmapFilter = wgpu::MipmapFilterMode::Linear};
        cloudSmooth = device.CreateSampler(&sampling);
        sampling.addressModeU = sampling.addressModeV = sampling.addressModeW = wgpu::AddressMode::Repeat;
        cloudWrap = device.CreateSampler(&sampling);
        UpscaleAsync::addCompute(async, cloudPictureProgram, "Upscale preceding cloud drift", load("upscale-cloud-picture"), cloudPictureKind, "previousClouds");
        UpscaleAsync::addRender(async, cloudMaskProgram, cloudMaskKind.pipeline, vertex, load("upscale-cloud-mask"),
            "upscale-cloud-mask", "cloudMask", mask);
        // Start FSR compute pipelines in the background alongside the bridge,
        // even while prepared-off, without allocating any view images or histories.
        prepareFsr();
    }
    void advance() {
        if (failure != Reason::none) return;
        try {
            initialize();
            if (!started || failure != Reason::none) return;
            if (!ready) {
                Reason why; std::string text;
                const auto state = programCheck->read(why, text);
                if (state == State::failed && why == Reason::memoryRefused) { fail(why, std::move(text)); return; }
                if (!async->fault.empty()) {
                    fail(Reason::evaluationFailed, "Upscale bridge program refused: " + async->fault); return;
                }
                if (state == State::failed) { fail(why, std::move(text)); return; }
                if (state == State::ready && async->pending == 0) ready = true;
            }
            if (fsr && !fsrReady && fsrFailure == Reason::none) {
                const auto fsrState = sr::Fsr31::programState(*fsr);
                if (fsrState.state == sr::Fsr31::Preparation::State::failed) {
                    fsrFailure = fsrState.reason; fsrDetail = fsrState.detail;
                } else if (fsrState.state == sr::Fsr31::Preparation::State::ready) fsrReady = true;
            }
        } catch (const std::bad_alloc&) { fail(Reason::memoryRefused, "Upscale bridge program preparation"); }
          catch (const std::exception& error) { std::string text = error.what(); fail(exceptionReason(text), std::move(text)); }
    }
    std::unique_ptr<sr::Fsr31> graph(const std::shared_ptr<sr::ResourceAllocator>& allocator) {
        if (fsr) return std::make_unique<sr::Fsr31>(allocator, fsr);
        if (fsrAttempted) return {};
        prepareFsr();
        return fsr ? std::make_unique<sr::Fsr31>(allocator, fsr) : std::unique_ptr<sr::Fsr31>{};
    }
};
class UpscaleBridge final : public UpscalePart {
    struct SpatialBindings {
        Inputs inputs;
        wgpu::TextureView color, motion;
        std::array<wgpu::BindGroup, 2> groups;
        std::shared_ptr<Check> check;
    };
    struct Images {
        Extent render{}, output{};
        Allocation color, masks, result, snapshot, cloudUniform;
        wgpu::TextureView colorView, maskView, resultView, snapshotView;
        std::array<wgpu::BindGroup, 2> compose, finish, capture, composite, reflectionCapture, reflectionMasks;
        std::shared_ptr<Check> check;
    };
    struct CloudBindings {
        CloudInputs inputs;
        wgpu::BindGroup picture, mask;
        void clear() { inputs = {}; picture = {}; mask = {}; }
    };
    Device device;
    gpu::UpscaleFormatTier tier = gpu::UpscaleFormatTier::none;
    bool photometric = false, programsReady = false;
    std::shared_ptr<BridgePrograms> shared;
    std::shared_ptr<Budget> budget = std::make_shared<Budget>();
    std::shared_ptr<sr::ResourceAllocator> allocator;
    Allocation uniform;
    std::unique_ptr<sr::Fsr31> fsr;
    std::unique_ptr<SpatialBindings> spatialBindings, spatialCandidate;
    std::unique_ptr<Images> images, candidate;
    CloudBindings cloudBindings, cloudSpare; // The constants of the sky take turns.
    gpu::detail::HighFrame cloudBefore{}, cloudPending{};
    bool cloudActive = false, cloudValid = false, cloudRecorded = false;
    Inputs requestedInputs;
    bool haveInputs = false, spatialFailed = false, requested = false;
    bool compositeSnapshot = false;
    Extent requestedRender{}, requestedOutput{};
    Reason failure = Reason::none;
    std::string failureDetail;
    bool fatal = false;

    Allocation allocate(const sr::ResourceRequest& request) {
        const auto live = budget->bytes.load();
        if (request.bytes > budget->limit || live > budget->limit - request.bytes)
            throw BudgetRefusal("Upscale view budget: " + request.label);
        auto charge = std::make_shared<Charge>();
        charge->gpu = device; charge->budget = budget; charge->bytes = request.bytes;
        budget->bytes.fetch_add(request.bytes);
        if (request.kind == sr::ResourceRequest::Kind::texture) {
            const wgpu::TextureDescriptor desc{.label = request.label.c_str(), .usage = request.textureUsage,
                .dimension = wgpu::TextureDimension::e2D, .size = {request.size.width, request.size.height, 1},
                .format = request.format, .mipLevelCount = request.mipLevels, .sampleCount = 1};
            charge->texture = device.CreateTexture(&desc);
            if (!charge->texture) throw std::runtime_error("Upscale allocation refused: " + request.label);
        } else {
            const wgpu::BufferDescriptor desc{.label = request.label.c_str(), .usage = request.bufferUsage, .size = request.bytes};
            charge->buffer = device.CreateBuffer(&desc);
            if (!charge->buffer) throw std::runtime_error("Upscale allocation refused: " + request.label);
        }
        return {charge->texture, charge->buffer, request.bytes, std::move(charge)};
    }
    // Their previous picture and its bindings belong to one set of images.
    void forgetClouds() { cloudBindings.clear(); cloudSpare.clear(); cloudActive = cloudValid = cloudRecorded = false; }
    void fail(Reason reason, std::string detail, bool permanent = false) {
        // No candidate dimension survives refusal. Compiled programs and the
        // allocation-independent fallback bindings remain available.
        if (fsr) fsr->release();
        candidate.reset(); images.reset(); forgetClouds();
        failure = reason; failureDetail = std::move(detail); fatal = permanent;
    }
    wgpu::BindGroup group(const ComputeKind& kind, const Inputs& inputs, unsigned frame,
                         const wgpu::TextureView& color, const wgpu::TextureView& motion, const wgpu::TextureView& third) {
        return shared->programs.group(kind, {{.binding = 0, .buffer = inputs.frames[frame], .size = 1024},
            {.binding = 1, .textureView = color}, {.binding = 2, .textureView = motion}, {.binding = 3, .textureView = third},
            {.binding = 4, .buffer = uniform.buffer, .size = sizeof(BridgeConstants)}});
    }
    void makeSpatial() {
        if (!programsReady || !haveInputs || spatialFailed || spatialCandidate || (spatialBindings && same(spatialBindings->inputs, requestedInputs))) return;
        const auto& in = requestedInputs;
        if (!in.color || !in.motion || !in.depth || !in.frames[0] || !in.frames[1] ||
            in.color.GetSampleCount() != 1 || in.motion.GetSampleCount() != 1 || in.depth.GetSampleCount() != 1 ||
            in.color.GetFormat() != wgpu::TextureFormat::RGBA16Float || in.motion.GetFormat() != wgpu::TextureFormat::RGBA16Float ||
            in.depth.GetFormat() != wgpu::TextureFormat::Depth32Float ||
            in.color.GetWidth() != in.motion.GetWidth() || in.color.GetHeight() != in.motion.GetHeight() ||
            in.color.GetWidth() != in.depth.GetWidth() || in.color.GetHeight() != in.depth.GetHeight() ||
            in.frames[0].GetSize() < 1024 || in.frames[1].GetSize() < 1024) {
            spatialFailed = true;
            fail(Reason::evaluationFailed, "Upscale scene attachments/frame uniforms");
            return;
        }
        Scope scope(device);
        if (!uniform.buffer) uniform = allocator->allocate({.kind = sr::ResourceRequest::Kind::buffer, .label = "Upscale bridge constants",
            .bufferUsage = wgpu::BufferUsage::Uniform | wgpu::BufferUsage::CopyDst, .bytes = sizeof(BridgeConstants)});
        auto next = std::make_unique<SpatialBindings>();
        next->inputs = in; next->check = scope.check;
        next->color = in.color.CreateView(); next->motion = in.motion.CreateView();
        for (unsigned f = 0; f != 2; ++f) next->groups[f] = group(shared->finishKind, in, f, next->color, next->motion, next->color);
        spatialCandidate = std::move(next);
    }
    void makeImages() {
        if (!requested || failure != Reason::none || !programsReady || !spatialBindings || spatialCandidate || candidate ||
            (images && images->render == requestedRender && images->output == requestedOutput &&
             bool(images->snapshotView) == compositeSnapshot)) return;
        if (tier == gpu::UpscaleFormatTier::none) { fail(Reason::hardwareUnsupported, "Portable FSR format tier unavailable"); return; }
        if (shared->fsrFailure != Reason::none) { fail(shared->fsrFailure, shared->fsrDetail); return; }
        if (!shared->fsrReady) return;
        if (!sr::fsrSize(requestedRender, requestedOutput) || requestedOutput.width != requestedInputs.color.GetWidth() ||
            requestedOutput.height != requestedInputs.color.GetHeight())
            throw std::invalid_argument("Upscale render/output extent");
        const auto required = sr::memory(requestedRender, requestedOutput, tier, compositeSnapshot).totalBytes;
        if (required > budget->limit) {
            fail(Reason::memoryBudget, "Upscale replacement exceeds the current view/combined memory budget");
            return;
        }
        // Keep the live graph drawing during a mode switch when both fit in
        // budget; retire it first only when the replacement does not fit beside it.
        const auto live = budget->bytes.load();
        const auto retiring = live - std::min(live, uniform.bytes);
        if (retiring > budget->limit - required) {
            if (images) {
                if (fsr) fsr->release();
                images.reset(); forgetClouds();
            }
            return;
        }
        if (!fsr) fsr = shared->graph(allocator);
        if (!fsr) { fail(shared->fsrFailure, shared->fsrDetail); return; }
        auto next = std::make_unique<Images>();
        {
            Scope scope(device);
            next->render = requestedRender; next->output = requestedOutput; next->check = scope.check;
            const auto texture = [&](const char* label, Extent size, wgpu::TextureFormat format, unsigned bytes, wgpu::TextureUsage usage) {
                return allocator->allocate({.label = label, .size = size, .format = format, .textureUsage = usage,
                    .bytes = std::uint64_t(size.width) * size.height * bytes});
            };
            const auto sampledStorage = wgpu::TextureUsage::TextureBinding | wgpu::TextureUsage::StorageBinding;
            next->color = texture("Upscale composed color", next->render, wgpu::TextureFormat::RGBA16Float, 8, sampledStorage);
            if (compositeSnapshot) {
                next->snapshot = texture("Upscale composite snapshot", next->render, wgpu::TextureFormat::RGBA16Float, 8, sampledStorage | wgpu::TextureUsage::RenderAttachment);
                next->snapshotView = next->snapshot.texture.CreateView();
                next->cloudUniform = allocator->allocate({.kind = sr::ResourceRequest::Kind::buffer,
                    .label = "Upscale cloud constants", .bufferUsage = wgpu::BufferUsage::Uniform | wgpu::BufferUsage::CopyDst,
                    .bytes = sizeof(sr::CloudConstants)});
            }
            next->result = texture("Upscale sharp result", next->output, wgpu::TextureFormat::RGBA16Float, 8, sampledStorage | wgpu::TextureUsage::RenderAttachment);
            next->masks = texture("Upscale reactive/transparency mask", next->output, wgpu::TextureFormat::RG8Unorm, 2,
                wgpu::TextureUsage::TextureBinding | wgpu::TextureUsage::RenderAttachment);
            next->colorView = next->color.texture.CreateView(); next->maskView = next->masks.texture.CreateView(); next->resultView = next->result.texture.CreateView();
            const auto reflection = requestedInputs.reflection ? requestedInputs.reflection.CreateView() : wgpu::TextureView{};
            for (unsigned f = 0; f != 2; ++f) {
                next->compose[f] = group(shared->composeKind, requestedInputs, f, spatialBindings->color, spatialBindings->motion, next->colorView);
                next->finish[f] = group(shared->finishKind, requestedInputs, f, spatialBindings->color, spatialBindings->motion, next->resultView);
                if (next->snapshotView) {
                    next->capture[f] = group(shared->composeKind, requestedInputs, f, spatialBindings->color, spatialBindings->motion, next->snapshotView);
                    next->composite[f] = group(shared->finishKind, requestedInputs, f, spatialBindings->color, spatialBindings->motion, next->snapshotView);
                    if (reflection) {
                        next->reflectionCapture[f] = group(shared->finishKind, requestedInputs, f, reflection, spatialBindings->motion, reflection);
                        next->reflectionMasks[f] = group(shared->finishKind, requestedInputs, f, reflection, spatialBindings->motion, next->snapshotView);
                    }
                }
            }
        }
        // Keep FSR's own OOM error scope separate from bridge allocations, while
        // issuing prepare and bindInputs in the same frame for one validation round-trip.
        fsr->prepare(next->render, next->output);
        fsr->bindInputs({next->color.texture, requestedInputs.depth, requestedInputs.motion,
            next->masks.texture, next->result.texture, {}});
        candidate = std::move(next);
    }
    void advance() {
        if (fatal) return;
        try {
            shared->advance();
            if (shared->failure != Reason::none) { fail(shared->failure, shared->detail, true); return; }
            if (shared->fsrFailure != Reason::none && failure == Reason::none)
                fail(shared->fsrFailure, shared->fsrDetail);
            if (!shared->ready) return;
            programsReady = true;
            Reason why; std::string detail;
            makeSpatial();
            if (spatialCandidate) {
                const auto state = spatialCandidate->check->read(why, detail);
                if (state == State::failed) { spatialCandidate.reset(); spatialFailed = true; fail(why, std::move(detail)); return; }
                if (state != State::ready) return;
                spatialBindings = std::move(spatialCandidate);
            }
            makeImages();
            if (!candidate) return;
            const auto bridgeState = candidate->check->read(why, detail);
            // The images here and the histories of FSR change in the same frame, never one before the other.
            const auto preparation = fsr->preparation(bridgeState == State::ready);
            if (preparation.state == sr::Fsr31::Preparation::State::failed &&
                (bridgeState != State::preparing || preparation.reason == Reason::memoryRefused)) {
                fail(preparation.reason, "FSR preparation: " + preparation.detail); return;
            }
            if (bridgeState == State::failed) { fail(why, std::move(detail)); return; }
            if (bridgeState != State::ready || preparation.state != sr::Fsr31::Preparation::State::ready) return;
            images = std::move(candidate); forgetClouds();
        } catch (const BudgetRefusal& error) { fail(Reason::memoryBudget, error.what(), !programsReady); }
          catch (const std::bad_alloc& error) { fail(Reason::memoryRefused, error.what(), !programsReady); }
          catch (const std::exception& error) { fail(Reason::evaluationFailed, error.what(), !programsReady); }
    }
    void constants(Extent render, Extent output, bool fromFsr) {
        const auto data = gpu::passes::bridge::prepare(render, output, fromFsr, photometric);
        device.GetQueue().WriteBuffer(uniform.buffer, 0, &data, sizeof(data));
    }
    void finish(const wgpu::CommandEncoder& encoder, const wgpu::BindGroup& bindings,
                const wgpu::TextureView& target, bool linear, const wgpu::BindGroup& exposure) {
        const wgpu::RenderPassColorAttachment attachment{.view = target, .loadOp = wgpu::LoadOp::Clear,
            .storeOp = wgpu::StoreOp::Store, .clearValue = {0, 0, 0, 1}};
        const wgpu::RenderPassDescriptor desc{.label = "Upscale spatial finish", .colorAttachmentCount = 1, .colorAttachments = &attachment};
        auto pass = beginPass(encoder, desc);
        pass.SetPipeline(linear ? shared->linearProgram : shared->displayProgram); pass.SetBindGroup(0, bindings);
        if (linear) pass.SetBindGroup(1, exposure);
        pass.Draw(3); pass.End();
    }
  public:
    void create(const Device& from, const Load& loader, gpu::UpscaleFormatTier formats, wgpu::TextureFormat output,
                bool exposed, const std::filesystem::path& shaderDirectory, SharedPrograms programSet) override {
        if (device || !from || !loader) throw std::invalid_argument("Upscale bridge creation");
        shared = programSet ? std::static_pointer_cast<BridgePrograms>(std::move(programSet)) :
            std::make_shared<BridgePrograms>(from, loader, formats, output, shaderDirectory);
        if (shared->device.Get() != from.Get() || shared->tier != formats || shared->displayFormat != output || shared->directory != shaderDirectory)
            throw std::invalid_argument("Upscale shared program configuration");
        device = from; tier = formats; photometric = exposed;
        allocator = std::make_shared<sr::ResourceAllocator>(device, [this](const sr::ResourceRequest& r) { return allocate(r); });
        // Start only the optional file fetch. All GPU setup waits until the owner
        // has admitted this view against the current whole-frame budget.
        std::string error;
        if (upscaleGroup(shared->directory, error) == UpscaleGroupStatus::failed) shared->fail(Reason::programMissing, std::move(error));
    }
    SharedPrograms sharedPrograms() const override { return shared; }
    void prepareSpatial(const Inputs& inputs) override {
        if (haveInputs && same(requestedInputs, inputs)) return;
        release(); spatialCandidate.reset(); spatialBindings.reset();
        requestedInputs = inputs; haveInputs = true; spatialFailed = false;
    }
    void prepare(Extent render, Extent output, std::uint64_t bytes, bool snapshot) override {
        budget->limit = bytes;
        if (requested && requestedRender == render && requestedOutput == output && compositeSnapshot == snapshot) return;
        candidate.reset();
        if (images) {
            if (images->render == render && images->output == output && bool(images->snapshotView) == snapshot) {
                if (fsr) fsr->prepare(render, output);
            } else if (images->output != output || bool(images->snapshotView) != snapshot) {
                if (fsr) fsr->release();
                images.reset(); forgetClouds();
            }
        }
        requested = true; requestedRender = render; requestedOutput = output;
        compositeSnapshot = snapshot;
        if (!fatal && shared->fsrFailure == Reason::none) { failure = Reason::none; failureDetail.clear(); }
    }
    void progress(std::uint64_t bytes) override { budget->limit = bytes; advance(); }
    Status status() override {
        Status result;
        result.bytes = budget->bytes.load();
        result.groupReady = shared && shared->started;
        result.spatialReady = programsReady && spatialBindings && !spatialCandidate && haveInputs && !spatialFailed;
        if (images) { result.render = images->render; result.output = images->output; }
        if (failure != Reason::none) { result.state = State::failed; result.reason = failure; result.detail = failureDetail; }
        else if (images && !candidate &&
                 (!requested || (images->render == requestedRender && images->output == requestedOutput))) {
            result.state = State::ready; result.reason = Reason::none;
        }
        else if (!result.spatialReady || requested) { result.state = State::preparing; result.reason = Reason::notPrepared; }
        else { result.state = State::empty; result.reason = Reason::none; }
        return result;
    }
    void beginMasks(const wgpu::CommandEncoder& encoder) override {
        if (!images) throw std::logic_error("Upscale masks are not ready");
        cloudRecorded = false;
        const wgpu::RenderPassColorAttachment mask{.view = images->maskView, .loadOp = wgpu::LoadOp::Clear,
            .storeOp = wgpu::StoreOp::Store, .clearValue = {0, 0, 0, 0}};
        const wgpu::RenderPassDescriptor clear{.label = "Upscale masks", .colorAttachmentCount = 1, .colorAttachments = &mask};
        beginPass(encoder, clear).End();
        constants(images->render, images->output, true);
    }
    void snapshot(const wgpu::CommandEncoder& encoder, unsigned frameIndex) override {
        if (!images || !images->snapshotView || frameIndex >= 2) throw std::logic_error("Upscale composite snapshot is not ready");
        const wgpu::ComputePassDescriptor desc{.label = "Upscale composite snapshot"};
        auto pass = beginPass(encoder, desc); pass.SetPipeline(shared->snapshotProgram); pass.SetBindGroup(0, images->capture[frameIndex]);
        const auto grid = gpu::passes::bridge::groups(images->render);
        pass.DispatchWorkgroups(grid.width, grid.height);
        pass.End();
    }
    void composite(const wgpu::CommandEncoder& encoder, unsigned frameIndex) override {
        if (!images || !images->snapshotView || frameIndex >= 2) throw std::logic_error("Upscale composite snapshot is not ready");
        const wgpu::RenderPassColorAttachment mask{.view = images->maskView, .loadOp = wgpu::LoadOp::Load, .storeOp = wgpu::StoreOp::Store};
        const wgpu::RenderPassDescriptor desc{.label = "Upscale composite masks", .colorAttachmentCount = 1, .colorAttachments = &mask};
        auto pass = beginPass(encoder, desc); pass.SetPipeline(shared->compositeProgram); pass.SetBindGroup(0, images->composite[frameIndex]);
        pass.SetViewport(0, 0, float(images->render.width), float(images->render.height), 0, 1); pass.Draw(3); pass.End();
    }
    void reflectionMask(const wgpu::CommandEncoder& encoder, unsigned frameIndex) override {
        if (!images || !images->snapshotView || frameIndex >= 2 || !images->reflectionMasks[frameIndex])
            throw std::logic_error("Upscale reflection snapshot is not ready");
        const wgpu::RenderPassColorAttachment mask{.view = images->maskView, .loadOp = wgpu::LoadOp::Load, .storeOp = wgpu::StoreOp::Store};
        const wgpu::RenderPassDescriptor desc{.label = "Upscale reflection mask", .colorAttachmentCount = 1, .colorAttachments = &mask};
        auto pass = beginPass(encoder, desc); pass.SetPipeline(shared->reflectionMaskProgram);
        pass.SetBindGroup(0, images->reflectionMasks[frameIndex]);
        pass.SetViewport(0, 0, float(images->render.width), float(images->render.height), 0, 1); pass.Draw(3); pass.End();
    }
    void reflectionSnapshot(const wgpu::CommandEncoder& encoder, unsigned frameIndex) override {
        if (!images || !images->snapshotView || frameIndex >= 2 || !images->reflectionCapture[frameIndex])
            throw std::logic_error("Upscale reflection snapshot is not ready");
        const wgpu::RenderPassColorAttachment color{.view = images->snapshotView, .loadOp = wgpu::LoadOp::Load, .storeOp = wgpu::StoreOp::Store};
        const wgpu::RenderPassDescriptor desc{.label = "Upscale reflection snapshot", .colorAttachmentCount = 1, .colorAttachments = &color};
        auto pass = beginPass(encoder, desc); pass.SetPipeline(shared->reflectionSnapshotProgram);
        pass.SetBindGroup(0, images->reflectionCapture[frameIndex]);
        pass.SetViewport(0, 0, float(images->render.width), float(images->render.height), 0, 1); pass.Draw(3); pass.End();
    }
    bool prepareClouds(const CloudInputs& in) override {
        cloudActive = cloudRecorded = false;
        if (!in.active) return true;
        if (!images || !images->snapshotView || !images->cloudUniform.buffer || !spatialBindings || !in.sky.buffer || !in.high) return false;
        for (const auto& view : in.images) if (!view) return false;
        const auto same = [&] {
            const auto& [old, picture, mask] = cloudBindings;
            bool all = picture && old.sky.buffer.Get() == in.sky.buffer.Get() && old.sky.offset == in.sky.offset;
            for (unsigned i = 0; all && i != in.images.size(); ++i)
                all = old.images[i].Get() == in.images[i].Get();
            return all;
        };
        if (!same()) std::swap(cloudBindings, cloudSpare);
        if (!same()) {
            const wgpu::BindGroupEntry& sky = in.sky,
                smooth{.binding = 2, .sampler = shared->cloudSmooth};
            cloudBindings.picture = shared->programs.group(shared->cloudPictureKind, {sky,
                {.binding = 1, .buffer = images->cloudUniform.buffer, .size = sizeof(gpu::detail::HighFrame)}, smooth,
                {.binding = 4, .sampler = shared->cloudWrap}, {.binding = 5, .textureView = in.images[CloudInputs::air]},
                {.binding = 6, .textureView = in.images[CloudInputs::fibres]}, {.binding = 7, .textureView = in.images[CloudInputs::cells]},
                {.binding = 8, .textureView = in.images[CloudInputs::wide]}, {.binding = 9, .textureView = in.images[CloudInputs::optics]},
                {.binding = 10, .textureView = images->snapshotView}});
            cloudBindings.mask = shared->programs.group(shared->cloudMaskKind, {sky,
                {.binding = 1, .buffer = images->cloudUniform.buffer, .size = sizeof(sr::CloudConstants)}, smooth,
                {.binding = 5, .textureView = in.images[CloudInputs::picture]}, {.binding = 6, .textureView = images->snapshotView},
                {.binding = 7, .textureView = spatialBindings->motion}});
        }
        cloudBindings.inputs = in;
        cloudActive = true;
        return true;
    }
    void clouds(const wgpu::CommandEncoder& encoder, bool cut) override {
        if (!cloudActive) { cloudPending = {}; cloudRecorded = true; return; }
        if (!images || !cloudBindings.picture || !cloudBindings.inputs.high) throw std::logic_error("Upscale cloud bindings are not ready");
        const auto& in = cloudBindings.inputs;
        const auto values = sr::cloudConstants(*in.high, cloudBefore, in.used, cloudValid && !cut);
        if (values.mode.x) {
            device.GetQueue().WriteBuffer(images->cloudUniform.buffer, 0, &values, sizeof(values));
            auto pass = beginPass(encoder, wgpu::ComputePassDescriptor{.label = "Upscale preceding cloud drift"});
            pass.SetPipeline(shared->cloudPictureProgram); pass.SetBindGroup(0, cloudBindings.picture);
            pass.DispatchWorkgroups((unsigned(in.used.x) + 7) / 8, (unsigned(in.used.y) + 7) / 8); pass.End();
            const wgpu::RenderPassColorAttachment mask{.view = images->maskView, .loadOp = wgpu::LoadOp::Load, .storeOp = wgpu::StoreOp::Store};
            const wgpu::RenderPassDescriptor desc{.label = "Upscale cloud masks", .colorAttachmentCount = 1, .colorAttachments = &mask};
            auto draw = beginPass(encoder, desc); draw.SetPipeline(shared->cloudMaskProgram); draw.SetBindGroup(0, cloudBindings.mask);
            draw.SetViewport(0, 0, float(images->render.width), float(images->render.height), 0, 1); draw.Draw(3); draw.End();
        }
        cloudPending = *in.high; cloudRecorded = true;
    }
    void reactive(const wgpu::CommandEncoder& encoder, std::array<unsigned, 4> r) override {
        if (!images || !r[2] || !r[3]) return;
        const wgpu::RenderPassColorAttachment mask{.view = images->maskView, .loadOp = wgpu::LoadOp::Load, .storeOp = wgpu::StoreOp::Store};
        const wgpu::RenderPassDescriptor desc{.label = "Upscale compositor coverage", .colorAttachmentCount = 1, .colorAttachments = &mask};
        auto pass = beginPass(encoder, desc); pass.SetPipeline(shared->reactiveProgram);
        pass.SetBindGroup(0, images->finish[0]);
        pass.SetViewport(0, 0, float(images->render.width), float(images->render.height), 0, 1);
        pass.SetScissorRect(r[0], r[1], r[2], r[3]); pass.Draw(3); pass.End();
    }
    wgpu::TextureView maskView() const override { return images ? images->maskView : wgpu::TextureView{}; }
    Ticket encode(const wgpu::CommandEncoder& encoder, sr::fsr31::Constants frame, const wgpu::TextureView& target,
                  bool linear, unsigned frameIndex, const wgpu::BindGroup& exposure) override {
        if (!images || !fsr || frameIndex >= 2 || !target) throw std::logic_error("Upscale bridge is not ready");
        if (linear && !exposure) throw std::invalid_argument("Linear upscale finish requires exposure state");
        constants(images->render, images->output, true);
        const wgpu::ComputePassDescriptor desc{.label = "Upscale compose"};
        auto pass = beginPass(encoder, desc); pass.SetPipeline(shared->composeProgram); pass.SetBindGroup(0, images->compose[frameIndex]);
        const auto grid = gpu::passes::bridge::groups(images->render);
        pass.DispatchWorkgroups(grid.width, grid.height);
        pass.End();
        const auto ticket = fsr->encode(encoder, frame);
        try { finish(encoder, images->finish[frameIndex], target, linear, exposure); }
        catch (...) { fsr->discarded(ticket); throw; }
        return ticket;
    }
    bool spatial(const wgpu::CommandEncoder& encoder, Extent render, Extent output, const wgpu::TextureView& target,
                 bool linear, unsigned frameIndex, const wgpu::BindGroup& exposure) override {
        if (!programsReady || !spatialBindings || spatialCandidate || !haveInputs || spatialFailed)
            throw std::logic_error("Upscale spatial finish is not ready");
        if (!render.width || !render.height || !output.width || !output.height || frameIndex >= 2 || !target ||
            (linear && !exposure) ||
            render.width > requestedInputs.color.GetWidth() || render.height > requestedInputs.color.GetHeight())
            throw std::invalid_argument("Upscale spatial extent/target");
        constants(render, output, false); finish(encoder, spatialBindings->groups[frameIndex], target, linear, exposure); return true;
    }
    void submitted(Ticket ticket) override {
        if (fsr) fsr->submitted(ticket);
        if (cloudRecorded) { cloudBefore = cloudPending; cloudValid = true; cloudRecorded = false; }
    }
    void discarded(Ticket ticket) override { if (fsr) fsr->discarded(ticket); cloudRecorded = false; }
    void reset() override { if (fsr) fsr->reset(); cloudValid = cloudRecorded = false; }
    void release() override {
        if (fsr) fsr->release();
        candidate.reset(); images.reset(); forgetClouds();
        requested = false; requestedRender = {}; requestedOutput = {};
        if (!fatal && shared->fsrFailure == Reason::none) { failure = Reason::none; failureDetail.clear(); }
    }
    wgpu::Texture resultTexture() const override { return images ? images->result.texture : wgpu::Texture{}; }
    wgpu::TextureView resultView() const override { return images ? images->resultView : wgpu::TextureView{}; }
};
} // namespace
} // namespace engine::webgpu

extern "C" { extern const int raysynapse_upscaling; }
[[gnu::used]] const int raysynapse_upscaling = [] {
    engine::webgpu::makeUpscale = []() -> std::unique_ptr<engine::webgpu::UpscalePart> { return std::make_unique<engine::webgpu::UpscaleBridge>(); };
    return 1;
}();
