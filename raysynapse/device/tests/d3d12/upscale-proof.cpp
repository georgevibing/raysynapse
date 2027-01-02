#include "../../d3d12/upscale/upscale.hpp"
#include "../../d3d12/display.hpp"
#include "../../../render/renderer.hpp"
#include <glm/gtc/packing.hpp>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <exception>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <thread>
#include <utility>
#include <vector>

namespace {
using namespace raysynapse::gpu::d3d12;
namespace render = raysynapse::render;
using namespace upscale;

void require(bool valid, const char* message) {
    if (!valid)
        throw std::runtime_error(message);
}

constexpr UINT64 MEMORY_LIMIT = 1024ULL * 1024 * 1024;
constexpr DWORD RUN_LIMIT_MS = 295000, FENCE_LIMIT_MS = 5000;

// A driver or vendor call may block without returning. Keep the watchdog alive
// through native destruction too. A timeout ends the process rather than trying
// to destroy resources that may still be referenced by a stuck command queue.
class Watchdog {
  public:
    Watchdog() : event(CreateEventW(nullptr, TRUE, FALSE, nullptr)) {
        require(event != nullptr, "Cannot create proof watchdog event");
        worker = std::thread([this] {
            if (WaitForSingleObject(event, RUN_LIMIT_MS) != WAIT_OBJECT_0)
                TerminateProcess(GetCurrentProcess(), 124);
        });
    }
    ~Watchdog() {
        SetEvent(event);
        worker.join();
        CloseHandle(event);
    }
    Watchdog(const Watchdog&) = delete;
    Watchdog& operator=(const Watchdog&) = delete;

  private:
    HANDLE event;
    std::thread worker;
};

void wait(Context& gpu, UINT64 serial) {
    const auto started = GetTickCount64();
    while (!gpu.finished(serial) && !gpu.lost()) {
        if (GetTickCount64() - started >= FENCE_LIMIT_MS)
            TerminateProcess(GetCurrentProcess(), 2);
        Sleep(1);
    }
    gpu.wait(serial); // Does not wait any more. It throws for a lost device and names it.
}

void drain(Context& gpu) {
    const auto allocator = gpu.allocator();
    const auto commands = gpu.commandList(*allocator.Get());
    wait(gpu, gpu.submit(*commands.Get()));
    gpu.diagnostics();
}

struct Shutdown {
    Context& gpu;
    Session& filter;
    bool stopped = false;
    void finish() {
        if (!stopped) {
            if (filter.status() != Status::shutdown) {
                drain(gpu);
                filter.shutdown();
            }
            stopped = true;
        }
    }
    ~Shutdown() noexcept {
        try {
            finish();
        } catch (...) {
            // Device loss/fence failure cannot safely continue ordinary teardown.
            TerminateProcess(GetCurrentProcess(), 3);
        }
    }
};

struct KeepInputsOnFailure {
    Context& gpu;
    Session& filter;
    int exceptions = std::uncaught_exceptions();
    ~KeepInputsOnFailure() noexcept {
        if (std::uncaught_exceptions() > exceptions) {
            try {
                drain(gpu);
                filter.shutdown();
            } catch (...) {
                TerminateProcess(GetCurrentProcess(), 3);
            }
        }
    }
};

struct Budget {
    Context& gpu;
    UINT64 native = 0, vendor = 0, peakNative = 0, peakVendor = 0, peakObserved = 0;

