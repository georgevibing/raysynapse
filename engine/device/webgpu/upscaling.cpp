#include "upscaling.hpp"
#include "../passes/reconstruction.hpp"
#include "upscale-async.hpp"
#include "timing.hpp"
#include <algorithm>
#include <array>
#include <mutex>
#include <stdexcept>
#include <utility>
#include <vector>

namespace engine::gpu::upscaling {
namespace {
namespace reconstruction = passes::reconstruction;
using R = fsr31::Resource;
using F = fsr31::Format;
constexpr std::size_t passCount = std::size(fsr31::passes);
[[noreturn]] void bad(const std::string& field) { throw std::invalid_argument("FSR WebGPU: " + field); }
unsigned divUp(unsigned a, unsigned b) { return (a + b - 1) / b; }
wgpu::TextureFormat format(F f) {
    using T = wgpu::TextureFormat;
    switch (f) {
    case F::r8Unorm: return T::R8Unorm;
    case F::rg8Unorm: return T::RG8Unorm;
    case F::rgba8Unorm: return T::RGBA8Unorm;
    case F::r16Float: return T::R16Float;
    case F::rg16Float: return T::RG16Float;
    case F::rgba16Float: return T::RGBA16Float;
    case F::r32Float: return T::R32Float;
    case F::depth32Float: return T::Depth32Float;
    default: bad("buffer has no texture format");
    }
}
unsigned texelBytes(F f) {
    switch (f) {
    case F::r8Unorm: return 1;
    case F::rg8Unorm: case F::r16Float: return 2;
    case F::rgba8Unorm: case F::rg16Float: case F::r32Float: case F::depth32Float: return 4;
    case F::rgba16Float: return 8;
    default: bad("buffer has no texel size");
    }
}
F resourceFormat(R resource, UpscaleFormatTier tier) {
    switch (resource) {
    case R::color: case R::motion: case R::result: return F::rgba16Float;
    case R::depth: return F::depth32Float;
    case R::masks: return F::rg8Unorm;
    case R::exposure: return F::r32Float;
    default: resource = reconstruction::physical(resource, 0).base; break;
    }
    for (const auto& info : fsr31::resourceInfos)
        if (info.resource == resource) return tier == UpscaleFormatTier::narrow ? info.narrow : info.wide;
    bad("unknown resource");
}
struct Retirement {
    engine::webgpu::Device device;
    wgpu::Texture texture;
    wgpu::Buffer buffer;
    ~Retirement() { device.retire(texture); device.retire(buffer); }
};
struct ErrorCheck {
    std::mutex mutex;
    unsigned remaining = 3;
    std::string fault;
    UpscaleReason reason = UpscaleReason::none;
    Fsr31::Preparation read() {
        std::lock_guard lock(mutex);
        return {remaining ? Fsr31::Preparation::State::pending : fault.empty() ? Fsr31::Preparation::State::ready : Fsr31::Preparation::State::failed, fault, reason};
    }
};
// Balances all scopes even if an injected allocator or shader loader throws.
struct ErrorScopes {
    engine::webgpu::Device gpu;
    std::shared_ptr<ErrorCheck> check = std::make_shared<ErrorCheck>();
    explicit ErrorScopes(engine::webgpu::Device device) : gpu(std::move(device)) {
        for (auto filter : {wgpu::ErrorFilter::Internal, wgpu::ErrorFilter::OutOfMemory, wgpu::ErrorFilter::Validation}) gpu.PushErrorScope(filter);
    }
    ~ErrorScopes() {
        for (unsigned i = 0; i != 3; ++i)
            gpu.PopErrorScope(wgpu::CallbackMode::AllowSpontaneous,
                [state = check](wgpu::PopErrorScopeStatus status, wgpu::ErrorType type, wgpu::StringView why) {
                    std::lock_guard lock(state->mutex);
                    if ((status != wgpu::PopErrorScopeStatus::Success || type != wgpu::ErrorType::NoError) &&
                        (state->fault.empty() || type == wgpu::ErrorType::OutOfMemory)) {
                        state->reason = type == wgpu::ErrorType::OutOfMemory ? UpscaleReason::memoryRefused : UpscaleReason::evaluationFailed;
                        state->fault = std::string(std::string_view(why).substr(0, 2000));
                        if (state->fault.empty()) state->fault = "WebGPU preparation or device failed";
                    }
                    --state->remaining;
                });
    }
};
} // namespace

ResourceAllocator::ResourceAllocator(engine::webgpu::Device device, Make factory) : gpu(std::move(device)), make(std::move(factory)) {
    if (!gpu) bad("allocator device");
}
Allocation ResourceAllocator::allocate(const ResourceRequest& r) const {
    if (!r.bytes || r.label.empty()) bad("allocation request");
    if (r.kind == ResourceRequest::Kind::texture && (!r.size.width || !r.size.height || !r.mipLevels || r.format == wgpu::TextureFormat::Undefined))
        bad("texture allocation request");
    Allocation a;
    if (make) a = make(r);
    else if (r.kind == ResourceRequest::Kind::texture) {
        const wgpu::TextureDescriptor d{.label = r.label.c_str(), .usage = r.textureUsage, .dimension = wgpu::TextureDimension::e2D,
            .size = {r.size.width, r.size.height, 1}, .format = r.format, .mipLevelCount = r.mipLevels, .sampleCount = 1};
        a.texture = gpu.CreateTexture(&d);
    } else {
        const wgpu::BufferDescriptor d{.label = r.label.c_str(), .usage = r.bufferUsage, .size = r.bytes};
        a.buffer = gpu.CreateBuffer(&d);
    }
    if (r.kind == ResourceRequest::Kind::texture ? !a.texture || bool(a.buffer) : !a.buffer || bool(a.texture))
        throw std::runtime_error("FSR allocation refused: " + r.label);
    a.bytes = std::max(a.bytes, r.bytes); // Preserve future allocator alignment/accounting.
    if (!a.lifetime) {
        auto retirement = std::make_shared<Retirement>();
        retirement->device = gpu; retirement->texture = a.texture; retirement->buffer = a.buffer;
        a.lifetime = std::move(retirement);
    }
    return a;
}

struct Fsr31::Programs {
    struct Program { std::array<wgpu::BindGroupLayout, 3> groups; wgpu::ComputePipeline pipeline; };
    engine::webgpu::Device gpu;
    UpscaleFormatTier tier;
    std::array<Program, passCount> programs;
    std::shared_ptr<engine::webgpu::UpscaleAsync> async;
    wgpu::Sampler linear;
    std::shared_ptr<ErrorCheck> programCheck;
    ~Programs() { if (async) async->alive = false; }
    Programs(engine::webgpu::Device device, const Load& load, UpscaleFormatTier t)
        : gpu(std::move(device)), tier(t), async(gpu ? std::make_shared<engine::webgpu::UpscaleAsync>(gpu) : nullptr) {
        if (!gpu || !load) bad("device or shader loader");
        if (tier != UpscaleFormatTier::wide && tier != UpscaleFormatTier::narrow) bad("format tier");
        if (tier == UpscaleFormatTier::narrow && !gpu.HasFeature(wgpu::FeatureName::TextureFormatsTier1)) bad("narrow formats require enabled texture-formats-tier1");
        wgpu::Limits l;
        if (gpu.GetLimits(&l) != wgpu::Status::Success || l.maxComputeInvocationsPerWorkgroup < 256 || l.maxComputeWorkgroupSizeX < 256 ||
            l.maxComputeWorkgroupStorageSize < 4096 || l.maxSampledTexturesPerShaderStage < 8 || l.maxStorageTexturesPerShaderStage < 4 ||
            l.maxStorageBuffersPerShaderStage < 2 || l.maxUniformBuffersPerShaderStage < 2 || l.maxSamplersPerShaderStage < 1 || l.maxBindGroups < 3)
            bad("device limits");
        ErrorScopes errors(gpu);
        programCheck = errors.check;
        const wgpu::SamplerDescriptor sampler{.label = "FSR linear clamp", .addressModeU = wgpu::AddressMode::ClampToEdge,
            .addressModeV = wgpu::AddressMode::ClampToEdge, .addressModeW = wgpu::AddressMode::ClampToEdge,
            .magFilter = wgpu::FilterMode::Linear, .minFilter = wgpu::FilterMode::Linear, .mipmapFilter = wgpu::MipmapFilterMode::Nearest};
        linear = gpu.CreateSampler(&sampler);
        for (const auto& info : fsr31::passes) {
            auto& p = programs[unsigned(info.pass)];
            std::array<std::vector<wgpu::BindGroupLayoutEntry>, 3> entries;
            entries[0].push_back({.binding = 0, .visibility = wgpu::ShaderStage::Compute,
                .buffer = {.type = wgpu::BufferBindingType::Uniform, .minBindingSize = sizeof(fsr31::Constants)}});
            if (info.linearSampler) entries[0].push_back({.binding = 1, .visibility = wgpu::ShaderStage::Compute, .sampler = {.type = wgpu::SamplerBindingType::Filtering}});
            if (info.reductionConstants) entries[0].push_back({.binding = 2, .visibility = wgpu::ShaderStage::Compute,
                .buffer = {.type = wgpu::BufferBindingType::Uniform, .minBindingSize = sizeof(fsr31::ReductionConstants)}});
            for (const auto& b : info.bindings) {
                wgpu::BindGroupLayoutEntry e{.binding = b.number, .visibility = wgpu::ShaderStage::Compute};
                if (b.kind == fsr31::BindingKind::sampled) {
                    // Same depth binding as the stock depth pyramid: Texture2D<float>
                    // emits texture_2d<f32>; depth32float permits unfilterable-float loads.
                    e.texture = {.sampleType = b.filterable ? wgpu::TextureSampleType::Float : wgpu::TextureSampleType::UnfilterableFloat,
                        .viewDimension = wgpu::TextureViewDimension::e2D, .multisampled = false};
                } else if (b.kind == fsr31::BindingKind::storageTexture)
                    e.storageTexture = {.access = wgpu::StorageTextureAccess::WriteOnly, .format = format(resourceFormat(b.resource, tier)), .viewDimension = wgpu::TextureViewDimension::e2D};
                else e.buffer = {.type = b.kind == fsr31::BindingKind::readBuffer ? wgpu::BufferBindingType::ReadOnlyStorage : wgpu::BufferBindingType::Storage};
                entries[0].push_back(e);
            }
            for (unsigned g = 0; g != 3; ++g) {
                const wgpu::BindGroupLayoutDescriptor d{.entryCount = entries[g].size(), .entries = entries[g].data()};
                p.groups[g] = gpu.CreateBindGroupLayout(&d);
            }
            const wgpu::PipelineLayoutDescriptor d{.bindGroupLayoutCount = 3, .bindGroupLayouts = p.groups.data()};
            const auto layout = gpu.CreatePipelineLayout(&d);
            const auto stem = std::string(info.shaderStem) + (tier == UpscaleFormatTier::narrow ? "-narrow" : "-wide");
            const auto module = load(stem.c_str());
            if (!module) throw std::runtime_error("FSR program missing: " + stem);
            engine::webgpu::UpscaleAsync::addCompute(async, p.pipeline, info.shaderStem.data(), module, layout, "main");
        }
    }
    [[nodiscard]] Preparation state() const {
        auto s = programCheck->read();
        if (s.state == Preparation::State::failed && s.reason == UpscaleReason::memoryRefused) return s;
        if (!async->fault.empty())
            return {Preparation::State::failed, "FSR program refused: " + async->fault, UpscaleReason::evaluationFailed};
        if (s.state == Preparation::State::ready && async->pending) {
            s.state = Preparation::State::pending;
            s.reason = UpscaleReason::notPrepared;
        }
        return s;
    }
};

struct Fsr31::Impl {
    struct Owned { R resource; unsigned copy; Allocation allocation; wgpu::TextureView view; std::array<wgpu::TextureView, 3> mips{}; };
    struct Set {
        reconstruction::Schedule schedule;
        Set(Extent r, Extent d) : schedule(r, d) {}
        std::vector<Owned> owned;
        Allocation constants, reduction, exposure, resetData;
        wgpu::TextureView exposureView;
        std::uint64_t bytes = 0;
    };
    struct Bindings {
        Inputs inputs;
        Extent scene{};
        std::array<wgpu::TextureView, 6> views;
        std::array<std::array<std::array<wgpu::BindGroup, 3>, passCount>, 2> groups;
        std::shared_ptr<ErrorCheck> check;
        bool forCandidate = false;
    };
    std::shared_ptr<ResourceAllocator> allocator;
    engine::webgpu::Device gpu;
    UpscaleFormatTier tier;
    SharedPrograms shared;
    std::unique_ptr<Set> set;
    std::unique_ptr<Set> candidate;
    std::shared_ptr<ErrorCheck> candidateCheck;
    std::unique_ptr<Bindings> bindings, candidateBindings;
    Preparation lastPreparation;
    Trace trace;
    reconstruction::Recording recording;

