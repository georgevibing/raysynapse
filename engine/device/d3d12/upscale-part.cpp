#include "upscale-part.hpp"
#include "../passes/fsr31.hpp"
#include "upscale/vendor-part.hpp"
#include <algorithm>
#include <limits>
#include <stdexcept>
#include <utility>

namespace engine::gpu::d3d12 {
namespace {
constexpr auto pixel = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
constexpr auto compute = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
constexpr auto writable = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
namespace fsr31 = passes::reconstruction;
struct Refused : std::runtime_error { using std::runtime_error::runtime_error; };
// Constructed exactly once by the optional Pipeline factory. This object
// remains immutable after creation and survives replacement of every view.
class Shared final : public UpscaleShared, public std::enable_shared_from_this<Shared> {
  public:
    Context* const context;
    EffectContext& effects;
    const bool photometric;
    const UpscalePrograms around;
    fsr31::Programs<EffectContext> fsr;
    UpscaleReason failure = around.failure;
    std::string detail = around.detail;
    Shared(Context& gpu, EffectContext& owner, const std::filesystem::path& directory, bool exposed)
        : context(&gpu), effects(owner), photometric(exposed), around(owner, directory) {
        if (failure != UpscaleReason::none) return;
        try {
            // Presence prepares programs and format support even while off;
            // only prepare() allocates a view's active graph images.
            if (runs(*gpu.gpu.Get(), directory)) fsr.create(owner, UpscaleFormatTier::narrow);
        } catch (const DeviceLost&) { throw; }
          catch (const std::bad_alloc&) { failure = UpscaleReason::memoryRefused; detail = "Upscale bridge program preparation"; }
          catch (const std::exception& e) { failure = UpscaleReason::evaluationFailed; detail = e.what(); }
    }
    std::unique_ptr<UpscalePart> makeView() const override;
    const UpscalePrograms& programs() const override { return around; }
  private:
    // Whether the programs of FSR are there and can run. They never read what they store into.
    bool runs(ID3D12Device& gpu, const std::filesystem::path& directory) {
        for (const auto format : {DXGI_FORMAT_R8_UNORM, DXGI_FORMAT_R16_FLOAT, DXGI_FORMAT_R16G16_FLOAT, DXGI_FORMAT_R8G8B8A8_UNORM,
                                  DXGI_FORMAT_R16G16B16A16_FLOAT, DXGI_FORMAT_R32_FLOAT}) {
            D3D12_FEATURE_DATA_FORMAT_SUPPORT support{format};
            const auto needed = D3D12_FORMAT_SUPPORT1_TEXTURE2D | D3D12_FORMAT_SUPPORT1_SHADER_LOAD | D3D12_FORMAT_SUPPORT1_RENDER_TARGET |
                                D3D12_FORMAT_SUPPORT1_TYPED_UNORDERED_ACCESS_VIEW |
                                (format == DXGI_FORMAT_R32_FLOAT ? D3D12_FORMAT_SUPPORT1_NONE : D3D12_FORMAT_SUPPORT1_SHADER_SAMPLE);
            if (FAILED(gpu.CheckFeatureSupport(D3D12_FEATURE_FORMAT_SUPPORT, &support, sizeof(support))) ||
                (support.Support1 & needed) != needed || !(support.Support2 & D3D12_FORMAT_SUPPORT2_UAV_TYPED_STORE)) {
                failure = UpscaleReason::hardwareUnsupported;
                detail = "FSR narrow texture format is unsupported: " + std::to_string(unsigned(format));
                return false;
            }
        }
        for (const auto& info : upscaling::fsr31::passes)
            if (const auto file = std::string(info.shaderStem) + "-narrow.dxil"; !std::filesystem::is_regular_file(directory / file)) {
                failure = UpscaleReason::programMissing, detail = "FSR program missing: " + file;
                return false;
            }
        return true;
    }
};

class Bridge final : public UpscalePart {
    std::shared_ptr<const Shared> shared;
    Context* const context;
    fsr31::View<EffectContext> fsr;
    std::uint64_t fsrBytes = 0; // Of what it draws with.
    Inputs inputs;
    std::unique_ptr<UpscaleImages> images;
    UpscaleSteps around;
    struct Retired {
        UINT64 serial;
        std::unique_ptr<UpscaleImages> images;
        Inputs inputs;
        std::uint64_t fsr = 0;
        [[nodiscard]] std::uint64_t bytes() const { return fsr + (images ? images->bytes : 0); }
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
        fsr.release(shared->effects);
        around.release();
        if (images) retired.push_back({context->latest(), std::move(images), {}, std::exchange(fsrBytes, 0)});
    }
    // What the histories of this size take, as the card places them.
    std::uint64_t aligned(Extent render, Extent output) const {
        const auto wanted = fsr31::wanted(UpscaleFormatTier::narrow, render, output);
        std::uint64_t bytes = 0;
        const auto add = [&](const auto& each) {
            for (const auto& one : each) {
                const auto desc = EffectContext::described(one);
                const auto size = context->gpu->GetResourceAllocationInfo(0, 1, &desc).SizeInBytes;
                if (size == std::numeric_limits<UINT64>::max()) throw std::length_error("FSR resource exceeds device limits: " + std::string(one.label));
                bytes += size;
            }
        };
        add(wanted.images), add(wanted.buffers);
        return bytes;
    }
    void fail(UpscaleReason reason, std::string why) {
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
            const auto required = upscaling::memory(render, output, UpscaleFormatTier::narrow, compositeSnapshot).totalBytes;
            if (required > budget) { fail(UpscaleReason::memoryBudget, upscaling::budgetDetail("Upscale view", required, budget)); return; }
            std::uint64_t retiring = 0, histories = 0;
            for (const auto& r : retired) retiring += r.bytes(), histories += r.fsr;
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
            const auto needed = aligned(render, output);
            const auto room = std::min(budget - next->bytes - (retiring - histories), upscaling::viewBudget);
            if (needed > room) { fail(UpscaleReason::memoryBudget, upscaling::budgetDetail("FSR aligned graph", needed, room)); return; }
            if (histories > room - needed) return; // Those of the last size leave first.
            if (fsr.prepare(shared->effects, shared->fsr, render, output) != rhi::Fit::yes)
                throw Refused("The graphics card refused the histories of FSR 3.1");
            around.use(inputs, next.get());
            fsr.accept(shared->effects);
            fsrBytes = needed;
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
        s.bytes = fsrBytes;
        for (const auto& r : retired) s.bytes += r.bytes();
        if (images) { s.bytes += images->bytes; s.render = images->render; s.output = images->output; }
        s.reason = failure; s.detail = detail;
        s.state = failure != UpscaleReason::none ? Status::State::failed : images ? Status::State::ready : requestedOutput.width ? Status::State::preparing : Status::State::empty;
        return s;
    }
    std::uint64_t bytes() const noexcept override {
        std::uint64_t total = fsrBytes;
        if (images) total += images->bytes;
        for (const auto& r : retired) if (!context->finished(r.serial)) total += r.bytes();
        return total;
    }
    UpscaleSteps& steps() override { return around; }
    Ticket encode(List& list, upscaling::fsr31::Constants constants, const EffectContext::Source& frame,
                  D3D12_CPU_DESCRIPTOR_HANDLE target, bool linear, const EffectContext::Source& exposure) override {
        if (!images || failure != UpscaleReason::none) throw std::logic_error("Upscale graph not prepared");
        constexpr auto both = pixel | compute; // From here on every stage only reads them.
        transition(list, *inputs.color.Get(), pixel, both);
        transition(list, *inputs.motion.Get(), pixel, both);
        around.compose(list, frame, both);
        using enum UpscaleImages::Picture;
        const auto& own = *images;
        transition(list, *own[mask].Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, compute); // It rests so until the next scene.
        using Lent = EffectContext::Lent;
        const Lent color{{own[composed]}, compute, compute}, depth{EffectContext::depth(*inputs.depth.Get()), D3D12_RESOURCE_STATE_DEPTH_WRITE, compute},
            motion{{inputs.motion}, both, both}, masks{{own[mask]}, compute, compute}, sharp{{own[result]}, compute, writable};
        const auto scene = inputs.depth->GetDesc();
        EffectContext::Recorder recorder(list, shared->effects);
        const Ticket ticket{fsr.record(shared->effects, recorder, shared->fsr,
            {.color = color, .depth = depth, .motion = motion, .masks = masks, .result = sharp, .scene = {unsigned(scene.Width), scene.Height}}, constants)};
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
    void submitted(Ticket ticket) override {
        if (!fsr.submitted(ticket.value)) throw std::invalid_argument("FSR D3D12: stale submitted ticket");
        around.submitted();
    }
    void discarded(Ticket ticket) override {
        if (!fsr.discarded(ticket.value)) throw std::invalid_argument("FSR D3D12: stale discarded ticket");
        around.discarded();
    }
    void reset() override { fsr.reset(); around.cut(); }
    void release() override {
        // The ordinary off/spatial frame is a handful of comparisons. Pending
        // retirements are collected by status(), not by this idle path.
        if (!images && !requestedRender.width && !requestedOutput.width &&
            (failure == UpscaleReason::none || fatal || portableUnavailable)) return;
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