    void observe() {
        DXGI_QUERY_VIDEO_MEMORY_INFO local{}, other{};
        check(gpu.adapter->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &local),
              "Query proof local GPU memory");
        check(gpu.adapter->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_NON_LOCAL, &other),
              "Query proof nonlocal GPU memory");
        require(local.CurrentUsage <= MEMORY_LIMIT && other.CurrentUsage <= MEMORY_LIMIT - local.CurrentUsage,
                "Observed native/vendor memory exceeds the 1 GiB proof cap");
        peakObserved = std::max(peakObserved, local.CurrentUsage + other.CurrentUsage);
        require(native <= MEMORY_LIMIT && vendor <= MEMORY_LIMIT - native,
                "Accounted native/vendor memory exceeds the 1 GiB proof cap");
        peakNative = std::max(peakNative, native);
        peakVendor = std::max(peakVendor, vendor);
    }

    UINT64 reserve(const D3D12_RESOURCE_DESC& desc) {
        observe();
        const auto bytes = gpu.gpu->GetResourceAllocationInfo(0, 1, &desc).SizeInBytes;
        require(bytes != std::numeric_limits<UINT64>::max() && native <= MEMORY_LIMIT / 2 &&
                    bytes <= MEMORY_LIMIT / 2 - native && bytes <= MEMORY_LIMIT - native - vendor,
                "Native allocation refused by the 1 GiB proof cap");
        native += bytes;
        peakNative = std::max(peakNative, native);
        return bytes;
    }

    void report() const {
        std::cout << "MEMORY aligned-native-peak=" << peakNative << " vendor-peak=" << peakVendor
                  << " dxgi-local-plus-nonlocal-peak=" << peakObserved << " cap=" << MEMORY_LIMIT << '\n';
    }
};

Config request(Mode mode) {
    wchar_t runtime[32768]{};
    char project[37]{};
    const auto length = GetEnvironmentVariableW(L"RAYSYNAPSE_STREAMLINE_DIR", runtime, 32768);
    require(length && length < 32768, "Set RAYSYNAPSE_STREAMLINE_DIR to a trusted runtime directory");
    require(GetEnvironmentVariableA("RAYSYNAPSE_STREAMLINE_PROJECT_ID", project, 37) == 36,
            "Set RAYSYNAPSE_STREAMLINE_PROJECT_ID to the proof application's GUID");
    return {.mode = mode,
            .runtime = runtime,
            .projectId = project,
            .engineVersion = "1.0.0",
            .applicationId = {},
            .memoryLimit = MEMORY_LIMIT / 2};
}

constexpr auto READ = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
constexpr auto WRITE = D3D12_RESOURCE_STATE_COPY_DEST;
constexpr auto RESULT = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
constexpr auto COPY = D3D12_RESOURCE_STATE_COPY_SOURCE;
constexpr auto LOCAL = D3D12_HEAP_TYPE_DEFAULT;

// Upload a pair of diagnostic colour fields to the actual HDR inputs.
// Each frame supplies independent depth, motion and (in RR) all five guides.
struct Samples {
    enum Field : UINT { color, motion, diffuse, specular, normal, distance, opaque, exposure, count };
    std::array<Resource, count> images, staging;
    std::array<D3D12_PLACED_SUBRESOURCE_FOOTPRINT, count> inputsLayout{};
    Descriptors dsv;
    Resource depth, output, pixels, times;
    ComPtr<ID3D12QueryHeap> query;
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT layout{};
    UINT width, height;
    bool normalized;
    Budget& budget;
    UINT64 allocated = 0;

    Resource create(const D3D12_RESOURCE_DESC& desc, D3D12_RESOURCE_STATES state,
                    D3D12_HEAP_TYPE heap, const wchar_t* name, const D3D12_CLEAR_VALUE* clear = nullptr) {
        allocated += budget.reserve(desc);
        auto result = budget.gpu.create(desc, state, heap, name, clear);
        budget.observe();
        return result;
    }

    Resource buffer(UINT64 bytes, D3D12_RESOURCE_STATES state, D3D12_HEAP_TYPE heap, const wchar_t* name) {
        return create(bufferDesc(bytes, D3D12_RESOURCE_FLAG_NONE), state, heap, name);
    }

    Samples(Context& gpu, const Session& filter, Budget& memory, UINT outWidth, UINT outHeight)
        : Samples(gpu, filter.renderSize(), filter.rayReconstruction(), memory, outWidth, outHeight, false) {}

