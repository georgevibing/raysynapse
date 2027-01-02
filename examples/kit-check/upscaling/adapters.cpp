// Bounded Windows replay of recorded input through the production adapters.
// The reference host owns the codec and oracle. This host never loads vendor
// entry points directly, downloads a runtime, or changes the caller's DLLs.
#include "host.hpp"
#include "recorded.hpp"
#include "raysynapse/device/d3d12/upscale/amd.hpp"
#include "raysynapse/device/d3d12/upscale/dlss.hpp"
#include <psapi.h>
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cctype>
#include <condition_variable>
#include <cstring>
#include <iostream>
#include <limits>
#include <memory>
#include <regex>
#include <sstream>
#include <stdexcept>
#include <thread>

namespace upscale_reference {
namespace fs = std::filesystem;
namespace vendor = raysynapse::gpu::d3d12::upscale::vendor;
namespace {
constexpr std::uint64_t inputLimit = 64ull * 1024 * 1024;
constexpr std::uint64_t privateCommitLimit = 448ull * 1024 * 1024;
constexpr std::uint64_t combinedLimit = 960ull * 1024 * 1024;
constexpr std::uint64_t outputLimit = 2ull * 1024 * 1024 * 1024;
constexpr vendor::View view = 1;
void require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}
std::string jsonString(std::string_view value) {
    std::string result = "\""; constexpr char hex[] = "0123456789abcdef";
    for (unsigned char c : value) {
        if (c == '"' || c == '\\') { result += '\\'; result += static_cast<char>(c); }
        else if (c < 32) { result += "\\u00"; result += hex[c >> 4]; result += hex[c & 15]; }
        else result += static_cast<char>(c);
    }
    return result + '"';
}
std::string textFile(const fs::path& path, std::uint64_t limit = 64 * 1024) {
    const auto bytes = readBytes(path, limit);
    return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
}
void writeText(const fs::path& path, const std::string& text) {
    writeBytes(path, std::as_bytes(std::span(text.data(), text.size())));
}
// reference.cpp emits unique string keys for these provenance fields. Decode
// its JSON string escapes; do not infer provider identity from an output path.
std::string referenceString(const std::string& text, std::string_view key) {
    const auto token = jsonString(key);
    auto at = text.find(token);
    require(at != std::string::npos && text.find(token, at + token.size()) == std::string::npos,
            "reference.json has a missing or ambiguous field: " + std::string(key));
    at += token.size();
    const auto whitespace = [&] { while (at < text.size() && std::isspace(static_cast<unsigned char>(text[at]))) ++at; };
    whitespace(); require(at < text.size() && text[at++] == ':', "invalid reference.json field");
    whitespace(); require(at < text.size() && text[at++] == '"', "reference.json field must be a string");
    std::string result;
    while (at < text.size()) {
        const char c = text[at++];
        if (c == '"') return result;
        require(static_cast<unsigned char>(c) >= 32, "invalid JSON string");
        if (c != '\\') { result += c; continue; }
        require(at < text.size(), "truncated JSON escape");
        const char e = text[at++];
        if (e == '"' || e == '\\' || e == '/') result += e;
        else if (e == 'b') result += '\b';
        else if (e == 'f') result += '\f';
        else if (e == 'n') result += '\n';
        else if (e == 'r') result += '\r';
        else if (e == 't') result += '\t';
        else if (e == 'u') {
            require(at + 4 <= text.size() && text.substr(at, 2) == "00", "unsupported JSON Unicode escape");
            const auto digits = text.substr(at + 2, 2);
            require(digits.find_first_not_of("0123456789abcdefABCDEF") == std::string::npos, "invalid JSON escape");
            result += static_cast<char>(std::stoul(digits, nullptr, 16)); at += 4;
        } else throw std::runtime_error("invalid JSON escape");
    }
    throw std::runtime_error("unterminated reference.json string");
}
bool within(const fs::path& child, const fs::path& parent) {
    auto item = child.begin();
    for (auto part = parent.begin(); part != parent.end(); ++part, ++item)
        if (item == child.end() || _wcsicmp(item->c_str(), part->c_str()) != 0) return false;
    return true;
}
struct Options {
    std::string vendorName, sequence, expectedVersion, camera, projectId, engineVersion = "0.1.0", refusal;
    vendor::Mode mode = vendor::Mode::quality;
    std::string modeName = "quality";
    fs::path input, output, dlls, lock, reference;
};
Options arguments(int argc, wchar_t** argv) {
    Options result;
    for (int i = 1; i < argc; i += 2) {
        require(i + 1 < argc, "each option needs a value");
        const std::wstring name = argv[i]; const fs::path value = argv[i + 1];
        if (name == L"--vendor") result.vendorName = value.string();
        else if (name == L"--input") result.input = value;
        else if (name == L"--output") result.output = value;
        else if (name == L"--dll-dir") result.dlls = value;
        else if (name == L"--lock") result.lock = value;
        else if (name == L"--reference") result.reference = value;
        else if (name == L"--sequence") result.sequence = value.string();
        else if (name == L"--expected-version") result.expectedVersion = value.string();
        else if (name == L"--camera") result.camera = value.string();
        else if (name == L"--project-id") result.projectId = value.string();
        else if (name == L"--engine-version") result.engineVersion = value.string();
        else if (name == L"--expect-refusal") result.refusal = value.string();
        else if (name == L"--quality") {
            result.modeName = value.string();
            if (result.modeName == "native") result.mode = vendor::Mode::native;
            else if (result.modeName == "quality") result.mode = vendor::Mode::quality;
            else if (result.modeName == "balanced") result.mode = vendor::Mode::balanced;
            else if (result.modeName == "performance") result.mode = vendor::Mode::performance;
            else if (result.modeName == "ultra-performance") result.mode = vendor::Mode::ultraPerformance;
            else throw std::runtime_error("unknown --quality");
        } else throw std::runtime_error("unknown option: " + fs::path(name).string());
    }
    require(result.vendorName == "amd" || result.vendorName == "dlss", "--vendor must be amd or dlss");
    require(!result.input.empty() && !result.output.empty() && !result.dlls.empty() && !result.lock.empty(),
            "supply --input --output --dll-dir --lock");
    require(!result.sequence.empty() && result.sequence != "." && result.sequence != ".." &&
            result.sequence.find_first_of("/\\:") == std::string::npos, "supply one --sequence name");
    require(!result.expectedVersion.empty(), "supply --expected-version (AMD exact 3.1 patch; DLSS exact four-part file version)");
    require(result.refusal.empty() || result.refusal == "wrong-hash" || result.refusal == "wrong-signer" ||
            result.refusal == "extra-dll" || result.refusal == "beside-exe", "unknown --expect-refusal");
    if (result.vendorName == "amd")
        require(std::regex_match(result.expectedVersion, std::regex(R"(3\.1\.[0-9]+)")), "AMD --expected-version must be an exact 3.1 patch");
    if (result.vendorName == "amd" || !result.refusal.empty())
        require(!result.reference.empty(), "AMD parity and refusal checks need --reference from the signed reference host");
    if (result.vendorName == "dlss" && result.refusal.empty()) {
        require(result.camera == "stationary", "projectionUnsupported: recorded v1 has no view/eye matrices; DLSS requires explicit --camera stationary for a stationary-camera fixture");
        require(!result.projectId.empty(), "DLSS requires the caller's --project-id UUID");
    }
    result.input = fs::canonical(result.input);
    result.output = fs::weakly_canonical(fs::absolute(result.output));
    // Keep the lexical runtime ancestry: RuntimeLease itself rejects reparse
    // points. canonical() here would erase the evidence it is meant to check.
    result.dlls = fs::absolute(result.dlls).lexically_normal();
    require(!within(result.input, result.output) && !within(result.output, result.input), "input and output folders overlap");
    require(!within(result.output, result.dlls) && !within(result.dlls, result.output), "runtime and output folders overlap");
    if (!result.reference.empty()) {
        result.reference = fs::canonical(result.reference);
        require(!within(result.output, result.reference) && !within(result.reference, result.output), "reference and output folders overlap");
    }
    require(!fs::exists(result.output / result.sequence) && !fs::exists(result.output / "adapter.json"), "output already contains a run; choose a fresh output folder");
    return result;
}
vendor::Runtime readLock(const fs::path& directory, const fs::path& path) {
    vendor::Runtime result; result.directory = directory;
    std::istringstream input(textFile(path)); std::string line;
    while (std::getline(input, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line.front() == '#') continue;
        std::array<std::string, 4> fields; std::size_t start = 0;
        for (std::size_t i = 0; i < fields.size(); ++i) {
            const auto end = line.find('\t', start);
            require((i == 3) == (end == std::string::npos), "runtime lock needs four TAB-separated fields: filename signer version SHA256");
            fields[i] = line.substr(start, end == std::string::npos ? end : end - start);
            require(!fields[i].empty(), "runtime lock field is empty"); start = end + 1;
        }
        require(result.files.size() < 4, "runtime lock has too many files");
        result.files.push_back({fields[0], fields[1], fields[2], fields[3]});
    }
    require(!result.files.empty(), "runtime lock is empty");
    return result;
}
std::string lockText(const vendor::Runtime& runtime) {
    auto files = runtime.files;
    std::sort(files.begin(), files.end(), [](const auto& a, const auto& b) { return a.name < b.name; });
    std::string result;
    for (const auto& f : files) {
        auto hash = f.sha256;
        std::transform(hash.begin(), hash.end(), hash.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        result += f.name + '\t' + f.signer + '\t' + f.version + '\t' + hash + '\n';
    }
    return result;
}
std::vector<fs::path> frames(const Options& options) {
    std::vector<fs::path> result;
    for (const auto& entry : fs::directory_iterator(options.input / options.sequence)) {
        if (entry.path().extension() != L".rsup") continue;
        require(entry.is_regular_file() && std::regex_match(entry.path().stem().string(), std::regex("[0-9]{4}")), "frames must be named 0001.rsup through 0240.rsup");
        result.push_back(entry.path());
    }
    require(!result.empty() && result.size() <= 240, "one sequence must contain 1..240 frames");
    std::sort(result.begin(), result.end());
    for (std::size_t i = 0; i < result.size(); ++i)
        require(std::stoul(result[i].stem().string()) == i + 1, "frames must be contiguous and 1-based");
    return result;
}
// Driver calls can stall as well as fences. No stream writes from this thread:
// a blocked log pipe must not keep the finite process alive.
class DeadlineGuard {
    std::mutex mutex; std::condition_variable cv; bool finished = false;
    std::thread watchdog;
  public:
    Deadline value;
    explicit DeadlineGuard(std::chrono::seconds budget) : value(std::chrono::steady_clock::now() + budget) {
        watchdog = std::thread([this] {
            std::unique_lock lock(mutex);
            if (!cv.wait_until(lock, value, [this] { return finished; })) TerminateProcess(GetCurrentProcess(), 124);
        });
    }
    ~DeadlineGuard() { { std::lock_guard lock(mutex); finished = true; } cv.notify_all(); watchdog.join(); }
};
// Hard process-private commit admission, including codec vectors and vendor
// CPU allocations. Paired with the 512 MiB resource ledger this is 960 MiB.
// Driver allocations outside callbacks are additionally observed, not claimed
// to have a complete transient high-water measurement.
class MemoryJob {
    HANDLE job = nullptr;
  public:
    MemoryJob() {
        job = CreateJobObjectW(nullptr, nullptr);
        require(job != nullptr, "memoryRefused: cannot create process memory-limit job");
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limit{};
        limit.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_PROCESS_MEMORY;
        limit.ProcessMemoryLimit = static_cast<SIZE_T>(privateCommitLimit);
        if (!SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limit, sizeof(limit)) ||
            !AssignProcessToJobObject(job, GetCurrentProcess())) {
            const auto code = GetLastError(); CloseHandle(job); job = nullptr;
            throw std::runtime_error("memoryRefused: cannot install 448 MiB private-commit limit, Win32=" + std::to_string(code));
        }
    }
    ~MemoryJob() { if (job) CloseHandle(job); } // no kill-on-close flag
    std::uint64_t peak() const {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION info{};
        require(QueryInformationJobObject(job, JobObjectExtendedLimitInformation, &info, sizeof(info), nullptr) != FALSE,
                "memoryRefused: cannot inspect process commit-limit job");
        return info.PeakProcessMemoryUsed;
    }
};
// Counts provider native allocation callbacks in the same 512 MiB ledger as
// the reference-host resources. A separate observation below includes external
// driver allocations, NON_LOCAL memory, and process private bytes.
struct Memory {
    Device* gpu = nullptr;
    std::mutex mutex;
    std::uint64_t live = 0, peak = 0;
    static bool reserve(void* user, std::uint64_t bytes) noexcept {
        auto& self = *static_cast<Memory*>(user);
        try {
            std::lock_guard lock(self.mutex);
            if (!self.gpu) return false;
            self.gpu->reserve(bytes); self.live += bytes; self.peak = std::max(self.peak, self.live); return true;
        } catch (...) { return false; }
    }
    static void release(void* user, std::uint64_t bytes) noexcept {
        auto& self = *static_cast<Memory*>(user); std::lock_guard lock(self.mutex);
        if (self.gpu) self.gpu->release(bytes);
        self.live = bytes <= self.live ? self.live - bytes : 0;
    }
    vendor::Memory callbacks() { return {this, reserve, release, memoryLimit}; }
};
class ObservedMemory {
    Device& gpu;
    Memory& callbacks;
    ComPtr<IDXGIAdapter3> adapter;
  public:
    std::uint64_t peakLocal = 0, peakNonlocal = 0, peakPrivate = 0, peakCombined = 0;
    explicit ObservedMemory(Device& device, Memory& budget) : gpu(device), callbacks(budget) {
        ComPtr<IDXGIFactory4> factory;
        check(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory)), "memory factory");
        check(factory->EnumAdapterByLuid(gpu.device->GetAdapterLuid(), IID_PPV_ARGS(&adapter)), "memory adapter");
        sample();
    }
    void sample(std::uint64_t providerEstimate = 0) {
        DXGI_QUERY_VIDEO_MEMORY_INFO local{}, nonlocal{};
        check(adapter->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &local), "LOCAL memory");
        check(adapter->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_NON_LOCAL, &nonlocal), "NON_LOCAL memory");
        PROCESS_MEMORY_COUNTERS_EX process{}; process.cb = sizeof(process);
        require(GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&process), sizeof(process)) != FALSE, "process memory query failed");
        require(local.CurrentUsage <= combinedLimit && nonlocal.CurrentUsage <= combinedLimit - local.CurrentUsage, "memoryRefused: observed video memory cap");
        std::uint64_t callbackBytes = 0;
        { std::lock_guard lock(callbacks.mutex); callbackBytes = callbacks.live; }
        const auto extraEstimate = providerEstimate > callbackBytes ? providerEstimate - callbackBytes : 0;
        const auto accounted = gpu.memoryBytes();
        require(extraEstimate <= memoryLimit && accounted <= memoryLimit - extraEstimate, "memoryRefused: host resources plus provider estimate exceed 512 MiB");
        const auto deviceBytes = std::max(accounted + extraEstimate, local.CurrentUsage + nonlocal.CurrentUsage);
        require(providerEstimate <= memoryLimit, "memoryRefused: provider estimate exceeds 512 MiB");
        require(process.PrivateUsage <= combinedLimit && deviceBytes <= combinedLimit - process.PrivateUsage, "memoryRefused: combined private/observed video memory exceeds 960 MiB");
        peakLocal = std::max(peakLocal, local.CurrentUsage); peakNonlocal = std::max(peakNonlocal, nonlocal.CurrentUsage);
        peakPrivate = std::max(peakPrivate, std::uint64_t(process.PrivateUsage));
        peakCombined = std::max(peakCombined, deviceBytes + process.PrivateUsage);
    }
};
struct Resource {
    Device* gpu = nullptr; ComPtr<ID3D12Resource> value; std::uint64_t bytes = 0;
    D3D12_RESOURCE_STATES state = D3D12_RESOURCE_STATE_COMMON;
    Resource() = default; Resource(const Resource&) = delete; Resource& operator=(const Resource&) = delete;
    Resource(Resource&& other) noexcept : gpu(other.gpu), value(std::move(other.value)), bytes(other.bytes), state(other.state) { other.gpu = nullptr; }
    ~Resource() { value.Reset(); if (gpu) gpu->release(bytes); }
};
Resource allocate(Device& gpu, const D3D12_RESOURCE_DESC& desc, D3D12_HEAP_TYPE type, D3D12_RESOURCE_STATES state) {
    Resource result; result.state = state; result.bytes = gpu.device->GetResourceAllocationInfo(0, 1, &desc).SizeInBytes;
    gpu.reserve(result.bytes); result.gpu = &gpu;
    D3D12_HEAP_PROPERTIES heap{}; heap.Type = type; heap.CreationNodeMask = heap.VisibleNodeMask = 1;
    check(gpu.device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, state, nullptr, IID_PPV_ARGS(&result.value)), "host resource allocation");
    return result;
}
Resource texture(Device& gpu, Extent size, DXGI_FORMAT format, bool output = false) {
    D3D12_RESOURCE_DESC desc{}; desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D; desc.Width = size.width; desc.Height = size.height;
    desc.DepthOrArraySize = 1; desc.MipLevels = 1; desc.Format = format; desc.SampleDesc.Count = 1;
    desc.Flags = output ? D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS : D3D12_RESOURCE_FLAG_NONE;
    return allocate(gpu, desc, D3D12_HEAP_TYPE_DEFAULT, output ? D3D12_RESOURCE_STATE_UNORDERED_ACCESS : D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
}
Resource buffer(Device& gpu, std::uint64_t bytes, D3D12_HEAP_TYPE type) {
    D3D12_RESOURCE_DESC desc{}; desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; desc.Width = bytes; desc.Height = 1;
    desc.DepthOrArraySize = 1; desc.MipLevels = 1; desc.SampleDesc.Count = 1; desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    return allocate(gpu, desc, type, type == D3D12_HEAP_TYPE_UPLOAD ? D3D12_RESOURCE_STATE_GENERIC_READ : D3D12_RESOURCE_STATE_COPY_DEST);
}
void transition(Device& gpu, Resource& resource, D3D12_RESOURCE_STATES state) {
    if (resource.state == state) return;
    D3D12_RESOURCE_BARRIER barrier{}; barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition = {resource.value.Get(), D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, resource.state, state};
    gpu.list->ResourceBarrier(1, &barrier); resource.state = state;
}
Resource upload(Device& gpu, Resource& image, std::span<const std::byte> data, unsigned pixelBytes, D3D12_RESOURCE_STATES after) {
    const auto desc = image.value->GetDesc(); D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{}; std::uint64_t bytes = 0;
    gpu.device->GetCopyableFootprints(&desc, 0, 1, 0, &footprint, nullptr, nullptr, &bytes);
    require(data.size() == desc.Width * desc.Height * pixelBytes, "upload plane byte count");
    auto staging = buffer(gpu, bytes, D3D12_HEAP_TYPE_UPLOAD); void* mapped = nullptr; D3D12_RANGE empty{};
    check(staging.value->Map(0, &empty, &mapped), "upload Map");
    for (unsigned y = 0; y < desc.Height; ++y)
        std::memcpy(static_cast<std::byte*>(mapped) + std::size_t(y) * footprint.Footprint.RowPitch,
                    data.data() + std::size_t(y) * desc.Width * pixelBytes, std::size_t(desc.Width) * pixelBytes);
    staging.value->Unmap(0, nullptr); transition(gpu, image, D3D12_RESOURCE_STATE_COPY_DEST);
    D3D12_TEXTURE_COPY_LOCATION to{}; to.pResource = image.value.Get(); to.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    D3D12_TEXTURE_COPY_LOCATION from{}; from.pResource = staging.value.Get(); from.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; from.PlacedFootprint = footprint;
    gpu.list->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr); transition(gpu, image, after); return staging;
}
// If a submission or its fence fails, do not unwind resources still referenced
// by the GPU. Process termination is the bounded diagnostic-host recovery.
void submit(Device& gpu, Deadline deadline) {
    try { gpu.submitAndWait(deadline); }
    catch (...) { TerminateProcess(GetCurrentProcess(), 125); std::terminate(); }
}
std::vector<std::uint16_t> readback(Device& gpu, Resource& output, Deadline deadline) {
    const auto desc = output.value->GetDesc(); D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{}; std::uint64_t bytes = 0;
    gpu.device->GetCopyableFootprints(&desc, 0, 1, 0, &footprint, nullptr, nullptr, &bytes);
    auto result = buffer(gpu, bytes, D3D12_HEAP_TYPE_READBACK);
    transition(gpu, output, D3D12_RESOURCE_STATE_COPY_SOURCE);
    D3D12_TEXTURE_COPY_LOCATION from{}; from.pResource = output.value.Get(); from.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    D3D12_TEXTURE_COPY_LOCATION to{}; to.pResource = result.value.Get(); to.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; to.PlacedFootprint = footprint;
    gpu.list->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr); transition(gpu, output, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    submit(gpu, deadline);
    std::vector<std::uint16_t> pixels(std::size_t(desc.Width) * desc.Height * 4); void* mapped = nullptr;
    D3D12_RANGE range{0, static_cast<SIZE_T>(bytes)}; check(result.value->Map(0, &range, &mapped), "readback Map");
    for (unsigned y = 0; y < desc.Height; ++y)
        std::memcpy(pixels.data() + std::size_t(y) * desc.Width * 4, static_cast<std::byte*>(mapped) + std::size_t(y) * footprint.Footprint.RowPitch, std::size_t(desc.Width) * 8);
    D3D12_RANGE empty{}; result.value->Unmap(0, &empty); return pixels;
}
struct Projection { float nearPlane, farPlane, verticalFov; };
Projection projection(const RecordedFrame& frame) {
    const auto a = frame.deviceToViewDepth[0], b = frame.deviceToViewDepth[1];
    const float z0 = b / -a, z1 = b / (1 - a);
    Projection result{std::min(z0, z1), std::max(z0, z1), 2 * std::atan(frame.deviceToViewDepth[3])};
    require(std::isfinite(result.nearPlane) && std::isfinite(result.farPlane) && result.nearPlane > 0 && result.farPlane > result.nearPlane,
            "projectionUnsupported: recorded near/far planes are not finite perspective");
    require((frame.invertedDepth ? z1 : z0) == result.nearPlane, "projectionUnsupported: inversion disagrees with recorded projection");
    const auto close = [](float x, float y) { return std::abs(x - y) <= 2e-6f * std::max(1.f, std::abs(y)); };
    require(close(frame.deviceToViewDepth[2], frame.tanHalfFov) &&
            close(frame.deviceToViewDepth[3] * float(frame.renderSize.width) / float(frame.renderSize.height), frame.tanHalfFov),
            "projectionUnsupported: recorded FOV/aspect differ");
    return result;
}
std::array<float, 16> stationaryProjection(const RecordedFrame& frame, std::array<float, 2> jitter) {
    // Explicit caller assertion: origin camera, forward -Z, up +Y. Recorded
    // image-space motion still includes all moving content. This cannot recover
    // a camera turn from record v1 and is not claimed to do so.
    std::array<float, 16> result{};
    result[0] = 1 / frame.deviceToViewDepth[2]; result[5] = 1 / frame.deviceToViewDepth[3];
    result[8] = -2 * jitter[0] / float(frame.renderSize.width);
    result[9] = 2 * jitter[1] / float(frame.renderSize.height);
    result[10] = -frame.deviceToViewDepth[0]; result[11] = -1; result[14] = frame.deviceToViewDepth[1];
    return result;
}
class Chain {
    Device& gpu; HWND window = nullptr; std::uint64_t bytes = 0;
  public:
    ComPtr<IDXGISwapChain3> value;
    explicit Chain(Device& device) : gpu(device) {
        WNDCLASSW type{}; type.lpfnWndProc = DefWindowProcW; type.hInstance = GetModuleHandleW(nullptr); type.lpszClassName = L"RaySynapseAdapterReplay";
        require(RegisterClassW(&type) || GetLastError() == ERROR_CLASS_ALREADY_EXISTS, "hidden window registration failed");
        window = CreateWindowExW(0, type.lpszClassName, L"Adapter replay", WS_OVERLAPPEDWINDOW, 0, 0, 32, 32, nullptr, nullptr, type.hInstance, nullptr);
        require(window != nullptr, "hidden window creation failed");
        try {
            ComPtr<IDXGIFactory4> factory; check(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory)), "chain factory");
            DXGI_SWAP_CHAIN_DESC1 desc{}; desc.Width = desc.Height = 16; desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            desc.SampleDesc.Count = 1; desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT; desc.BufferCount = 2;
            desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD; desc.Flags = DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT;
            // Account the tiny chain before allocation; inspect its actual
            // buffers afterwards so hidden-window work is in the host ledger.
            gpu.reserve(2 * D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT); bytes = 2 * D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT;
            ComPtr<IDXGISwapChain1> chain;
            check(factory->CreateSwapChainForHwnd(gpu.queue.Get(), window, &desc, nullptr, nullptr, &chain), "hidden chain");
            check(chain.As(&value), "IDXGISwapChain3"); check(value->SetMaximumFrameLatency(1), "maximum frame latency");
            std::uint64_t actual = 0;
            for (unsigned i = 0; i < 2; ++i) {
                ComPtr<ID3D12Resource> image; check(value->GetBuffer(i, IID_PPV_ARGS(&image)), "chain buffer");
                const auto imageDesc = image->GetDesc(); actual += gpu.device->GetResourceAllocationInfo(0, 1, &imageDesc).SizeInBytes;
            }
            if (actual > bytes) { gpu.reserve(actual - bytes); bytes = actual; }
        } catch (...) { value.Reset(); if (bytes) gpu.release(bytes); DestroyWindow(window); window = nullptr; throw; }
    }
    ~Chain() { value.Reset(); if (bytes) gpu.release(bytes); if (window) DestroyWindow(window); }
    void present(Deadline sequenceDeadline) try {
        const auto deadline = std::min(sequenceDeadline, std::chrono::steady_clock::now() + std::chrono::seconds(1));
        for (;;) {
            const auto hr = value->Present(0, DXGI_PRESENT_DO_NOT_WAIT);
            if (hr == DXGI_ERROR_WAS_STILL_DRAWING) {
                require(std::chrono::steady_clock::now() < deadline, "Present exceeded one second"); Sleep(1); continue;
            }
            check(hr, "hidden Present"); break;
        }
        // Present and its references finish before the next prepare/release.
        gpu.begin(); submit(gpu, sequenceDeadline);
    } catch (...) {
        // A failed/blocked Present may retain tagged resources. Do not unwind
        // proxies or provider state whose completion cannot be proved.
        TerminateProcess(GetCurrentProcess(), 125); std::terminate();
    }
};
struct Shutdown {
    std::unique_ptr<vendor::Adapter>& adapter; bool stopped = false;
    void stop() {
        if (stopped || !adapter) return;
        adapter->shutdown(); stopped = true;
        if (adapter->reason() == vendor::Reason::evaluationFailed || adapter->reason() == vendor::Reason::deviceLost) {
            TerminateProcess(GetCurrentProcess(), 126); std::terminate();
        }
    }
    ~Shutdown() { stop(); }
};
class Replay {
    Device& gpu; vendor::Adapter& adapter; bool dlss;
    Extent render, output, scene; bool inverted;
    std::array<float, 4> projectionCoefficients;
    float tanHalfFov;
    Resource color, depth, motion, reactive, composition, exposure, result;
  public:
    Replay(Device& device, vendor::Adapter& provider, const RecordedFrame& frame, bool nvidia) :
        gpu(device), adapter(provider), dlss(nvidia), render(frame.renderSize), output(frame.outputSize), scene(frame.sceneSize), inverted(frame.invertedDepth),
        projectionCoefficients(frame.deviceToViewDepth), tanHalfFov(frame.tanHalfFov),
        color(texture(gpu, render, DXGI_FORMAT_R16G16B16A16_FLOAT)), depth(texture(gpu, render, DXGI_FORMAT_R32_FLOAT)),
        motion(texture(gpu, render, DXGI_FORMAT_R16G16_FLOAT)), reactive(texture(gpu, scene, DXGI_FORMAT_R8_UNORM)),
        composition(texture(gpu, scene, DXGI_FORMAT_R8_UNORM)), exposure(texture(gpu, {1, 1}, DXGI_FORMAT_R32_FLOAT)),
        result(texture(gpu, output, DXGI_FORMAT_R16G16B16A16_FLOAT, true)) {}
    std::vector<std::uint16_t> run(const RecordedFrame& input, float preExposure, std::uint64_t serial, Deadline deadline) {
        require(input.renderSize == render && input.outputSize == output && input.sceneSize == scene && input.invertedDepth == inverted,
                "viewSizeUnsupported: split changes of resource size or depth convention into separate sequences");
        require(input.exposure == 1.f, "combinationUnsupported: record exposure must be 1; adapter contract cannot reinterpret a non-unit exposure image");
        require(!dlss || (input.deviceToViewDepth == projectionCoefficients && input.tanHalfFov == tanHalfFov),
                "projectionUnsupported: --camera stationary requires unchanged projection/FOV; recorded v1 has no previous camera matrix");
        const auto p = projection(input);
        const auto r = std::size_t(render.width) * render.height, d = std::size_t(scene.width) * scene.height;
        std::vector<float> z(r); std::vector<std::uint16_t> mv(2 * r); std::vector<std::uint8_t> react(d), trans(d);
        // Match reference.cpp exactly: top-left R depth/motion, full D masks.
        for (unsigned y = 0; y < render.height; ++y) for (unsigned x = 0; x < render.width; ++x) {
            const auto to = std::size_t(y) * render.width + x, from = std::size_t(y) * scene.width + x;
            z[to] = input.depth[from]; mv[2 * to] = input.motion[4 * from]; mv[2 * to + 1] = input.motion[4 * from + 1];
        }
        for (std::size_t i = 0; i < d; ++i) { react[i] = input.masks[2 * i]; trans[i] = input.masks[2 * i + 1]; }
        gpu.begin(); std::vector<Resource> staging; staging.reserve(6);
        const auto inputState = dlss ? D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE : D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        staging.push_back(upload(gpu, color, std::as_bytes(std::span(input.color)), 8, inputState));
        staging.push_back(upload(gpu, depth, std::as_bytes(std::span(z)), 4, inputState));
        staging.push_back(upload(gpu, motion, std::as_bytes(std::span(mv)), 4, inputState));
        staging.push_back(upload(gpu, reactive, std::as_bytes(std::span(react)), 1, inputState));
        staging.push_back(upload(gpu, composition, std::as_bytes(std::span(trans)), 1, inputState));
        staging.push_back(upload(gpu, exposure, std::as_bytes(std::span(&input.exposure, 1)), 4, inputState));
        vendor::Frame frame;
        frame.presentedFrame = serial; frame.render = {render.width, render.height};
        frame.images = {color.value.Get(), depth.value.Get(), motion.value.Get(), exposure.value.Get(), result.value.Get(),
                        dlss ? nullptr : reactive.value.Get(), dlss ? nullptr : composition.value.Get()};
        frame.viewProjection = stationaryProjection(input, input.jitter);
        frame.previousViewProjection = stationaryProjection(input, input.previousJitter);
        frame.jitter = {double(input.jitter[0]) / double(render.width), double(input.jitter[1]) / double(render.height)};
        frame.previousJitter = {double(input.previousJitter[0]) / double(render.width), double(input.previousJitter[1]) / double(render.height)};
        frame.nearClip = p.nearPlane; frame.farClip = p.farPlane; frame.verticalFov = p.verticalFov;
        frame.preExposure = preExposure; frame.milliseconds = input.deltaTime * 1000;
        frame.viewSpaceToMeters = input.viewSpaceToMeters; frame.reset = input.reset;
        if (!adapter.encode(view, *gpu.list.Get(), frame)) {
            // No submission, so partial provider work cannot affect a completed
            // picture. Close this isolated list before its resources go away.
            check(gpu.list->Close(), "discard refused command list");
            throw std::runtime_error("adapter encode refused: " + std::string(adapter.detail()));
        }
        auto pixels = readback(gpu, result, deadline);
        adapter.submitted(view); // submission already completed successfully
        return pixels;
    }
};
std::string providerName(const Options& options, const Device& gpu) {
    if (options.vendorName != "amd" || !options.refusal.empty()) return {};
    const auto reference = textFile(options.reference / "reference.json");
    require(referenceString(reference, "mode") == "runtime", "AMD parity needs reference.cpp --mode runtime");
    require(referenceString(reference, "backend") == "Direct3D12" && referenceString(reference, "adapter") == gpu.adapterName(), "reference backend/adapter differs");
    require(referenceString(reference, "expectedVersion") == options.expectedVersion, "providerSelected: reference expected version differs");
    return referenceString(reference, "name");
}
void provenance(const Options& options, const Device& gpu, const vendor::Runtime& runtime, const vendor::Selection& selected,
                const ObservedMemory& memory, std::size_t count, bool identical, std::string_view refusal = {}, std::string_view detail = {}) {
    std::ostringstream json;
    json << "{\n  \"schema\": 1,\n  \"mode\": " << jsonString(refusal.empty() ? "adapter" : "refusal")
         << ",\n  \"vendor\": " << jsonString(options.vendorName) << ",\n  \"backend\": \"Direct3D12\",\n  \"adapter\": " << jsonString(gpu.adapterName())
         << ",\n  \"expectedVersion\": " << jsonString(options.expectedVersion)
         << ",\n  \"provider\": {\"name\": " << jsonString(selected.version) << ", \"version\": " << jsonString(selected.version) << "},"
         << "\n  \"sequence\": " << jsonString(options.sequence) << ",\n  \"quality\": " << jsonString(options.modeName)
         << ",\n  \"frames\": " << count << ",\n  \"byteIdentical\": " << (identical ? "true" : "false")
         << ",\n  \"camera\": " << jsonString(options.vendorName == "dlss" ? "caller-asserted-stationary-perspective" : "unused-by-amd")
         << ",\n  \"exposureImage\": 1,\n  \"preExposure\": \"cumulative recorded deltaPreExposure; initially 1\",\n  \"automaticExposure\": false,\n  \"sharpening\": false,\n  \"debug\": false,"
         << "\n  \"runtimeDirectory\": " << jsonString(runtime.directory.string()) << ",\n  \"runtimeLock\": \"runtime-lock.tsv\",\n  \"runtimeFiles\": [";
    for (std::size_t i = 0; i < runtime.files.size(); ++i) {
        const auto& file = runtime.files[i];
        if (i) json << ',';
        json << "{\"name\":" << jsonString(file.name) << ",\"signer\":" << jsonString(file.signer)
             << ",\"version\":" << jsonString(file.version) << ",\"sha256\":" << jsonString(file.sha256) << '}';
    }
    json << "],\n  \"bounds\": {\"commandSeconds\":295,\"sequenceSeconds\":55,\"fenceSeconds\":5,\"presentSeconds\":1,\"frames\":240,\"accountedBytes\":" << memoryLimit
         << ",\"privateCommitBytes\":" << privateCommitLimit << ",\"combinedPrivateAndVideoBytes\":" << combinedLimit << ",\"inputFileBytes\":" << inputLimit << ",\"outputDiskBytes\":" << outputLimit << "},"
         << "\n  \"peakBytes\": {\"accounted\":" << gpu.peakBytes() << ",\"local\":" << memory.peakLocal << ",\"nonlocal\":" << memory.peakNonlocal
         << ",\"private\":" << memory.peakPrivate << ",\"combined\":" << memory.peakCombined << "},"
         << "\n  \"refusal\": " << jsonString(refusal) << ",\n  \"reason\": " << jsonString(refusal.empty() ? "none" : "signatureRejected")
         << ",\n  \"detail\": " << jsonString(detail) << "\n}\n";
    writeText(options.output / "adapter.json", json.str());
    writeText(options.output / "runtime-lock.tsv", lockText(runtime));
}
std::string refusalDetail(std::string_view refusal) {
    if (refusal == "wrong-hash") return "SHA256 rejected:";
    if (refusal == "wrong-signer") return "Offline embedded signature or exact signer rejected:";
    if (refusal == "extra-dll") return "Unexpected DLL in dedicated runtime folder:";
    return "Conflicting runtime beside executable:";
}
} // namespace

