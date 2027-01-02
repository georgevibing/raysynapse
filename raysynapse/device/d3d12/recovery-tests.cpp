// SPDX-License-Identifier: MIT
// Manual offscreen regression. Run this as a separate process with the selected
// hardware idle. Only --lose-device retires this process's D3D12 device.
#include "context.hpp"
#include "effects.hpp"
#include "../passes/skinning.hpp"
#include "../pipeline.hpp"
#include "../../assets/stream.hpp"
#include "../../render/primitives.hpp"
#include "../../render/skinning.hpp"
#include "../../render/stream.hpp"
#include <bcrypt.h>
#include <wincodec.h>
#include <glm/ext/matrix_transform.hpp>
#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <chrono>
#include <climits>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <iostream>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace {
using namespace raysynapse;
using gpu::d3d12::check;
using gpu::d3d12::ComPtr;
namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;
using Pixels = std::vector<std::uint8_t>;
using Range = render::SceneEdit::Range;
using Storage = std::map<std::string, std::pair<std::uint64_t, unsigned>>;
constexpr unsigned width = 640, height = 360;

void require(bool ok, std::string_view message) {
    if (!ok)
        throw std::runtime_error(std::string(message));
}

void expect(std::string_view field, const auto &actual, const auto &expected) {
    if (actual != expected)
        throw std::runtime_error(std::format("{}: got {}, expected {}", field, actual, expected));
}

unsigned number(std::string_view arg, unsigned minimum) {
    unsigned result = 0;
    const auto end = arg.data() + arg.size();
    const auto converted = std::from_chars(arg.data(), end, result);
    require(converted.ec == std::errc{} && converted.ptr == end && result >= minimum && result <= 1'000'000,
            "Invalid repetition count or duration");
    return result;
}

double elapsed(Clock::time_point start) {
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

std::string quote(std::string_view value) {
    std::string out;
    render::detail::appendQuoted(out, value);
    return out;
}

std::string digest(const auto &feed) {
    struct Hash {
        BCRYPT_ALG_HANDLE algorithm{};
        BCRYPT_HASH_HANDLE handle{};
        ~Hash() {
            if (handle)
                BCryptDestroyHash(handle);
            if (algorithm)
                BCryptCloseAlgorithmProvider(algorithm, 0);
        }
    } h;
    require(BCryptOpenAlgorithmProvider(&h.algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0) >= 0 &&
                BCryptCreateHash(h.algorithm, &h.handle, nullptr, 0, nullptr, 0, 0) >= 0,
            "Start SHA-256");
    feed([&](std::span<std::uint8_t> bytes) {
        require(bytes.size() <= ULONG_MAX && BCryptHashData(h.handle, bytes.data(), ULONG(bytes.size()), 0) >= 0, "Update SHA-256");
    });
    std::array<unsigned char, 32> bytes;
    require(BCryptFinishHash(h.handle, bytes.data(), ULONG(bytes.size()), 0) >= 0, "Finish SHA-256");
    std::string out;
    for (unsigned i = 0; i < 32; ++i)
        out += std::format("{:02x}", bytes[i]);
    return out;
}

std::string sha256(const fs::path &file) {
    std::ifstream in(file, std::ios::binary);
    require(in.good(), "Cannot read " + file.string());
    return digest([&](const auto &add) {
        std::array<unsigned char, 65536> bytes;
        do {
            in.read(reinterpret_cast<char *>(bytes.data()), bytes.size());
            if (in.gcount())
                add(std::span(bytes).first(std::size_t(in.gcount())));
        } while (in);
        require(in.eof() && !in.bad(), "Incomplete read of " + file.string());
    });
}

Pixels decode(const fs::path &file) {
    ComPtr<IWICImagingFactory> factory;
    check(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory)), "Create decoder factory");
    ComPtr<IWICBitmapDecoder> decoder;
    check(factory->CreateDecoderFromFilename(file.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnLoad, &decoder), "Load PNG");
    ComPtr<IWICBitmapFrameDecode> image;
    check(decoder->GetFrame(0, &image), "Decode PNG");
    UINT w, h;
    check(image->GetSize(&w, &h), "Read PNG extent");
    require(w == width && h == height, "Unexpected frame extent");
    ComPtr<IWICBitmapSource> rgba;
    check(WICConvertBitmapSource(GUID_WICPixelFormat32bppRGBA, image.Get(), &rgba), "Convert PNG");
    Pixels pixels(width * height * 4);
    check(rgba->CopyPixels(nullptr, width * 4, UINT(pixels.size()), pixels.data()), "Read PNG pixels");
    return pixels;
}

void same(const Pixels &actual, const Pixels &reference) {
    const auto diff = std::ranges::mismatch(actual, reference);
    if (diff.in1 != actual.end()) {
        const auto i = std::size_t(diff.in1 - actual.begin());
        throw std::runtime_error(std::format("Mismatch at ({}, {}), channel {}. Got {}, expected {}", i / 4 % width, i / 4 / width,
                                             i % 4, actual[i], reference.at(i)));
    }
    require(actual.size() == reference.size(), "Truncated result");
}

// Refuse the wrong default hardware before creating any D3D12 device. Check the
// actual Pipeline as well because DXGI preference is not a binding.
std::string selectHardware(std::string_view requested, std::ostream &log) {
    ComPtr<IDXGIFactory6> factory;
    check(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory)), "Create factory");
    ComPtr<IDXGIAdapter1> adapter;
    check(factory->EnumAdapterByGpuPreference(0, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(&adapter)), "Find hardware");
    DXGI_ADAPTER_DESC1 desc{};
    check(adapter->GetDesc1(&desc), "Query hardware");
    char utf8[512]{};
    require(WideCharToMultiByte(CP_UTF8, 0, desc.Description, -1, utf8, sizeof(utf8), nullptr, nullptr) > 0, "Adapter name");
    std::string name(utf8);
    require(!(desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) && !requested.empty() && name.contains(requested),
            "First high performance adapter does not match request: " + name);
    LARGE_INTEGER driver{};
    const auto available = SUCCEEDED(adapter->CheckInterfaceSupport(__uuidof(IDXGIDevice), &driver));
    log << "{\"adapter\":" << quote(name) << ",\"driver\":" << (available ? std::to_string(driver.QuadPart) : "null")
        << ",\"luid\":" << quote(std::format("{:08x}{:08x}", UINT(desc.AdapterLuid.HighPart), desc.AdapterLuid.LowPart)) << "}\n";
    return name;
}

