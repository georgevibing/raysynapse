#include "upscale.hpp"
#include "../display.hpp"
#include "../../../render/renderer.hpp"
#include <glm/gtc/packing.hpp>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <utility>
#include <vector>

namespace {
using namespace engine::gpu::d3d12;
namespace render = engine::render;
using namespace upscale;

void require(bool valid, const char* message) {
    if (!valid)
        throw std::runtime_error(message);
}

Config request(Mode mode) {
    wchar_t runtime[32768]{};
    char project[37]{};
    const auto length = GetEnvironmentVariableW(L"ENGINE_STREAMLINE_DIR", runtime, 32768);
    require(length && length < 32768, "Set ENGINE_STREAMLINE_DIR to a trusted runtime directory");
    require(GetEnvironmentVariableA("ENGINE_STREAMLINE_PROJECT_ID", project, 37) == 36,
            "Set ENGINE_STREAMLINE_PROJECT_ID to the proof application's GUID");
    return {.mode = mode,
            .runtime = runtime,
            .projectId = project,
            .engineVersion = "1.0.0",
            .applicationId = {}};
}

constexpr auto READ = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
constexpr auto WRITE = D3D12_RESOURCE_STATE_COPY_DEST;
constexpr auto RESULT = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
constexpr auto COPY = D3D12_RESOURCE_STATE_COPY_SOURCE;
constexpr auto LOCAL = D3D12_HEAP_TYPE_DEFAULT;

// Upload a pair of diagnostic colour fields to the actual HDR inputs.
// Each frame supplies independent depth, motion and (in RR) all five guides.
struct Samples {
    enum Field : UINT { color, motion, diffuse, specular, normal, distance, opaque, count };
    std::array<Resource, count> images, staging;
    std::array<D3D12_PLACED_SUBRESOURCE_FOOTPRINT, count> inputsLayout{};
    Descriptors dsv;
    Resource depth, output, pixels, times;
    ComPtr<ID3D12QueryHeap> query;
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT layout{};
    UINT width, height;

