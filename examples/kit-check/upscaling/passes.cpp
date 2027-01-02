#include "passes.hpp"
#include "raysynapse/device/upscaling/fsr31.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iostream>
#include <limits>
#include <map>
#include <sstream>
#include <stdexcept>
#include <utility>

namespace upscale_reference {
namespace {
using Frame = RecordedFrame;
using Extent = raysynapse::gpu::upscaling::Extent;
namespace fsr = raysynapse::gpu::upscaling::fsr31;
namespace fs = std::filesystem;
constexpr unsigned descriptorCount = 128, tableStart = 64, tableWidth = 16;
constexpr std::array<const char*, 7> stages{
    "prepare-inputs", "luma-pyramid", "shading-pyramid", "shading-change",
    "prepare-reactivity", "luma-instability", "accumulate"};
constexpr std::array<const char*, 7> shaderNames{
    "prepare-inputs", "luma-pyramid", "shading-change-pyramid", "shading-change",
    "prepare-reactivity", "luma-instability", "accumulate"};

void timeLeft(Deadline deadline) {
    if (std::chrono::steady_clock::now() >= deadline)
        throw std::runtime_error("per-pass sequence exceeded its 60-second deadline");
}
unsigned divUp(unsigned value, unsigned divisor) { return (value + divisor - 1) / divisor; }
std::uint64_t alignUp(std::uint64_t value, std::uint64_t alignment) {
    return (value + alignment - 1) / alignment * alignment;
}
std::wstring quoted(const std::wstring& argument) {
    std::wstring result = L"\"";
    unsigned slashes = 0;
    for (const wchar_t c : argument) {
        if (c == L'\\') { ++slashes; continue; }
        result.append(c == L'"' ? 2 * slashes + 1 : slashes, L'\\');
        slashes = 0;
        result.push_back(c);
    }
    result.append(2 * slashes, L'\\');
    return result + L'"';
}
struct Handle {
    HANDLE value = nullptr;
    ~Handle() { if (value && value != INVALID_HANDLE_VALUE) CloseHandle(value); }
    Handle() = default;
    explicit Handle(HANDLE handle) : value(handle) {}
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
};
// No shell or PATH lookup. The explicitly selected DXC runs in a kill-on-close
// job; each invocation has a five-minute deadline, before sequence timing starts.
void compile(const fs::path& executable, const std::vector<std::wstring>& args, const fs::path& log) {
    fs::create_directories(log.parent_path());
    SECURITY_ATTRIBUTES security{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
    Handle output(CreateFileW(log.c_str(), GENERIC_WRITE, FILE_SHARE_READ, &security,
                              CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (output.value == INVALID_HANDLE_VALUE) throw std::runtime_error("cannot create DXC log");
    Handle input(CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &security,
                            OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (input.value == INVALID_HANDLE_VALUE) throw std::runtime_error("cannot create DXC stdin handle");
    Handle job(CreateJobObjectW(nullptr, nullptr));
    if (!job.value) throw std::runtime_error("cannot create DXC job");
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!SetInformationJobObject(job.value, JobObjectExtendedLimitInformation, &limits, sizeof(limits)))
        throw std::runtime_error("cannot bound DXC child lifetime");
    std::wstring command = quoted(executable.wstring());
    for (const auto& arg : args) command += L" " + quoted(arg);
    STARTUPINFOW start{};
    start.cb = sizeof(start); start.dwFlags = STARTF_USESTDHANDLES;
    start.hStdOutput = start.hStdError = output.value;
    start.hStdInput = input.value;
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(executable.c_str(), command.data(), nullptr, nullptr, TRUE,
                        CREATE_NO_WINDOW | CREATE_SUSPENDED, nullptr, nullptr, &start, &process))
        throw std::runtime_error("cannot launch supplied DXC executable");
    Handle child(process.hProcess), thread(process.hThread);
    if (!AssignProcessToJobObject(job.value, child.value)) {
        TerminateProcess(child.value, 1); WaitForSingleObject(child.value, 5000);
        throw std::runtime_error("cannot assign DXC to bounded job");
    }
    if (ResumeThread(thread.value) == DWORD(-1)) throw std::runtime_error("cannot resume DXC");
    if (WaitForSingleObject(child.value, 290000) != WAIT_OBJECT_0) {
        TerminateJobObject(job.value, 1); WaitForSingleObject(child.value, 5000);
        throw std::runtime_error("DXC exceeded five minutes; see shader log");
    }
    DWORD code = 1;
    if (!GetExitCodeProcess(child.value, &code) || code)
        throw std::runtime_error("DXC failed; see " + log.filename().string());
}
using ShaderSet = std::array<std::array<std::vector<std::byte>, 7>, 2>;
void validateSdkVersion(const fs::path& sdk) {
    const auto bytes = readBytes(sdk / "upscalers/fsr3/include/ffx_fsr3upscaler.h", 1024 * 1024);
    std::istringstream lines(std::string(reinterpret_cast<const char*>(bytes.data()), bytes.size()));
    constexpr std::array<const char*, 3> names{"FFX_FSR3UPSCALER_VERSION_MAJOR",
        "FFX_FSR3UPSCALER_VERSION_MINOR", "FFX_FSR3UPSCALER_VERSION_PATCH"};
    constexpr std::array<const char*, 3> values{"3", "1", "6"};
    std::array<bool, 3> found{};
    for (std::string line; std::getline(lines, line);) {
        std::istringstream fields(line);
        std::string directive, name, value;
        fields >> directive >> name >> value;
        if (directive != "#define") continue;
        for (unsigned i = 0; i != names.size(); ++i) if (name == names[i]) {
            if (found[i] || (value != values[i] && value != '(' + std::string(values[i]) + ')'))
                throw std::runtime_error("per-pass reference requires external AMD FSR 3.1.6 source");
            found[i] = true;
        }
    }
    if (!std::all_of(found.begin(), found.end(), [](bool value) { return value; }))
        throw std::runtime_error("external AMD FSR version macros were not found");
}
const ShaderSet& compileShaders(const fs::path& sdkRoot, const fs::path& dxcPath,
                               const fs::path& sourceRoot, const fs::path& output, const std::string& optimization) {
    // Cache only within this program, never trust stale DXIL from an earlier run.
    static std::map<std::wstring, ShaderSet> cache;
    const auto sdk = fs::canonical(sdkRoot), dxc = fs::canonical(dxcPath), source = fs::canonical(sourceRoot);
    validateSdkVersion(sdk);
    const auto key = sdk.wstring() + L"\n" + dxc.wstring() + L"\n" + source.wstring();
    if (const auto found = cache.find(key); found != cache.end()) return found->second;
    ShaderSet shaders;
    for (unsigned inverted = 0; inverted != 2; ++inverted) {
        for (unsigned pass = 0; pass != stages.size(); ++pass) {
            const std::string name = std::string(shaderNames[pass]) + (inverted ? "-reversed" : "-standard");
            const auto shader = source / "examples/kit-check/upscaling/shaders" / (std::string("amd-") + shaderNames[pass] + ".hlsl");
            const auto binary = output / "shaders" / (name + ".dxil");
            const auto log = output / "shaders" / (name + ".log");
            std::vector<std::wstring> args{shader.wstring(), L"-T", L"cs_6_0", L"-E", L"CS", std::wstring(optimization.begin(), optimization.end()),
                L"-HV", L"2021", L"-I", sdk.wstring(), L"-I", (sdk / "upscalers/fsr3/include/gpu").wstring(),
                L"-D", L"FFX_FSR3UPSCALER_OPTION_INVERTED_DEPTH=" + std::to_wstring(inverted),
                L"-Fo", binary.wstring()};
            compile(dxc, args, log);
            shaders[inverted][pass] = readBytes(binary, 16ull * 1024 * 1024);
        }
    }
    std::cout << "PASSES shaders AMD 3.1.6 FP32 no-wave no-LUT no-RCAS: 14 DXC variants " << optimization << '\n';
    return cache.emplace(key, std::move(shaders)).first->second;
}

struct Allocation {
    Device* owner = nullptr;
    ComPtr<ID3D12Resource> resource;
    std::uint64_t bytes = 0;
    Allocation() = default;
    Allocation(Device& device, ComPtr<ID3D12Resource> object, std::uint64_t count)
        : owner(&device), resource(std::move(object)), bytes(count) {}
    Allocation(Allocation&& other) noexcept
        : owner(std::exchange(other.owner, nullptr)), resource(std::move(other.resource)), bytes(std::exchange(other.bytes, 0)) {}
    Allocation& operator=(Allocation&&) = delete;
    Allocation(const Allocation&) = delete;
    ~Allocation() { resource.Reset(); if (owner) owner->release(bytes); }
};
Allocation allocate(Device& device, const D3D12_RESOURCE_DESC& desc,
                    D3D12_HEAP_TYPE type, D3D12_RESOURCE_STATES state) {
    const auto info = device.device->GetResourceAllocationInfo(0, 1, &desc);
    if (info.SizeInBytes == std::numeric_limits<UINT64>::max()) throw std::runtime_error("invalid D3D allocation description");
    device.reserve(info.SizeInBytes);
    D3D12_HEAP_PROPERTIES heap{}; heap.Type = type; heap.CreationNodeMask = heap.VisibleNodeMask = 1;
    ComPtr<ID3D12Resource> object;
    const auto result = device.device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
                                                              state, nullptr, IID_PPV_ARGS(&object));
    if (FAILED(result)) { device.release(info.SizeInBytes); check(result, "CreateCommittedResource (passes)"); }
    return {device, std::move(object), info.SizeInBytes};
}
Allocation buffer(Device& device, std::uint64_t size, D3D12_HEAP_TYPE type) {
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; desc.Width = size;
    desc.Height = desc.DepthOrArraySize = desc.MipLevels = 1;
    desc.SampleDesc.Count = 1; desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    return allocate(device, desc, type, type == D3D12_HEAP_TYPE_UPLOAD ? D3D12_RESOURCE_STATE_GENERIC_READ : D3D12_RESOURCE_STATE_COPY_DEST);
}
struct Format {
    DXGI_FORMAT native;
    const char* name;
    unsigned bytes, channels;
};
constexpr Format r8{DXGI_FORMAT_R8_UNORM, "r8Unorm", 1, 1};
constexpr Format rgba8{DXGI_FORMAT_R8G8B8A8_UNORM, "rgba8Unorm", 4, 4};
constexpr Format r16{DXGI_FORMAT_R16_FLOAT, "r16Float", 2, 1};
constexpr Format rg16{DXGI_FORMAT_R16G16_FLOAT, "rg16Float", 4, 2};
constexpr Format rgba16{DXGI_FORMAT_R16G16B16A16_FLOAT, "rgba16Float", 8, 4};
constexpr Format r32{DXGI_FORMAT_R32_FLOAT, "r32Float", 4, 1};
constexpr Format rgba32{DXGI_FORMAT_R32G32B32A32_FLOAT, "rgba32Float", 16, 4};
// Reconstructed depth is stored as uint float-bits; the dump is canonical r32Float.
constexpr Format r32bits{DXGI_FORMAT_R32_UINT, "r32Float", 4, 1};
struct Texture {
    Allocation allocation;
    Format format;
    unsigned width, height, mips, clearSlot;
    D3D12_RESOURCE_STATES state = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
    Texture(Allocation&& data, Format f, unsigned w, unsigned h, unsigned levels, unsigned slot)
        : allocation(std::move(data)), format(f), width(w), height(h), mips(levels), clearSlot(slot) {}
};
enum class Id : unsigned {
    color, motion, depth, reactive, transparency, exposure, result,
    dilatedMotion, dilatedDepth, reconstructedDepth, farthest,
    luma0, luma1, accumulation0, accumulation1, history0, history1,
    lumaHistory0, lumaHistory1, spd, frameInfo, spdAtomic, farthestMip1,
    shadingChange, dilatedReactive, locks, count
};
struct View { Id image; unsigned mip = 0; bool allMips = false; };
struct Dump { const char* name; View view; unsigned channels = 0; };
struct Copy {
    Dump dump;
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
    unsigned width{}, height{}, rowBytes{};
};
} // namespace

struct Passes::Impl {
    Device& gpu;
    fs::path output;
    ComPtr<ID3D12DescriptorHeap> heap, clearHeap;
    ComPtr<ID3D12RootSignature> root;
    std::array<std::array<ComPtr<ID3D12PipelineState>, 7>, 2> pipelines;
    std::array<std::unique_ptr<Texture>, unsigned(Id::count)> images;
    std::unique_ptr<Allocation> constants;
    unsigned stride = 0, nextClear = 0, previous = 0, age = 0;
    bool initialized = false, descriptorAccounted = false, inverted = false;
    Extent render{}, display{}, scene{};