struct Run {
    fs::path out, pack;
    gpu::Config config;
    std::ofstream record;
    std::string adapter;
    std::atomic_bool removing{false};
    std::atomic_uint warnings{0}, errors{0}, removalMessages{0};
    unsigned frame = 0;
    render::Log messages;

    Run(const fs::path &exe, const char *gpuName, const fs::path &output, std::string_view action, unsigned cycles, unsigned seconds,
        bool sharedFull, bool fixedRest)
        : out(output), pack(exe.parent_path() / "studio.pack"), config{.width = width,
                                                                       .height = height,
                                                                       .shaderDirectory = exe.parent_path() / "shaders",
                                                                       .debug = true,
                                                                       .markPasses = true,
                                                                       .trackMemory = true} {
        require(fs::create_directories(out), "Use a fresh output directory");
        record.exceptions(std::ios::badbit | std::ios::failbit);
        record.open(out / "manifest.jsonl");
        record << "{\"action\":" << quote(action) << ",\"cycles\":" << cycles << ",\"seconds\":" << seconds << ",\"width\":" << width
               << ",\"height\":" << height << (sharedFull ? ",\"sharedFull\":true" : "")
               << (fixedRest ? ",\"fixedRest\":true" : "")
               << ",\"samples\":1,\"debug\":true,\"raster\":true}\n";
        adapter = selectHardware(gpuName, record);
        std::vector<fs::path> inputs{exe, pack};
        for (const auto &file : fs::directory_iterator(config.shaderDirectory))
            if (file.path().extension() == ".dxil")
                inputs.push_back(file.path());
        std::ranges::sort(inputs);
        for (const auto &path : inputs)
            record << "{\"input\":" << quote(path.filename().string()) << ",\"sha256\":\"" << sha256(path) << "\"}\n";
        messages.pass([this](const render::LogLine &line) {
            if (line.level < render::LogLevel::warning)
                return;
            std::cerr << line.topic << " " << line.text << '\n';
            // Count only the removal diagnostic in its injection window. The
            // loss report must independently match DXGI_ERROR_DEVICE_REMOVED.
            if (removing && line.topic == "gpu" &&
                (line.text.starts_with("D3D12 [234] ") ||
                 ((line.text.starts_with("D3D12 [232] ") || line.text.starts_with("D3D12 [233] ")) &&
                  line.text.contains("RemoveDevice"))))
                ++removalMessages;
            else if (line.level == render::LogLevel::error)
                ++errors;
            else
                ++warnings;
        });
        messages.start();
        progress("starting", 0);
    }

    void progress(std::string_view stage, unsigned cycle) {
        const auto line = std::format(R"({{"stage":{},"cycle":{},"frame":{}}})", quote(stage), cycle, frame);
        record << line << std::endl;
        std::cout << line << std::endl;
    }

    void closed() {
        require(!gpu::d3d12::Context::any(), "Device context still alive");
        DWORD handles = 0;
        require(GetProcessHandleCount(GetCurrentProcess(), &handles) && handles, "Process handle count unavailable");
        record << "{\"closedFrame\":" << frame << ",\"handles\":" << handles
               << ",\"warnings\":" << warnings.load() << ",\"unexpectedErrors\":" << errors.load()
               << ",\"removalMessages\":" << removalMessages.load() << ",\"log\":" << messages.json() << "}" << std::endl;
        require(errors == 0, "Unexpected renderer validation error");
        removing = false;
        messages.clear();
    }

    void ready(gpu::Pipeline &p, const render::Scene &scene, Clock::time_point start) {
        const auto ms = elapsed(start);
        require(p.adapter() == adapter && !p.tracing() && p.rasterProfile().sceneSamples == 1 && !p.lost(),
                "Unexpected active device or profile");
        const auto images = p.textureStats();
        std::size_t bytes = 0;
        for (const auto &image : scene.textures)
            bytes += image.byteCount();
        require(bytes && images.count == scene.textures.size() && images.sourceBytes == bytes && images.gpuBytes == bytes,
                "Unexpected scene texture charge");
        record << "{\"setupMs\":" << ms << ",\"textureBytes\":" << bytes << ",\"directSkinning\":" << int(p.directSkinning())
               << ",\"setupAdapter\":" << quote(p.adapter()) << "}"
               << std::endl;
    }

    // One fixed-exposure, non-temporal frame. Capture and CPU comparisons are outside submission timing.
    double draw(gpu::Pipeline &p, const render::MeshStream *stream = nullptr, float x = 0) {
        const render::ViewInput view{.camera = {{x, 0, 4}, {0, 0, -1}, 1, float(width) / height, .1f, 20},
                                     .width = width,
                                     .height = height,
                                     .jitter = false,
                                     .cut = true};
        const gpu::Lighting light{.ambient = {.25f, .25f, .25f}, .direction = {.25f, .5f, 1}};
        const gpu::Effects effects{.indirect = 0, .feedback = 0, .reflections = 0, .shadows = false};
        const auto start = Clock::now();
        if (stream)
            p.draw(view, light, effects, stream->policy());
        else
            p.draw(view, light, effects);
        const auto ms = elapsed(start);
        ++frame;
        require(!p.lost() && !errors, "Unexpected graphics error during drawing");
        return ms;
    }

    // Resized views must start at age zero and then advance without a cut.
    // A non-temporal reference alone cannot detect a history that never fills.
    void history(gpu::Pipeline &p) {
        const gpu::Lighting light{.ambient = {.25f, .25f, .25f}, .direction = {.25f, .5f, 1}};
        const gpu::Effects effects{.indirect = 0, .feedback = .85f, .reflections = 0, .shadows = false};
        for (const auto divisor : {2u, 1u}) {
            const auto w = width / divisor, h = height / divisor;
            p.resize(w, h);
            const render::ViewInput view{.camera = {{0, 0, 4}, {0, 0, -1}, 1, float(w) / h, .1f, 20},
                                         .width = w,
                                         .height = h,
                                         .sampling = render::Sampling::temporal};
            for (unsigned age = 0; age < 3; ++age) {
                p.draw(view, light, effects);
                ++frame;
                const auto state = p.temporalState();
                require(!p.lost() && !errors && state.technique == gpu::TemporalTechnique::stock && state.width == w &&
                            state.height == h && state.historyFrames == age,
                        "Resized target failed to restart or accumulate its temporal history");
                record << "{\"frame\":" << frame << ",\"historyFrames\":" << age << ",\"width\":" << w << ",\"height\":" << h
                       << "}\n";
            }
        }
    }