    Samples(Context& gpu, const Session& filter, UINT outWidth, UINT outHeight) {
        const auto size = filter.renderSize();
        width = size[0];
        height = size[1];
        require(width && height && width < outWidth && height < outHeight,
                "The requested mode did not upscale");
        std::cout << width << " x " << height << " -> " << outWidth << " x " << outHeight << '\n';
        const std::array formats{HDR_FORMAT,       VELOCITY_FORMAT,  GUIDE_FORMATS[0], GUIDE_FORMATS[1],
                                 GUIDE_FORMATS[2], GUIDE_FORMATS[3], HDR_FORMAT};
        for (UINT i = 0; i < (filter.rayReconstruction() ? count : diffuse); ++i) {
            const auto source = imageDesc(width, height, formats[i], D3D12_RESOURCE_FLAG_NONE);
            images[i] = gpu.create(source, READ, LOCAL, L"Reconstruction input");
            UINT64 uploadSize{};
            gpu.gpu->GetCopyableFootprints(&source, 0, 1, 0, &inputsLayout[i], nullptr, nullptr, &uploadSize);
            staging[i] = gpu.buffer(uploadSize, D3D12_RESOURCE_STATE_GENERIC_READ, D3D12_HEAP_TYPE_UPLOAD,
                                    L"Diagnostic field");
        }
        dsv.create(*gpu.gpu.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_DSV, 1);
        D3D12_CLEAR_VALUE clear{};
        clear.Format = DEPTH_FORMAT;
        clear.DepthStencil.Depth = .92f;
        depth = gpu.create(
            imageDesc(width, height, DXGI_FORMAT_R32_TYPELESS, D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL), READ,
            LOCAL, L"Depth", &clear);
        D3D12_DEPTH_STENCIL_VIEW_DESC view{};
        view.Format = DEPTH_FORMAT;
        view.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D;
        gpu.gpu->CreateDepthStencilView(depth.Get(), &view, dsv.cpu(0));
        const auto desc =
            imageDesc(outWidth, outHeight, HDR_FORMAT, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
        output = gpu.create(desc, RESULT, LOCAL, L"Reconstruction output");
        UINT64 bytes{};
        gpu.gpu->GetCopyableFootprints(&desc, 0, 1, 0, &layout, nullptr, nullptr, &bytes);
        pixels = gpu.buffer(bytes, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_HEAP_TYPE_READBACK,
                            L"Reconstruction readback");
        const D3D12_QUERY_HEAP_DESC clock{D3D12_QUERY_HEAP_TYPE_TIMESTAMP, 2, 0};
        check(gpu.gpu->CreateQueryHeap(&clock, IID_PPV_ARGS(&query)), "Timestamp query");
        times = gpu.buffer(2 * sizeof(UINT64), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_HEAP_TYPE_READBACK,
                           L"Reconstruction timestamps");
    }

    Images inputs() const {
        return {*images[color].Get(),
                *depth.Get(),
                *images[motion].Get(),
                *output.Get(),
                {images[diffuse].Get(), images[specular].Get(), images[normal].Get(), images[distance].Get(),
                 images[opaque].Get()}};
    }

    void fill(List& list, const Camera& camera, bool flip) const {
        const auto half = std::lround((.5f + camera.jitter.x) * float(width));
        auto upload = [&]<class Pixel>(Field field, Pixel left, Pixel right) {
            std::vector<Pixel> row(width, right);
            std::fill_n(row.begin(), half, left);
            D3D12_TEXTURE_COPY_LOCATION src{}, dst{};
            src.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            src.pResource = staging[field].Get();
            src.PlacedFootprint = inputsLayout[field];
            const Mapping mapped(*src.pResource);
            for (UINT y = 0; y < height; ++y)
                std::memcpy(mapped.data() + size_t(y) * src.PlacedFootprint.Footprint.RowPitch, row.data(),
                            width * sizeof(Pixel));
            auto& target = *images[field].Get();
            dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            dst.pResource = &target;
            transition(list, target, READ, WRITE);
            list.CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
            transition(list, target, WRITE, READ);
        };
        transition(list, *depth.Get(), READ, D3D12_RESOURCE_STATE_DEPTH_WRITE);
        list.ClearDepthStencilView(dsv.cpu(0), D3D12_CLEAR_FLAG_DEPTH, .92f, 0, 0, nullptr);
        transition(list, *depth.Get(), D3D12_RESOURCE_STATE_DEPTH_WRITE, READ);
        glm::vec4 blue(.02f, .06f, .8f, 1), red(.8f, .04f, .02f, 1);
        if (flip)
            std::swap(blue, red);
        const auto left = glm::packHalf4x16(red), right = glm::packHalf4x16(blue);
        const auto velocity = glm::packHalf2x16({camera.jitter.z, camera.jitter.w});
        upload(color, left, right);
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

    double verify(bool flip, UINT64 frequency) const {
        const auto& f = layout.Footprint;
        const Mapping map(*pixels.Get(), {0, static_cast<SIZE_T>(pixels->GetDesc().Width)});
        for (const auto x : {f.Width / 4, 3 * f.Width / 4}) {
            const size_t offset = layout.Offset + size_t(f.Height / 2) * f.RowPitch + size_t(x) * 8;
            std::array<uint16_t, 4> sample{};
            std::memcpy(sample.data(), map.data() + offset, sizeof(sample));
            const float red = glm::unpackHalf1x16(sample[0]);
            const float blue = glm::unpackHalf1x16(sample[2]);
            const bool redDominant = (x < f.Width / 2) != flip;
            require(std::isfinite(red) && std::isfinite(blue) &&
                        (redDominant ? red - blue : blue - red) > .2f,
                    "Reconstructed colour readback failed");
        }
        std::array<UINT64, 2> timestamps{};
        const Mapping clock(*times.Get(), {0, sizeof(timestamps)});
        std::memcpy(timestamps.data(), clock.data(), sizeof(timestamps));
        require(frequency && timestamps[1] > timestamps[0], "No GPU time recorded for dispatch");
        return 1000. * double(timestamps[1] - timestamps[0]) / double(frequency);
    }
};

void test(Context& gpu, Session& filter, Display& display, Descriptors& rtvs, UINT w, UINT h, bool rr,
          Quality preset) {
    display.resize(gpu, rtvs, w, h);
    require(filter.configure(w, h, preset) && filter.active() && filter.rayReconstruction() == rr,
            "The requested reconstruction feature was unavailable");
    Samples targets(gpu, filter, w, h);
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
        gpu.wait(gpu.submit(list));
        display.present(gpu, false);
        gpu.diagnostics();
        elapsed += targets.verify(i >= 5, gpu.frequency);
    }
    gpu.drain();
    std::cout << "10/10 " << (rr ? "RR" : "SR") << " dispatches with readback, " << elapsed / 10
              << " ms mean including initialization\n";
}
} // namespace

int main(int argc, char** argv) try {
    require(argc >= 2 && argc <= 3 && (argc == 2 || std::string_view(argv[2]) == "--debug"),
            "Expected sr or rr and optional --debug");
    const auto mode = std::string_view(argv[1]);
    const bool rr = mode == "rr";
    require(rr || mode == "sr", "Expected sr or rr");
    const auto config = request(rr ? Mode::rayReconstruction : Mode::superResolution);
    Session filter(config);
    require(filter.status() == Status::initialized, "Check project identity and signed runtime");
    require(Session(config).status() == Status::busy, "A second runtime owner must be rejected");
    Context gpu(argc == 3);
    std::cout << gpu.name << '\n';
    require(filter.bind(*gpu.gpu.Get()), "No hardware support");
    const std::unique_ptr<std::remove_pointer_t<HWND>, decltype(&DestroyWindow)> window(
        CreateWindowExW(0, L"STATIC", L"Reconstruction", WS_POPUP, 0, 0, 1920, 1080, nullptr, nullptr,
                        GetModuleHandleW(nullptr), nullptr),
        &DestroyWindow);
    require(window != nullptr, "Cannot create proof surface");
    Display display;
    display.create(gpu, window.get(), 1920, 1080);
    require(filter.attach(display.chain()), "Swap-chain proxy unavailable");
    Descriptors rtvs;
    rtvs.create(*gpu.gpu.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_RTV, FRAME_COUNT);
    // Resize before the first evaluation, then retire live viewports and restore Quality.
    require(filter.configure(1920, 1080), "Cannot query initial input size");
    test(gpu, filter, display, rtvs, 1600, 900, rr, Quality::quality);
    test(gpu, filter, display, rtvs, 1920, 1080, rr, Quality::balanced);
    test(gpu, filter, display, rtvs, 1600, 900, rr, Quality::quality);
    filter.disable();
    require(!filter.active() && !filter.configure(1920, 1080), "Failed to return to the native mode");
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