    Impl(std::shared_ptr<ResourceAllocator> a, SharedPrograms p)
        : allocator(std::move(a)), shared(std::move(p)) {
        if (!allocator || !shared || allocator->device().Get() != shared->gpu.Get()) bad("shared program device");
        gpu = allocator->device(); tier = shared->tier;
    }

    void prepare(Extent render, Extent output) {
        if (recording.busy()) bad("prepare while a ticket is pending");
        if (!fsrSize(render, output)) bad("render/output size");
        if (set && set->schedule.render == render && set->schedule.output == output) {
            candidate.reset(); candidateCheck.reset();
            if (candidateBindings && candidateBindings->forCandidate) candidateBindings.reset();
            lastPreparation = {Preparation::State::ready, {}};
            return;
        }
        if (candidate && candidate->schedule.render == render && candidate->schedule.output == output) return;
        wgpu::Limits l;
        const auto largestBuffer = std::max(4ull * render.width * render.height, 4ull * ((std::uint64_t(output.width) * output.height + 3) / 4));
        if (gpu.GetLimits(&l) != wgpu::Status::Success || std::max(output.width, output.height) > l.maxTextureDimension2D ||
            largestBuffer > l.maxStorageBufferBindingSize || largestBuffer > l.maxBufferSize ||
            divUp(std::max(output.width, output.height), 8) > l.maxComputeWorkgroupsPerDimension) bad("size exceeds device limits");
        auto next = std::make_unique<Set>(render, output);
        ErrorScopes errors(gpu);
        const auto make = [&](ResourceRequest request) { auto a = allocator->allocate(request); next->bytes += a.bytes; return a; };
        reconstruction::requestStorage(render, output, tier,
            [&](const auto& info, unsigned copy, const reconstruction::Storage& spec) {
                ResourceRequest req{.label = "FSR " + std::string(info.name) + " " + std::to_string(copy)};
                if (spec.bufferBytes) {
                    req.kind = ResourceRequest::Kind::buffer;
                    req.bufferUsage = wgpu::BufferUsage::Storage | wgpu::BufferUsage::CopyDst;
                    if (trace) req.bufferUsage |= wgpu::BufferUsage::CopySrc;
                    req.bytes = spec.bufferBytes;
                } else {
                    req.size = spec.size;
                    req.format = format(spec.format);
                    req.textureUsage = wgpu::TextureUsage::TextureBinding | wgpu::TextureUsage::StorageBinding | wgpu::TextureUsage::RenderAttachment;
                    if (trace) req.textureUsage |= wgpu::TextureUsage::CopySrc;
                    req.mipLevels = spec.levels;
                    for (unsigned m = 0; m != req.mipLevels; ++m)
                        req.bytes += std::uint64_t(std::max(1u, req.size.width >> m)) * std::max(1u, req.size.height >> m) * texelBytes(spec.format);
                }
                Owned owned{info.resource, copy, make(req), {}, {}};
                if (owned.allocation.texture) {
                    owned.view = owned.allocation.texture.CreateView();
                    for (unsigned m = 0; m != req.mipLevels; ++m) {
                        const wgpu::TextureViewDescriptor view{.baseMipLevel = m, .mipLevelCount = 1};
                        owned.mips[m] = owned.allocation.texture.CreateView(&view);
                    }
                }
                next->owned.push_back(std::move(owned));
            });
        next->constants = make({.kind = ResourceRequest::Kind::buffer, .label = "FSR constants",
            .bufferUsage = wgpu::BufferUsage::Uniform | wgpu::BufferUsage::CopyDst, .bytes = sizeof(fsr31::Constants)});
        next->reduction = make({.kind = ResourceRequest::Kind::buffer, .label = "FSR reduction constants",
            .bufferUsage = wgpu::BufferUsage::Uniform | wgpu::BufferUsage::CopyDst, .bytes = sizeof(fsr31::ReductionConstants)});
        next->exposure = make({.label = "FSR default exposure", .size = {1, 1}, .format = wgpu::TextureFormat::R32Float,
            .textureUsage = wgpu::TextureUsage::TextureBinding | wgpu::TextureUsage::CopyDst, .bytes = 4});
        next->exposureView = next->exposure.texture.CreateView();
        next->resetData = make({.kind = ResourceRequest::Kind::buffer, .label = "FSR reset data",
            .bufferUsage = wgpu::BufferUsage::CopySrc | wgpu::BufferUsage::CopyDst, .bytes = 16});
        constexpr auto initial = fsr31::resetFrameInfo; // AMD cpp:1059-1065.
        gpu.GetQueue().WriteBuffer(next->resetData.buffer, 0, initial.data(), sizeof(initial));
        const float one = 1;
        const wgpu::TexelCopyTextureInfo to{.texture = next->exposure.texture};
        const wgpu::TexelCopyBufferLayout row{.bytesPerRow = 4, .rowsPerImage = 1};
        const wgpu::Extent3D size{1, 1, 1};
        gpu.GetQueue().WriteTexture(&to, &one, sizeof(one), &row, &size);
        candidate = std::move(next); candidateCheck = errors.check;
        if (candidateBindings && candidateBindings->forCandidate) candidateBindings.reset();
        lastPreparation = {Preparation::State::pending, {}};
    }