    Pixels image(gpu::Pipeline &p, std::string_view name) {
        const auto file = out / (std::string(name) + ".png");
        p.capture(file);
        auto pixels = decode(file);
        const auto rgba = digest([&](const auto &add) { add(pixels); });
        record << "{\"frame\":" << frame << ",\"capture\":" << quote(file.filename().string()) << ",\"sha256\":\"" << sha256(file)
               << "\",\"rgbaSha256\":\"" << rgba << "\"}" << std::endl;
        return pixels;
    }

    Storage memory(gpu::Pipeline &p, bool reportAll = true) {
        const auto report = p.memory();
        if (reportAll)
            record << "{\"frame\":" << frame << ",\"memory\":" << report.json() << "}" << std::endl;
        require(report.tracked && report.bytes && report.peak >= report.bytes && report.peak < (1ull << 30),
                "Graphics budget exceeded or unavailable");
        require(report.failedResourceAllocations == 0 && report.transfers, "Missing transfer accounting or failed GPU allocation");
        Storage stable;
        std::uint64_t total = 0, upload = 0, readback = 0;
        for (const auto &use : report.uses) {
            total += use.bytes;
            if (use.heap == render::MemoryHeap::upload)
                upload += use.bytes;
            if (use.heap == render::MemoryHeap::readback)
                readback += use.bytes;
            require(use.count && use.bytes, "Invalid allocation");
            require(use.name != "Staging" && use.name != "Skin payload staging", "Staging survived a completed upload");
            if (use.name == "Scene edits")
                require(use.bytes <= (4u << 20), "Scene edit staging grew beyond its pool");
            else {
                auto &group = stable[std::string(render::memoryKindName(use.kind)) + "/" + use.name];
                group.first += use.bytes;
                group.second += use.count;
            }
        }
        require(upload == report.transfers->upload && readback == report.transfers->readback &&
                    upload <= report.transfers->peakUpload && readback <= report.transfers->peakReadback,
                "Transfer allocation totals disagree");
        require(report.transfers->peakUpload <= upload + (96u << 20) + (64u << 10), "Excess transfer staging");
        require(total == report.bytes && !stable.empty(), "Graphics allocation totals disagree");
        return stable;
    }
};

// Keep the actual file-backed decoder. Count successful and failed rereads without
// touching the pack on disk, including when reads move onto a loader thread.
struct ImageSource final : render::TextureSource {
    std::shared_ptr<const render::TextureSource> file;
    mutable std::atomic_uint reads{0};
    bool fail = false;
    size_t size() const noexcept override { return file->size(); }
    void read(std::span<std::uint8_t> dest) const override {
        ++reads;
        if (fail)
            throw std::runtime_error("Controlled image read failure");
        file->read(dest);
    }
};

// The static cards stay in front. Two smaller copies move above them, one per
// joint. Their visible triangles address the beginning, both sides of the 32 MiB
// skin upload break, and the final vertex. One draw also straddles the 96 MiB
// index upload break. Padding is uploaded once per creation and never drawn.
struct Posed {
    render::Scene scene;
    std::shared_ptr<ImageSource> source;
    std::optional<render::Skinning> skin;
    bool repeated;
    Posed(const fs::path &path, bool direct, unsigned stride, bool sharedFull, bool fixedRest, bool shortCast = false)
        : scene(assets::loadScene(path, {.deferTextureBytes = direct ? 1u : 0u})), repeated(stride != 64 || sharedFull) {
        require(scene.vertices.size() == 4 && scene.draws.size() == 2 && scene.textures.size() == 1,
                "Expected the studio card fixture");
        auto &image = scene.textures[0];
        if (direct) {
            require(image.source && image.bytes.empty(), "Expected the file-backed mip chain");
            source = std::make_shared<ImageSource>();
            source->file = image.source;
            image.source = source;
        } else {
            require(!image.source && !image.bytes.empty(), "Expected an owned mip chain");
        }
        scene.deform = {2, 4};
        const auto at = shortCast ? scene.indices.size() : (96u << 20) / sizeof(std::uint32_t) - 3;
        scene.indices.reserve(at + 12);
        scene.indices.resize(at);
        const auto split = shortCast ? 10u : (32u << 20) / (64u + stride);
        // Even after sharing rest rows, keep the constructor upload crossing the staging boundary.
        const auto posedVertexCount = ((split + 5u) & ~1u) * (fixedRest && !shortCast ? 2u : 1u);
        const auto half = posedVertexCount / 2;
        const auto fill = scene.vertices.front();
        scene.vertices.resize(4 + posedVertexCount, fill);
        std::vector<render::SkinWeights> weights(repeated ? half : posedVertexCount);
        for (unsigned i = 0; i < weights.size(); ++i) {
            if (repeated) {
                // Nonzero joint ids on both actors, including the high half of the last packed pair.
                weights[i].joints = {0, 1, 0, 1, 0, 0, 0, 1};
                if (sharedFull)
                    weights[i].weights = {.25f, .125f, .125f, .0625f, .0625f, .125f, .125f, .125f};
                else if (stride == 48)
                    weights[i].weights = {.5f, .125f, 0, .125f, 0, .125f, 0, .125f};
                else
                    weights[i].weights = {.5f, .25f, .125f, .125f};
                // The period does not divide the actor length. A global row
                // offset instead of an actor-local one changes the second card.
                if (i % (sharedFull ? 3u : 2u) == 1)
                    std::swap(weights[i].weights[0], weights[i].weights[3]);
            } else {
                weights[i].weights[0] = 1.f;
                weights[i].joints[0] = i >= split;
            }
        }
        for (unsigned i = 0; i < 2; ++i) {
            std::array<unsigned, 4> ids =
                i ? std::array{split, split + 1, split + 2, split + 3} : std::array{0u, 1u, split - 2, split - 1};
            if (repeated)
                ids = i ? std::array{split - 1, split, split + 1, posedVertexCount - 1} : std::array{0u, 1u, half - 2, half - 1};
            if (fixedRest) {
                ids = {0u, shortCast ? 1u : split - 1, shortCast ? half - 2 : split, half - 1};
                for (auto &id : ids)
                    id += i * half;
            }
            const auto first = unsigned(scene.indices.size());
            for (unsigned j = 0; j < 4; ++j) {
                auto &v = scene.vertices[4 + ids[j]];
                v = scene.vertices[j];
                v.position *= .5f;
            }
            for (unsigned j : {0u, 1u, 2u, 0u, 2u, 3u})
                scene.indices.push_back(4 + ids[j]);
            scene.nodes.push_back({"Joint"});
            scene.draws.push_back({2 + i, i, first, 6, {-2, .7f, 0}, {2, 1.6f, 0}});
        }
        scene.updateWorld();
        const auto tail = std::span(scene.vertices).subspan(4);
        const std::array<render::SkinActor, 2> actors{{
            {tail.first(weights.size()), weights, 2, 4},
            {tail.last(half), weights, 2, 4 + half},
        }};
        const auto cast = std::span(actors).first(repeated ? 2 : 1);
        using Skin = render::Skinning;
        if (direct)
            skin.emplace(scene, cast, fixedRest ? Skin::Rest::fixedScene : Skin::Rest::scene, Skin::Output::scene,
                         sharedFull ? Skin::Weights::shared : repeated ? Skin::Weights::compact : Skin::Weights::full);
        else
            skin.emplace(scene, cast);
        require(skin->borrowsRest() == direct, "Unexpected rest storage");
        require(skin->weightStride() == (direct ? stride : 64u) && skin->sharedWeights() == (direct && repeated),
                "Unexpected skin weight storage");
        expect("Fixed weight rows", skin->weightRows(), direct && repeated ? half : posedVertexCount);
        expect("Fixed rest mode", skin->fixedRest(), direct && fixedRest);
        expect("Fixed rest rows", skin->restRows(), direct && fixedRest ? half : posedVertexCount);
        scene.poser = &*skin;
        pose(false);
    }
    void pose(bool moved) {
        const float x = moved ? 1.25f : .65f;
        const std::array joints{glm::translate(glm::mat4(1), {-x, 1.15f, 0}), glm::translate(glm::mat4(1), {x, 1.15f, 0})};
        if (repeated) {
            for (unsigned i = 0; i < 2; ++i) {
                const std::array pair{joints[i], glm::translate(joints[i], {0, i ? .25f : -.25f, 0})};
                require(skin->setPalette(i, pair), "Invalid repeated test palette");
            }
        } else
            require(skin->setPalette(0, joints), "Invalid test palette");
    }
    void edit(gpu::Pipeline &p, bool dark) {
        for (unsigned i = 0; i < 4; ++i)
            scene.vertices[i].color = {dark ? .1f : 1.f, 1, dark ? .2f : 1.f, 1};
        const std::array vertices{Range{0, 4}}, draws{Range{0, 2}};
        const auto result = p.edit({.vertices = vertices, .draws = draws});
        require(!result.grew && result.uploaded == 4 * sizeof(render::Vertex), "Unexpected prefix edit");
    }
};