int runAdapters(int argc, wchar_t** argv) {
    DeadlineGuard commandTimer(std::chrono::seconds(295));
    MemoryJob memoryJob;
    static_assert(std::endian::native == std::endian::little);
    const auto options = arguments(argc, argv);
    std::cout << "LIMITS command_seconds=295 sequence_seconds=55 fence_seconds=5 present_seconds=1 frames=240"
              << " accounted_native_and_vendor_bytes=" << memoryLimit << " process_private_commit_bytes=" << privateCommitLimit
              << " combined_private_and_observed_LOCAL_NON_LOCAL_bytes=" << combinedLimit
              << " input_file_bytes=" << inputLimit << " output_disk_bytes=" << outputLimit << '\n' << std::flush;
    const auto paths = frames(options); const auto runtime = readLock(options.dlls, options.lock);
    const auto firstBytes = readBytes(paths.front(), inputLimit); const auto first = decodeRecorded(firstBytes);
    require(first.reset && first.deltaPreExposure == 1 && first.previousJitter == std::array<float, 2>{}, "first sequence frame must reset, with exposure ratio 1 and zero previous jitter");
    (void)projection(first);
    if (options.vendorName == "amd" && options.refusal.empty())
        require(lockText(runtime) == lockText(readLock(options.dlls, options.reference / "runtime-lock.tsv")), "reference runtime-lock.tsv differs from adapter lock");
    Memory budget;
    // Declaration order: adapter/session/module outlives every native proxy.
    std::unique_ptr<vendor::Adapter> adapter;
    if (options.vendorName == "dlss")
        adapter = std::make_unique<vendor::Dlss>(vendor::DlssConfig{runtime, options.projectId, options.engineVersion, 0, budget.callbacks()});
    Device gpu; budget.gpu = &gpu;
    std::unique_ptr<Chain> chain;
    Shutdown shutdown{adapter}; // explicit shutdown before chain/device destruction, including exceptions
    ObservedMemory observed(gpu, budget);
    DeadlineGuard sequenceTimer(std::chrono::seconds(55));
    const auto started = std::chrono::steady_clock::now();
    const vendor::Settings settings{{first.outputSize.width, first.outputSize.height}, options.mode,
                                    first.invertedDepth ? vendor::Depth::reversed : vendor::Depth::standard};
    if (!options.refusal.empty()) {
        const auto held = readBytes(options.reference / options.sequence / "0001.rgba16f", inputLimit);
        require(held.size() == std::uint64_t(first.outputSize.width) * first.outputSize.height * 8, "held picture dimensions differ");
        auto picture = texture(gpu, first.outputSize, DXGI_FORMAT_R16G16B16A16_FLOAT, true);
        gpu.begin(); auto staging = upload(gpu, picture, held, 8, D3D12_RESOURCE_STATE_UNORDERED_ACCESS); submit(gpu, sequenceTimer.value);
        if (options.vendorName == "amd") adapter = std::make_unique<vendor::Amd>(vendor::AmdConfig{gpu.device.Get(), runtime, budget.callbacks()});
        const auto reason = adapter->reason(); const std::string detail(adapter->detail());
        require(reason == vendor::Reason::signatureRejected && detail.find(refusalDetail(options.refusal)) != std::string::npos,
                "wrong refusal for " + options.refusal + ": " + detail);
        require(!adapter->prepare(view, settings), "rejected runtime unexpectedly prepared a view");
        gpu.begin(); const auto after = readback(gpu, picture, sequenceTimer.value);
        const auto afterBytes = std::as_bytes(std::span(after));
        require(std::equal(held.begin(), held.end(), afterBytes.begin(), afterBytes.end()), "refused runtime changed the retained GPU picture");
        writeBytes(options.output / options.sequence / "0001.retained.rgba16f", afterBytes);
        writeBytes(options.output / options.sequence / "0001.rsup", firstBytes);
        observed.sample(); provenance(options, gpu, runtime, {}, observed, 1, true, options.refusal, detail);
        shutdown.stop();
        std::cout << "CHECK PASS: " << options.refusal << " reason=signatureRejected detail=" << detail << " retained_picture_bytes=" << held.size() << '\n';
        return 0;
    }
    if (options.vendorName == "amd") adapter = std::make_unique<vendor::Amd>(vendor::AmdConfig{gpu.device.Get(), runtime, budget.callbacks()});
    else {
        auto& dlss = static_cast<vendor::Dlss&>(*adapter);
        require(dlss.bind(*gpu.device.Get()), "DLSS bind refused: " + std::string(dlss.detail()));
        chain = std::make_unique<Chain>(gpu);
        auto* raw = chain->value.Detach(); const auto attached = dlss.attach(raw); chain->value.Attach(raw);
        require(attached, "DLSS chain attach refused: " + std::string(dlss.detail()));
    }
    const auto expectedProvider = providerName(options, gpu);
    require(adapter->prepare(view, settings), "adapter prepare refused: " + std::string(adapter->detail()));
    const auto selected = adapter->selected(view);
    provenance(options, gpu, runtime, selected, observed, 0, false);
    require(selected.render == vendor::Size{first.renderSize.width, first.renderSize.height}, "viewSizeUnsupported: recorded render size differs from the vendor's selected mode; inputs are never resized");
    if (options.vendorName == "amd")
        require(selected.version == expectedProvider, "providerSelected: actual AMD provider '" + selected.version + "' differs from reference '" + expectedProvider + "'; comparison stopped");
    else require(selected.version == options.expectedVersion, "versionRejected: actual DLSS version differs from --expected-version");
    std::cout << "PROVIDER selected=" << selected.version << " render=" << selected.render.width << 'x' << selected.render.height << '\n';
    observed.sample(adapter->bytes());
    {
        Replay replay(gpu, *adapter, first, options.vendorName == "dlss");
        float preExposure = 1; std::array<float, 2> previousJitter{}; std::uint64_t written = 0;
        for (std::size_t i = 0; i < paths.size(); ++i) {
            const auto bytes = readBytes(paths[i], inputLimit); const auto input = decodeRecorded(bytes); const auto stem = paths[i].stem().string();
            require(input.previousJitter == previousJitter, "recorded previousJitter does not match the previous frame"); previousJitter = input.jitter;
            if (i) preExposure *= input.deltaPreExposure;
            require(std::isfinite(preExposure) && preExposure > 0, "cumulative preExposure overflow or underflow");
            const auto exact = readBytes(paths[i].parent_path() / (stem + ".reference.rgb32f"), inputLimit);
            require(exact.size() == std::uint64_t(input.outputSize.width) * input.outputSize.height * 12, "fine reference dimensions differ");
            const auto pixels = replay.run(input, preExposure, i + 1, sequenceTimer.value);
            const auto pixelBytes = std::as_bytes(std::span(pixels));
            if (chain) chain->present(sequenceTimer.value);
            observed.sample(adapter->bytes());
            const auto frameBytes = bytes.size() + exact.size() + pixelBytes.size();
            require(frameBytes <= outputLimit && written <= outputLimit - frameBytes, "sequence output exceeds 2 GiB disk cap"); written += frameBytes;
            const auto destination = options.output / options.sequence;
            // Preserve the first failure's complete input, oracle and candidate
            // before stopping. No further frame is run after a parity failure.
            writeBytes(destination / (stem + ".rsup"), bytes); writeBytes(destination / (stem + ".reference.rgb32f"), exact);
            writeBytes(destination / (stem + ".rgba16f"), pixelBytes);
            if (options.vendorName == "amd") {
                const auto referenceFolder = options.reference / options.sequence;
                require(bytes == readBytes(referenceFolder / (stem + ".rsup"), inputLimit) && exact == readBytes(referenceFolder / (stem + ".reference.rgb32f"), inputLimit), "AMD oracle input/fine reference bytes differ: " + stem);
                const auto reference = readBytes(referenceFolder / (stem + ".rgba16f"), inputLimit);
                if (!std::equal(reference.begin(), reference.end(), pixelBytes.begin(), pixelBytes.end())) {
                    const auto mismatch = std::mismatch(reference.begin(), reference.end(), pixelBytes.begin(), pixelBytes.end());
                    const auto offset = static_cast<std::size_t>(mismatch.first - reference.begin());
                    const auto message = "AMD adapter output is not byte-identical to signed reference: " + stem +
                        " first_byte=" + std::to_string(offset) + " pixel_x=" + std::to_string((offset / 8) % input.outputSize.width) +
                        " pixel_y=" + std::to_string((offset / 8) / input.outputSize.width);
                    provenance(options, gpu, runtime, selected, observed, i + 1, false);
                    writeText(options.output / "failure.json", "{\"frame\":" + jsonString(stem) + ",\"firstByte\":" + std::to_string(offset) +
                        ",\"referenceBytes\":" + std::to_string(reference.size()) + ",\"candidateBytes\":" + std::to_string(pixelBytes.size()) +
                        ",\"detail\":" + jsonString(message) + "}\n");
                    throw std::runtime_error(message);
                }
            }
            std::cout << "CHECK PASS: " << options.sequence << '/' << stem << " vendor=" << options.vendorName
                      << " byte_identical=" << (options.vendorName == "amd" ? "true" : "not-an-oracle") << " accounted_bytes=" << gpu.memoryBytes() << '\n';
        }
    }
    adapter->release(view); shutdown.stop(); observed.sample();
    provenance(options, gpu, runtime, selected, observed, paths.size(), options.vendorName == "amd");
    std::cout << "SEQUENCE " << options.sequence << " frames=" << paths.size() << " seconds="
              << std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count()
              << " peak_native_and_vendor_bytes=" << gpu.peakBytes() << " peak_vendor_callback_bytes=" << budget.peak
              << " peak_local_bytes=" << observed.peakLocal << " peak_nonlocal_bytes=" << observed.peakNonlocal
              << " peak_private_bytes=" << observed.peakPrivate << " peak_combined_bytes=" << observed.peakCombined << '\n';
    std::cout << "MEMORY process_job_peak_private_commit_bytes=" << memoryJob.peak() << '\n';
    return 0;
}
} // namespace upscale_reference
int wmain(int argc, wchar_t** argv) {
    try { return upscale_reference::runAdapters(argc, argv); }
    catch (const std::bad_alloc&) { std::cerr << "CHECK FAIL: memoryRefused: process allocation failed under the 448 MiB private-commit cap\n"; return 1; }
    catch (const std::exception& error) { std::cerr << "CHECK FAIL: " << error.what() << '\n'; return 1; }
}
