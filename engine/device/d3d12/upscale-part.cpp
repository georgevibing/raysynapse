#include "upscale-part.hpp"
#include "upscale/vendor-part.hpp"
#include <algorithm>
#include <stdexcept>
#include <utility>

namespace engine::gpu::d3d12 {
namespace {
constexpr auto pixel = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
constexpr auto compute = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
constexpr auto writable = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
struct Refused : std::runtime_error { using std::runtime_error::runtime_error; };
// Constructed exactly once by the optional Pipeline factory. This object
// remains immutable after creation and survives replacement of every view.
class Shared final : public UpscaleShared, public std::enable_shared_from_this<Shared> {
  public:
    Context* const context;
    EffectContext& effects;
    const bool photometric;
    const UpscalePrograms around;
    std::shared_ptr<const Fsr31::Programs> fsr;
    UpscaleReason failure = around.failure;
    std::string detail = around.detail;
    Shared(Context& gpu, EffectContext& owner, const std::filesystem::path& directory, bool exposed)
        : context(&gpu), effects(owner), photometric(exposed), around(owner, directory) {
        if (failure != UpscaleReason::none) return;
        try {
            // Presence prepares programs and format support even while off;
            // only prepare() allocates a view's active graph images.
            fsr = Fsr31::preparePrograms(gpu, directory);
            const auto preparation = Fsr31::programState(*fsr);
            if (preparation.state == Fsr31::Preparation::State::failed) failure = preparation.reason, detail = preparation.detail;
        } catch (const DeviceLost&) { throw; }
          catch (const std::bad_alloc&) { failure = UpscaleReason::memoryRefused; detail = "Upscale bridge program preparation"; }
          catch (const std::exception& e) { failure = UpscaleReason::evaluationFailed; detail = e.what(); }
    }
    std::unique_ptr<UpscalePart> makeView() const override;
    const UpscalePrograms& programs() const override { return around; }
};

class Bridge final : public UpscalePart {
    std::shared_ptr<const Shared> shared;
    Context* const context;
    std::unique_ptr<Fsr31> fsr;
    Inputs inputs;
    std::unique_ptr<UpscaleImages> images;
    UpscaleSteps around;
    struct Retired {
        UINT64 serial;
        std::unique_ptr<UpscaleImages> images;
        Inputs inputs;
    };
    std::vector<Retired> retired;
    UpscaleReason failure = UpscaleReason::none;
    std::string detail;
    const bool fatal, portableUnavailable;
    bool bound = false, compositeSnapshot = false;
    Extent requestedRender{}, requestedOutput{};
    void collect() {
        if (retired.empty()) return;
        std::erase_if(retired, [&](const Retired& r) { return context->finished(r.serial); });
    }
    void retire() {
        around.release();
        if (images) retired.push_back({context->latest(), std::move(images), {}});
    }
    void fail(UpscaleReason reason, std::string why) {
        if (fsr) fsr->release();
        retire();
        failure = reason; detail = std::move(why);
        collect();
    }
  public:
    explicit Bridge(std::shared_ptr<const Shared> prepared)
        : shared(std::move(prepared)), context(shared->context), around(shared->effects, shared->around, shared->photometric),
          failure(shared->failure), detail(shared->detail), fatal(!shared->around.finishes),
          portableUnavailable(shared->failure != UpscaleReason::none) {}
    ~Bridge() override {
        if (context) {
            try { context->wait(context->latest()); } catch (...) {}
        }
    }
    void prepareSpatial(const Inputs& in) override {
        const bool same = inputs.color.Get() == in.color.Get() && inputs.motion.Get() == in.motion.Get() &&
                          inputs.depth.Get() == in.depth.Get() && inputs.reflection.Get() == in.reflection.Get();
        const bool empty = !in.color && !in.motion && !in.depth;
        // Off visits this with empty inputs every frame. Reusing the accepted
        // handles (including the empty binding) touches no allocation/retirement.
        if (fatal || (same && (bound || empty))) return;
        collect();
        release();
        if (inputs.color) retired.push_back({context->latest(), {}, std::move(inputs)});
        inputs = {}; bound = false;
        if (!empty && (!in.color || !in.motion || !in.depth || in.color->GetDesc().SampleDesc.Count != 1))
            throw std::invalid_argument("Upscale scene attachments require one sample");
        try {
            around.use(in, nullptr);
            inputs = in; bound = !empty;
        } catch (const DeviceLost&) { throw; }
          catch (const std::bad_alloc&) { fail(UpscaleReason::memoryRefused, "Upscale spatial input descriptors"); }
          catch (const std::exception& e) { fail(UpscaleReason::evaluationFailed, e.what()); }
        collect();
    }
    void prepare(Extent render, Extent output, std::uint64_t budget, bool snapshot) override {
        collect();
        if (fatal || portableUnavailable || !bound) return;
        const bool same = requestedRender == render && requestedOutput == output && compositeSnapshot == snapshot;
        if (same && (images || failure != UpscaleReason::none)) return;
        if (!same) { release(); requestedRender = render; requestedOutput = output; compositeSnapshot = snapshot; }
        try {
            if (!fsr) fsr = std::make_unique<Fsr31>(shared->fsr);
            const auto preparation = fsr->preparation();
            if (preparation.state == Fsr31::Preparation::State::failed) { fail(preparation.reason, preparation.detail); return; }
            const auto required = upscaling::memory(render, output, UpscaleFormatTier::narrow, compositeSnapshot).totalBytes;
            if (required > budget) { fail(UpscaleReason::memoryBudget, upscaling::budgetDetail("Upscale view", required, budget)); return; }
            std::uint64_t bridgeRetiring = 0;
            for (const auto& r : retired) if (r.images) bridgeRetiring += r.images->bytes;
            const auto retiring = fsr->bytes() + bridgeRetiring;
            if (retiring > budget - required) return;
            auto next = std::make_unique<UpscaleImages>();
            next->render = render; next->output = output;
            next->create(*context->gpu.Get(), compositeSnapshot, UpscaleImages::names(),
                [&](Resource& destination, Extent size, DXGI_FORMAT format, D3D12_RESOURCE_FLAGS flags, D3D12_RESOURCE_STATES rest, std::string_view name) {
                    const auto desc = imageDesc(size.width, size.height, format, flags);
                    const auto bytes = context->gpu->GetResourceAllocationInfo(0, 1, &desc).SizeInBytes;
                    if (bytes > budget - retiring - next->bytes) throw std::length_error("Upscale bridge aligned allocation exceeds view budget");
                    D3D12_CLEAR_VALUE clear{}; clear.Format = format;
                    destination = context->tryCreate(desc, rest, D3D12_HEAP_TYPE_DEFAULT, std::wstring(name.begin(), name.end()),
                        flags & D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET ? &clear : nullptr);
                    if (!destination) throw Refused("The graphics card refused " + std::string(name));
                    next->bytes += bytes;
                });
            if (!fsr->prepare(render, output, budget - next->bytes - bridgeRetiring)) {
                const auto ready = fsr->preparation();
                if (ready.state == Fsr31::Preparation::State::failed) fail(ready.reason, ready.detail);
                return;
            }
            using enum UpscaleImages::Picture;
            fsr->bindInputs({(*next)[composed], inputs.depth, inputs.motion, (*next)[mask], (*next)[result], {}});
            around.use(inputs, next.get());
            images = std::move(next);
        } catch (const DeviceLost&) { throw; }
          catch (const Refused& e) { fail(UpscaleReason::memoryRefused, e.what()); }
          catch (const std::bad_alloc&) { fail(UpscaleReason::memoryRefused, "Upscale bridge setup has no CPU memory for its descriptors"); }
          catch (const std::length_error& e) { fail(UpscaleReason::memoryBudget, e.what()); }
          catch (const std::exception& e) { fail(UpscaleReason::evaluationFailed, e.what()); }
    }
    Status status() override {
        collect();
        Status s;
        s.spatialReady = bound && !fatal;
        s.bytes = fsr ? fsr->bytes() : 0;
        for (const auto& r : retired) if (r.images) s.bytes += r.images->bytes;
        if (images) { s.bytes += images->bytes; s.render = images->render; s.output = images->output; }
        s.reason = failure; s.detail = detail;
        s.state = failure != UpscaleReason::none ? Status::State::failed : images ? Status::State::ready : requestedOutput.width ? Status::State::preparing : Status::State::empty;
        return s;
    }
    std::uint64_t bytes() const noexcept override {
        std::uint64_t total = fsr ? fsr->bytes() : 0;
        if (images) total += images->bytes;
        for (const auto& r : retired) if (r.images && !context->finished(r.serial)) total += r.images->bytes;
        return total;
    }
    UpscaleSteps& steps() override { return around; }
    Ticket encode(List& list, upscaling::fsr31::Constants constants, const EffectContext::Source& frame,
                  D3D12_CPU_DESCRIPTOR_HANDLE target, bool linear, UINT flight,
                  const EffectContext::Source& exposure) override {
        if (!images || failure != UpscaleReason::none) throw std::logic_error("Upscale graph not prepared");
        constexpr auto both = pixel | compute; // From here on every stage only reads them.
        transition(list, *inputs.color.Get(), pixel, both);
        transition(list, *inputs.motion.Get(), pixel, both);
        around.compose(list, frame, both);
        auto& result = *(*images)[UpscaleImages::Picture::result].Get();
        transition(list, *inputs.depth.Get(), D3D12_RESOURCE_STATE_DEPTH_WRITE, compute);
        transition(list, *(*images)[UpscaleImages::Picture::mask].Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, compute);
        transition(list, result, compute, writable);
        const auto ticket = fsr->encode(list, constants, flight);
        transition(list, *inputs.depth.Get(), compute, D3D12_RESOURCE_STATE_DEPTH_WRITE);
        around.finish(list, frame, target, linear, exposure, both);
        transition(list, *inputs.color.Get(), both, pixel);
        transition(list, *inputs.motion.Get(), both, pixel);
        return ticket;
    }
    void spatial(List& list, Extent render, Extent output, const EffectContext::Source& frame,
                 D3D12_CPU_DESCRIPTOR_HANDLE target, bool linear, const EffectContext::Source& exposure) override {
        if (!bound || fatal) throw std::logic_error("Upscale spatial finish not prepared");
        around.spatial(list, render, output, frame, target, linear, exposure);
    }
    void submitted(Ticket ticket, UINT64 serial) override {
        fsr->submitted(ticket, serial);
        around.submitted();
    }
    void discarded(Ticket ticket) override { fsr->discarded(ticket); around.discarded(); }
    void reset() override { if (fsr) fsr->reset(); around.cut(); }
    void release() override {
        // The ordinary off/spatial frame is a handful of comparisons. Pending
        // retirements are collected by status(), not by this idle path.
        if (!images && !requestedRender.width && !requestedOutput.width &&
            (failure == UpscaleReason::none || fatal || portableUnavailable)) return;
        if (fsr) fsr->release();
        retire();
        requestedRender = {}; requestedOutput = {};
        if (!fatal && !portableUnavailable) { failure = UpscaleReason::none; detail.clear(); }
        collect();
    }
};
std::unique_ptr<UpscalePart> Shared::makeView() const {
    return std::make_unique<Bridge>(shared_from_this());
}

} // namespace
} // namespace engine::gpu::d3d12

extern "C" { extern const int raysynapse_upscaling; }
const int raysynapse_upscaling = [] {
    engine::gpu::d3d12::makeUpscale = [](engine::gpu::d3d12::Context& context, engine::gpu::d3d12::EffectContext& effects,
                                       const std::filesystem::path& directory,
                                       bool photometric) -> std::shared_ptr<const engine::gpu::d3d12::UpscaleShared> {
        return engine::gpu::d3d12::upscale::vendor::wrapShared(
            std::make_shared<engine::gpu::d3d12::Shared>(context, effects, directory, photometric), context, effects, directory, photometric);
    };
    return 1;
}();