void removeLocal(Run &run, gpu::Pipeline &p) {
    require(!p.lost() && run.errors == 0, "Device failed before the controlled removal");
    run.removing = true;
    p.loseDevice();
    const auto loss = p.lost();
    require(loss && loss->adapter == run.adapter && loss->reason == "DXGI_ERROR_DEVICE_REMOVED" && loss->memory.empty(),
            "Unexpected removal reason");
    run.record << "{\"applicationRemoval\":" << loss->json() << "}" << std::endl;
    if (loss->located)
        require(!loss->finished.empty() && loss->running.empty() && loss->waiting.empty(),
                "Missing or unfinished pass at a completed capture");
    // Both paths must reject work on this device, with the original completed pass list.
    const auto refuses = [&](std::string_view event, const auto &operation) {
        try {
            operation();
        } catch (const gpu::DeviceLost &error) {
            run.record << "{" << quote(event) << ":" << error.report().json() << "}" << std::endl;
            expect(event, error.report().json(), loss->json());
            return;
        }
        throw std::runtime_error(std::string(event) + " missing after application removal");
    };
    refuses("editRefused", [&] { (void)p.edit({}); });
    refuses("drawRefused", [&] { (void)run.draw(p); });
    const auto after = p.lost();
    require(after.has_value(), "Lost device report missing after rejected operations");
    expect("Report after rejected operations", after->json(), loss->json());
}

using Frames = std::array<Pixels, 3>;

void sensitivity(const Frames &frames) {
    std::array<unsigned, 2> motion{}, edits{};
    for (unsigned i = 0; i < width * height; ++i) {
        const auto side = unsigned(i % width >= width / 2);
        // Red and blue pigments. In the top third both moving cards must
        // change. The static edit must remain visible in the lower two thirds.
        const auto channel = i * 4 + side * 2;
        if (i / width < height / 3)
            motion[side] += frames[0][channel] != frames[1][channel];
        else
            edits[side] += frames[1][channel] != frames[2][channel];
    }
    for (unsigned i = 0; i < 2; ++i)
        require(motion[i] > 100 && edits[i] > 100, "Control did not show both poses and the static edit");
}

using Effects = gpu::d3d12::EffectContext;
// Refuses a load without exhausting the machine, or stops after the first of the two that a cast takes.
struct UploadTrial : Effects {
    struct Refused {};
    struct Interrupted {};
    using Piece = gpu::rhi::Piece<UploadTrial>;
    struct Recorder : Effects::Recorder {
        using Effects::Recorder::Recorder;
        using Effects::Recorder::load;
        void load(UploadTrial &gpu, const Buffer &to, std::span<const Piece> pieces) { Effects::Recorder::load(gpu, to, same(pieces)); }
        void order(std::span<const gpu::rhi::Change<UploadTrial>> changes) {
            std::vector<gpu::rhi::Change<Effects>> all;
            for (const auto &change : changes)
                all.push_back({change.image, change.buffer, change.from, change.to, change.lent, change.level});
            Effects::Recorder::order(all);
        }
    };
    using Effects::Effects;
    bool refuse = false, interrupt = false;
    void load(Buffer &to, std::span<const Piece> pieces, const char *label) {
        if (refuse)
            throw Refused{};
        Effects::load(to, same(pieces), label);
        if (interrupt)
            throw Interrupted{};
    }
    static std::vector<gpu::rhi::Piece<Effects>> same(std::span<const Piece> pieces) {
        std::vector<gpu::rhi::Piece<Effects>> all;
        for (const auto &piece : pieces)
            all.push_back({piece.at, piece.bytes, piece.from, piece.size, piece.pack});
        return all;
    }
};

