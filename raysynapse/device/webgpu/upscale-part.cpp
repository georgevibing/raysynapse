#include "upscale-part.hpp"
#include "../passes/upscale-view.hpp"
#include "submission-check.hpp"
#include "upscale-load.hpp"
#include <mutex>
#include <optional>
#include <stdexcept>
#include <utility>

namespace raysynapse::webgpu {
namespace {
namespace up = gpu::passes::upscale;
using up::Picture;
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
bool same(const UpscalePart::Inputs& a, const UpscalePart::Inputs& b) {
    return a.color.Get() == b.color.Get() && a.motion.Get() == b.motion.Get() && a.depth.Get() == b.depth.Get() &&
           a.reflection.Get() == b.reflection.Get();
}
struct BridgePrograms final : UpscalePart::Programs {
    Device device;
    EffectContext& effects;
    std::filesystem::path directory;
    gpu::UpscaleFormatTier tier;
    bool started = false;
    up::Shared<EffectContext> made;
    std::shared_ptr<Check> programCheck, fsrCheck;
    bool retire() const override {
        if (!made.lost && !made.refused) return false;
        forgetUpscaleGroup(directory);
        return true;
    }
    BridgePrograms(const Device& from, EffectContext& shared, gpu::UpscaleFormatTier formats, const std::filesystem::path& path)
        : device(from), effects(shared), directory(path), tier(formats) {}
    static Reason exceptionReason(const std::string& text) {
        return text.find("issing") != std::string::npos ? Reason::programMissing : Reason::evaluationFailed;
    }
    void fail(Reason why, std::string text) { made.lost = {why, std::move(text)}; }
    void prepareFsr() {
        if (tier == gpu::UpscaleFormatTier::none) return;
        Scope scope(device); fsrCheck = scope.check; // Separate scope, because the spatial filter works without these programs.
        try {
            made.fsr.create(effects, tier);
        } catch (const std::bad_alloc&) { made.refused = {Reason::memoryRefused, "FSR program preparation"}; }
          catch (const std::exception& error) { made.refused = {exceptionReason(error.what()), error.what()}; }
    }
    void initialize() {
        if (started || made.lost) return;
        std::string error;
        const auto group = upscaleGroup(directory, error);
        if (group == UpscaleGroupStatus::loading) return;
        if (group == UpscaleGroupStatus::failed) { fail(Reason::programMissing, std::move(error)); return; }
        started = true;
        Scope scope(device); programCheck = scope.check;
        for (const auto some : {std::span<const up::Program>(up::finishes), std::span<const up::Program>(up::masks),
                                std::span<const up::Program>(up::gas), std::span<const up::Program>(up::clouds)})
            made.around.add(effects, some, true);
        // Start FSR compute pipelines in the background alongside the bridge,
        // even while prepared-off, without allocating any view images or histories.
        prepareFsr();
    }
    // True when some of them are ready to draw. `why` changes only when one was rejected.
    bool arrived(const auto& programs, Check& check, const char* name, up::Refusal& why) const {
        Reason found; std::string said;
        const auto state = check.read(found, said);
        const auto compiled = programs.state(effects);
        if (compiled == gpu::rhi::Compiled::refused && !(state == State::failed && found == Reason::memoryRefused)) {
            why = {Reason::evaluationFailed, std::string(name) + " program refused: " + programs.fault(effects)};
        } else if (state == State::failed) {
            why = {found, std::move(said)};
        }
        return state == State::ready && compiled == gpu::rhi::Compiled::ready;
    }
    void advance() {
        if (made.lost) return;
        try {
            initialize();
            if (!started || made.lost) return;
            if (!made.ready) made.ready = arrived(made.around, *programCheck, "Upscale bridge", made.lost);
            if (made.lost || made.sharpens || !fsrCheck || made.refused) return;
            made.sharpens = arrived(made.fsr, *fsrCheck, "FSR", made.refused);
        } catch (const std::bad_alloc&) { fail(Reason::memoryRefused, "Upscale bridge program preparation"); }
          catch (const std::exception& error) { std::string text = error.what(); fail(exceptionReason(text), std::move(text)); }
    }
};
// Adapter between the shared upscaling code and WebGPU, which tracks resource states itself.
struct Browser {
    using Commands = const wgpu::CommandEncoder&;
    using Lent = EffectContext::Lent;
    static constexpr bool overlaps = true;
    Device device;
    const up::Pictures<EffectContext>* pictures = nullptr;

    [[nodiscard]] static EffectContext::Recorder recorder(Commands to) { return EffectContext::Recorder(to); }
    [[nodiscard]] static Lent lent(up::Resource, const EffectContext::Source& from, gpu::graph::State) { return {from}; }
    [[nodiscard]] static Lent lent(const EffectContext::Image& image, gpu::graph::State) { return {{.view = image.view}}; }
    [[nodiscard]] EffectContext::Target target(Picture one) const { return {.view = (*pictures)[one].view}; }
    void made(const up::Pictures<EffectContext>& own) { pictures = &own; }
    [[nodiscard]] static std::uint64_t cost(gpu::UpscaleFormatTier tier, up::Extent render, up::Extent output, bool compares) {
        return gpu::upscaling::memory(render, output, tier, compares).totalBytes;
    }
    [[nodiscard]] LeavingImages leaves() const {
        LeavingImages held;
        held.begin(device.GetQueue());
        return held;
    }
};
class UpscaleBridge final : public UpscalePart {
    std::shared_ptr<BridgePrograms> shared;
    std::optional<up::Upscaler<EffectContext, Browser>> view;
    Inputs inputs;