    Impl(Device& device, const fs::path& sdk, const fs::path& dxc, const fs::path& source, const fs::path& folder, const std::string& optimization)
        : gpu(device), output(folder) {
        const auto& shaders = compileShaders(sdk, dxc, source, output, optimization);
        D3D12_DESCRIPTOR_HEAP_DESC desc{};
        desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV; desc.NumDescriptors = descriptorCount;
        desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
        // Descriptor and pipeline driver allocation is additionally checked against
        // adapter-reported local memory by Device::checkMemory after each fence.
        gpu.reserve(2 * 65536);
        const auto created = gpu.device->CreateDescriptorHeap(&desc, IID_PPV_ARGS(&heap));
        if (FAILED(created)) { gpu.release(2 * 65536); check(created, "CreateDescriptorHeap (passes)"); }
        descriptorAccounted = true;
        stride = gpu.device->GetDescriptorHandleIncrementSize(desc.Type);
        try {
            // ClearUnorderedAccessView requires a separate non-shader-visible CPU
            // descriptor with the same UAV, not the shader-visible heap's CPU handle.
            desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE; desc.NumDescriptors = tableStart;
            check(gpu.device->CreateDescriptorHeap(&desc, IID_PPV_ARGS(&clearHeap)), "CreateDescriptorHeap (CPU clears)");
            D3D12_DESCRIPTOR_RANGE ranges[2]{};
            ranges[0] = {D3D12_DESCRIPTOR_RANGE_TYPE_SRV, tableWidth, 0, 0, 0};
            ranges[1] = {D3D12_DESCRIPTOR_RANGE_TYPE_UAV, tableWidth, 0, 0, 0};
            D3D12_ROOT_PARAMETER parameters[4]{};
            for (unsigned i = 0; i != 2; ++i) {
                parameters[i].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
                parameters[i].DescriptorTable = {1, &ranges[i]};
                parameters[i].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
            }
            for (unsigned i = 2; i != 4; ++i) {
                parameters[i].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
                parameters[i].Descriptor.ShaderRegister = i - 2;
                parameters[i].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
            }
            D3D12_STATIC_SAMPLER_DESC samplers[2]{};
            for (unsigned i = 0; i != 2; ++i) {
                auto& s = samplers[i];
                s.Filter = i ? D3D12_FILTER_MIN_MAG_MIP_LINEAR : D3D12_FILTER_MIN_MAG_MIP_POINT;
                s.AddressU = s.AddressV = s.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
                s.ComparisonFunc = D3D12_COMPARISON_FUNC_NEVER; s.MaxLOD = D3D12_FLOAT32_MAX;
                s.MaxAnisotropy = 1; s.ShaderRegister = i; s.ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
            }
            D3D12_ROOT_SIGNATURE_DESC signature{4, parameters, 2, samplers, D3D12_ROOT_SIGNATURE_FLAG_NONE};
            ComPtr<ID3DBlob> blob, errors;
            check(D3D12SerializeRootSignature(&signature, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &errors), "serialize pass root signature");
            check(gpu.device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(&root)), "create pass root signature");
            for (unsigned variant = 0; variant != 2; ++variant) for (unsigned i = 0; i != stages.size(); ++i) {
                D3D12_COMPUTE_PIPELINE_STATE_DESC pipeline{};
                pipeline.pRootSignature = root.Get();
                pipeline.CS = {shaders[variant][i].data(), shaders[variant][i].size()};
                check(gpu.device->CreateComputePipelineState(&pipeline, IID_PPV_ARGS(&pipelines[variant][i])), "create AMD pass pipeline");
            }
            constants = std::make_unique<Allocation>(buffer(gpu, 512 + gpu.reach(), D3D12_HEAP_TYPE_UPLOAD));
        } catch (...) {
            clearHeap.Reset(); heap.Reset(); gpu.release(2 * 65536); descriptorAccounted = false; throw;
        }
    }
    ~Impl() { clearHeap.Reset(); heap.Reset(); if (descriptorAccounted) gpu.release(2 * 65536); }
    Texture& image(Id id) { return *images[unsigned(id)]; }
    D3D12_CPU_DESCRIPTOR_HANDLE cpu(unsigned index) const {
        auto handle = heap->GetCPUDescriptorHandleForHeapStart(); handle.ptr += std::size_t(index) * stride; return handle;
    }
    D3D12_CPU_DESCRIPTOR_HANDLE clearCpu(unsigned index) const {
        auto handle = clearHeap->GetCPUDescriptorHandleForHeapStart(); handle.ptr += std::size_t(index) * stride; return handle;
    }
    D3D12_GPU_DESCRIPTOR_HANDLE gpuHandle(unsigned index) const {
        auto handle = heap->GetGPUDescriptorHandleForHeapStart(); handle.ptr += std::uint64_t(index) * stride; return handle;
    }
    void transition(Texture& t, D3D12_RESOURCE_STATES next) {
        if (t.state == next) return;
        D3D12_RESOURCE_BARRIER barrier{}; barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        barrier.Transition = {t.allocation.resource.Get(), D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, t.state, next};
        gpu.list->ResourceBarrier(1, &barrier); t.state = next;
    }
    void barrier() {
        D3D12_RESOURCE_BARRIER barrier{}; barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
        gpu.list->ResourceBarrier(1, &barrier);
    }
    void make(Id id, Format format, Extent extent, unsigned mips = 1) {
        if (nextClear + mips > tableStart) throw std::runtime_error("pass descriptor capacity");
        D3D12_FEATURE_DATA_FORMAT_SUPPORT support{format.native};
        check(gpu.device->CheckFeatureSupport(D3D12_FEATURE_FORMAT_SUPPORT, &support, sizeof(support)), "pass texture format support");
        if (!(support.Support1 & D3D12_FORMAT_SUPPORT1_TEXTURE2D) || !(support.Support2 & D3D12_FORMAT_SUPPORT2_UAV_TYPED_STORE))
            throw std::runtime_error("AMD pass texture format lacks typed UAV stores");
        if ((id == Id::spd || id == Id::frameInfo || id == Id::locks) && !(support.Support2 & D3D12_FORMAT_SUPPORT2_UAV_TYPED_LOAD))
            throw std::runtime_error("AMD pass texture format lacks typed UAV loads");
        if (id == Id::spdAtomic && !(support.Support2 & D3D12_FORMAT_SUPPORT2_UAV_ATOMIC_ADD))
            throw std::runtime_error("AMD SPD atomic format lacks atomic add");
        if (id == Id::reconstructedDepth && !(support.Support2 & D3D12_FORMAT_SUPPORT2_UAV_ATOMIC_UNSIGNED_MIN_OR_MAX))
            throw std::runtime_error("AMD reconstructed depth format lacks atomic min/max");
        D3D12_RESOURCE_DESC desc{};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D; desc.Width = extent.width; desc.Height = extent.height;
        desc.DepthOrArraySize = 1; desc.MipLevels = static_cast<UINT16>(mips); desc.Format = format.native;
        desc.SampleDesc.Count = 1; desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        images[unsigned(id)] = std::make_unique<Texture>(allocate(gpu, desc, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_UNORDERED_ACCESS),
                                                       format, extent.width, extent.height, mips, nextClear);
        for (unsigned mip = 0; mip != mips; ++mip) {
            D3D12_UNORDERED_ACCESS_VIEW_DESC view{}; view.Format = format.native;
            view.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D; view.Texture2D.MipSlice = mip;
            gpu.device->CreateUnorderedAccessView(image(id).allocation.resource.Get(), nullptr, &view, cpu(nextClear));
            gpu.device->CreateUnorderedAccessView(image(id).allocation.resource.Get(), nullptr, &view, clearCpu(nextClear));
            ++nextClear;
        }
    }
    void prepare(const Frame& f) {
        render = f.renderSize; display = f.outputSize; scene = f.sceneSize; inverted = f.invertedDepth;
        if (render.width < 64 || render.height < 64) throw std::runtime_error("per-pass render extent must be at least 64 per axis");
        const Extent half{std::max(1u, render.width / 2), std::max(1u, render.height / 2)};
        make(Id::color, rgba16, render); make(Id::motion, rg16, render); make(Id::depth, r32, render);
        make(Id::reactive, r8, scene); make(Id::transparency, r8, scene); make(Id::exposure, r32, {1, 1});
        make(Id::result, rgba16, display); make(Id::dilatedMotion, rg16, render); make(Id::dilatedDepth, r32, render);
        make(Id::reconstructedDepth, r32bits, render); make(Id::farthest, r16, render);
        for (const auto id : {Id::luma0, Id::luma1}) make(id, r16, render);
        for (const auto id : {Id::accumulation0, Id::accumulation1}) make(id, r8, render);
        for (const auto id : {Id::history0, Id::history1}) make(id, rgba16, display);
        for (const auto id : {Id::lumaHistory0, Id::lumaHistory1}) make(id, rgba16, render);
        // AMD callbacks expose only mips0..5. Later reduction levels remain in LDS;
        // this six-level chain preserves all writes/reads and its mip5 handoff.
        make(Id::spd, rg16, half, 6); make(Id::frameInfo, rgba32, {1, 1}); make(Id::spdAtomic, r32bits, {1, 1});
        make(Id::farthestMip1, r16, half); make(Id::shadingChange, r8, half);
        make(Id::dilatedReactive, rgba8, render); make(Id::locks, r8, display);
    }
    void clear(Id id, const std::array<float, 4>& values = {}) {
        auto& t = image(id); transition(t, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        for (unsigned mip = 0; mip != t.mips; ++mip) {
            const auto slot = t.clearSlot + mip;
            if (t.format.native == DXGI_FORMAT_R32_UINT) {
                const std::array<UINT, 4> bits{std::bit_cast<UINT>(values[0]), std::bit_cast<UINT>(values[1]),
                                              std::bit_cast<UINT>(values[2]), std::bit_cast<UINT>(values[3])};
                gpu.list->ClearUnorderedAccessViewUint(gpuHandle(slot), clearCpu(slot), t.allocation.resource.Get(), bits.data(), 0, nullptr);
            } else gpu.list->ClearUnorderedAccessViewFloat(gpuHandle(slot), clearCpu(slot), t.allocation.resource.Get(), values.data(), 0, nullptr);
        }
    }
    void upload(Id id, std::span<const std::byte> bytes, std::vector<Allocation>& staging) {
        auto& t = image(id); const auto desc = t.allocation.resource->GetDesc();
        if (bytes.size() != std::size_t(t.width) * t.height * t.format.bytes) throw std::runtime_error("pass upload size mismatch");
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{}; UINT64 total = 0;
        gpu.device->GetCopyableFootprints(&desc, 0, 1, 0, &footprint, nullptr, nullptr, &total);
        staging.emplace_back(buffer(gpu, total, D3D12_HEAP_TYPE_UPLOAD));
        void* mapped = nullptr; const D3D12_RANGE noRead{0, 0};
        check(staging.back().resource->Map(0, &noRead, &mapped), "map pass upload");
        const auto row = std::size_t(t.width) * t.format.bytes;
        for (unsigned y = 0; y != t.height; ++y)
            std::memcpy(static_cast<std::byte*>(mapped) + footprint.Offset + std::size_t(y) * footprint.Footprint.RowPitch, bytes.data() + std::size_t(y) * row, row);
        staging.back().resource->Unmap(0, nullptr);
        transition(t, D3D12_RESOURCE_STATE_COPY_DEST);
        D3D12_TEXTURE_COPY_LOCATION source{}; source.pResource = staging.back().resource.Get();
        source.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; source.PlacedFootprint = footprint;
        D3D12_TEXTURE_COPY_LOCATION destination{}; destination.pResource = t.allocation.resource.Get();
        destination.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        gpu.list->CopyTextureRegion(&destination, 0, 0, 0, &source, nullptr);
    }
    Id pair(Id first, bool next) const { return static_cast<Id>(unsigned(first) + (previous ^ unsigned(next))); }
    void bind(unsigned pass, std::span<const View> srvs, std::span<const View> uavs) {
        if (srvs.size() > tableWidth || uavs.size() > tableWidth) throw std::runtime_error("pass binding overflow");
        for (unsigned i = 0; i != tableWidth; ++i) {
            D3D12_SHADER_RESOURCE_VIEW_DESC s{}; s.Format = DXGI_FORMAT_R32_FLOAT; s.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
            s.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING; s.Texture2D.MipLevels = 1;
            ID3D12Resource* resource = nullptr;
            if (i < srvs.size()) { const auto v = srvs[i]; auto& t = image(v.image); transition(t, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
                resource = t.allocation.resource.Get(); s.Format = t.format.native; s.Texture2D.MostDetailedMip = v.mip; s.Texture2D.MipLevels = v.allMips ? t.mips - v.mip : 1; }
            gpu.device->CreateShaderResourceView(resource, &s, cpu(tableStart + i));
            D3D12_UNORDERED_ACCESS_VIEW_DESC u{}; u.Format = DXGI_FORMAT_R32_FLOAT; u.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
            resource = nullptr;
            if (i < uavs.size()) { const auto v = uavs[i]; auto& t = image(v.image); transition(t, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
                resource = t.allocation.resource.Get(); u.Format = t.format.native; u.Texture2D.MipSlice = v.mip; }
            gpu.device->CreateUnorderedAccessView(resource, nullptr, &u, cpu(tableStart + tableWidth + i));
        }
        ID3D12DescriptorHeap* heaps[]{heap.Get()}; gpu.list->SetDescriptorHeaps(1, heaps);
        gpu.list->SetComputeRootSignature(root.Get()); gpu.list->SetPipelineState(pipelines[unsigned(inverted)][pass].Get());
        gpu.list->SetComputeRootDescriptorTable(0, gpuHandle(tableStart));
        gpu.list->SetComputeRootDescriptorTable(1, gpuHandle(tableStart + tableWidth));
        gpu.list->SetComputeRootConstantBufferView(2, constants->resource->GetGPUVirtualAddress());
        gpu.list->SetComputeRootConstantBufferView(3, constants->resource->GetGPUVirtualAddress() + 256);
    }
    std::vector<std::uint16_t> dispatch(unsigned pass, std::initializer_list<View> srvs,
                 std::initializer_list<View> uavs, unsigned x, unsigned y,
                 std::initializer_list<Dump> dumps, const fs::path& directory,
                 std::ostringstream& manifest, bool& first, Deadline deadline) {
        timeLeft(deadline); std::cout << "PASS " << stages[pass] << '\n'; gpu.begin(); bind(pass, srvs, uavs); gpu.list->Dispatch(x, y, 1); barrier();
        std::vector<Copy> copies;
        UINT64 total = 0;
        for (const auto& dump : dumps) {
            auto& t = image(dump.view.image); const auto desc = t.allocation.resource->GetDesc();
            Copy copy{dump}; copy.width = std::max(1u, t.width >> dump.view.mip); copy.height = std::max(1u, t.height >> dump.view.mip);
            copy.rowBytes = copy.width * t.format.bytes;
            const auto offset = alignUp(total, D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT);
            gpu.device->GetCopyableFootprints(&desc, dump.view.mip, 1, offset, &copy.footprint, nullptr, nullptr, nullptr);
            // Include the complete final row and the returned placement offset,
            // so adjacent images can never overlap in readback.
            total = copy.footprint.Offset + UINT64(copy.footprint.Footprint.RowPitch) * copy.height;
            copies.push_back(copy);
        }
        auto readback = buffer(gpu, total, D3D12_HEAP_TYPE_READBACK);
        for (const auto& copy : copies) {
            auto& t = image(copy.dump.view.image); transition(t, D3D12_RESOURCE_STATE_COPY_SOURCE);
            D3D12_TEXTURE_COPY_LOCATION source{}; source.pResource = t.allocation.resource.Get();
            source.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX; source.SubresourceIndex = copy.dump.view.mip;
            D3D12_TEXTURE_COPY_LOCATION destination{}; destination.pResource = readback.resource.Get();
            destination.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; destination.PlacedFootprint = copy.footprint;
            gpu.list->CopyTextureRegion(&destination, 0, 0, 0, &source, nullptr);
        }
        gpu.submitAndWait(deadline);
        void* mapped = nullptr; const D3D12_RANGE range{0, static_cast<SIZE_T>(total)};
        check(readback.resource->Map(0, &range, &mapped), "map pass readback");
        std::vector<std::uint16_t> result;
        try {
            for (const auto& copy : copies) {
                timeLeft(deadline); const auto& t = image(copy.dump.view.image);
                std::vector<std::byte> bytes(std::size_t(copy.rowBytes) * copy.height);
                for (unsigned row = 0; row != copy.height; ++row)
                    std::memcpy(bytes.data() + std::size_t(row) * copy.rowBytes,
                        static_cast<const std::byte*>(mapped) + copy.footprint.Offset + std::size_t(row) * copy.footprint.Footprint.RowPitch, copy.rowBytes);
                const std::string filename = std::string(stages[pass]) + "-" + copy.dump.name + ".bin";
                writeBytes(directory / filename, bytes);
                if (!first) manifest << ",\n"; first = false;
                manifest << "{\"stage\":\"" << stages[pass] << "\",\"resource\":\"" << copy.dump.name
                    << "\",\"file\":\"" << filename << "\",\"width\":" << copy.width << ",\"height\":" << copy.height
                    << ",\"format\":\"" << t.format.name << "\",\"channels\":" << (copy.dump.channels ? copy.dump.channels : t.format.channels) << '}';
                if (copy.dump.view.image == Id::result) {
                    result.resize(bytes.size() / sizeof(std::uint16_t)); std::memcpy(result.data(), bytes.data(), bytes.size());
                }
            }
        } catch (...) { const D3D12_RANGE noWrite{0, 0}; readback.resource->Unmap(0, &noWrite); throw; }
        const D3D12_RANGE noWrite{0, 0}; readback.resource->Unmap(0, &noWrite);
        return result;
    }
    std::vector<std::uint16_t> run(const Frame& f, const std::string& stem, float preExposure, Deadline deadline) {
        timeLeft(deadline); validateRecorded(f);
        if (stem.empty() || stem.find_first_not_of("0123456789") != std::string::npos)
            throw std::invalid_argument("pass frame stem must contain decimal digits only");
        if (!std::isfinite(preExposure) || preExposure <= 0) throw std::invalid_argument("invalid pass preExposure");
        if (!initialized) prepare(f);
        else if (f.renderSize != render || f.outputSize != display || f.sceneSize != scene || f.invertedDepth != inverted)
            throw std::runtime_error("per-pass sequence changed dimensions or depth convention; start a new sequence");
        const bool resetting = !initialized || f.reset;
        age = resetting ? 0 : age + 1;
        fsr::Constants c;
        c.renderSize = c.previousRenderSize = c.maxRenderSize = {static_cast<std::int32_t>(render.width), static_cast<std::int32_t>(render.height)};
        c.upscaleSize = c.previousUpscaleSize = c.maxUpscaleSize = {static_cast<std::int32_t>(display.width), static_cast<std::int32_t>(display.height)};
        c.deviceToViewDepth = f.deviceToViewDepth; c.jitter = f.jitter; c.previousJitter = f.previousJitter;
        c.downscaleFactor = {float(render.width) / display.width, float(render.height) / display.height};
        c.tanHalfFov = f.tanHalfFov;
        const float ratio = float(display.width) / float(render.width);
        c.jitterPhaseCount = float(unsigned(8.f * std::pow(ratio, 2.f)));
        c.deltaTime = f.deltaTime; c.deltaPreExposure = initialized ? f.deltaPreExposure : 1;
        c.viewSpaceToMeters = f.viewSpaceToMeters; c.frameIndex = float(age);
        // AMD's cbuffer ends after minDisocclusionAccumulation at byte148.
        // The extra port fields occupy unused cbuffer padding and are never read.
        static_assert(offsetof(fsr::Constants, minDisocclusionAccumulation) == 144);
        const fsr::ReductionConstants reduction{.mipCount = std::min(12u, unsigned(std::bit_width(std::max(render.width, render.height)) - 1)),
            .numWorkGroups = divUp(render.width, 64) * divUp(render.height, 64), .renderSize = {render.width, render.height}};
        void* mapped = nullptr; const D3D12_RANGE noRead{0, 0};
        check(constants->resource->Map(0, &noRead, &mapped), "map AMD constants");
        std::memset(mapped, 0, 512); std::memcpy(mapped, &c, sizeof(c));
        std::memcpy(static_cast<std::byte*>(mapped) + 256, &reduction, sizeof(reduction));
        constants->resource->Unmap(0, nullptr);
        gpu.begin(); ID3D12DescriptorHeap* heaps[]{heap.Get()}; gpu.list->SetDescriptorHeaps(1, heaps);
        if (!initialized) {
            // Deterministic first-use reads match the port; AMD's frameIndex0
            // ignores history colour. Later cuts deliberately retain colour/luma.
            for (unsigned id = 0; id != unsigned(Id::count); ++id) clear(static_cast<Id>(id));
            barrier();
        }
        barrier();
        if (resetting) {
            clear(pair(Id::accumulation0, false)); clear(Id::frameInfo, {-1, 1, 0, 0});
        }
        // AMD ffx_fsr3upscaler.cpp:1045–1150. Its accumulate pass clears locks
        // after use; explicitly zeroing them here also defines the first frame.
        const float farDepth = inverted ? 0.f : 1.f;
        clear(Id::reconstructedDepth, {farDepth, farDepth, farDepth, farDepth});
        clear(Id::spdAtomic); clear(Id::spd); clear(Id::locks); barrier();
        std::vector<float> depth(std::size_t(render.width) * render.height);
        std::vector<std::uint16_t> motion(depth.size() * 2);
        for (unsigned y = 0; y != render.height; ++y) for (unsigned x = 0; x != render.width; ++x) {
            const auto source = std::size_t(y) * scene.width + x, destination = std::size_t(y) * render.width + x;
            depth[destination] = f.depth[source]; motion[destination * 2] = f.motion[source * 4]; motion[destination * 2 + 1] = f.motion[source * 4 + 1];
        }
        std::vector<std::uint8_t> reactive(std::size_t(scene.width) * scene.height), transparency(reactive.size());
        for (std::size_t i = 0; i != reactive.size(); ++i) { reactive[i] = f.masks[i * 2]; transparency[i] = f.masks[i * 2 + 1]; }
        std::vector<Allocation> staging;
        upload(Id::color, std::as_bytes(std::span(f.color)), staging);
        upload(Id::depth, std::as_bytes(std::span(depth)), staging);
        upload(Id::motion, std::as_bytes(std::span(motion)), staging);
        upload(Id::reactive, std::as_bytes(std::span(reactive)), staging);
        upload(Id::transparency, std::as_bytes(std::span(transparency)), staging);
        upload(Id::exposure, std::as_bytes(std::span(&f.exposure, 1)), staging);
        gpu.submitAndWait(deadline); staging.clear();
        const auto directory = output / "passes" / stem;
        std::ostringstream manifest;
        manifest << "{\"version\":1,\"producer\":\"AMD-original-HLSL-FP32\",\"preExposure\":" << preExposure
                 << ",\"deltaPreExposure\":" << c.deltaPreExposure << ",\"reset\":" << (resetting ? "true" : "false")
                 << ",\"frameIndex\":" << age << ",\"images\":[\n";
        bool first = true;
        const auto currentLuma = pair(Id::luma0, true), previousLuma = pair(Id::luma0, false);
        const auto currentAccumulation = pair(Id::accumulation0, true), previousAccumulation = pair(Id::accumulation0, false);
        const auto currentHistory = pair(Id::history0, true), previousHistory = pair(Id::history0, false);
        const auto currentLumaHistory = pair(Id::lumaHistory0, true), previousLumaHistory = pair(Id::lumaHistory0, false);
        const auto rx = divUp(render.width, 8), ry = divUp(render.height, 8), sx = divUp(render.width, 64), sy = divUp(render.height, 64);
        // These register lists mirror the original SDK internal/shaders/*_pass.hlsl.
        // No callback, arithmetic, wave, lock or SPD implementation is replaced.
        dispatch(0, {{Id::motion}, {Id::depth}, {Id::color}},
            {{Id::dilatedMotion}, {Id::dilatedDepth}, {Id::reconstructedDepth}, {Id::farthest}, {currentLuma}}, rx, ry,
            {{"dilated-depth", {Id::dilatedDepth}}, {"dilated-motion", {Id::dilatedMotion}}, {"current-luma", {currentLuma}},
             {"farthest-depth", {Id::farthest}}, {"reconstructed-depth", {Id::reconstructedDepth}}}, directory, manifest, first, deadline);
        dispatch(1, {{currentLuma}, {Id::farthest}},
            {{Id::spdAtomic}, {Id::frameInfo}, {Id::spd, 0}, {Id::spd, 1}, {Id::spd, 2}, {Id::spd, 3}, {Id::spd, 4}, {Id::spd, 5}, {Id::farthestMip1}}, sx, sy,
            {{"farthest-mip1", {Id::farthestMip1}}, {"luma-summary", {Id::spd, 5}}, {"frame-info", {Id::frameInfo}}}, directory, manifest, first, deadline);
        dispatch(2, {{currentLuma}, {previousLuma}, {Id::dilatedMotion}, {Id::exposure}},
            {{Id::spdAtomic}, {Id::spd, 0}, {Id::spd, 1}, {Id::spd, 2}, {Id::spd, 3}, {Id::spd, 4}, {Id::spd, 5}}, sx, sy,
            {{"shading-mip0", {Id::spd, 0}}, {"shading-mip1", {Id::spd, 1}}, {"shading-mip2", {Id::spd, 2}},
             {"shading-mip3", {Id::spd, 3}}, {"shading-mip4", {Id::spd, 4}}, {"shading-mip5", {Id::spd, 5}}}, directory, manifest, first, deadline);
        dispatch(3, {{Id::spd, 0, true}}, {{Id::shadingChange}}, divUp(render.width / 2, 8), divUp(render.height / 2, 8),
            {{"shading-change", {Id::shadingChange}}}, directory, manifest, first, deadline);
        dispatch(4, {{Id::reconstructedDepth}, {Id::dilatedMotion}, {Id::dilatedDepth}, {Id::reactive}, {Id::transparency},
                     {previousAccumulation}, {Id::shadingChange}, {currentLuma}, {Id::exposure}},
            {{Id::dilatedReactive}, {Id::locks}, {currentAccumulation}}, rx, ry,
            {{"dilated-reactive", {Id::dilatedReactive}}, {"accumulation", {currentAccumulation}}, {"new-locks", {Id::locks}}}, directory, manifest, first, deadline);
        dispatch(5, {{Id::exposure}, {Id::dilatedReactive}, {Id::dilatedMotion}, {Id::frameInfo}, {previousLumaHistory}, {Id::farthestMip1}, {currentLuma}},
            {{currentLumaHistory}, {Id::farthest}}, rx, ry,
            {{"instability", {Id::farthest}}, {"luma-history", {currentLumaHistory}}}, directory, manifest, first, deadline);
        // t4 is the disabled LUT slot: bound to a valid scalar input but never
        // fetched in the fixed reference-Lanczos permutation.
        auto result = dispatch(6, {{Id::exposure}, {Id::dilatedReactive}, {Id::dilatedMotion}, {previousHistory}, {Id::exposure},
                                   {Id::farthestMip1}, {currentLuma}, {Id::farthest}, {Id::color}},
            {{currentHistory}, {Id::result}, {Id::locks}}, divUp(display.width, 8), divUp(display.height, 8),
            {{"color-history", {currentHistory}}, {"result", {Id::result}, 3}, {"cleared-locks", {Id::locks}}}, directory, manifest, first, deadline);
        manifest << "\n]}\n";
        const auto json = manifest.str(); writeBytes(directory / "manifest.json", std::as_bytes(std::span(json)));
        timeLeft(deadline); previous ^= 1; initialized = true;
        std::cout << "PASSES frame " << stem << " 7 passes, 19 comparable images, 4 additional AMD images; "
                  << gpu.memoryBytes() << " bytes resident-accounted\n";
        return result;
    }
};

Passes::Passes(Device& device, const fs::path& sdk, const fs::path& dxc, const fs::path& source, const fs::path& output, const std::string& optimization)
    : impl(std::make_unique<Impl>(device, sdk, dxc, source, output, optimization)) {}
Passes::~Passes() = default;
std::vector<std::uint16_t> Passes::run(const Frame& frame, const std::string& stem, float preExposure, Deadline deadline) {
    return impl->run(frame, stem, preExposure, deadline);
}
} // namespace upscale_reference