    Samples(Context& gpu, std::array<UINT, 2> size, bool rr, Budget& memory, UINT outWidth,
            UINT outHeight, bool canonical)
        : width(size[0]), height(size[1]), normalized(canonical), budget(memory) {
        require(width && height && width <= outWidth && height <= outHeight,
                "The requested mode returned invalid input dimensions");
        std::cout << width << " x " << height << " -> " << outWidth << " x " << outHeight << '\n';
        const std::array formats{HDR_FORMAT, normalized ? HDR_FORMAT : VELOCITY_FORMAT,
                                 GUIDE_FORMATS[0], GUIDE_FORMATS[1], GUIDE_FORMATS[2], GUIDE_FORMATS[3],
                                 HDR_FORMAT, DXGI_FORMAT_R32_FLOAT};
        for (UINT i = 0; i < count; ++i) {
            if (i >= diffuse && !(rr && i < exposure) && !(normalized && i == exposure))
                continue;
            const auto source = imageDesc(i == exposure ? 1 : width, i == exposure ? 1 : height,
                                           formats[i], D3D12_RESOURCE_FLAG_NONE);
            images[i] = create(source, READ, LOCAL, L"Reconstruction input");
            UINT64 uploadSize{};
            gpu.gpu->GetCopyableFootprints(&source, 0, 1, 0, &inputsLayout[i], nullptr, nullptr, &uploadSize);
            staging[i] = buffer(uploadSize, D3D12_RESOURCE_STATE_GENERIC_READ, D3D12_HEAP_TYPE_UPLOAD,
                                L"Diagnostic field");
        }
        dsv.create(*gpu.gpu.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_DSV, 1);
        D3D12_CLEAR_VALUE clear{};
        clear.Format = DEPTH_FORMAT;
        clear.DepthStencil.Depth = .92f;
        depth = create(
            imageDesc(normalized ? outWidth + 8 : width, normalized ? outHeight + 8 : height,
                      DXGI_FORMAT_R32_TYPELESS, D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL), READ,
            LOCAL, L"Depth", &clear);
        D3D12_DEPTH_STENCIL_VIEW_DESC view{};
        view.Format = DEPTH_FORMAT;
        view.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D;
        gpu.gpu->CreateDepthStencilView(depth.Get(), &view, dsv.cpu(0));
        const auto desc =
            imageDesc(outWidth, outHeight, HDR_FORMAT, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
        output = create(desc, RESULT, LOCAL, L"Reconstruction output");
        UINT64 bytes{};
        gpu.gpu->GetCopyableFootprints(&desc, 0, 1, 0, &layout, nullptr, nullptr, &bytes);
        pixels = buffer(bytes, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_HEAP_TYPE_READBACK,
                            L"Reconstruction readback");
        const D3D12_QUERY_HEAP_DESC clock{D3D12_QUERY_HEAP_TYPE_TIMESTAMP, 2, 0};
        check(gpu.gpu->CreateQueryHeap(&clock, IID_PPV_ARGS(&query)), "Timestamp query");
        times = buffer(2 * sizeof(UINT64), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_HEAP_TYPE_READBACK,
                           L"Reconstruction timestamps");
    }

    ~Samples() { budget.native -= allocated; }
    Samples(const Samples&) = delete;
    Samples& operator=(const Samples&) = delete;

    Images inputs() const {
        return {*images[color].Get(),
                *depth.Get(),
                *images[motion].Get(),
                *output.Get(),
                {images[diffuse].Get(), images[specular].Get(), images[normal].Get(), images[distance].Get(),
                 images[opaque].Get()}};
    }

    NormalizedImages canonical(float gain = 1.f, bool inverted = false) const {
        return {inputs(), *images[exposure].Get(), 3, 5, inverted, gain, 1.f};
    }

    void fill(List& list, const Camera& camera, bool flip, float gain = 1.f, bool inverted = false,
              bool empty = false) const {
        const auto half = std::lround((.5f + camera.jitter.x) * float(width));
        auto upload = [&]<class Pixel>(Field field, Pixel left, Pixel right) {
            const UINT fieldWidth = field == exposure ? 1 : width;
            const UINT fieldHeight = field == exposure ? 1 : height;
            std::vector<Pixel> row(fieldWidth, right);
            std::fill_n(row.begin(), field == exposure ? 1 : half, left);
            D3D12_TEXTURE_COPY_LOCATION src{}, dst{};
            src.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            src.pResource = staging[field].Get();
            src.PlacedFootprint = inputsLayout[field];
            const Mapping mapped(*src.pResource);
            for (UINT y = 0; y < fieldHeight; ++y)
                std::memcpy(mapped.data() + size_t(y) * src.PlacedFootprint.Footprint.RowPitch, row.data(),
                            fieldWidth * sizeof(Pixel));
            auto& target = *images[field].Get();
            dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            dst.pResource = &target;
            transition(list, target, READ, WRITE);
            list.CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
            transition(list, target, WRITE, READ);
        };
        transition(list, *depth.Get(), READ, D3D12_RESOURCE_STATE_DEPTH_WRITE);
        list.ClearDepthStencilView(dsv.cpu(0), D3D12_CLEAR_FLAG_DEPTH, inverted ? .08f : .92f, 0, 0, nullptr);
        transition(list, *depth.Get(), D3D12_RESOURCE_STATE_DEPTH_WRITE, READ);
        glm::vec4 blue(.02f, .06f, .8f, 1), red(.8f, .04f, .02f, 1);
        if (flip)
            std::swap(blue, red);
        red *= gain;
        blue *= gain;
        if (empty)
            red = blue = glm::vec4(0.f);
        red.a = blue.a = 1.f;
        const auto left = glm::packHalf4x16(red), right = glm::packHalf4x16(blue);
        const auto velocity = glm::packHalf2x16({camera.jitter.z, camera.jitter.w});
        upload(color, left, right);
        if (normalized) {
            const auto zero = glm::packHalf4x16(glm::vec4(0.f));
            upload(motion, zero, zero);
            upload(exposure, 1.f, 1.f);
        } else
            upload(motion, velocity, velocity);
        if (images[diffuse]) {
            const auto f0 = glm::packF2x11_1x10(glm::vec3(.04f));
            const auto N = glm::packHalf4x16({0, 0, 1, .65f});
            const auto hit = glm::packHalf1x16(1);
            upload(diffuse, glm::packF2x11_1x10(glm::vec3(red)), glm::packF2x11_1x10(glm::vec3(blue)));
            upload(specular, f0, f0);
            upload(normal, N, N);
            upload(distance, hit, hit);
            upload(opaque, left, right);
        }
    }

    void read(List& list) const {
        list.ResolveQueryData(query.Get(), D3D12_QUERY_TYPE_TIMESTAMP, 0, 2, times.Get(), 0);
        transition(list, *output.Get(), RESULT, COPY);
        D3D12_TEXTURE_COPY_LOCATION dst{}, src{};
        dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        dst.pResource = pixels.Get();
        dst.PlacedFootprint = layout;
        src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        src.pResource = output.Get();
        list.CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
        transition(list, *output.Get(), COPY, RESULT);
    }

    std::vector<std::byte> snapshot() const {
        const auto& f = layout.Footprint;
        std::vector<std::byte> result(size_t(f.Width) * f.Height * 8);
        const Mapping map(*pixels.Get(), {0, static_cast<SIZE_T>(pixels->GetDesc().Width)});
        for (UINT y = 0; y < f.Height; ++y)
            std::memcpy(result.data() + size_t(y) * f.Width * 8,
                        map.data() + layout.Offset + size_t(y) * f.RowPitch, size_t(f.Width) * 8);
        return result;
    }

    double verify(bool flip, UINT64 frequency, float gain = 1.f, bool empty = false) const {
        const auto& f = layout.Footprint;
        const Mapping map(*pixels.Get(), {0, static_cast<SIZE_T>(pixels->GetDesc().Width)});
        for (const auto x : {f.Width / 4, 3 * f.Width / 4}) {
            const size_t offset = layout.Offset + size_t(f.Height / 2) * f.RowPitch + size_t(x) * 8;
            std::array<uint16_t, 4> sample{};
            std::memcpy(sample.data(), map.data() + offset, sizeof(sample));
            const float red = glm::unpackHalf1x16(sample[0]);
            const float blue = glm::unpackHalf1x16(sample[2]);
            const bool redDominant = (x < f.Width / 2) != flip;
            require(std::isfinite(red) && std::isfinite(blue), "Nonfinite reconstructed colour readback");
            if (empty)
                require(std::abs(red) < .001f && std::abs(blue) < .001f,
                        "Empty input retained bright history after reset");
            else {
                require((redDominant ? red - blue : blue - red) > .2f * gain,
                        "Reconstructed colour readback failed");
                if (normalized)
                    require(std::abs((redDominant ? red : blue) / (.8f * gain) - 1.f) < .1f,
                            "Canonical preExposure/exposure texture changed flat-field gain by more than 10%");
            }
        }
        std::array<UINT64, 2> timestamps{};
        const Mapping clock(*times.Get(), {0, sizeof(timestamps)});
        std::memcpy(timestamps.data(), clock.data(), sizeof(timestamps));
        require(frequency && timestamps[1] > timestamps[0], "No GPU time recorded for dispatch");
        return 1000. * double(timestamps[1] - timestamps[0]) / double(frequency);
    }
};

void test(Context& gpu, Session& filter, Budget& budget, Display& display, Descriptors& rtvs, UINT w, UINT h, bool rr,
          Quality preset) {
    display.resize(gpu, rtvs, w, h);
    require(filter.configure(w, h, preset) && filter.active() && filter.rayReconstruction() == rr,
            "The requested reconstruction feature was unavailable");
    budget.vendor = std::max(filter.allocatedBytes(), filter.bytes(0));
    budget.observe();
    Samples targets(gpu, filter, budget, w, h);
    KeepInputsOnFailure keepInputs{gpu, filter};
    render::Scene scene;
    render::Renderer<> renderer(scene);
    const render::Perspective lens{{1, 2, 5}, {0, 0, -1}, 1.1f, float(targets.width) / float(targets.height),
                                   .1f,       100};
    double elapsed = 0;
    for (unsigned i = 0; i < 10; ++i) {
        if (i == 5) {
            renderer.reset();
            filter.resetHistory();
        }
        const auto& frame = renderer.prepare({.camera = lens,
                                              .width = targets.width,
                                              .height = targets.height,
                                              .time = float(i) / 60.f,
                                              .sampling = render::Sampling::temporal});
        const auto camera = Camera::from(frame.view, lens.nearClip, lens.farClip);
        const auto allocator = gpu.allocator();
        const auto commands = gpu.commandList(*allocator.Get());
        auto& list = *commands.Get();
        targets.fill(list, camera, i >= 5);
        list.EndQuery(targets.query.Get(), D3D12_QUERY_TYPE_TIMESTAMP, 0);
        require(filter.evaluate(list, camera, targets.inputs()), "Failed hardware evaluation");
        list.EndQuery(targets.query.Get(), D3D12_QUERY_TYPE_TIMESTAMP, 1);
        targets.read(list);
        wait(gpu, gpu.submit(list));
        display.present(gpu, false);
        budget.vendor = std::max(filter.allocatedBytes(), filter.bytes(0));
        budget.observe();
        gpu.diagnostics();
        elapsed += targets.verify(i >= 5, gpu.frequency);
    }
    drain(gpu);
    std::cout << "10/10 " << (rr ? "RR" : "SR") << " dispatches with readback, " << elapsed / 10
              << " ms mean including initialization\n";
}

// Small, deliberately serialized hardware contract check. This proves lifecycle
// and flat-field signal handling only; it is not image-quality qualification.
void multi(Context& gpu, Session& filter, Budget& budget, Display& display, Descriptors& rtvs) {
    constexpr std::array<View, 4> views{1, 2, 3, 4};
    constexpr std::array modes{Quality::quality, Quality::balanced, Quality::performance,
                               Quality::ultraPerformance, Quality::dlaa};
    auto memory = [&] {
        UINT64 estimated = 0;
        for (auto view : views) {
            const auto bytes = filter.bytes(view);
            require(bytes <= MEMORY_LIMIT - estimated, "Driver feature estimates exceed the proof cap");
            estimated += bytes;
        }
        budget.vendor = std::max(estimated, filter.allocatedBytes());
        budget.observe();
    };
    display.resize(gpu, rtvs, 640, 360);
    const auto supportAllocations = filter.allocatedBytes();
    for (auto mode : modes) {
        const auto support = filter.support(640, 360, mode);
        require(support.status == Status::deviceReady && support.maxViews == 4 &&
                    support.render[0] && support.render[1],
                "A required mode or the four-view capability is unavailable");
        std::cout << "SUPPORT mode=" << static_cast<unsigned>(mode) << " render=" << support.render[0]
                  << 'x' << support.render[1] << " bytes=" << support.bytes
                  << " maxViews=" << support.maxViews << '\n';
    }
    require(filter.frameTokenCount() == 0 && filter.allocatedBytes() == supportAllocations,
            "Support queries must not acquire frame tokens or create feature resources");

    std::array<std::unique_ptr<Samples>, 4> targets, previous;
    KeepInputsOnFailure keepInputs{gpu, filter};
    std::array<render::Scene, 4> scenes;
    std::array<std::unique_ptr<render::Renderer<>>, 4> renderers;
    for (size_t j = 0; j < views.size(); ++j) {
        require(filter.prepare(views[j], 640, 360, modes[j]), "Cannot prepare a required view");
        memory();
        targets[j] = std::make_unique<Samples>(gpu, filter.renderSize(views[j]), false, budget, 640, 360, true);
        renderers[j] = std::make_unique<render::Renderer<>>(scenes[j]);
    }
    require(!filter.prepare(5, 640, 360) && filter.status() == Status::viewLimit,
            "The fifth view must be refused with viewLimit");
    std::cout << "REFUSAL fifth-view=viewLimit detail=" << filter.detail() << '\n';

    UINT64 presents = 0, dispatches = 0;
    for (UINT frame = 0; frame < 12; ++frame) {
        if (frame == 4 || frame == 8) {
            // Keep the old completed image alive while dimensions and the feature
            // change. collect is legal here: every prior frame was fence-complete
            // and presented. It does not invent a fifth viewport.
            filter.collect(gpu.latest());
            const bool larger = frame == 4;
            const UINT width = larger ? 672 : 640, height = larger ? 384 : 360;
            require(filter.prepare(views[0], width, height, larger ? Quality::balanced : Quality::quality),
                    "Size/mode change failed");
            previous[0] = std::move(targets[0]);
            memory();
            targets[0] = std::make_unique<Samples>(gpu, filter.renderSize(views[0]), false, budget,
                                                   width, height, true);
            renderers[0]->reset();
        }
        if (frame == 5) {
            for (size_t j = 0; j < views.size(); ++j) {
                renderers[j]->reset();
                filter.resetHistory(views[j]);
            }
        }
        for (size_t j = 0; j < views.size(); ++j) {
            auto& target = *targets[j];
            const bool flip = (frame >= 5) != (j % 2 != 0);
            const float gain = (j == 1 ? .5f : j == 2 ? 2.f : 1.f) * (frame >= 6 ? 2.f : 1.f);
            const bool inverted = j == 3;
            const bool empty = j == 3 && frame >= 10;
            if (empty && frame == 10) {
                renderers[j]->reset();
                filter.resetHistory(views[j]);
            }
            render::Perspective lens{{1, 2, 5}, {0, 0, -1}, 1.1f,
                                       float(target.width) / float(target.height), .1f, 100};
            const auto& prepared = renderers[j]->prepare({.camera = lens,
                                                         .width = target.width,
                                                         .height = target.height,
                                                         .time = float(frame) / 60.f,
                                                         .sampling = render::Sampling::temporal});
            auto camera = Camera::from(prepared.view, lens.nearClip, lens.farClip);
            if (inverted) {
                // Invert the actual projection along with the uploaded device-Z.
                glm::mat4 invertDepth(1.f);
                invertDepth[2][2] = -1.f;
                invertDepth[3][2] = 1.f;
                camera.viewProjection = invertDepth * camera.viewProjection;
                camera.previousVP = invertDepth * camera.previousVP;
            }
            if (frame == 2 && j == 0) {
                const auto before = filter.renderSize(views[j]);
                require(!filter.prepare(views[j], 0, 360) && filter.status() == Status::configurationFailed &&
                            filter.renderSize(views[j]) == before,
                        "Rejected size edit changed the current view");
                std::cout << "REFUSAL invalid-size retained=" << before[0] << 'x' << before[1] << '\n';
            }
            const auto allocator = gpu.allocator();
            const auto commands = gpu.commandList(*allocator.Get());
            auto& list = *commands.Get();
            target.fill(list, camera, flip, gain, inverted, empty);
            list.EndQuery(target.query.Get(), D3D12_QUERY_TYPE_TIMESTAMP, 0);
            if (frame == 3 && j == 0) {
                const auto retained = target.snapshot();
                require(filter.evaluate(views[j], frame + 1, list, camera, target.canonical(gain, inverted)),
                        "Discard test could not encode");
                filter.discarded(views[j]);
                check(list.Close(), "Close discarded proof command list");
                // Copy in a separate list. None of the rejected list's resource
                // barriers or vendor writes reached the queue.
                const auto readAllocator = gpu.allocator();
                const auto readCommands = gpu.commandList(*readAllocator.Get());
                target.read(*readCommands.Get());
                wait(gpu, gpu.submit(*readCommands.Get()));
                require(target.snapshot() == retained, "Discarded work changed the last completed picture");
                std::cout << "DISCARD retained-last-picture=byte-identical\n";
                memory();
                continue;
            }
            if (frame == 7 && j == 1) {
                auto bad = target.canonical(gain, inverted);
                bad.depthX = static_cast<UINT>(target.depth->GetDesc().Width);
                require(!filter.evaluate(views[j], frame + 1, list, camera, bad) &&
                            filter.status() == Status::invalidFrame,
                        "Out-of-bounds padded depth must be rejected before dispatch");
                filter.discarded(views[j]);
                check(list.Close(), "Close refused proof command list");
                const auto retained = target.snapshot();
                const auto readAllocator = gpu.allocator();
                const auto readCommands = gpu.commandList(*readAllocator.Get());
                target.read(*readCommands.Get());
                wait(gpu, gpu.submit(*readCommands.Get()));
                require(target.snapshot() == retained, "Rejected input changed the last completed picture");
                std::cout << "REFUSAL invalid-depth-rectangle retained-last-picture=byte-identical\n";
                memory();
                continue;
            }
            require(filter.evaluate(views[j], frame + 1, list, camera, target.canonical(gain, inverted)),
                    "Normalized multi-view hardware evaluation failed");
            list.EndQuery(target.query.Get(), D3D12_QUERY_TYPE_TIMESTAMP, 1);
            target.read(list);
            const auto serial = gpu.submit(list);
            filter.submitted(views[j], serial);
            wait(gpu, serial);
            (void)target.verify(flip, gpu.frequency, gain, empty);
            ++dispatches;
            memory();
        }
        display.present(gpu, false);
        ++presents;
        gpu.diagnostics();
        filter.collect(gpu.latest());
        for (auto& old : previous)
            old.reset();
        require(filter.frameTokenCount() == presents, "Several views acquired more than one token per Present");
    }
    drain(gpu);
    for (auto view : views)
        require(filter.release(view, gpu.latest()), "Fence-complete view could not be released");
    memory();
    require(dispatches == 46 && presents == 12 && filter.frameTokenCount() == presents,
            "Multi-view run did not finish its bounded workload");
    std::cout << "MULTI four-views=pass fifth=viewLimit submitted=" << dispatches << " presents=" << presents
              << " tokens=" << filter.frameTokenCount()
              << " resize-and-mode=pass reset=pass empty=pass exposure=1 gain=.5/1/2 one-EV-step=pass"
              << " depth=standard/inverted/padded\n";
}
} // namespace

