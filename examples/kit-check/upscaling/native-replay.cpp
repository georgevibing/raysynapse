// Isolated replay of the shared upscaler on D3D12. No Pipeline, scene bridge or window.
#include "native-replay-protocol.hpp"
#include "../../../raysynapse/device/d3d12/effects.hpp"
#include "../../../raysynapse/device/passes/fsr31.hpp"
#include <algorithm>
#include <atomic>
#include <bit>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <mutex>
#include <regex>
#include <thread>

namespace {
namespace fs = std::filesystem;
namespace gpu = raysynapse::gpu::d3d12;
namespace fsr = raysynapse::gpu::passes::reconstruction;
using Effects = gpu::EffectContext;
using Programs = fsr::Programs<Effects>;
using namespace native_replay;
constexpr std::uint64_t memoryLimit = 512ull << 20;
struct Options { fs::path input, output, shaders; std::string sequence; bool software = false, debug = false; };
bool within(const fs::path& child, const fs::path& parent) {
    auto at = child.begin();
    for (const auto& part : parent) {
        if (at == child.end() || _wcsicmp(at->c_str(), part.c_str()) != 0) return false;
        ++at;
    }
    return true;
}
void ordinary(const fs::path& path) {
    const auto flags = GetFileAttributesW(path.c_str());
    require(flags != INVALID_FILE_ATTRIBUTES && !(flags & FILE_ATTRIBUTE_REPARSE_POINT), "missing or redirected path: " + path.string());
}
Options arguments(int argc, wchar_t** argv) {
    Options out;
    for (int i = 1; i < argc; ++i) {
        const std::wstring name = argv[i];
        if (name == L"--software") { out.software = true; continue; }
        if (name == L"--debug") { out.debug = true; continue; }
        require(i + 1 < argc, "option needs a value");
        const fs::path value = argv[++i];
        if (name == L"--input") out.input = value;
        else if (name == L"--output") out.output = value;
        else if (name == L"--shaders") out.shaders = value;
        else if (name == L"--sequence") out.sequence = value.string();
        else require(false, "unknown option: " + fs::path(name).string());
    }
    require(!out.input.empty() && !out.output.empty() && !out.shaders.empty(),
            "supply --input folder --output new/folder --shaders folder [--sequence name] [--software] [--debug]");
    ordinary(out.input); ordinary(out.shaders);
    out.input = fs::canonical(out.input); out.shaders = fs::canonical(out.shaders);
    out.output = fs::weakly_canonical(fs::absolute(out.output));
    require(!within(out.input, out.output) && !within(out.output, out.input), "input and output folders overlap");
    if (fs::exists(out.output)) ordinary(out.output);
    return out;
}
std::vector<std::byte> read(const fs::path& path, std::uint64_t limit = memoryLimit) {
    ordinary(path);
    require(fs::is_regular_file(path), "not a file: " + path.string());
    const auto length = fs::file_size(path);
    require(length <= limit, "file exceeds byte limit: " + path.string());
    std::vector<std::byte> result(static_cast<std::size_t>(length));
    std::ifstream file(path, std::ios::binary);
    require(bool(file.read(reinterpret_cast<char*>(result.data()), std::streamsize(result.size()))), "cannot read " + path.string());
    return result;
}
void write(const fs::path& path, std::span<const std::byte> bytes) {
    require(!fs::exists(path), "output already exists: " + path.string());
    fs::create_directories(path.parent_path());
    std::ofstream file(path, std::ios::binary);
    require(bool(file.write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size()))), "cannot write " + path.string());
}
void text(const fs::path& path, const std::string& value) { write(path, std::as_bytes(std::span(value))); }
std::string jsonText(const std::string& value) {
    std::string result; raysynapse::render::detail::appendQuoted(result, value); return result;
}
struct Sequence { std::string name; std::vector<fs::path> frames; };
std::vector<Sequence> sequences(const Options& options) {
    std::vector<Sequence> result;
    for (const auto& entry : fs::directory_iterator(options.input)) {
        if (!entry.is_directory()) continue;
        const auto name = entry.path().filename().string();
        if (!options.sequence.empty() && name != options.sequence) continue;
        ordinary(entry.path());
        require(std::regex_match(name, std::regex("[a-z][a-z0-9-]{0,79}")), "invalid sequence name");
        Sequence next{name, {}};
        for (const auto& file : fs::directory_iterator(entry.path())) {
            if (file.path().extension() != L".rsup") continue;
            ordinary(file.path());
            require(file.is_regular_file() && std::regex_match(file.path().stem().string(), std::regex("[0-9]{4}")), "frames need four-digit names");
            next.frames.push_back(file.path());
        }
        if (next.frames.empty()) continue;
        std::sort(next.frames.begin(), next.frames.end());
        require(next.frames.size() <= 240, "sequence exceeds 240 frames");
        for (std::size_t i = 0; i != next.frames.size(); ++i)
            require(std::stoul(next.frames[i].stem().string()) == i + 1, "frames must be contiguous from 0001: " + name);
        require(!fs::exists(options.output / name), "sequence output already exists: " + name);
        result.push_back(std::move(next));
    }
    std::sort(result.begin(), result.end(), [](const auto& a, const auto& b) { return a.name < b.name; });
    require(!result.empty(), "no recorded sequences matched");
    return result;
}
// Also bounds driver calls and Context::wait, which itself deliberately has no timeout.
class Watchdog {
    std::mutex mutex;
    std::condition_variable cv;
    bool done = false;
    std::thread thread;
  public:
    Watchdog() : thread([this] {
        std::unique_lock lock(mutex);
        if (!cv.wait_for(lock, std::chrono::seconds(540), [this] { return done; }))
            TerminateProcess(GetCurrentProcess(), 124);
    }) {}
    ~Watchdog() { { std::lock_guard lock(mutex); done = true; } cv.notify_all(); thread.join(); }
};
struct Image {
    gpu::Resource resource;
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT layout{};
    unsigned rowBytes = 0, rows = 0;
};
class Replay {
    gpu::Context& context;
    Effects& effects;
    const Programs& programs;
    fsr::View<Effects> view;
    std::array<Image, 6> inputs; // Exposed color, device depth, UV motion, masks, result, exposure.
    gpu::Resource upload, readback;
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT outputLayout{};
    UINT64 outputBytes = 0, submission = 0;
    gpu::ComPtr<ID3D12CommandAllocator> allocator;
    gpu::ComPtr<gpu::List> list;
    sr::Extent output;
    std::uint64_t residentBytes = 0;
    Effects::Lent lent(unsigned index, D3D12_RESOURCE_STATES use = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE) const {
        return {{inputs[index].resource}, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, use};
    }
    void image(unsigned index, sr::Extent size, DXGI_FORMAT format, unsigned bytes, UINT64& uploadBytes, bool result = false) {
        auto& next = inputs[index]; next.rowBytes = size.width * bytes; next.rows = size.height;
        const auto desc = gpu::imageDesc(size.width, size.height, format,
            result ? D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS : D3D12_RESOURCE_FLAG_NONE);
        next.resource = context.create(desc, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_HEAP_TYPE_DEFAULT, L"Replay input/output");
        if (result) {
            context.gpu->GetCopyableFootprints(&desc, 0, 1, 0, &outputLayout, nullptr, nullptr, &outputBytes);
        } else {
            uploadBytes = (uploadBytes + D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT - 1) & ~UINT64(D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT - 1);
            context.gpu->GetCopyableFootprints(&desc, 0, 1, uploadBytes, &next.layout, nullptr, nullptr, nullptr);
            uploadBytes = next.layout.Offset + UINT64(next.layout.Footprint.RowPitch) * next.rows;
        }
    }
  public:
    Replay(gpu::Context& device, Effects& owner, const Programs& shared, const RecordedFrame& frame)
        : context(device), effects(owner), programs(shared), output(frame.outputSize) {
        effects.begin(0); // Lets go of the sequence before.
        UINT64 bytes = 0;
        image(0, frame.renderSize, DXGI_FORMAT_R16G16B16A16_FLOAT, 8, bytes);
        image(1, frame.sceneSize, DXGI_FORMAT_R32_FLOAT, 4, bytes);
        image(2, frame.sceneSize, DXGI_FORMAT_R16G16B16A16_FLOAT, 8, bytes);
        image(3, frame.sceneSize, DXGI_FORMAT_R8G8_UNORM, 2, bytes);
        image(4, frame.outputSize, DXGI_FORMAT_R16G16B16A16_FLOAT, 8, bytes, true);
        image(5, {1, 1}, DXGI_FORMAT_R32_FLOAT, 4, bytes);
        upload = context.buffer(bytes, D3D12_RESOURCE_STATE_GENERIC_READ, D3D12_HEAP_TYPE_UPLOAD, L"Replay upload");
        readback = context.buffer(outputBytes, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_HEAP_TYPE_READBACK, L"Replay readback");
        const auto borrowed = context.memory().bytes;
        require(borrowed < memoryLimit, "512 MiB input allocation limit");
        require(view.prepare(effects, programs, frame.renderSize, frame.outputSize) == raysynapse::gpu::rhi::Fit::yes, "FSR memory refused");
        view.accept(effects);
        allocator = context.allocator(); list = context.commandList(*allocator.Get());
        gpu::check(list->Close(), "Close initial replay list");
        require(context.memory().bytes <= memoryLimit, "512 MiB committed allocation limit");
    }
    ~Replay() { try { context.drain(); view.release(effects); } catch (...) {} }
    std::vector<std::uint16_t> run(const RecordedFrame& frame, unsigned flight) {
        // Every frame completes before these reusable upload/readback allocations are reused.
        if (submission) context.wait(submission);
        gpu::check(allocator->Reset(), "Reset replay allocator");
        gpu::check(list->Reset(allocator.Get(), nullptr), "Reset replay list");
        const std::array<std::span<const std::byte>, 6> planes{
            std::as_bytes(std::span(frame.color)), std::as_bytes(std::span(frame.depth)),
            std::as_bytes(std::span(frame.motion)), std::as_bytes(std::span(frame.masks)), {},
            std::as_bytes(std::span(&frame.exposure, 1))};
        {
            const gpu::Mapping mapped(*upload.Get());
            for (unsigned i = 0; i != inputs.size(); ++i) {
                if (i == 4) continue;
                const auto& input = inputs[i];
                require(planes[i].size() == std::size_t(input.rowBytes) * input.rows, "upload plane length");
                for (unsigned y = 0; y != input.rows; ++y)
                    std::memcpy(mapped.data() + input.layout.Offset + UINT64(y) * input.layout.Footprint.RowPitch,
                                planes[i].data() + std::size_t(y) * input.rowBytes, input.rowBytes);
            }
        }
        for (unsigned i = 0; i != inputs.size(); ++i) {
            if (i == 4) continue;
            const auto& input = inputs[i];
            gpu::transition(*list.Get(), *input.resource.Get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_DEST);
            D3D12_TEXTURE_COPY_LOCATION from{}, to{};
            from.pResource = upload.Get(); from.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; from.PlacedFootprint = input.layout;
            to.pResource = input.resource.Get(); to.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            list->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
            gpu::transition(*list.Get(), *input.resource.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        }
        auto& result = *inputs[4].resource.Get();
        effects.begin(flight % Effects::flights);
        effects.open();
        std::uint64_t ticket = 0;
        try {
            Effects::Recorder recorder(*list.Get(), effects);
            const auto color = lent(0), depth = lent(1), motion = lent(2), masks = lent(3), exposure = lent(5);
            const auto sharp = lent(4, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            ticket = view.record(effects, recorder, programs, {color, depth, motion, masks, sharp, frame.sceneSize, &exposure}, constants(frame));
            gpu::transition(*list.Get(), result, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_SOURCE);
            D3D12_TEXTURE_COPY_LOCATION from{}, to{};
            from.pResource = &result; from.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            to.pResource = readback.Get(); to.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; to.PlacedFootprint = outputLayout;
            list->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
            gpu::transition(*list.Get(), result, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
            submission = context.submit(*list.Get());
        } catch (...) {
            try { context.drain(); } catch (...) {}
            (void)view.discarded(ticket); throw;
        }
        effects.submitted(submission);
        require(view.submitted(ticket), "stale submitted ticket");
        context.wait(submission); context.diagnostics();
        // The first frame stages an exposure of its own.
        if (!residentBytes) residentBytes = context.memory().bytes;
        require(context.memory().bytes == residentBytes && residentBytes <= memoryLimit, "steady replay changed committed allocation bytes");
        std::vector<std::uint16_t> pixels(std::size_t(output.width) * output.height * 4);
        const gpu::Mapping mapped(*readback.Get(), {0, SIZE_T(outputBytes)});
        for (unsigned y = 0; y != output.height; ++y)
            std::memcpy(pixels.data() + std::size_t(y) * output.width * 4,
                        mapped.data() + outputLayout.Offset + UINT64(y) * outputLayout.Footprint.RowPitch, std::size_t(output.width) * 8);
        validateResult(pixels, output);
        return pixels;
    }
};
std::string identity(gpu::Context& context) {
    DXGI_ADAPTER_DESC1 desc{};
    gpu::check(context.adapter->GetDesc1(&desc), "Replay adapter identity");
    return "{\"vendorId\":" + std::to_string(desc.VendorId) + ",\"deviceId\":" + std::to_string(desc.DeviceId) +
        ",\"subSysId\":" + std::to_string(desc.SubSysId) + ",\"revision\":" + std::to_string(desc.Revision) +
        ",\"luid\":{\"low\":" + std::to_string(desc.AdapterLuid.LowPart) + ",\"high\":" + std::to_string(desc.AdapterLuid.HighPart) + "}}";
}
int run(int argc, wchar_t** argv) {
    static_assert(std::endian::native == std::endian::little);
    const auto options = arguments(argc, argv);
    const auto selected = sequences(options);
    Watchdog watchdog;
    std::atomic<unsigned> messages = 0;
    raysynapse::render::Log log;
    log.pass([&](const raysynapse::render::LogLine& line) {
        if (line.topic == "gpu" && line.text.starts_with("D3D12 [")) ++messages;
        std::cerr << line.text << '\n';
    });
    log.start();
    gpu::Context context({.validate = options.debug, .software = options.software, .follow = true});
    std::cout << "ADAPTER " << context.name << " API Direct3D12\n";
    Effects effects(context, options.shaders);
    Programs programs;
    programs.create(effects, raysynapse::gpu::UpscaleFormatTier::narrow);
    require(programs.state(effects) == raysynapse::gpu::rhi::Compiled::ready, "FSR programs: " + programs.fault(effects));
    context.diagnostics(); require(messages == 0, "debug layer emitted messages during preparation");
    for (const auto& sequence : selected) {
        const auto began = std::chrono::steady_clock::now();
        SequenceContract contract;
        std::unique_ptr<Replay> replay;
        const auto destination = options.output / sequence.name;
        for (unsigned index = 0; index != sequence.frames.size(); ++index) {
            const auto& path = sequence.frames[index]; const auto stem = path.stem().string();
            const auto bytes = read(path);
            const auto frame = upscale_reference::decodeRecorded(bytes); contract.accept(frame);
            const auto exact = read(path.parent_path() / (stem + ".reference.rgb32f"));
            require(exact.size() == std::size_t(frame.outputSize.width) * frame.outputSize.height * 12, "reference.rgb32f dimensions");
            if (!replay) replay = std::make_unique<Replay>(context, effects, programs, frame);
            const auto output = replay->run(frame, index);
            require(messages == 0, "debug layer emitted messages during replay");
            write(destination / (stem + ".rsup"), bytes);
            write(destination / (stem + ".reference.rgb32f"), exact);
            write(destination / (stem + ".rgba16f"), std::as_bytes(std::span(output)));
            std::cout << "CHECK PASS: " << sequence.name << '/' << stem << '\n';
        }
        const auto memory = context.memory(); replay.reset();
        context.diagnostics(); require(messages == 0, "debug layer emitted messages during release");
        const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count();
        text(destination / "native.json", "{\"schema\":1,\"backend\":\"Direct3D12\",\"provider\":\"FSR 3.1.6 FP32\",\"tier\":\"narrow\",\"adapter\":" + jsonText(context.name) +
            ",\"adapterIdentity\":" + identity(context) + ",\"softwareAdapter\":" + (options.software ? "true" : "false") +
            ",\"debug\":" + (options.debug ? "true" : "false") + ",\"debugMessages\":0,\"complete\":true,\"frames\":" + std::to_string(sequence.frames.size()) +
            ",\"seconds\":" + std::to_string(seconds) + ",\"memory\":" + memory.json() + "}\n");
        std::cout << "SEQUENCE " << sequence.name << " frames=" << sequence.frames.size() << " seconds=" << seconds << '\n';
    }
    return 0;
}
LONG WINAPI crashed(EXCEPTION_POINTERS* now) {
    static LONG once = 0; if (InterlockedExchange(&once, 1)) return EXCEPTION_EXECUTE_HANDLER;
    const auto& record = *now->ExceptionRecord; auto context = *now->ContextRecord;
    std::fprintf(stderr, "CRASH code=%08lx", record.ExceptionCode);
    if (record.ExceptionCode == EXCEPTION_ACCESS_VIOLATION && record.NumberParameters > 1)
        std::fprintf(stderr, " %s %p", record.ExceptionInformation[0] ? "writes" : "reads", reinterpret_cast<void*>(record.ExceptionInformation[1]));
    std::fputc('\n', stderr);
    for (unsigned depth = 0; depth < 24 && context.Rip; ++depth) {
        HMODULE module = nullptr; wchar_t path[MAX_PATH] = L"program made at run time";
        if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCWSTR>(context.Rip), &module))
            GetModuleFileNameW(module, path, MAX_PATH);
        std::fprintf(stderr, "  %ls + %llx\n", path, static_cast<unsigned long long>(context.Rip - reinterpret_cast<DWORD64>(module)));
        DWORD64 base = 0, frame = 0; void* data = nullptr;
        const auto* entry = RtlLookupFunctionEntry(context.Rip, &base, nullptr);
        if (!entry) break;
        RtlVirtualUnwind(UNW_FLAG_NHANDLER, base, context.Rip, const_cast<PRUNTIME_FUNCTION>(entry), &context, &data, &frame, nullptr);
    }
    std::fflush(stderr); return EXCEPTION_EXECUTE_HANDLER;
}
} // namespace
int wmain(int argc, wchar_t** argv) {
    std::cout << std::unitbuf;
    SetUnhandledExceptionFilter(crashed);
    try { return run(argc, argv); }
    catch (const std::exception& error) { std::cerr << "CHECK FAIL: " << error.what() << '\n'; return 1; }
}