// Two seven-vertex actors share one set of rows. Exercise the deferred upload
// and its retries on the same hardware as the large, constructor-time upload.
void shortShared(Run &run, gpu::d3d12::Context &context, unsigned stride, bool fixedRest) {
    using namespace gpu::d3d12;
    Posed model(run.pack, true, stride, stride == 64, fixedRest, true);
    auto &skin = *model.skin;
    const auto bytes = skin.rest().size_bytes(), offset = skin.firstVertex() * sizeof(render::Vertex);
    const auto payload = skin.restRows() * sizeof(render::Vertex) + skin.weightRows() * stride;
    EffectContext effects(context, run.config.shaderDirectory);
    gpu::passes::deform::Skins<EffectContext> pass;
    pass.create(effects, skin, model.scene, 1, {.direct = true});
    require(!context.memory().bytes && pass.direct() && skin.weightRows() == 7, "Small skin must defer its shared upload");
    expect("Short skin reservation", pass.reserved(), payload);
    const auto target = context.buffer(offset + bytes, D3D12_RESOURCE_STATE_COMMON, D3D12_HEAP_TYPE_DEFAULT,
                                       L"Short skin target", D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
    const auto result = context.buffer(bytes, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_HEAP_TYPE_READBACK, L"Short skin readback");
    const EffectContext::Lent tail{{target, DXGI_FORMAT_UNKNOWN, offset}, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_UNORDERED_ACCESS};
    unsigned flight = 0;
    std::vector<render::Vertex> previous;
    const auto pose = [&](bool motion, bool abandon = false) {
        const auto allocator = context.allocator();
        const auto list = context.commandList(*allocator.Get());
        effects.begin(flight);
        const auto job = pass.profile(motion, UINT32_MAX);
        require(pass.prepare(effects, 0, {job, {}, false, false, bytes}, tail), "Missing short dispatch");
        effects.open();
        {
            EffectContext::Recorder recorder(*list.Get(), effects);
            pass.record(effects, recorder, tail);
        }
        if (abandon) {
            check(list->Close(), "Abandon unsubmitted skin copies");
            return;
        }
        transition(*list.Get(), *target.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE);
        list->CopyBufferRegion(result.Get(), 0, target.Get(), offset, bytes);
        const auto serial = context.submit(*list.Get());
        effects.submitted(serial), flight = (flight + 1) % EffectContext::flights;
        context.wait(serial);
        pass.committed();
        context.diagnostics();
        std::vector<float> rows(skin.joints() * render::Skinning::JOINT_FLOATS);
        std::vector<render::Vertex> expected(skin.vertices());
        skin.pack(rows);
        skin.reference(rows, {}, false, expected);
        const Mapping mapped(*result.Get(), {0, bytes});
        for (size_t i = 0; i < expected.size(); ++i) {
            render::Vertex got;
            std::memcpy(&got, mapped.data() + i * sizeof(got), sizeof(got));
            require(glm::length(got.position - expected[i].position) < 1e-5f, "Short skin position " + std::to_string(i));
            if (motion)
                require(glm::length(glm::vec3(got.color) - previous.at(i).position) < 1e-5f, "Short skin prior " + std::to_string(i));
        }
        previous = std::move(expected);
    };
    pose(false, true);
    pose(false);
    const auto moved = glm::translate(glm::mat4(1), {1.25f, 1.15f, 0});
    const std::array pair{moved, glm::translate(moved, {0, .25f, 0})};
    require(skin.setPalette(1, pair), "Move only the second actor");
    const auto rest = skin.rest().last(7);
    std::vector<render::Vertex> shape(rest.begin(), rest.end());
    const render::SkinRun changed{2, 1};
    if (fixedRest) {
        const auto layout = skin.layout();
        shape[2].position.y += .125f;
        try {
            (void)skin.reshape(1, shape, std::span(&changed, 1));
            throw std::runtime_error("Immutable shared rest accepted a reshape");
        } catch (const std::logic_error &) {
        }
        require(skin.layout() == layout && skin.borrowsRest() && skin.restRows() == 7, "Reshape changed immutable rest");
        pose(true); // Both current and prior positions must survive the refused edit.
        return;
    }
    pose(true); // Only the palette moves on this frame.
    for (unsigned i = 0; i < 2; ++i) {
        shape[2].position.y += .125f;
        require(skin.reshape(1, shape, std::span(&changed, 1)), "Reshape one repeated vertex");
        if (!i)
            pose(false, true);
        pose(false);
    }
}

void interruptedSetup(Run &run, const render::Skinning &skin, const render::Scene &scene) {
    gpu::d3d12::Context trial({.validate = true, .follow = true});
    require(trial.name == run.adapter, "Unexpected upload trial adapter");
    const auto start = trial.latest();
    {
        UploadTrial effects(trial, run.config.shaderDirectory);
        const auto make = [&] {
            gpu::passes::deform::Skins<UploadTrial> made;
            made.create(effects, skin, scene, 1, {.direct = true});
            expect("Fixed skin reservation", made.reserved(), skin.restRows() * sizeof(render::Vertex) + skin.weightRows() * skin.weightStride());
            require(trial.memory().bytes >= made.reserved(), "A cast that was loaded holds no memory");
        };
        effects.refuse = true;
        try {
            make();
            throw std::runtime_error("Missed controlled staging allocation failure");
        } catch (const UploadTrial::Refused &) {
        }
        require(!trial.memory().bytes && trial.latest() == start, "Failed allocation retained skin storage or submitted work");
        effects.refuse = false, effects.interrupt = true;
        try {
            make();
            throw std::runtime_error("Missed controlled copy interruption");
        } catch (const UploadTrial::Interrupted &) {
        }
        require(!trial.memory().bytes && trial.latest() == start + 1 && trial.finished(trial.latest()),
                "Interrupted upload retained resources or continued copying");
        effects.interrupt = false;
        make();
        require(trial.latest() == start + 3 && trial.finished(trial.latest()), "Retry did not complete both batches");
    }
    require(!trial.memory().bytes, "Retained storage after retry");
    const auto before = trial.latest();
    if (skin.sharedWeights())
        shortShared(run, trial, unsigned(skin.weightStride()), skin.fixedRest());
    const auto submitted = trial.latest() - before;
    expect("Short skin submissions", submitted, skin.fixedRest() ? 2u : skin.sharedWeights() ? 4u : 0u);
    require(!trial.memory().bytes, "Retained storage after short skin");
    run.record << "{\"simulatedStagingRefusals\":1,\"interruptedAfterBatch\":1,\"retryBatches\":2,\"shortSharedSubmissions\":"
               << submitted << (skin.fixedRest() ? ",\"reshapeRefused\":true" : "") << "}" << std::endl;
}

void recovery(Run &run, unsigned cycles, bool lose, unsigned stride, bool sharedFull, bool fixedRest) {
    Frames reference;
    Pixels temporal;
    Storage initial;
    for (const bool direct : {false, true}) {
        Posed model(run.pack, direct, stride, sharedFull, fixedRest);
        if (direct) {
            run.progress("upload faults", 0);
            interruptedSetup(run, *model.skin, model.scene);
            run.closed();
        }
        gpu::Quality quality{.shadowResolution = 256};
        quality.skinning = &*model.skin;
        for (unsigned i = 0; i <= (direct ? cycles : 0); ++i) {
            const std::string label = !direct ? "control" : !i ? "borrowed" : i == 1 ? "recovered" : "latest";
            run.progress(label, i);
            if (i) {
                // Refuse each reconstruction once. The original source and all
                // application edits must still work when the read succeeds.
                model.source->fail = true;
                try {
                    gpu::Pipeline failed(model.scene, run.config, quality);
                    throw std::runtime_error("Accepted missing image");
                } catch (const std::runtime_error &error) {
                    if (!std::string_view(error.what()).contains("Controlled image read failure"))
                        throw;
                }
                model.source->fail = false;
                expect("Reads after rejected setup", model.source->reads.load(), i * 4);
                run.record << "{\"readRefused\":\"setup\",\"fileReads\":" << model.source->reads.load() << "}" << std::endl;
                run.closed();
            }
            {
                const auto started = Clock::now();
                gpu::Pipeline p(model.scene, run.config, quality);
                run.ready(p, model.scene, started);
                require(p.directSkinning() == direct && model.skin->borrowsRest() == direct, "Wrong fixed skin path");
                if (direct) {
                    expect("Reads after setup", model.source->reads.load(), i * 4 + 1);
                    expect("Retained texture source after setup", model.scene.textures[0].source == model.source, true);
                    expect("Owned texture bytes after setup", model.scene.textures[0].bytes.size(), std::size_t(0));
                }
                const auto before = run.memory(p);
                require(before.contains("buffer/Skin rest vertices") && before.contains("buffer/Skin influences") &&
                            before.contains("buffer/Skin result") == !direct,
                        "Unexpected fixed skin allocation");
                const auto shot = [&](unsigned pose, std::string_view suffix) {
                    const auto ms = run.draw(p);
                    run.record << "{\"pose\":" << pose << ",\"submissionMs\":" << ms << "}\n";
                    auto pixels = run.image(p, label + "-" + std::string(suffix));
                    if (!direct)
                        reference[pose] = std::move(pixels);
                    else
                        same(pixels, reference[pose]);
                };
                if (i) {
                    shot(2, "first");
                    model.edit(p, false);
                    model.pose(false);
                }
                shot(0, "rest");
                if (direct) {
                    // Fail a replacement while the device is healthy. Capture the old picture before a successful retry.
                    const std::array images{0u};
                    const auto reserved = p.edit({}).reserved;
                    model.source->fail = true;
                    try {
                        (void)p.edit({.textures = images});
                        throw std::runtime_error("Accepted unreadable texture replacement");
                    } catch (const std::runtime_error &error) {
                        if (!std::string_view(error.what()).contains("Controlled image read failure"))
                            throw;
                    }
                    model.source->fail = false;
                    expect("Reads after rejected edit", model.source->reads.load(), i * 4 + 2);
                    require(!p.lost(), "Device lost after rejected texture edit");
                    run.record << "{\"readRefused\":\"edit\",\"fileReads\":" << model.source->reads.load() << "}" << std::endl;
                    shot(0, "rejected");
                    // The first successful replacement may grow the descriptor heap. The mesh buffers must stay put.
                    const auto retry = p.edit({.textures = images});
                    expect("Reads after texture retry", model.source->reads.load(), i * 4 + 3);
                    expect("Reserved mesh bytes after texture retry", retry.reserved, reserved);
                    require(retry.uploaded > 0, "Texture retry uploaded 0 bytes, expected a nonempty mip chain");
                    expect("Retained texture source after retry", model.scene.textures[0].source == model.source, true);
                    expect("Owned texture bytes after retry", model.scene.textures[0].bytes.size(), std::size_t(0));
                    run.record << "{\"textureRetryBytes\":" << retry.uploaded << ",\"fileReads\":" << model.source->reads.load()
                               << ",\"grew\":" << (retry.grew ? "true" : "false") << ",\"reservedBefore\":" << reserved
                               << ",\"reservedAfter\":" << retry.reserved << "}" << std::endl;
                    shot(0, "retried");
                    const std::array tail{Range{4, 1}};
                    try {
                        (void)p.edit({.vertices = tail});
                        throw std::runtime_error("Accepted CPU writes to the GPU skin destination");
                    } catch (const std::invalid_argument &) {
                    }
                }
                model.pose(true);
                shot(1, "moved");
                const auto storage = p.edit({});
                const auto skinBytes = std::uint64_t(model.skin->restRows() + (direct ? 0 : model.skin->vertices())) * 64u +
                                       model.skin->weightRows() * model.skin->weightStride();
                expect("Retiring bytes after capture", storage.retiring, std::uint64_t(0));
                expect("Fixed skin storage bytes", storage.skinning, skinBytes);
                run.record << "{\"skinBytes\":" << skinBytes << ",\"weightStride\":" << model.skin->weightStride()
                           << ",\"weightRows\":" << model.skin->weightRows() << ",\"vertices\":" << model.skin->vertices();
                if (fixedRest)
                    run.record << ",\"restRows\":" << model.skin->restRows();
                run.record << ",\"fileReads\":" << (direct ? model.source->reads.load() : 0) << "}\n";
                if (direct) {
                    if (i == 0)
                        initial = before;
                    else
                        require(before == initial, "Device recreation changed initial allocations");
                }
                (void)run.memory(p);
                run.history(p);
                auto accumulated = run.image(p, label + "-history");
                if (!direct)
                    temporal = std::move(accumulated);
                else
                    same(accumulated, temporal);
                model.edit(p, true);
                if (!direct) {
                    shot(2, "edited");
                    sensitivity(reference);
                } else if (i < cycles && lose) {
                    // There is an unsubmitted prefix edit but no GPU work in
                    // flight. No forced timeout, blocked queue or adapter reset.
                    removeLocal(run, p);
                }
            }
            run.closed();
        }
    }
}

// Repeat each card texel as a solid square to exercise multi-megabyte edits
// without installing another test asset.
Pixels expand(const Pixels &ink) {
    require(ink.size() == 4 * 4 * 4, "Expected a 4 by 4 card image");
    Pixels result(1024 * 1024 * 4);
    for (unsigned y = 0; y < 1024; ++y)
        for (unsigned x = 0; x < 1024; ++x)
            std::copy_n(ink.data() + 4 * (y / 256 * 4 + x / 256), 4, result.data() + 4 * (y * 1024 + x));
    return result;
}

// A fixed-size stream, independent of the skin's deformation tail. Move through
// twelve distinct page shapes for two slots and return to the original cards.
unsigned stress(Run &run, unsigned cycles, unsigned seconds) {
    using namespace assets;
    auto scene = loadScene(run.pack);
    const auto vertexCount = scene.vertices.size();
    const auto ink = scene.textures.at(0).bytes;
    auto &texture = scene.textures[0];
    texture.width = texture.height = 1024;
    texture.bytes = expand(ink);
    constexpr unsigned grid = 24, triangles = 12 * grid * grid;
    constexpr unsigned pageBytes = triangles * 3 * sizeof(render::Vertex);
    render::MeshStream stream(scene, {.capacity = 2, .triangles = triangles});
    Stream<render::Scene> loads;
    require(loads.threaded(), "Worker loads required");
    const auto started = Clock::now();
    gpu::Pipeline p(scene, run.config, {.shadowResolution = 256});
    run.ready(p, scene, started);
    (void)run.memory(p);
    require(!p.directSkinning() && p.editable(), "Expected an editable CPU stream");
    const auto warm = run.draw(p, &stream);
    const auto reference = run.image(p, "empty");
    const auto reserved = p.edit({}).reserved;
    Storage settled;
    Pixels active, edited, initial, publishedImage;
    const auto begin = Clock::now();
    run.record << "{\"firstSubmissionMs\":" << warm << ",\"reserved\":" << reserved << "}\n";
    unsigned cycle = 1;
    std::int64_t completedMs = 0;
    for (; cycle <= cycles || completedMs < 1000ll * seconds; ++cycle) {
        run.progress("stream", cycle);
        const auto start = Clock::now();
        const auto first = run.frame;
        const bool verify = cycle <= 2 || cycle % 60 == 0;
        const auto checkpoint = [&](std::string_view name, Pixels &control) {
            if (cycle == 1)
                control = run.image(p, name);
            else if (verify)
                same(run.image(p, std::string(name) + "-latest"), control);
        };
        double maxFrame = 0, maxEdit = 0, loadMs = 0;
        std::uint64_t peakRetiring = 0, uploaded = 0;
        std::size_t meshBytes = 0;
        const auto frame = [&](float offset = 0) { maxFrame = std::max(maxFrame, run.draw(p, &stream, offset)); };
        // Cancel a request, reject a truncated pack, supersede an obsolete
        // request, then publish only the latest valid data on the render thread.
        loads.submit(Source::file(run.pack), sceneDecoder());
        loads.cancel();
        require(loads.poll() == LoadStatus::cancelled && !loads.take(), "Abandoned load published");
        const auto wait = [&] {
            const auto began = Clock::now();
            const auto deadline = began + std::chrono::seconds(10);
            frame();
            while (true) {
                const auto status = loads.poll();
                if (status != LoadStatus::loading) {
                    loadMs += elapsed(began);
                    return status;
                }
                require(Clock::now() < deadline, "Timed out waiting for an asset");
                std::this_thread::yield();
            }
        };
        loads.submit(Source::memory(std::vector<std::byte>(5)), sceneDecoder());
        require(wait() == LoadStatus::failed && !loads.error().empty() && !loads.take(), "Invalid load published");
        const std::array invalid{Range{unsigned(scene.vertices.size()), 1}};
        try {
            (void)p.edit({.vertices = invalid});
            throw std::runtime_error("Accepted out-of-range edit");
        } catch (const std::invalid_argument &) {
        }
        frame();
        if (verify)
            same(run.image(p, cycle == 1 ? "rejected" : "rejected-latest"), reference);
        loads.submit(Source::memory(std::vector<std::byte>(5)), sceneDecoder());
        const auto last = loads.submit(Source::file(run.pack), sceneDecoder());
        require(wait() == LoadStatus::ready && loads.ticket() == last, "Wrong load completed");
        auto loaded = loads.take();
        require(loaded && loaded->textures.at(0).bytes == ink && loaded->vertices.size() == vertexCount, "Load did not recover");
        const auto edit = [&](bool replace) {
            const auto change = Clock::now();
            std::ranges::copy(loaded->vertices, scene.vertices.begin());
            auto &pixels = scene.textures.at(0).bytes;
            pixels = expand(loaded->textures[0].bytes);
            if (replace) {
                for (std::size_t i = 0; i < pixels.size(); i += 4)
                    pixels[i] = 32;
                for (unsigned i = 0; i < vertexCount; ++i)
                    scene.vertices[i].color.b = .1f;
            }
            const std::array vertices{Range{0, unsigned(vertexCount)}}, draws{Range{0, 2}};
            const std::array images{0u};
            const auto storage = p.edit({.vertices = vertices, .textures = images, .draws = draws});
            uploaded += storage.uploaded;
            maxEdit = std::max(maxEdit, elapsed(change));
            peakRetiring = std::max(peakRetiring, storage.retiring);
            require(storage.uploaded >= vertexCount * sizeof(render::Vertex) + pixels.size() && storage.reserved == reserved &&
                        storage.retiring <= 3 * pixels.size(),
                    "Edit cost or retirement mismatch");
        };
        edit(true);
        frame();
        checkpoint("edited", edited);
        if (cycle == 1) {
            const auto sample = [](const Pixels &pixels, unsigned x, unsigned channel) {
                return pixels[(width * height / 2 + x) * 4 + channel];
            };
            require(sample(edited, 266, 0) < sample(reference, 266, 0) && sample(edited, 374, 2) < sample(reference, 374, 2),
                    "Texture and vertex edits must darken different cards");
        }
        const auto add = [](render::MeshStream &pages, float x) {
            return pages.add(render::box(.5f, .9f, .6f, grid, grid, grid), {.name = "Stream", .base = {.1f, 1, .2f, 1}},
                             glm::translate(glm::mat4(1), {x, 0, 0}));
        };
        const auto left = add(stream, -1.9f), right = add(stream, 1.9f);
        try {
            (void)add(stream, 0);
            throw std::runtime_error("Accepted a third mesh");
        } catch (const std::length_error &) {
        }
        const auto published = stream.flush(2 * pageBytes);
        require(published.published == 2 && !published.pending && stream.live() == 2, "Initial stream publication");
        frame();
        checkpoint("before-replacement", initial);
        meshBytes += published.bytes;
        for (unsigned step = 0; step < 12; ++step) {
            const auto id = step % 2 ? left : right;
            const auto old = stream.draw(id);
            const auto stale = stream.request(id), fresh = stream.request(id);
            const auto next = render::box(.5f + .025f * float(step), .55f + .05f * float(step), .6f, grid, grid, grid);
            require(stream.complete(fresh, next) && !stream.complete(stale, next) && !stream.complete(fresh, next),
                    "Stale or duplicate mesh completion");
            const auto blocked = stream.flush(0);
            require(blocked.pending == 1 && !blocked.bytes && blocked.required && stream.draw(id) == old, "Zero budget published");
            for (unsigned block = 1; block <= 4; ++block) {
                constexpr unsigned slice = pageBytes / 4;
                const auto change = Clock::now();
                const auto update = stream.flush(slice);
                maxEdit = std::max(maxEdit, elapsed(change));
                meshBytes += update.bytes;
                require(update.bytes == slice && update.published == unsigned(block == 4) && stream.ready(id) &&
                            (stream.draw(id) == old) == (block < 4),
                        "Partial stream replaced a live mesh");
                frame(step ? .025f * float(int(step) - 6) : 0.f);
                if (verify && !step && block == 3)
                    same(run.image(p, cycle == 1 ? "pending" : "pending-latest"), initial);
                if (verify && !step && block == 4) {
                    checkpoint("published", publishedImage);
                    require(publishedImage != initial, "Completed replacement invisible");
                }
            }
        }
        require(meshBytes == 14 * pageBytes && stream.pending() == 0, "Stream byte count");
        // Return over three views. A full lap uses exactly 57 submissions, so
        // each frame slot faces the same worst-case staging size on every lap.
        frame(.1f);
        frame(.05f);
        frame();
        auto shown = run.image(p, cycle == 1 ? "active" : "active-latest");
        if (cycle == 1) {
            // Both side meshes must affect their own region, away from the
            // cards. An edit alone cannot satisfy this check.
            std::array<unsigned, 2> changes{};
            for (unsigned i = 0; i < width * height; ++i) {
                const auto x = i % width;
                if (x < width / 3 || x >= 2 * width / 3)
                    changes[x >= width / 2] += shown[4 * i + 1] != edited[4 * i + 1];
            }
            require(changes[0] > 100 && changes[1] > 100, "Missing streamed mesh");
            active = std::move(shown);
        } else
            same(shown, active);
        const auto expired = stream.request(right);
        stream.remove(left);
        stream.remove(right);
        const auto again = add(stream, 0);
        require(!stream.complete(expired, render::box()) && !stream.alive(right), "Stale handle survived eviction");
        stream.remove(again);
        require(!stream.flush(0).pending && !stream.live(), "Unpublished mesh leaked after removal");
        edit(false);
        frame();
        same(run.image(p, cycle == 1 ? "return" : "return-latest"), reference);
        const auto idle = p.edit({});
        require(!idle.retiring && !idle.uploaded && idle.reserved == reserved, "Storage not retired at the completed return");
        const auto now = run.memory(p, verify);
        if (cycle == 1)
            settled = now;
        else if (now != settled) {
            (void)run.memory(p);
            throw std::runtime_error("Live allocations changed on return");
        }
        require(run.frame - first == 57, "Unexpected replay length");
        completedMs = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - begin).count();
        run.record << "{\"cycle\":" << cycle << ",\"frames\":" << run.frame - first << ",\"meshBytes\":" << meshBytes
                   << ",\"retiring\":" << idle.retiring << ",\"reserved\":" << idle.reserved
                   << ",\"editBytes\":" << uploaded << ",\"loadWaitMs\":" << loadMs << ",\"peakRetiring\":" << peakRetiring
                   << ",\"maxEditMs\":" << maxEdit << ",\"maxSubmissionMs\":" << maxFrame << ",\"cycleMs\":" << elapsed(start)
                   << ",\"elapsedMs\":" << completedMs << "}" << std::endl;
    }
    (void)run.memory(p);
    return cycle - 1;
}
} // namespace