int main(int argc, char** argv) try {
    Watchdog watchdog;
    const auto started = GetTickCount64();
    require(argc >= 2 && argc <= 3 && (argc == 2 || std::string_view(argv[2]) == "--debug"),
            "Expected sr, rr or multi and optional --debug");
    const auto mode = std::string_view(argv[1]);
    const bool rr = mode == "rr";
    require(rr || mode == "sr" || mode == "multi", "Expected sr, rr or multi");
    std::cout << "LIMITS seconds=295 fence-seconds=5 native-MiB=512 vendor-MiB=512 total-MiB=1024\n";
    const auto config = request(rr ? Mode::rayReconstruction : Mode::superResolution);
    Session filter(config);
    require(filter.status() == Status::initialized, "Check project identity and signed runtime");
    require(Session(config).status() == Status::busy, "A second runtime owner must be rejected");
    const std::unique_ptr<std::remove_pointer_t<HWND>, decltype(&DestroyWindow)> window(
        CreateWindowExW(0, L"STATIC", L"Reconstruction", WS_POPUP, 0, 0, 1920, 1080, nullptr, nullptr,
                        GetModuleHandleW(nullptr), nullptr),
        &DestroyWindow);
    require(window != nullptr, "Cannot create proof surface");
    Context gpu({.validate = argc == 3});
    Display display;
    Descriptors rtvs;
    // Declaration order matters: stop Streamline while Display and Context still
    // exist, including on an exception. Session retains the interposer afterwards.
    Shutdown shutdown{gpu, filter};
    std::cout << gpu.name << '\n';
    require(filter.bind(*gpu.gpu.Get()), "No hardware support");
    display.create(gpu, window.get(), 1920, 1080);
    require(filter.attach(display.chain()), "Swap-chain proxy unavailable");
    rtvs.create(*gpu.gpu.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_RTV, FRAME_COUNT);
    Budget budget{gpu};
    budget.observe();
    if (mode == "multi")
        multi(gpu, filter, budget, display, rtvs);
    else {
        // Keep the original SR/RR command and workload available unchanged.
        require(filter.configure(1920, 1080), "Cannot query initial input size");
        test(gpu, filter, budget, display, rtvs, 1600, 900, rr, Quality::quality);
        test(gpu, filter, budget, display, rtvs, 1920, 1080, rr, Quality::balanced);
        test(gpu, filter, budget, display, rtvs, 1600, 900, rr, Quality::quality);
        filter.disable();
        require(!filter.active() && !filter.configure(1920, 1080), "Failed to return to the native mode");
    }
    shutdown.finish();
    require(filter.status() == Status::shutdown, "Explicit Streamline shutdown failed");
    budget.report();
    std::cout << "SHUTDOWN before-native-destruction=pass elapsed-seconds="
              << double(GetTickCount64() - started) / 1000. << '\n';
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