  public:
    void create(const Device& from, EffectContext& effects, gpu::UpscaleFormatTier formats, bool photometric,
                const std::filesystem::path& shaderDirectory, SharedPrograms programSet) override {
        if (view || !from) throw std::invalid_argument("Upscale bridge creation");
        shared = programSet ? std::static_pointer_cast<BridgePrograms>(std::move(programSet)) :
            std::make_shared<BridgePrograms>(from, effects, formats, shaderDirectory);
        if (shared->device.Get() != from.Get() || &shared->effects != &effects || shared->tier != formats || shared->directory != shaderDirectory)
            throw std::invalid_argument("Upscale shared program configuration");
        view.emplace(effects, shared->made, Browser{from}, photometric);
        // Start only the optional file fetch. All GPU setup waits until the owner
        // has admitted this view against the current whole-frame budget.
        std::string error;
        if (upscaleGroup(shared->directory, error) == UpscaleGroupStatus::failed) shared->fail(Reason::programMissing, std::move(error));
    }
    SharedPrograms sharedPrograms() const override { return shared; }
    void prepareSpatial(const Inputs& in) override {
        if (same(inputs, in)) return;
        inputs = in;
        const auto source = [](const wgpu::Texture& image) { return image ? Source{.view = image.CreateView()} : Source{}; };
        view->use({source(in.color), source(in.motion), source(in.depth), source(in.reflection),
                   in.color ? up::Extent{in.color.GetWidth(), in.color.GetHeight()} : up::Extent{}});
    }
    void prepare(Extent render, Extent output, bool snapshot) override { view->prepare(render, output, snapshot); }
    void progress(std::uint64_t bytes) override { shared->advance(), view->progress(bytes); }
    Status status() override { return {view->status(), shared->started}; }
    void beginMasks(const wgpu::CommandEncoder& encoder) override {
        auto clear = view->around.at.target(Picture::mask);
        clear.keeps = false;
        view->around.begin(encoder, clear);
    }
    void reflections(const wgpu::CommandEncoder& encoder, const Source& frame) override { view->around.reflections(encoder, frame); }
    bool take(const CloudInputs& in) override { return view->around.take(in); }
    void clouds(const wgpu::CommandEncoder& encoder, bool cut) override { (void)view->around.clouds(encoder, {}, cut); }
    void snapshot(const wgpu::CommandEncoder& encoder, const Source& frame) override { view->around.snapshot(encoder, frame); }
    void composite(const wgpu::CommandEncoder& encoder, const Source& frame) override { view->around.composite(encoder, frame); }
    void coverage(const wgpu::CommandEncoder& encoder, const Source& frame, const gpu::detail::VolumeFrame& smoke) override {
        view->around.coverage(encoder, frame, smoke);
    }
    void remember(const wgpu::CommandEncoder& encoder) override { view->around.remember(encoder, {}); }
    wgpu::TextureView maskView() const override { return picture(Picture::mask).view; }
    Ticket encode(const wgpu::CommandEncoder& encoder, const gpu::upscaling::fsr31::Constants& camera, const wgpu::TextureView& target,
                  bool linear, const Source& frame, const Source& exposure) override {
        return {view->encode(encoder, frame, camera, {.view = target, .keeps = false}, linear, exposure)};
    }
    void spatial(const wgpu::CommandEncoder& encoder, Extent render, Extent output, const wgpu::TextureView& target, bool linear,
                 const Source& frame, const Source& exposure) override {
        view->around.spatial(encoder, frame, render, output, {.view = target, .keeps = false}, linear, exposure);
    }
    void submitted(Ticket ticket) override { view->submitted(ticket.value); }
    void discarded(Ticket ticket) override { view->discarded(ticket.value); }
    void reset() override { view->reset(); }
    void release() override { view->release(); }
    wgpu::Texture resultTexture() const override { return picture(Picture::result).texture; }
    wgpu::TextureView resultView() const override { return picture(Picture::result).view; }

  private:
    [[nodiscard]] const EffectContext::Image& picture(Picture one) const {
        static const EffectContext::Image none;
        const auto* const found = view->around.picture(one);
        return found ? *found : none;
    }
};
} // namespace
} // namespace raysynapse::webgpu

extern "C" { extern const int raysynapse_upscaling; }
[[gnu::used]] const int raysynapse_upscaling = [] {
    raysynapse::webgpu::makeUpscale = []() -> std::unique_ptr<raysynapse::webgpu::UpscalePart> { return std::make_unique<raysynapse::webgpu::UpscaleBridge>(); };
    return 1;
}();
