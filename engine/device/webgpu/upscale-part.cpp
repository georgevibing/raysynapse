#include "upscale-part.hpp"
#include "../passes/fsr31.hpp"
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
namespace fsr31 = gpu::passes::reconstruction;
using Reason = gpu::UpscaleReason;
using State = UpscalePart::Status::State;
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
// Bytes that a view counts, with an image of its own or for the histories of FSR.
struct Charge {
    Device gpu;
    std::shared_ptr<Budget> budget;
    std::uint64_t bytes = 0;
    wgpu::Texture texture;
    ~Charge() {
        gpu.retire(texture);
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
    std::filesystem::path directory;
    gpu::UpscaleFormatTier tier;
    bool started = false, ready = false, fsrReady = false;
    up::Programs<EffectContext> around;
    fsr31::Programs<EffectContext> fsr;
    std::shared_ptr<Check> programCheck, fsrCheck;
    Reason failure = Reason::none, fsrFailure = Reason::none;
    std::string detail, fsrDetail;
    bool retire() const override {
        if (failure == Reason::none && fsrFailure == Reason::none) return false;
        forgetUpscaleGroup(directory);
        return true;
    }
    BridgePrograms(const Device& from, EffectContext& shared, gpu::UpscaleFormatTier formats, const std::filesystem::path& path)
        : device(from), effects(shared), directory(path), tier(formats) {}
    static Reason exceptionReason(const std::string& text) {
        return text.find("issing") != std::string::npos ? Reason::programMissing : Reason::evaluationFailed;
    }
    void fail(Reason why, std::string text) { failure = why; detail = std::move(text); }
    void prepareFsr() {
        if (tier == gpu::UpscaleFormatTier::none) return;
        Scope scope(device); fsrCheck = scope.check; // Its own, because the spatial filter does without them.
        try {
            fsr.create(effects, tier);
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
    // Whether some of them are ready to draw. `why` and `text` change only when something refused them.
    bool arrived(const auto& programs, Check& check, const char* name, Reason& why, std::string& text) const {
        Reason found; std::string said;
        const auto state = check.read(found, said);
        const auto compiled = programs.state(effects);
        if (compiled == gpu::rhi::Compiled::refused && !(state == State::failed && found == Reason::memoryRefused)) {
            why = Reason::evaluationFailed;
            text = std::string(name) + " program refused: " + programs.fault(effects);
        } else if (state == State::failed) {
            why = found; text = std::move(said);
        }
        return state == State::ready && compiled == gpu::rhi::Compiled::ready;
    }
    void advance() {
        if (failure != Reason::none) return;
        try {
            initialize();
            if (!started || failure != Reason::none) return;
            if (!ready) ready = arrived(around, *programCheck, "Upscale bridge", failure, detail);
            if (failure != Reason::none || fsrReady || !fsrCheck || fsrFailure != Reason::none) return;
            fsrReady = arrived(fsr, *fsrCheck, "FSR", fsrFailure, fsrDetail);
        } catch (const std::bad_alloc&) { fail(Reason::memoryRefused, "Upscale bridge program preparation"); }
          catch (const std::exception& error) { std::string text = error.what(); fail(exceptionReason(text), std::move(text)); }
    }
};
class UpscaleBridge final : public UpscalePart {
    using Picture = up::Picture;
    struct Images {
        Extent render{}, output{};
        std::array<std::unique_ptr<Charge>, unsigned(Picture::count)> all;
        std::array<wgpu::TextureView, unsigned(Picture::count)> views;
        std::unique_ptr<Charge> histories; // Of FSR, which it keeps itself.
        std::shared_ptr<Check> check;
        [[nodiscard]] const wgpu::TextureView& view(Picture one) const { return views[unsigned(one)]; }
        [[nodiscard]] bool compares() const { return bool(view(Picture::before)); }
    };
    Device device;
    gpu::UpscaleFormatTier tier = gpu::UpscaleFormatTier::none;
    bool photometric = false, programsReady = false;
    std::shared_ptr<BridgePrograms> shared;
    std::shared_ptr<Budget> budget = std::make_shared<Budget>();
    fsr31::View<EffectContext> fsr;
    std::unique_ptr<Images> images, candidate;
    std::optional<up::View<EffectContext>> around;
    struct { wgpu::TextureView color, motion, depth, reflection; } scene; // There once the spatial filter can draw.
    Inputs requestedInputs;
    bool haveInputs = false, spatialFailed = false, requested = false;
    bool compositeSnapshot = false;
    Extent requestedRender{}, requestedOutput{};
    Reason failure = Reason::none;
    std::string failureDetail;
    bool fatal = false;

    std::unique_ptr<Charge> charge(const char* label, std::uint64_t bytes) {
        const auto live = budget->bytes.load();
        if (bytes > budget->limit || live > budget->limit - bytes)
            throw BudgetRefusal("Upscale view budget: " + std::string(label));
        auto made = std::make_unique<Charge>(device, budget, bytes);
        budget->bytes.fetch_add(bytes);
        return made;
    }
    std::unique_ptr<Charge> allocate(const up::Image& image, Extent size) {
        auto made = charge(image.label, std::uint64_t(size.width) * size.height * gpu::rhi::texelBytes(image.format));
        const wgpu::TextureDescriptor desc{.label = image.label,
            .usage = wgpu::TextureUsage::TextureBinding |
                (image.stored ? wgpu::TextureUsage::StorageBinding : wgpu::TextureUsage::None) |
                (image.drawn ? wgpu::TextureUsage::RenderAttachment : wgpu::TextureUsage::None),
            .size = {size.width, size.height, 1},
            .format = image.format == gpu::rhi::Format::rg8 ? wgpu::TextureFormat::RG8Unorm : wgpu::TextureFormat::RGBA16Float};
        made->texture = device.CreateTexture(&desc);
        if (!made->texture) throw std::runtime_error("Upscale allocation refused: " + std::string(image.label));
        return made;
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
        fsr.release(shared->effects);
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
        scene = {in.color.CreateView(), in.motion.CreateView(), in.depth.CreateView(), in.reflection ? in.reflection.CreateView() : wgpu::TextureView{}};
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
                fsr.release(shared->effects);
                draw({});
            }
            return;
        }
        auto next = std::make_unique<Images>();
        Scope scope(device);
        next->render = requestedRender; next->output = requestedOutput; next->check = scope.check;
        for (unsigned i = 0; i != up::images.size(); ++i) {
            const auto& image = up::images[i];
            if (Picture(i) == Picture::before && !compositeSnapshot) continue;
            next->all[i] = allocate(image, image.shown ? next->output : next->render);
            next->views[i] = next->all[i]->texture.CreateView();
        }
        next->histories = charge("FSR histories", sr::memory(next->render, next->output, tier, false).internalBytes);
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
            if (!candidate || fsr.pending()) return;
            // Asked in the frame that asks for the images here, but in a scope of its own.
            const auto fit = fsr.prepare(shared->effects, shared->fsr, candidate->render, candidate->output);
            if (fit == gpu::rhi::Fit::no) { fail(Reason::memoryRefused, "FSR preparation: the browser has no memory for its histories"); return; }
            const auto bridgeState = candidate->check->read(why, detail);
            if (bridgeState == State::failed) { fail(why, std::move(detail)); return; }
            // The images here and the histories of FSR change in the same frame, never one before the other.
            if (bridgeState != State::ready || fit != gpu::rhi::Fit::yes) return;
            fsr.accept(shared->effects);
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
    void create(const Device& from, EffectContext& effects, gpu::UpscaleFormatTier formats, bool exposed,
                const std::filesystem::path& shaderDirectory, SharedPrograms programSet) override {
        if (device || !from) throw std::invalid_argument("Upscale bridge creation");
        shared = programSet ? std::static_pointer_cast<BridgePrograms>(std::move(programSet)) :
            std::make_shared<BridgePrograms>(from, effects, formats, shaderDirectory);
        if (shared->device.Get() != from.Get() || &shared->effects != &effects || shared->tier != formats || shared->directory != shaderDirectory)
            throw std::invalid_argument("Upscale shared program configuration");
        around.emplace(effects, shared->around);
        device = from; tier = formats; photometric = exposed;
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
        if (images && images->output == output && images->compares() == snapshot) {
            // It draws until the next size is ready. Asking for the accepted one drops what an earlier request left.
            (void)fsr.prepare(shared->effects, shared->fsr, images->render, output);
        } else {
            fsr.release(shared->effects);
            if (images) draw({});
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
        if (!images || !target) throw std::logic_error("Upscale bridge is not ready");
        if (linear && !exposure.buffer) throw std::invalid_argument("Linear upscale finish requires exposure state");
        record(encoder, frame, [&](auto& recorder, const auto& lend) { around->compose(recorder, lend, area()); });
        const EffectContext::Lent color{{.view = images->view(Picture::composed)}}, depth{{.view = scene.depth}}, motion{{.view = scene.motion}},
            masks{{.view = images->view(Picture::mask)}}, result{{.view = images->view(Picture::result)}};
        EffectContext::Recorder recorder(encoder);
        const Ticket ticket{fsr.record(shared->effects, recorder, shared->fsr,
            {.color = color, .depth = depth, .motion = motion, .masks = masks, .result = result, .scene = images->output}, constants)};
        try { finish(encoder, frame, target, linear, exposure, area()); }
        catch (...) { (void)fsr.discarded(ticket.value); throw; }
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
        if (!fsr.submitted(ticket.value)) throw std::invalid_argument("FSR WebGPU: stale submitted ticket");
        around->submitted();
    }
    void discarded(Ticket ticket) override {
        if (!fsr.discarded(ticket.value)) throw std::invalid_argument("FSR WebGPU: stale discarded ticket");
        around->discarded();
    }
    void reset() override { fsr.reset(); around->cut(); }
    void release() override {
        fsr.release(shared->effects);
        candidate.reset();
        if (images) draw({});
        requested = false; requestedRender = {}; requestedOutput = {};
        if (!fatal && shared->fsrFailure == Reason::none) { failure = Reason::none; failureDetail.clear(); }
    }
    wgpu::Texture resultTexture() const override { return images ? images->all[unsigned(Picture::result)]->texture : wgpu::Texture{}; }
    wgpu::TextureView resultView() const override { return images ? images->view(Picture::result) : wgpu::TextureView{}; }
};
} // namespace
} // namespace engine::webgpu

extern "C" { extern const int raysynapse_upscaling; }
[[gnu::used]] const int raysynapse_upscaling = [] {
    engine::webgpu::makeUpscale = []() -> std::unique_ptr<engine::webgpu::UpscalePart> { return std::make_unique<engine::webgpu::UpscaleBridge>(); };
    return 1;
}();