    // Without `accept` a replacement that is ready stays beside the live set, which goes on drawing.
    Preparation preparation(bool accept = true) {
        const auto programsState = shared->state();
        if (programsState.state != Preparation::State::ready) return programsState;
        if (candidate) {
            auto state = candidateCheck->read();
            if (state.state == Preparation::State::ready && candidateBindings && candidateBindings->forCandidate)
                state = candidateBindings->check->read();
            if (state.state == Preparation::State::ready) {
                if (recording.busy()) return {Preparation::State::pending, "waiting for outstanding frame ticket"};
                if (!accept) return {Preparation::State::pending, "waiting for the images around it"};
                set = std::move(candidate); candidateCheck.reset();
                if (candidateBindings && candidateBindings->forCandidate) {
                    bindings = std::move(candidateBindings); bindings->forCandidate = false;
                } else { bindings.reset(); candidateBindings.reset(); }
                recording.retire();
            } else if (state.state == Preparation::State::failed) {
                candidate.reset(); candidateCheck.reset();
                if (candidateBindings && candidateBindings->forCandidate) candidateBindings.reset();
            }
            lastPreparation = std::move(state);
            return lastPreparation;
        }
        if (candidateBindings) {
            auto state = candidateBindings->check->read();
            if (state.state == Preparation::State::ready) {
                if (recording.busy()) return {Preparation::State::pending, "waiting for outstanding frame ticket"};
                if (!accept) return {Preparation::State::pending, "waiting for the images around it"};
                bindings = std::move(candidateBindings);
            } else if (state.state == Preparation::State::failed) candidateBindings.reset();
            lastPreparation = std::move(state);
        }
        return lastPreparation;
    }

