#include "upscale-part.hpp"
#include "upscale/vendor-part.hpp"
#include <array>
#include <initializer_list>
#include <span>
#include <stdexcept>
#include <utility>

namespace raysynapse::gpu::d3d12 {
namespace {
constexpr auto pixel = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
namespace up = passes::upscale;
// Checks that the FSR shaders exist and that the device supports their formats. No shader reads from an image that it
// stores to.
up::Refusal unfit(ID3D12Device& gpu, const std::filesystem::path& directory) {
    for (const auto format : {DXGI_FORMAT_R8_UNORM, DXGI_FORMAT_R16_FLOAT, DXGI_FORMAT_R16G16_FLOAT, DXGI_FORMAT_R8G8B8A8_UNORM,
                              DXGI_FORMAT_R16G16B16A16_FLOAT, DXGI_FORMAT_R32_FLOAT}) {
        D3D12_FEATURE_DATA_FORMAT_SUPPORT support{format};
        const auto needed = D3D12_FORMAT_SUPPORT1_TEXTURE2D | D3D12_FORMAT_SUPPORT1_SHADER_LOAD | D3D12_FORMAT_SUPPORT1_RENDER_TARGET |
                            D3D12_FORMAT_SUPPORT1_TYPED_UNORDERED_ACCESS_VIEW |
                            (format == DXGI_FORMAT_R32_FLOAT ? D3D12_FORMAT_SUPPORT1_NONE : D3D12_FORMAT_SUPPORT1_SHADER_SAMPLE);
        if (FAILED(gpu.CheckFeatureSupport(D3D12_FEATURE_FORMAT_SUPPORT, &support, sizeof(support))) ||
            (support.Support1 & needed) != needed || !(support.Support2 & D3D12_FORMAT_SUPPORT2_UAV_TYPED_STORE))
            return {UpscaleReason::hardwareUnsupported, "FSR narrow texture format is unsupported: " + std::to_string(unsigned(format))};
    }
    for (const auto& info : upscaling::fsr31::passes)
        if (const auto file = std::string(info.shaderStem) + "-narrow.dxil"; !std::filesystem::is_regular_file(directory / file))
            return {UpscaleReason::programMissing, "FSR program missing: " + file};
    return {};
}
// Constructed exactly once by the optional Pipeline factory. This object
// remains immutable after creation and survives replacement of every view.
class Shared final : public UpscaleShared, public std::enable_shared_from_this<Shared> {
  public:
    Context& context;
    EffectContext& effects;
    const bool photometric;
    UpscalePrograms made;
    Shared(Context& gpu, EffectContext& owner, const std::filesystem::path& directory, bool exposed)
        : context(gpu), effects(owner), photometric(exposed) {
        const auto attempt = [](up::Refusal& why, auto&& work) {
            try {
                work();
            } catch (const DeviceLost&) { throw; }
              catch (const std::bad_alloc&) { why = {UpscaleReason::memoryRefused, "Upscale bridge program preparation"}; }
              catch (const std::exception& e) { why = {UpscaleReason::evaluationFailed, e.what()}; }
            return !why;
        };
        const auto add = [&](up::Refusal& why, std::initializer_list<std::span<const up::Program>> groups) {
            return attempt(why, [&] {
                for (const auto some : groups)
                    for (const auto one : some)
                        for (const std::string name : {up::vertexFile, up::step(one).file})
                            if (!std::filesystem::is_regular_file(directory / (name + ".dxil"))) {
                                why = {UpscaleReason::programMissing, "Upscale program missing: " + name + ".dxil"};
                                return;
                            }
                for (const auto some : groups)
                    made.around.add(owner, some);
            });
        };
        made.ready = add(made.lost, {up::finishes}); // Required by every technique, including the spatial filter.
        if (!made.ready || !add(made.steps, {up::masks, up::gas, up::clouds})) {
            made.refused = made.ready ? made.steps : made.lost;
            made.steps = made.refused;
            return;
        }
        // Presence prepares programs and format support even while off;
        // only prepare() allocates a view's active graph images.
        made.sharpens = attempt(made.refused, [&] {
            made.refused = unfit(*gpu.gpu.Get(), directory);
            if (!made.refused) made.fsr.create(owner, UpscaleFormatTier::narrow);
        });
    }
    std::unique_ptr<UpscalePart> makeView() const override;
    const UpscalePrograms& programs() const override { return made; }
};

class Bridge final : public UpscalePart {
    std::shared_ptr<const Shared> shared;
    up::Upscaler<EffectContext, UpscaleLoans> view;
  public:
    explicit Bridge(std::shared_ptr<const Shared> prepared)
        : shared(std::move(prepared)), view(shared->effects, shared->made, UpscaleLoans{&shared->context, &shared->effects}, shared->photometric) {}
    ~Bridge() override {
        try { shared->context.wait(shared->context.latest()); } catch (...) {}
    }
    void prepareSpatial(const Inputs& scene) override { view.use(scene); }
    void prepare(Extent render, Extent output, std::uint64_t budget, bool snapshot) override {
        view.prepare(render, output, snapshot);
        view.progress(budget);
    }
    Status status() override { return {view.status()}; }
    std::uint64_t bytes() const noexcept override { return view.bytes(); }
    UpscaleSteps& steps() override { return view.around; }
    Ticket encode(List& list, upscaling::fsr31::Constants constants, const EffectContext::Source& frame,
                  D3D12_CPU_DESCRIPTOR_HANDLE target, bool linear, const EffectContext::Source& exposure) override {
        constexpr auto readable = UpscaleLoans::REST; // All later stages only read these images.
        auto& around = view.around;
        auto &mask = *around.own(Picture::mask).resource.Get(), &colour = *around.lights().colour.resource.Get(), &motion = *around.lights().motion.resource.Get();
        transition(list, mask, D3D12_RESOURCE_STATE_RENDER_TARGET, readable);
        transition(list, colour, pixel, readable);
        transition(list, motion, pixel, readable);
        around.at.scene = readable;
        const Ticket ticket{view.encode(list, frame, constants, {.view = target}, linear, exposure)};
        transition(list, colour, readable, pixel);
        transition(list, motion, readable, pixel);
        return ticket;
    }
    void spatial(List& list, Extent render, Extent output, const EffectContext::Source& frame,
                 D3D12_CPU_DESCRIPTOR_HANDLE target, bool linear, const EffectContext::Source& exposure) override {
        view.around.at.scene = pixel;
        view.around.spatial(list, frame, render, output, {.view = target}, linear, exposure);
    }
    void submitted(Ticket ticket) override { view.submitted(ticket.value); }
    void discarded(Ticket ticket) override { view.discarded(ticket.value); }
    void reset() override { view.reset(); }
    void release() override { view.release(); }
};
std::unique_ptr<UpscalePart> Shared::makeView() const {
    return std::make_unique<Bridge>(shared_from_this());
}

} // namespace
} // namespace raysynapse::gpu::d3d12

extern "C" { extern const int raysynapse_upscaling; }
const int raysynapse_upscaling = [] {
    raysynapse::gpu::d3d12::makeUpscale = [](raysynapse::gpu::d3d12::Context& context, raysynapse::gpu::d3d12::EffectContext& effects,
                                       const std::filesystem::path& directory,
                                       bool photometric) -> std::shared_ptr<const raysynapse::gpu::d3d12::UpscaleShared> {
        return raysynapse::gpu::d3d12::upscale::vendor::wrapShared(
            std::make_shared<raysynapse::gpu::d3d12::Shared>(context, effects, directory, photometric), context, effects, directory, photometric);
    };
    return 1;
}();
