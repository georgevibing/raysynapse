#include "upscale-part.hpp"
#include "../passes/upscale.hpp"
#include "upscale-load.hpp"
#include <algorithm>
#include <atomic>
#include <mutex>
#include <stdexcept>
#include <utility>

namespace engine::webgpu {
namespace {
namespace sr = gpu::upscaling;
namespace up = gpu::passes::upscale;
using Reason = gpu::UpscaleReason;
using State = UpscalePart::Status::State;
using Allocation = sr::Allocation;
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
           a.reflection.Get() == b.reflection.Get();
}
struct BridgePrograms final : UpscalePart::Programs {
    Device device;
    EffectContext& effects;
    UpscalePart::Load load;
    std::filesystem::path directory;
    gpu::UpscaleFormatTier tier;
    bool started = false, ready = false, fsrAttempted = false, fsrReady = false;
    up::Programs<EffectContext> around;
    std::shared_ptr<Check> programCheck;
    sr::Fsr31::SharedPrograms fsr;
    Reason failure = Reason::none, fsrFailure = Reason::none;
    std::string detail, fsrDetail;
    bool retire() const override {
        if (failure == Reason::none && fsrFailure == Reason::none) return false;
        forgetUpscaleGroup(directory);
        return true;
    }
    BridgePrograms(const Device& from, EffectContext& shared, const UpscalePart::Load& loader, gpu::UpscaleFormatTier formats,
                   const std::filesystem::path& path)
        : device(from), effects(shared), load(loader), directory(path), tier(formats) {}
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
        for (const auto some : {std::span<const up::Program>(up::finishes), std::span<const up::Program>(up::masks),
                                std::span<const up::Program>(up::gas), std::span<const up::Program>(up::clouds)})
            around.add(effects, some, true);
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
                const auto compiled = around.state(effects);
                if (compiled == gpu::rhi::Compiled::refused) {
                    fail(Reason::evaluationFailed, "Upscale bridge program refused: " + around.fault(effects)); return;
                }
                if (state == State::failed) { fail(why, std::move(text)); return; }
                if (state == State::ready && compiled == gpu::rhi::Compiled::ready) ready = true;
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
    using Picture = up::Picture;
    struct Images {
        Extent render{}, output{};
        std::array<Allocation, unsigned(Picture::count)> all;
        std::array<wgpu::TextureView, unsigned(Picture::count)> views;
        std::shared_ptr<Check> check;
        [[nodiscard]] const wgpu::Texture& operator[](Picture one) const { return all[unsigned(one)].texture; }
        [[nodiscard]] const wgpu::TextureView& view(Picture one) const { return views[unsigned(one)]; }
        [[nodiscard]] bool compares() const { return bool(view(Picture::before)); }
    };
    Device device;
    gpu::UpscaleFormatTier tier = gpu::UpscaleFormatTier::none;
    bool photometric = false, programsReady = false;
    std::shared_ptr<BridgePrograms> shared;
    std::shared_ptr<Budget> budget = std::make_shared<Budget>();
    std::shared_ptr<sr::ResourceAllocator> allocator;
    std::unique_ptr<sr::Fsr31> fsr;
    std::unique_ptr<Images> images, candidate;
    std::optional<up::View<EffectContext>> around;
    struct { wgpu::TextureView color, motion, reflection; } scene; // There once the spatial filter can draw.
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
    // The steps let go of the old images first, and of the clouds that went with them.
    void draw(std::unique_ptr<Images> next) {
        around->release();
        images = std::move(next);
        around->create(images && images->compares());
    }
    void fail(Reason reason, std::string detail, bool permanent = false) {
        // No candidate dimension survives refusal. Compiled programs and the
        // allocation-independent fallback bindings remain available.
        if (fsr) fsr->release();
        candidate.reset();
        if (images) draw({});
        failure = reason; failureDetail = std::move(detail); fatal = permanent;
    }
    void makeSpatial() {
        if (!programsReady || !haveInputs || spatialFailed || scene.color) return;
        const auto& in = requestedInputs;
        if (!in.color || !in.motion || !in.depth ||
            in.color.GetSampleCount() != 1 || in.motion.GetSampleCount() != 1 || in.depth.GetSampleCount() != 1 ||
            in.color.GetFormat() != wgpu::TextureFormat::RGBA16Float || in.motion.GetFormat() != wgpu::TextureFormat::RGBA16Float ||
            in.depth.GetFormat() != wgpu::TextureFormat::Depth32Float ||
            in.color.GetWidth() != in.motion.GetWidth() || in.color.GetHeight() != in.motion.GetHeight() ||
            in.color.GetWidth() != in.depth.GetWidth() || in.color.GetHeight() != in.depth.GetHeight()) {
            spatialFailed = true;
            fail(Reason::evaluationFailed, "Upscale scene attachments");
            return;
        }
        around->create(false);
        scene = {in.color.CreateView(), in.motion.CreateView(), in.reflection ? in.reflection.CreateView() : wgpu::TextureView{}};
    }
    void makeImages() {
        if (!requested || failure != Reason::none || !programsReady || !scene.color || candidate ||
            (images && images->render == requestedRender && images->output == requestedOutput &&
             images->compares() == compositeSnapshot)) return;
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
        const auto retiring = budget->bytes.load();
        if (retiring > budget->limit - required) {
            if (images) {
                if (fsr) fsr->release();
                draw({});
            }
            return;
        }
        if (!fsr) fsr = shared->graph(allocator);
        if (!fsr) { fail(shared->fsrFailure, shared->fsrDetail); return; }
        auto next = std::make_unique<Images>();
        {
            Scope scope(device);
            next->render = requestedRender; next->output = requestedOutput; next->check = scope.check;
            for (unsigned i = 0; i != up::images.size(); ++i) {
                const auto& image = up::images[i];
                if (Picture(i) == Picture::before && !compositeSnapshot) continue;
                const auto size = image.shown ? next->output : next->render;
                next->all[i] = allocator->allocate({.label = image.label, .size = size,
                    .format = Picture(i) == Picture::mask ? wgpu::TextureFormat::RG8Unorm : wgpu::TextureFormat::RGBA16Float,
                    .textureUsage = wgpu::TextureUsage::TextureBinding |
                        (image.stored ? wgpu::TextureUsage::StorageBinding : wgpu::TextureUsage::None) |
                        (image.drawn ? wgpu::TextureUsage::RenderAttachment : wgpu::TextureUsage::None),
                    .bytes = std::uint64_t(size.width) * size.height * gpu::rhi::texelBytes(image.format)});
                next->views[i] = next->all[i].texture.CreateView();
            }
        }
        // Keep FSR's own OOM error scope separate from bridge allocations, while
        // issuing prepare and bindInputs in the same frame for one validation round-trip.
        fsr->prepare(next->render, next->output);
        const auto& made = *next;
        fsr->bindInputs({made[Picture::composed], requestedInputs.depth, requestedInputs.motion,
            made[Picture::mask], made[Picture::result], {}});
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
            draw(std::move(candidate));
        } catch (const BudgetRefusal& error) { fail(Reason::memoryBudget, error.what(), !programsReady); }
          catch (const std::bad_alloc& error) { fail(Reason::memoryRefused, error.what(), !programsReady); }
          catch (const std::exception& error) { fail(Reason::evaluationFailed, error.what(), !programsReady); }
    }
    [[nodiscard]] up::Constants area() const { return gpu::passes::bridge::prepare(images->render, images->output, true, photometric); }
    [[nodiscard]] EffectContext::Target mask() const { return {.view = images->view(Picture::mask)}; }
    void record(const wgpu::CommandEncoder& encoder, const Source& frame, auto&& step, const Source& exposure = {}) {
        using R = up::Resource;
        const auto lend = [&](R one, gpu::graph::State) -> EffectContext::Lent {
            const auto own = [&](Picture picture) -> EffectContext::Lent {
                if (!images || !images->view(picture)) throw std::logic_error("Upscale images are not ready");
                return {{.view = images->view(picture)}};
            };
            switch (one) {
            case R::frame: return {frame};
            case R::exposure: return {exposure};
            case R::colour: return {{.view = scene.color}};
            case R::motion: return {{.view = scene.motion}};
            case R::reflected: return {{.view = scene.reflection}};
            case R::before: return own(Picture::before);
            case R::composed: return own(Picture::composed);
            case R::result: return own(Picture::result);
            default: throw std::logic_error("A step of the upscaling asks for what the view does not lend");
            }
        };
        EffectContext::Recorder recorder(encoder);
        step(recorder, lend);
    }
    void finish(const wgpu::CommandEncoder& encoder, const Source& frame, const wgpu::TextureView& target, bool linear, const Source& exposure,
                const up::Constants& sizes) {
        record(encoder, frame, [&](auto& recorder, const auto& lend) {
            around->finish(recorder, lend, {.view = target, .keeps = false}, sizes, linear);
        }, exposure);
    }
  public:
    void create(const Device& from, EffectContext& effects, const Load& loader, gpu::UpscaleFormatTier formats,
                bool exposed, const std::filesystem::path& shaderDirectory, SharedPrograms programSet) override {
        if (device || !from || !loader) throw std::invalid_argument("Upscale bridge creation");
        shared = programSet ? std::static_pointer_cast<BridgePrograms>(std::move(programSet)) :
            std::make_shared<BridgePrograms>(from, effects, loader, formats, shaderDirectory);
        if (shared->device.Get() != from.Get() || &shared->effects != &effects || shared->tier != formats || shared->directory != shaderDirectory)
            throw std::invalid_argument("Upscale shared program configuration");
        around.emplace(effects, shared->around);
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
        release(); around->release(); scene = {};
        requestedInputs = inputs; haveInputs = true; spatialFailed = false;
    }
    void prepare(Extent render, Extent output, std::uint64_t bytes, bool snapshot) override {
        budget->limit = bytes;
        if (requested && requestedRender == render && requestedOutput == output && compositeSnapshot == snapshot) return;
        candidate.reset();
        if (images) {
            if (images->render == render && images->output == output && images->compares() == snapshot) {
                if (fsr) fsr->prepare(render, output);
            } else if (images->output != output || images->compares() != snapshot) {
                if (fsr) fsr->release();
                draw({});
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
        result.spatialReady = bool(scene.color);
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
        around->discarded();
        const EffectContext::Target clear{.view = images->view(Picture::mask), .keeps = false};
        EffectContext::Recorder recorder(encoder);
        recorder.begin("Upscale masks");
        recorder.open(clear, gpu::rhi::Extent{images->output.width, images->output.height});
        recorder.close(clear);
        recorder.end();
    }
    void reflections(const wgpu::CommandEncoder& encoder, const Source& frame) override {
        record(encoder, frame, [&](auto& recorder, const auto& lend) { around->reflections(recorder, lend, mask(), area()); });
    }
    bool take(const CloudInputs& in) override { return around->take(in, images && images->compares()); }
    void clouds(const wgpu::CommandEncoder& encoder, bool cut) override {
        record(encoder, {}, [&](auto& recorder, const auto& lend) { (void)around->drift(recorder, lend, mask(), area(), cut); });
    }
    void snapshot(const wgpu::CommandEncoder& encoder, const Source& frame) override {
        record(encoder, frame, [&](auto& recorder, const auto& lend) { around->snapshot(recorder, lend, area()); });
    }
    void composite(const wgpu::CommandEncoder& encoder, const Source& frame) override {
        record(encoder, frame, [&](auto& recorder, const auto& lend) { around->composite(recorder, lend, mask(), area()); });
    }
    void coverage(const wgpu::CommandEncoder& encoder, const Source& frame, const gpu::detail::VolumeFrame& smoke) override {
        record(encoder, frame, [&](auto& recorder, const auto& lend) { around->coverage(recorder, lend, mask(), area(), smoke); });
    }
    void remember(const wgpu::CommandEncoder& encoder) override {
        record(encoder, {}, [&](auto& recorder, const auto& lend) {
            around->remember(recorder, lend, {.view = images->view(Picture::before)}, area());
        });
    }
    wgpu::TextureView maskView() const override { return images ? images->view(Picture::mask) : wgpu::TextureView{}; }
    Ticket encode(const wgpu::CommandEncoder& encoder, sr::fsr31::Constants constants, const wgpu::TextureView& target,
                  bool linear, const Source& frame, const Source& exposure) override {
        if (!images || !fsr || !target) throw std::logic_error("Upscale bridge is not ready");
        if (linear && !exposure.buffer) throw std::invalid_argument("Linear upscale finish requires exposure state");
        record(encoder, frame, [&](auto& recorder, const auto& lend) { around->compose(recorder, lend, area()); });
        const auto ticket = fsr->encode(encoder, constants);
        try { finish(encoder, frame, target, linear, exposure, area()); }
        catch (...) { fsr->discarded(ticket); throw; }
        return ticket;
    }
    bool spatial(const wgpu::CommandEncoder& encoder, Extent render, Extent output, const wgpu::TextureView& target,
                 bool linear, const Source& frame, const Source& exposure) override {
        if (!scene.color)
            throw std::logic_error("Upscale spatial finish is not ready");
        if (!render.width || !render.height || !output.width || !output.height || !target || (linear && !exposure.buffer) ||
            render.width > requestedInputs.color.GetWidth() || render.height > requestedInputs.color.GetHeight())
            throw std::invalid_argument("Upscale spatial extent/target");
        finish(encoder, frame, target, linear, exposure, gpu::passes::bridge::prepare(render, output, false, photometric));
        return true;
    }
    void submitted(Ticket ticket) override {
        if (fsr) fsr->submitted(ticket);
        around->submitted();
    }
    void discarded(Ticket ticket) override { if (fsr) fsr->discarded(ticket); around->discarded(); }
    void reset() override { if (fsr) fsr->reset(); around->cut(); }
    void release() override {
        if (fsr) fsr->release();
        candidate.reset();
        if (images) draw({});
        requested = false; requestedRender = {}; requestedOutput = {};
        if (!fatal && shared->fsrFailure == Reason::none) { failure = Reason::none; failureDetail.clear(); }
    }
    wgpu::Texture resultTexture() const override { return images ? (*images)[Picture::result] : wgpu::Texture{}; }
    wgpu::TextureView resultView() const override { return images ? images->view(Picture::result) : wgpu::TextureView{}; }
};
} // namespace
} // namespace engine::webgpu

extern "C" { extern const int raysynapse_upscaling; }
[[gnu::used]] const int raysynapse_upscaling = [] {
    engine::webgpu::makeUpscale = []() -> std::unique_ptr<engine::webgpu::UpscalePart> { return std::make_unique<engine::webgpu::UpscaleBridge>(); };
    return 1;
}();