    const Owned& owned(const Set& from, R resource, unsigned parity) const {
        return from.owned[reconstruction::index(resource, parity)];
    }
    const Owned& owned(R resource, unsigned parity) const { return owned(*set, resource, parity); }
    void bindInputs(const Inputs& in) {
        const auto ready = preparation(false);
        const Set* const target = candidate ? candidate.get() : set.get();
        if (!target || recording.busy() || shared->state().state == Preparation::State::failed ||
            ready.state == Preparation::State::failed)
            throw std::runtime_error("FSR preparation is not ready: " + ready.detail);
        const bool pendingSet = candidate != nullptr;
        const auto same = [&](const std::unique_ptr<Bindings>& b) {
            return b && b->inputs.color.Get() == in.color.Get() && b->inputs.depth.Get() == in.depth.Get() && b->inputs.motion.Get() == in.motion.Get() &&
                b->inputs.masks.Get() == in.masks.Get() && b->inputs.result.Get() == in.result.Get() && b->inputs.exposure.Get() == in.exposure.Get();
        };
        if (!pendingSet && same(bindings)) { candidateBindings.reset(); lastPreparation = {Preparation::State::ready, {}}; return; }
        if (same(candidateBindings) && candidateBindings->forCandidate == pendingSet) return;
        const auto check = [](const wgpu::Texture& t, Extent size, wgpu::TextureFormat fmt, wgpu::TextureUsage usage, const char* field) {
            if (!t || t.GetWidth() != size.width || t.GetHeight() != size.height || t.GetDepthOrArrayLayers() != 1 ||
                t.GetSampleCount() != 1 || t.GetFormat() != fmt || (t.GetUsage() & usage) != usage) bad(field);
        };
        if (!in.depth) bad("depth");
        const Extent scene{in.depth.GetWidth(), in.depth.GetHeight()};
        if (scene.width < target->schedule.render.width || scene.height < target->schedule.render.height) bad("scene render rectangle");
        check(in.color, target->schedule.render, wgpu::TextureFormat::RGBA16Float, wgpu::TextureUsage::TextureBinding, "color");
        check(in.depth, scene, wgpu::TextureFormat::Depth32Float, wgpu::TextureUsage::TextureBinding, "depth");
        check(in.motion, scene, wgpu::TextureFormat::RGBA16Float, wgpu::TextureUsage::TextureBinding, "motion");
        check(in.masks, scene, wgpu::TextureFormat::RG8Unorm, wgpu::TextureUsage::TextureBinding, "masks");
        check(in.result, target->schedule.output, wgpu::TextureFormat::RGBA16Float, wgpu::TextureUsage::TextureBinding | wgpu::TextureUsage::StorageBinding, "result");
        if (trace && !(in.result.GetUsage() & wgpu::TextureUsage::CopySrc)) bad("traced result requires CopySrc");
        if (in.exposure) check(in.exposure, {1, 1}, wgpu::TextureFormat::R32Float, wgpu::TextureUsage::TextureBinding, "exposure");
        const auto id = [](const auto& object) { return std::uint64_t(reinterpret_cast<std::uintptr_t>(object.Get())); };
        reconstruction::checkBindings(
            {id(in.color), id(in.motion), id(in.depth), id(in.masks),
             id(in.exposure ? in.exposure : target->exposure.texture), id(in.result)},
            target->owned.size(), [&](unsigned i) {
                const auto& item = target->owned[i];
                return reconstruction::Object{{item.resource, item.copy}, id(item.allocation.texture),
                                              id(item.allocation.buffer)};
            });
        ErrorScopes errors(gpu);
        auto next = std::make_unique<Bindings>();
        next->inputs = in; next->scene = scene; next->check = errors.check; next->forCandidate = pendingSet;
        next->views = {in.color.CreateView(), in.motion.CreateView(), in.depth.CreateView(), in.masks.CreateView(),
            in.exposure ? in.exposure.CreateView() : target->exposureView, in.result.CreateView()};
        for (unsigned parity = 0; parity != 2; ++parity) {
            const auto view = [&](R resource) -> wgpu::TextureView {
                if (resource <= R::exposure) return next->views[unsigned(resource)];
                if (resource == R::result) return next->views[5];
                const auto& o = owned(*target, resource, parity);
                if (reconstruction::singleMip(resource)) return o.mips[reconstruction::mip(resource)];
                return o.view;
            };
            for (const auto& info : fsr31::passes) {
                std::array<std::array<wgpu::BindGroupEntry, 14>, 3> entries;
                std::array<unsigned, 3> counts{};
                entries[0][counts[0]++] = {.binding = 0, .buffer = target->constants.buffer, .size = sizeof(fsr31::Constants)};
                if (info.linearSampler) entries[0][counts[0]++] = {.binding = 1, .sampler = shared->linear};
                if (info.reductionConstants) entries[0][counts[0]++] = {.binding = 2, .buffer = target->reduction.buffer, .size = sizeof(fsr31::ReductionConstants)};
                for (const auto& b : info.bindings) {
                    wgpu::BindGroupEntry e{.binding = b.number};
                    if (b.kind == fsr31::BindingKind::sampled || b.kind == fsr31::BindingKind::storageTexture) e.textureView = view(b.resource);
                    else { e.buffer = owned(*target, b.resource, parity).allocation.buffer; e.size = e.buffer.GetSize(); }
                    entries[0][counts[0]++] = e;
                }
                for (unsigned g = 0; g != 3; ++g) {
                    const wgpu::BindGroupDescriptor desc{.layout = shared->programs[unsigned(info.pass)].groups[g], .entryCount = counts[g], .entries = entries[g].data()};
                    next->groups[parity][unsigned(info.pass)][g] = gpu.CreateBindGroup(&desc);
                }
            }
        }
        candidateBindings = std::move(next);
        lastPreparation = {Preparation::State::pending, {}};
    }
    Ticket encode(const wgpu::CommandEncoder& encoder, fsr31::Constants c) {
        // A replacement under way leaves the accepted set and its inputs as they are.
        const bool live = set && bindings && (candidate || candidateBindings);
        const auto ready = live ? Preparation{Preparation::State::ready, {}} : preparation();
        if (!set || !bindings || ready.state != Preparation::State::ready)
            throw std::runtime_error("FSR inputs are not ready: " + ready.detail);
        if (!encoder || recording.busy()) bad("encoder/pending ticket");
        const auto begin = [&](const reconstruction::Frame& frame) {
            // One mip per render clear, so each pass has one writable view and stays below 32 B/px.
            frame.initialize([&](unsigned i, unsigned levels) {
                for (unsigned m = 0; m != levels; ++m) {
                    const wgpu::RenderPassColorAttachment attachment{.view = set->owned[i].mips[m],
                        .loadOp = wgpu::LoadOp::Clear, .storeOp = wgpu::StoreOp::Store, .clearValue = {0, 0, 0, 0}};
                    const wgpu::RenderPassDescriptor desc{.label = "FSR reset texture", .colorAttachmentCount = 1,
                                                          .colorAttachments = &attachment};
                    encoder.BeginRenderPass(&desc).End();
                }
            }, [&](unsigned i) {
                encoder.CopyBufferToBuffer(set->resetData.buffer, 0, set->owned[i].allocation.buffer, 0,
                                           sizeof(fsr31::resetFrameInfo));
            });
            gpu.GetQueue().WriteBuffer(set->constants.buffer, 0, &frame.constants, sizeof(frame.constants));
            const auto reduction = set->schedule.reduction();
            gpu.GetQueue().WriteBuffer(set->reduction.buffer, 0, &reduction, sizeof(reduction));
        };
        const auto invoke = [&](const reconstruction::Dispatch& step, unsigned previous) {
            const auto& info = step.program();
            const auto& program = shared->programs[unsigned(info.pass)];
            const wgpu::ComputePassDescriptor label{.label = info.shaderStem.data()};
            auto pass = engine::webgpu::beginPass(encoder, label);
            pass.SetPipeline(program.pipeline);
            for (unsigned g = 0; g != 3; ++g) pass.SetBindGroup(g, bindings->groups[previous][unsigned(info.pass)][g]);
            pass.DispatchWorkgroups(step.groups.width, step.groups.height);
            pass.End();
            if (trace) {
                constexpr R resources[]{R::dilatedDepth, R::dilatedMotion, R::currentLuma,
                    R::farthestDepth, R::reconstructedDepth, R::farthestDepthMip1,
                    R::lumaSummary, R::frameInfo, R::shadingMip0, R::shadingMip1,
                    R::shadingMip2, R::shadingChange, R::dilatedReactive,
                    R::newAccumulation, R::locks, R::instability, R::newLumaHistory,
                    R::newColorHistory, R::result};
                std::array<TraceResource, std::size(resources)> snapshots;
                for (std::size_t n = 0; n != snapshots.size(); ++n) {
                    const auto r = resources[n];
                    auto& s = snapshots[n];
                    s.resource = r; s.format = resourceFormat(r, tier);
                    s.mipLevel = reconstruction::mip(r);
                    if (r == R::result) s.texture = bindings->inputs.result;
                    else { const auto& a = owned(r, previous).allocation; s.texture = a.texture; s.buffer = a.buffer; }
                    if (s.texture) s.size = {std::max(1u, s.texture.GetWidth() >> s.mipLevel), std::max(1u, s.texture.GetHeight() >> s.mipLevel)};
                    else s.size = r == R::locks ? set->schedule.output : r == R::frameInfo ? Extent{1, 1} : set->schedule.render;
                }
                trace(encoder, info.pass, snapshots);
            }
        };
        return {recording.encode(set->schedule, bindings->scene, c, begin, invoke, [] {})};
    }
};

Fsr31::Fsr31(std::shared_ptr<ResourceAllocator> allocator, const Load& load, UpscaleFormatTier tier)
    : Fsr31(allocator, preparePrograms(allocator ? allocator->device() : engine::webgpu::Device{}, load, tier)) {}
Fsr31::Fsr31(std::shared_ptr<ResourceAllocator> allocator, SharedPrograms programs)
    : impl(std::make_unique<Impl>(std::move(allocator), std::move(programs))) {}
Fsr31::SharedPrograms Fsr31::preparePrograms(engine::webgpu::Device device, const Load& load, UpscaleFormatTier tier) {
    return std::make_shared<Programs>(std::move(device), load, tier);
}
Fsr31::Preparation Fsr31::programState(const Programs& programs) { return programs.state(); }
Fsr31::SharedPrograms Fsr31::sharedPrograms() const { return impl->shared; }
Fsr31::~Fsr31() = default;
void Fsr31::setTrace(Trace trace) {
    if (impl->set || impl->candidate || impl->recording.busy()) bad("setTrace must precede prepare");
    impl->trace = std::move(trace);
}
void Fsr31::prepare(Extent render, Extent output) { impl->prepare(render, output); }
Fsr31::Preparation Fsr31::preparation(bool accept) { return impl->preparation(accept); }
void Fsr31::bindInputs(const Inputs& in) { impl->bindInputs(in); }
Fsr31::Ticket Fsr31::encode(const wgpu::CommandEncoder& encoder, fsr31::Constants constants) { return impl->encode(encoder, constants); }
void Fsr31::submitted(Ticket ticket) {
    if (!impl->recording.submitted(ticket.value)) bad("stale submitted ticket");
}
void Fsr31::discarded(Ticket ticket) {
    if (!impl->recording.discard(ticket.value)) bad("stale discarded ticket");
}
void Fsr31::reset() { impl->recording.reset(); }
void Fsr31::release() {
    if (impl->recording.busy()) bad("release while a ticket is pending");
    impl->candidateBindings.reset(); impl->bindings.reset();
    impl->candidate.reset(); impl->set.reset(); impl->candidateCheck.reset();
    impl->recording.retire();
    impl->lastPreparation = {};
}
std::uint64_t Fsr31::bytes() const { return impl->set ? impl->set->bytes : 0; }
UpscaleFormatTier Fsr31::formatTier() const { return impl->tier; }

} // namespace engine::gpu::upscaling
