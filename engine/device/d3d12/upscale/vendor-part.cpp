#include "vendor-part.hpp"
#include "transport-owner.hpp"
#include "vendor-state.hpp"
#include "../pipeline.hpp"
#include "../timing.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <memory>
#include <new>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

namespace engine::gpu::d3d12::upscale::vendor {
namespace {
constexpr auto pixel = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
constexpr auto compute = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
constexpr auto writable = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
constexpr auto readable = UpscaleLoans::REST; // The pictures of the view.
struct Constants {
    std::array<unsigned, 2> render, output;
    std::array<float, 2> depth{}, jitter{};
    unsigned invertedDepth = 0;
    std::array<unsigned, 3> padding{};
};
static_assert(sizeof(Constants) == 48);

class Programs {
  public:
    Context& context;
    const std::shared_ptr<const UpscaleShared> around; // With the programs of the steps that every upscaler shares.
    ComPtr<ID3D12RootSignature> depthRoot, masksRoot, exposureRoot;
    Pipeline masks, depth, exposure;
    Reason failure = Reason::none;
    std::string detail;
    Programs(Context& gpu, const std::filesystem::path& directory, std::shared_ptr<const UpscaleShared> shared)
        : context(gpu), around(std::move(shared)), failure(around->programs().steps.reason), detail(around->programs().steps.detail) {
        if (failure != Reason::none) return;
        try {
            const auto shader = [&](const char* name) {
                auto file = directory / name;
                if (!std::filesystem::is_regular_file(file))
                    throw std::runtime_error(std::string("Upscale program missing: ") + name);
                return Shader(file);
            };
            const auto vs = shader("upscale-bridge-vs.dxil");
            D3D12_COMPUTE_PIPELINE_STATE_DESC description{};
            D3D12_ROOT_PARAMETER vendorConstants{};
            vendorConstants.ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
            vendorConstants.Constants = {0, 0, UINT(sizeof(Constants) / 4)};

            const D3D12_DESCRIPTOR_RANGE depthInput{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 0, 0, 0};
            depthRoot = signature(*gpu.gpu.Get(), std::array{vendorConstants, table(depthInput)}, {});
            const auto physicalDepth = shader("upscale-vendor-depth.dxil");
            auto depthDraw = graphics(depthRoot.Get(), vs, physicalDepth.code(), true, true);
            depthDraw.NumRenderTargets = 1; depthDraw.RTVFormats[0] = HDR_FORMAT;
            depthDraw.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALPHA;
            depth = build(gpu, depthDraw);

            const D3D12_DESCRIPTOR_RANGE maskInput{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 1, 0, 0};
            const D3D12_DESCRIPTOR_RANGE maskOutputs{D3D12_DESCRIPTOR_RANGE_TYPE_UAV, 2, 0, 0, 0};
            masksRoot = signature(*gpu.gpu.Get(), std::array{vendorConstants, table(maskInput), table(maskOutputs)}, {});
            const auto maskCode = shader("upscale-vendor-masks.dxil");
            description.pRootSignature = masksRoot.Get(); description.CS = maskCode.code();
            masks = build(gpu, description, "Create vendor mask split");

            const D3D12_DESCRIPTOR_RANGE exposureOutput{D3D12_DESCRIPTOR_RANGE_TYPE_UAV, 1, 2, 0, 0};
            exposureRoot = signature(*gpu.gpu.Get(), std::array{table(exposureOutput)}, {});
            const auto exposureCode = shader("upscale-vendor-exposure.dxil");
            description.pRootSignature = exposureRoot.Get(); description.CS = exposureCode.code();
            exposure = build(gpu, description, "Create vendor unit exposure");
        } catch (const DeviceLost&) { throw; }
          catch (const std::bad_alloc&) { failure = Reason::memoryRefused; detail = "Vendor bridge program memory refused"; }
          catch (const std::exception& e) { failure = Reason::programMissing; detail = e.what(); }
    }
};

class Part final : public UpscalePart {
    std::unique_ptr<UpscalePart> portable;
    std::shared_ptr<const Programs> programs;
    Context& context;
    const View view;
    Inputs inputs;
    Adapter* adapter = nullptr;
    Settings settings{};
    Selection selection{};
    Reason failure = Reason::none;
    std::string diagnostic;
    bool releasing = false, spatialReady = false, snapshotActive = false;
    UpscaleActive attempted = UpscaleActive::off;
    struct Images {
        UpscaleLoans::Pictures pictures;
        std::uint64_t bytes = 0;
        Resource reactive, composition, biasHint, exposure;
        // A preallocated holder can retain every bridge dependency if a wait
        // fails while the device is still live. The error path allocates nothing.
        Inputs retainedInputs;
        std::shared_ptr<const Programs> retainedPrograms;
        Descriptors heap; // Depth, both masks as they are drawn, the split ones, and the exposure.
        struct Flight { ComPtr<ID3D12CommandAllocator> allocator; ComPtr<List> list; UINT64 serial = 0; };
        std::array<Flight, 3> flights;
    };
    std::unique_ptr<Images> images;
    std::unique_ptr<UpscaleSteps> around;
    std::uint64_t featureBytes = 0;
    UINT64 releaseSerial = 0;
    static View identity() {
        static std::atomic<View> next{1};
        const auto value = next.fetch_add(1);
        if (!value) throw std::overflow_error("Upscale view identity exhausted");
        return value;
    }
    void collect() {
        if (releasing && context.finished(releaseSerial)) {
            if (adapter) {
                bool refusedRelease = false;
                try {
                    adapter->release(view);
                    const auto remaining = adapter->selected(view);
                    refusedRelease = remaining.provider != UpscaleActive::off || remaining.render.width != 0;
                    if (refusedRelease) refuse(adapter->reason(), adapter->detail());
                } catch (const std::bad_alloc&) {
                    refusedRelease = true; refuse(Reason::memoryRefused, "Vendor view release bookkeeping refused");
                } catch (...) {
                    refusedRelease = true; refuse(Reason::evaluationFailed, "Vendor view release failed");
                }
                if (refusedRelease)
                    if (auto* owner = context.vendors()) owner->refused(attempted == UpscaleActive::dlss, failure, diagnostic);
            }
            around->release();
            adapter = nullptr; images.reset(); featureBytes = 0; selection = {};
            releasing = false; releaseSerial = 0; snapshotActive = false;
        }
    }
    void refuse(Reason why, std::string_view detail) {
        if (failure != Reason::none) return;
        failure = why == Reason::none ? Reason::evaluationFailed : why;
        diagnostic = detail;
    }
  public:
    Part(std::unique_ptr<UpscalePart> fallback, std::shared_ptr<const Programs> p, std::unique_ptr<UpscaleSteps> steps)
        : portable(std::move(fallback)), programs(std::move(p)), context(programs->context), view(identity()), around(std::move(steps)) {}
    ~Part() override {
        bool idle = false;
        try { context.wait(context.latest()); idle = true; }
        catch (...) { idle = context.gpu && FAILED(context.gpu->GetDeviceRemovedReason()); }
        if (!idle) {
            // Context retains the feature until a safe shutdown. Keep our input,
            // image, allocator and program references when completion is unknown.
            (void)images.release(); (void)portable.release(); (void)around.release();
            return;
        }
        if (adapter) try { adapter->release(view); } catch (...) {}
    }
    void prepareSpatial(const Inputs& in) override {
        if (!(inputs == in)) {
            if (adapter || images || releasing) { context.wait(context.latest()); release(); collect(); }
            inputs = in;
        }
        portable->prepareSpatial(in);
        spatialReady = portable->status().spatialReady;
    }
    void prepare(Extent render, Extent output, std::uint64_t budget, bool compositeSnapshot = false) override {
        if (adapter) release(); // The built-in FSR has drawn already without one, and goes on with its histories.
        collect();
        if (!adapter) { failure = Reason::none; diagnostic.clear(); portable->prepare(render, output, budget, compositeSnapshot); }
    }
    UpscaleSteps& steps() override { return vendorActive() ? *around : portable->steps(); }
    void prepareVendor(Adapter& provider, const Settings& requested, std::uint64_t budget, bool compositeSnapshot = false) override {
        collect();
        auto* const owner = context.vendors();
        const bool nvidia = owner && owner->dlss() == &provider;
        const bool amd = owner && owner->amd() == &provider;
        const bool wantSnapshot = amd && compositeSnapshot;
        if (adapter == &provider && settings == requested && snapshotActive == wantSnapshot && vendorActive()) return;
        if (adapter) { release(); collect(); if (adapter) return; }
        portable->release();
        failure = Reason::none; diagnostic.clear();
        // This is a refusal category until creation identifies AMD's algorithm.
        // Only selected(view) may supply the identity of a successful picture.
        attempted = nvidia ? UpscaleActive::dlss : UpscaleActive::fsr31Runtime;
        settings = requested;
        if ((!nvidia && !amd) || !logic::validSettings(requested)) {
            refuse(Reason::combinationUnsupported, "Vendor adapter or view settings do not belong to this context"); return;
        }
        if (programs->failure != Reason::none) { refuse(programs->failure, programs->detail); return; }
        const auto support = provider.query(requested.output);
        const auto mode = static_cast<unsigned>(requested.mode);
        if (!support.available || mode >= support.modes.size() || !support.modes[mode].available) {
            const auto reason = !support.available ? support.reason : mode >= support.modes.size()
                ? Reason::combinationUnsupported : support.modes[mode].reason;
            refuse(reason, support.detail); return;
        }
        const Size render{support.modes[mode].width, support.modes[mode].height};
        if (!logic::validSize(render) || render.width > requested.output.width || render.height > requested.output.height) {
            refuse(Reason::viewSizeUnsupported, "Vendor returned an invalid render extent"); return;
        }
        const auto estimate = support.modes[mode].estimatedBytes;
        const auto retiring = portable->bytes();
        if (retiring > budget || estimate > budget - retiring) { refuse(Reason::memoryBudget, "Vendor feature exceeds view budget"); return; }
        // Retain uncommitted images until any queued exposure initialization completes.
        // On the happy path ownership transfers to `images` without waiting on the GPU.
        struct Pending {
            Context& gpu;
            UpscaleSteps& steps;
            std::unique_ptr<Images> resources;
            UINT64 serial = 0;
            ~Pending() {
                if (resources) steps.release();
                if (!resources || !serial) return;
                bool idle = false;
                try { gpu.wait(serial); idle = true; }
                catch (...) { idle = gpu.gpu && FAILED(gpu.gpu->GetDeviceRemovedReason()); }
                if (!idle) (void)resources.release();
            }
        } pending{context, *around, nullptr, 0};
        try {
            pending.resources = std::make_unique<Images>();
            auto& next = pending.resources;
            next->retainedInputs = inputs; next->retainedPrograms = programs;
            auto& pictures = next->pictures;
            pictures.render = {render.width, render.height}; pictures.output = {requested.output.width, requested.output.height};
            pictures.compares = wantSnapshot;
            const auto texture = [&](Resource& target, const D3D12_RESOURCE_DESC& desc, D3D12_RESOURCE_STATES rest, std::string_view name) {
                const auto amount = context.gpu->GetResourceAllocationInfo(0, 1, &desc).SizeInBytes;
                if (amount > budget - retiring - estimate - next->bytes) throw std::length_error("Vendor bridge exceeds view budget");
                D3D12_CLEAR_VALUE clear{}; clear.Format = desc.Format;
                target = context.tryCreate(desc, rest, D3D12_HEAP_TYPE_DEFAULT, std::wstring(name.begin(), name.end()),
                    desc.Flags & D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET ? &clear : nullptr);
                if (!target) throw std::bad_alloc();
                next->bytes += amount;
            };
            const auto stored = [&](Resource& target, Extent size, DXGI_FORMAT format, std::string_view name) {
                texture(target, imageDesc(size.width, size.height, format, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS), compute, name);
            };
            // Blended camera pipelines bind the output-sized RG8 attachment alongside HDR and motion. The snapshot and the
            // constants for clouds exist only while AMD's signed program draws.
            static constexpr std::array names{"Vendor composed color", "Vendor composite snapshot", "Vendor RGB and physical depth", "Vendor packed masks"};
            const auto wanted = passes::upscale::wanted(pictures.render, pictures.output, wantSnapshot);
            passes::upscale::each(wantSnapshot, [&, one = wanted.begin()](Picture which) mutable {
                texture(pictures[which].resource, EffectContext::described(*one++), readable, names[unsigned(which)]);
            });
            around->use(inputs, &pictures, nvidia);
            stored(next->exposure, {1, 1}, DXGI_FORMAT_R32_FLOAT, "Vendor unit exposure");
            if (amd) { // Separate render-sized R8 planes.
                stored(next->reactive, pictures.render, DXGI_FORMAT_R8_UNORM, "Vendor reactive mask");
                stored(next->composition, pictures.render, DXGI_FORMAT_R8_UNORM, "Vendor composition mask");
            } else // DLSS consumes a single render-sized R8 bias-current-color plane from the packed masks.
                stored(next->biasHint, pictures.render, DXGI_FORMAT_R8_UNORM, "Vendor DLSS bias hint");
            next->heap.create(*context.gpu.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 5);
            const auto srv = [&](ID3D12Resource* resource, UINT index, DXGI_FORMAT format) {
                D3D12_SHADER_RESOURCE_VIEW_DESC desc{};
                desc.Format = format; desc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D; desc.Texture2D.MipLevels = 1;
                desc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
                context.gpu->CreateShaderResourceView(resource, &desc, next->heap.cpu(index));
            };
            const auto uav = [&](const Resource& resource, UINT index) {
                context.gpu->CreateUnorderedAccessView(resource.Get(), nullptr, nullptr, next->heap.cpu(index));
            };
            srv(inputs.depth.resource.Get(), 0, DXGI_FORMAT_R32_FLOAT);
            srv(pictures[Picture::mask].resource.Get(), 1, DXGI_FORMAT_R8G8_UNORM);
            uav(amd ? next->reactive : next->biasHint, 2);
            uav(amd ? next->composition : next->biasHint, 3);
            uav(next->exposure, 4);
            for (auto& flight : next->flights) {
                flight.allocator = context.allocator(); flight.list = context.commandList(*flight.allocator.Get());
                check(flight.list->Close(), "Close prepared vendor commands");
            }
            // Unit exposure never changes. Queue its write on flights.back() without
            // stalling: direct-queue ordering precedes later reads, flights[0] and
            // flights[1] run first with zero wait, and `pending` waits only on failure.
            auto& initFlight = next->flights.back();
            check(initFlight.list->Reset(initFlight.allocator.Get(), nullptr), "Open vendor exposure commands");
            transition(*initFlight.list.Get(), *next->exposure.Get(), compute, writable);
            ID3D12DescriptorHeap* initHeaps[]{next->heap.get()};
            initFlight.list->SetDescriptorHeaps(1, initHeaps);
            initFlight.list->SetComputeRootSignature(programs->exposureRoot.Get());
            initFlight.list->SetPipelineState(programs->exposure.Get());
            initFlight.list->SetComputeRootDescriptorTable(0, next->heap.gpu(4));
            initFlight.list->Dispatch(1, 1, 1);
            transition(*initFlight.list.Get(), *next->exposure.Get(), writable, compute);
            initFlight.serial = context.submit(*initFlight.list.Get());
            pending.serial = initFlight.serial;

            const auto available = budget - retiring - next->bytes;
            const auto shared = owner->bytes(true) + owner->bytes(false);
            owner->constrainMemoryLimit(shared > UINT64_MAX - available ? UINT64_MAX : shared + available);
            const auto before = provider.bytes();
            if (!provider.prepare(view, requested)) { refuse(provider.reason(), provider.detail()); return; }
            const auto chosen = provider.selected(view);
            const auto after = provider.bytes();
            const auto grown = after - std::min(before, after);
            const bool actualProvider = nvidia ? chosen.provider == UpscaleActive::dlss
                : chosen.provider == UpscaleActive::fsr31Runtime || chosen.provider == UpscaleActive::fsr4;
            if (chosen.render != render || chosen.settings != requested || !actualProvider || grown > available) {
                try { provider.release(view); } catch (...) {}
                refuse(grown > available ? Reason::memoryBudget : Reason::providerUnknown,
                       grown > available ? "Vendor feature exceeds view budget"
                                         : "Vendor prepared a different provider or render extent");
                return;
            }
            adapter = &provider; settings = requested; selection = chosen;
            featureBytes = grown;
            attempted = selection.provider;
            snapshotActive = wantSnapshot;
            images = std::move(next);
        } catch (const DeviceLost&) { throw; }
          catch (const std::length_error& e) { refuse(Reason::memoryBudget, e.what()); }
          catch (const std::bad_alloc&) { refuse(Reason::memoryRefused, "Vendor bridge images or descriptors refused"); }
          catch (const std::exception& e) { refuse(Reason::evaluationFailed, e.what()); }
    }
    const Selection* vendorSelection() const noexcept override { return vendorActive() ? &selection : nullptr; }
    bool vendorActive() const noexcept override { return adapter && images && !releasing && failure == Reason::none; }
    Status status() override {
        collect();
        if (!adapter && failure == Reason::none) return portable->status();
        Status s; s.spatialReady = spatialReady;
        s.bytes = bytes(); s.provider = attempted; s.reason = failure; s.detail = diagnostic;
        s.render = {selection.render.width, selection.render.height}; s.output = {settings.output.width, settings.output.height};
        s.state = releasing ? Status::State::preparing : failure != Reason::none ? Status::State::failed : !images ? Status::State::preparing : Status::State::ready;
        return s;
    }
    std::uint64_t bytes() const noexcept override { return portable->bytes() + featureBytes + (images ? images->bytes : 0); }
    std::uint64_t vendorBytes() const noexcept override { return featureBytes; }
    bool evaluateVendor(List& scene, ID3D12CommandAllocator& sceneAllocator, Frame frame, const EffectContext::Source& constants, UINT index,
                        VendorProgress* progress = nullptr, List* transfer = nullptr) override {
        if (!vendorActive() || index >= images->flights.size()) throw std::logic_error("Vendor view not prepared");
        const auto split = passes::bridge::split(selection.provider, bool(images->reactive),
                                                  bool(images->composition), bool(images->biasHint));
        const bool amd = split == passes::bridge::Split::reactiveAndComposition;
        const auto& owned = images->pictures;
        const auto &color = owned[Picture::composed].resource, &result = owned[Picture::result].resource, &packed = owned[Picture::mask].resource;
        const auto &motion = inputs.motion.resource, &depth = inputs.depth.resource;
        const auto grid = passes::bridge::groups(owned.render);
        const auto read = amd ? compute : pixel;
        around->at.scene = pixel;
        around->compose(scene, constants);
        transition(scene, *packed.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, readable);
        {
            const TimedPass pass(scene, "Upscale split masks");
            if (amd) {
                transition(scene, *images->reactive.Get(), compute, writable);
                transition(scene, *images->composition.Get(), compute, writable);
            } else {
                transition(scene, *images->biasHint.Get(), compute, writable);
            }
            Constants c{{selection.render.width, selection.render.height}, {settings.output.width, settings.output.height}};
            c.padding[0] = unsigned(split);
            ID3D12DescriptorHeap* heaps[]{images->heap.get()}; scene.SetDescriptorHeaps(1, heaps);
            scene.SetComputeRootSignature(programs->masksRoot.Get()); scene.SetPipelineState(programs->masks.Get());
            scene.SetComputeRoot32BitConstants(0, UINT(sizeof(c) / 4), &c, 0);
            scene.SetComputeRootDescriptorTable(1, images->heap.gpu(1));
            scene.SetComputeRootDescriptorTable(2, images->heap.gpu(2));
            scene.Dispatch(grid.width, grid.height, 1);
            if (amd) {
                transition(scene, *images->reactive.Get(), writable, compute);
                transition(scene, *images->composition.Get(), writable, compute);
            } else {
                transition(scene, *images->biasHint.Get(), writable, compute);
            }
        }
        auto& flight = images->flights[index]; context.wait(flight.serial);
        check(flight.allocator->Reset(), "Reset vendor allocator");
        check(flight.list->Reset(flight.allocator.Get(), nullptr), "Open vendor commands");
        transition(*flight.list.Get(), *color.Get(), readable, read);
        transition(*flight.list.Get(), *motion.Get(), pixel, read);
        transition(*flight.list.Get(), *depth.Get(), D3D12_RESOURCE_STATE_DEPTH_WRITE, read);
        transition(*flight.list.Get(), *images->exposure.Get(), compute, read);
        if (!amd) transition(*flight.list.Get(), *images->biasHint.Get(), compute, read);
        transition(*flight.list.Get(), *result.Get(), readable, writable);
        frame.images = {color.Get(), depth.Get(), motion.Get(), images->exposure.Get(),
                        result.Get(), images->reactive.Get(), images->composition.Get(), images->biasHint.Get()};
        frame.render = selection.render;
        const auto beforeBytes = adapter->bytes();
        bool accepted = false;
        try {
            const TimedPass pass(*flight.list.Get(), amd ? "Vendor FSR" : "Vendor DLSS");
            accepted = adapter->encode(view, *flight.list.Get(), frame);
        } catch (...) { (void)flight.list->Close(); throw; }
        if (!accepted) {
            (void)flight.list->Close();
            around->discarded();
            refuse(adapter->reason(), adapter->detail());
            // Latch device-wide refusal only on fatal provider errors so per-view
            // validation refusals keep other views active and allow Off-and-back retry.
            const bool fatal = failure == Reason::evaluationFailed || failure == Reason::memoryRefused ||
                               failure == Reason::deviceLost || failure == Reason::sessionMismatch;
            if (fatal)
                if (auto* owner = context.vendors()) owner->refused(!amd, failure, diagnostic);
            if (failure == Reason::deviceLost) {
                if (auto lost = context.lost()) throw DeviceLost(std::move(*lost));
                throw std::runtime_error("Vendor device lost; recreate the pipeline");
            }
            return false;
        }
        transition(*flight.list.Get(), *color.Get(), read, readable);
        transition(*flight.list.Get(), *motion.Get(), read, pixel);
        transition(*flight.list.Get(), *depth.Get(), read, D3D12_RESOURCE_STATE_DEPTH_WRITE);
        transition(*flight.list.Get(), *images->exposure.Get(), read, compute);
        if (!amd) transition(*flight.list.Get(), *images->biasHint.Get(), read, compute);
        transition(*flight.list.Get(), *result.Get(), writable, readable);
        // Submit ordered lists only once vendor encoding succeeded.
        bool submittedScene = false;
        try {
            if (transfer) {
                (void)context.submit(*transfer);
                if (progress) progress->transferSubmitted = true;
            }
            if (progress) progress->sceneClosed = true;
            (void)context.submit(scene);
            submittedScene = true;
            if (progress) progress->sceneSubmitted = true;
            flight.serial = context.submit(*flight.list.Get());
        } catch (...) {
            if (!submittedScene) {
                (void)flight.list->Close();
                adapter->discarded(view);
            } else if (context.gpu && FAILED(context.gpu->GetDeviceRemovedReason())) {
                // ExecuteCommandLists may have run before Signal reported device removal.
                adapter->submitted(view);
                if (auto* owner = context.vendors()) owner->markFrameUsed(!amd);
                if (progress) progress->vendorSubmitted = true;
            } else {
                adapter->discarded(view);
            }
            around->discarded();
            throw;
        }
        adapter->submitted(view);
        if (auto* owner = context.vendors()) owner->markFrameUsed(!amd);
        if (progress) progress->vendorSubmitted = true;
        const auto afterBytes = adapter->bytes();
        if (afterBytes > beforeBytes) featureBytes += afterBytes - beforeBytes;
        // Resetting a submitted command list is legal while its allocator is in
        // use. The allocator itself is reset only by the next retired Slot.
        check(scene.Reset(&sceneAllocator, nullptr), "Open vendor display commands");
        if (progress) progress->sceneClosed = false;
        return true;
    }
    Ticket encode(List& list, upscaling::fsr31::Constants constants, const EffectContext::Source& frame,
                  D3D12_CPU_DESCRIPTOR_HANDLE target, bool linear, const EffectContext::Source& exposure) override {
        if (!vendorActive()) return portable->encode(list, constants, frame, target, linear, exposure);
        auto &result = *images->pictures[Picture::result].resource.Get(), &depth = *inputs.depth.resource.Get();
        transition(list, depth, D3D12_RESOURCE_STATE_DEPTH_WRITE, pixel);
        transition(list, result, readable, D3D12_RESOURCE_STATE_RENDER_TARGET);
        const Constants c{{selection.render.width, selection.render.height}, {settings.output.width, settings.output.height},
                          {constants.deviceToViewDepth[0], constants.deviceToViewDepth[1]}, constants.jitter,
                          unsigned(constants.invertedDepth), {}};
        ID3D12DescriptorHeap* heaps[]{images->heap.get()}; list.SetDescriptorHeaps(1, heaps);
        const D3D12_VIEWPORT viewport{0, 0, float(settings.output.width), float(settings.output.height), 0, 1};
        const D3D12_RECT scissor{0, 0, LONG(settings.output.width), LONG(settings.output.height)};
        list.RSSetViewports(1, &viewport); list.RSSetScissorRects(1, &scissor);
        list.SetGraphicsRootSignature(programs->depthRoot.Get()); list.SetPipelineState(programs->depth.Get());
        list.SetGraphicsRoot32BitConstants(0, UINT(sizeof(c) / 4), &c, 0);
        list.SetGraphicsRootDescriptorTable(1, images->heap.gpu(0));
        const auto depthTarget = around->at.target(Picture::result).view;
        list.OMSetRenderTargets(1, &depthTarget, FALSE, nullptr); list.IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        list.DrawInstanced(3, 1, 0, 0);
        transition(list, result, D3D12_RESOURCE_STATE_RENDER_TARGET, readable);
        transition(list, depth, pixel, D3D12_RESOURCE_STATE_DEPTH_WRITE);
        around->at.scene = pixel;
        around->finish(list, frame, {.view = target}, linear, exposure);
        return {};
    }
    void spatial(List& list, Extent render, Extent output, const EffectContext::Source& frame,
                 D3D12_CPU_DESCRIPTOR_HANDLE target, bool linear, const EffectContext::Source& exposure) override {
        portable->spatial(list, render, output, frame, target, linear, exposure);
    }
    void submitted(Ticket ticket) override {
        if (vendorActive()) { around->submitted(); return; }
        portable->submitted(ticket);
    }
    void discarded(Ticket ticket) override {
        if (vendorActive()) { around->discarded(); return; }
        portable->discarded(ticket);
    }
    void release() override {
        if (adapter && !releasing) { releasing = true; releaseSerial = context.latest(); }
        collect(); portable->release();
    }
    void reset() override { if (adapter) adapter->reset(view); around->cut(); portable->reset(); }
};

class Shared final : public UpscaleShared {
    std::shared_ptr<const Programs> native;
    EffectContext& effects;
    const bool photometric;
  public:
    Shared(std::shared_ptr<const UpscaleShared> portable, Context& context, EffectContext& owner, const std::filesystem::path& directory, bool exposed)
        : native(std::make_shared<Programs>(context, directory, std::move(portable))), effects(owner), photometric(exposed) {}
    std::unique_ptr<UpscalePart> makeView() const override {
        return std::make_unique<Part>(native->around->makeView(), native, std::make_unique<UpscaleSteps>(effects, programs().around, UpscaleLoans{&native->context, &effects}, photometric));
    }
    const UpscalePrograms& programs() const override { return native->around->programs(); }
};
} // namespace

std::shared_ptr<const UpscaleShared> wrapShared(std::shared_ptr<const UpscaleShared> fallback, Context& context, EffectContext& effects,
                                               const std::filesystem::path& directory, bool photometric) {
    if (!context.vendors()) return fallback;
    return std::make_shared<Shared>(std::move(fallback), context, effects, directory, photometric);
}
} // namespace engine::gpu::d3d12::upscale::vendor