int main(int argc, char **argv) try {
    require(argc == 5 || argc == 7 || argc == 8 || argc == 9,
            "Usage: raysynapse-hardware-recovery ADAPTER NEW_DIRECTORY (--recreate|--lose-device|--stress) CYCLES "
            "[--seconds N|--weight-stride 32|48|64 [--shared-full [--fixed-rest]]]");
    const std::string action = argv[3];
    require(action == "--recreate" || action == "--lose-device" || action == "--stress", "Unknown hardware check");
    const bool streaming = action == "--stress";
    require(argc == 5 || std::string_view(argv[5]) == (streaming ? "--seconds" : "--weight-stride"), "Wrong option for mode");
    const unsigned cycles = number(argv[4], 2), seconds = streaming && argc == 7 ? number(argv[6], 1) : 0;
    const unsigned stride = !streaming && argc >= 7 ? number(argv[6], 1) : 64;
    require(stride == 32 || stride == 48 || stride == 64, "Expected 32, 48 or 64 bytes per skin weight row");
    const bool sharedFull = argc >= 8, fixedRest = argc == 9;
    require(!sharedFull || (!streaming && stride == 64 && std::string_view(argv[7]) == "--shared-full"),
            "Expected --shared-full only after --weight-stride 64");
    require(!fixedRest || std::string_view(argv[8]) == "--fixed-rest", "Expected --fixed-rest after --shared-full");
    check(CoInitializeEx(nullptr, COINIT_MULTITHREADED), "Initialize COM");
    struct Cleanup {
        ~Cleanup() { CoUninitialize(); }
    } cleanup;
    Run run(fs::canonical(argv[0]), argv[1], argv[2], action, cycles, seconds, sharedFull, fixedRest);
    try {
        unsigned done = cycles;
        if (action == "--stress") {
            done = stress(run, cycles, seconds);
            run.closed();
        } else {
            recovery(run, cycles, action == "--lose-device", stride, sharedFull, fixedRest);
        }
        run.progress("passed", done);
    } catch (const std::exception &e) {
        run.record << "{\"failure\":" << quote(e.what()) << ",\"frame\":" << run.frame << ",\"log\":" << run.messages.json() << "}"
                   << std::endl;
        throw;
    }
    return 0;
} catch (const std::exception &e) {
    std::cerr << "Hardware check failed: " << e.what() << '\n';
    return 1;
}
