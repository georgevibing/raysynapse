#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include <windows.h>
#include <d3d12.h>
#include <d3d12sdklayers.h>
#include <dxgi1_6.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <filesystem>
#include <format>
#include <fstream>
#include <limits>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#if !defined(_M_X64)
#error Build the finish probe with an x64 MSVC target
#endif

namespace {

using Microsoft::WRL::ComPtr;

constexpr uint32_t REQ_MAGIC = 0x46505251u; // 'FPRQ'
constexpr uint32_t RSP_MAGIC = 0x46505253u; // 'FPRS'
constexpr uint32_t PROTOCOL_VERSION = 1u;
constexpr uint32_t PARAMS_BYTES = 112u;
constexpr uint32_t CB_STRIDE = 256u;
constexpr uint32_t SAMPLE_COUNT = 4u;
constexpr uint32_t NVIDIA_VENDOR_ID = 0x10DEu;
constexpr uint32_t LANE_TAG = 0x4321u;
constexpr DWORD FENCE_TIMEOUT_MS = 30'000u;

struct ReqHeader {
    uint32_t magic, version, width, height, colourCount, bloomCount;
};

struct RspHeader {
    uint32_t magic, version, width, height, sampleCount, colourCount, bloomCount;
    uint32_t vendorId, deviceId, adapterLen, driverLen;
};
static_assert(sizeof(ReqHeader) == 24 && sizeof(RspHeader) == 44);

struct EventHandle {
    HANDLE handle = nullptr;
    EventHandle() = default;
    explicit EventHandle(HANDLE h) : handle(h) {}
    ~EventHandle() {
        if (handle) CloseHandle(handle);
    }
    EventHandle(const EventHandle&) = delete;
    EventHandle& operator=(const EventHandle&) = delete;
};

void check(HRESULT hr, std::string_view action) {
    if (FAILED(hr)) {
        throw std::runtime_error(
            std::format("{} failed (HRESULT 0x{:08X})", action, static_cast<uint32_t>(hr)));
    }
}

bool icontains(std::string_view hay, std::string_view needle) {
    if (needle.empty()) return true;
    auto eq = [](char a, char b) {
        return std::tolower(static_cast<unsigned char>(a)) ==
               std::tolower(static_cast<unsigned char>(b));
    };
    return std::search(hay.begin(), hay.end(), needle.begin(), needle.end(), eq) != hay.end();
}

std::string toUtf8(std::wstring_view wide) {
    if (wide.empty()) return {};
    const int len = WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()),
                                        nullptr, 0, nullptr, nullptr);
    if (len <= 0) throw std::runtime_error("Failed to convert DXGI adapter name to UTF-8");
    std::string out(static_cast<size_t>(len), '\0');
    if (WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()),
                            out.data(), len, nullptr, nullptr) <= 0) {
        throw std::runtime_error("Failed to encode DXGI adapter name");
    }
    return out;
}

std::vector<uint8_t> readBinary(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in) throw std::runtime_error("Cannot open input: " + path.string());
    const std::streamoff size = in.tellg();
    if (size <= 0 || size > 16 * 1024 * 1024)
        throw std::runtime_error("Invalid probe input size: " + path.string());
    std::vector<uint8_t> bytes(static_cast<size_t>(size));
    in.seekg(0);
    if (!in.read(reinterpret_cast<char*>(bytes.data()), size))
        throw std::runtime_error("Failed reading input: " + path.string());
    return bytes;
}

// Two cbuffers and 35 colour fields precede 41 filter fields or 256 geometry cases.
// Check the uploaded dimensions and modes before allowing any shader to index them.
ReqHeader validateRequest(std::span<const uint8_t> bytes) {
    ReqHeader req{};
    if (bytes.size() < sizeof(req)) throw std::runtime_error("Truncated request");
    std::memcpy(&req, bytes.data(), sizeof(req));
    if (req.magic != REQ_MAGIC || req.version != PROTOCOL_VERSION || req.width != 21 ||
        req.height != 16 || req.colourCount != 35 || (req.bloomCount != 41 && req.bloomCount != 256))
        throw std::runtime_error("Unexpected finish probe request header");
    if (bytes.size() != sizeof(req) + 2 * PARAMS_BYTES +
        (req.colourCount + req.bloomCount) * req.width * req.height * 16)
        throw std::runtime_error("Request size mismatch");
    for (uint32_t mode = 0; mode < 2; ++mode) {
        float screen[3]{};
        std::memcpy(screen, bytes.data() + sizeof(req) + mode * PARAMS_BYTES, sizeof(screen));
        if (screen[0] != float(req.width) || screen[1] != float(req.height) ||
            screen[2] != (mode == 1 && req.bloomCount == 256 ? 2.f : float(mode))) throw std::runtime_error("Invalid screen or probe mode");
    }
    return req;
}

ComPtr<ID3D12Resource> createBuffer(ID3D12Device& dev, uint64_t bytes, D3D12_HEAP_TYPE heap,
                                    D3D12_RESOURCE_FLAGS flags, D3D12_RESOURCE_STATES state) {
    const D3D12_HEAP_PROPERTIES hp{heap, D3D12_CPU_PAGE_PROPERTY_UNKNOWN,
                                   D3D12_MEMORY_POOL_UNKNOWN, 1, 1};
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    desc.Width = bytes;
    desc.Height = 1;
    desc.DepthOrArraySize = 1;
    desc.MipLevels = 1;
    desc.Format = DXGI_FORMAT_UNKNOWN;
    desc.SampleDesc = {1, 0};
    desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    desc.Flags = flags;
    ComPtr<ID3D12Resource> res;
    check(dev.CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &desc, state, nullptr,
                                      IID_PPV_ARGS(&res)),
          "Create buffer");
    return res;
}

ComPtr<ID3D12Resource> createMsaaTarget(ID3D12Device& dev, uint32_t width, uint32_t height) {
    const D3D12_HEAP_PROPERTIES hp{D3D12_HEAP_TYPE_DEFAULT, D3D12_CPU_PAGE_PROPERTY_UNKNOWN,
                                   D3D12_MEMORY_POOL_UNKNOWN, 1, 1};
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width = width;
    desc.Height = height;
    desc.DepthOrArraySize = 1;
    desc.MipLevels = 1;
    desc.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
    desc.SampleDesc = {SAMPLE_COUNT, 0};
    desc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
    desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
    D3D12_CLEAR_VALUE clear{};
    clear.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
    ComPtr<ID3D12Resource> res;
    check(dev.CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &desc,
                                      D3D12_RESOURCE_STATE_RENDER_TARGET, &clear,
                                      IID_PPV_ARGS(&res)),
          "Create 4x MSAA render target");
    return res;
}

D3D12_RESOURCE_BARRIER transition(ID3D12Resource* res, D3D12_RESOURCE_STATES before,
                                  D3D12_RESOURCE_STATES after) {
    D3D12_RESOURCE_BARRIER b{};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition = {res, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, before, after};
    return b;
}

ComPtr<ID3D12RootSignature> createRootSig(ID3D12Device& dev,
                                          std::span<const D3D12_ROOT_PARAMETER> params) {
    D3D12_ROOT_SIGNATURE_DESC desc{};
    desc.NumParameters = static_cast<UINT>(params.size());
    desc.pParameters = params.data();
    desc.Flags = D3D12_ROOT_SIGNATURE_FLAG_NONE;
    ComPtr<ID3DBlob> blob;
    ComPtr<ID3DBlob> err;
    const HRESULT hr = D3D12SerializeRootSignature(&desc, D3D_ROOT_SIGNATURE_VERSION_1_0,
                                                   &blob, &err);
    if (FAILED(hr)) {
        const std::string_view msg = err
            ? std::string_view(static_cast<const char*>(err->GetBufferPointer()),
                               err->GetBufferSize())
            : std::string_view("unknown root signature error");
        throw std::runtime_error(std::format("Serialize root signature failed: {}", msg));
    }
    ComPtr<ID3D12RootSignature> sig;
    check(dev.CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(),
                                  IID_PPV_ARGS(&sig)),
          "Create root signature");
    return sig;
}

void uploadBytes(ID3D12Resource& res, const void* src, size_t bytes, size_t offset = 0) {
    const D3D12_RANGE noRead{0, 0};
    void* dst = nullptr;
    check(res.Map(0, &noRead, &dst), "Map upload buffer");
    std::memcpy(static_cast<uint8_t*>(dst) + offset, src, bytes);
    res.Unmap(0, nullptr);
}

void readbackBytes(ID3D12Resource& res, void* dst, size_t bytes) {
    const D3D12_RANGE readRange{0, bytes};
    const D3D12_RANGE noWrite{0, 0};
    void* src = nullptr;
    check(res.Map(0, &readRange, &src), "Map readback buffer");
    std::memcpy(dst, src, bytes);
    res.Unmap(0, &noWrite);
}

void verifyLanes(std::span<const uint8_t> raw, uint32_t pixelCount) {
    if (raw.size() != static_cast<size_t>(pixelCount) * 16u) {
        throw std::runtime_error("Unexpected lane readback size");
    }
    for (uint32_t i = 0; i < pixelCount; ++i) {
        float w = 0.0f;
        std::memcpy(&w, raw.data() + static_cast<size_t>(i) * 16u + 12u, sizeof(float));
        if (w != static_cast<float>(LANE_TAG)) {
            throw std::runtime_error(
                std::format("Missing 4x MSAA sample tag at pixel {} (got {})", i, w));
        }
    }
}

void drainDiagnostics(ID3D12InfoQueue* info) {
    if (!info) return;
    bool hasError = false;
    const UINT64 count = info->GetNumStoredMessagesAllowedByRetrievalFilter();
    for (UINT64 i = 0; i < count; ++i) {
        SIZE_T len = 0;
        if (FAILED(info->GetMessage(i, nullptr, &len)) || len == 0) continue;
        std::vector<uint8_t> buf(len);
        auto* msg = reinterpret_cast<D3D12_MESSAGE*>(buf.data());
        if (FAILED(info->GetMessage(i, msg, &len))) continue;
        if (msg->Severity <= D3D12_MESSAGE_SEVERITY_WARNING) {
            std::fprintf(stderr, "D3D12 [%u] %s\n", static_cast<unsigned>(msg->ID),
                         msg->pDescription);
        }
        if (msg->Severity <= D3D12_MESSAGE_SEVERITY_ERROR) hasError = true;
    }
    info->ClearStoredMessages();
    if (hasError) throw std::runtime_error("D3D12 validation layer reported an error");
}

struct HardwareDevice {
    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12InfoQueue> info;
    std::string adapterName;
    std::string driverVersion;
    uint32_t vendorId = 0;
    uint32_t deviceId = 0;
};

HardwareDevice createRtx4090Device(bool debugLayer) {
    if (debugLayer) {
        ComPtr<ID3D12Debug> debug;
        check(D3D12GetDebugInterface(IID_PPV_ARGS(&debug)), "Enable D3D12 debug layer");
        debug->EnableDebugLayer();
    }
    ComPtr<IDXGIFactory6> factory;
    check(CreateDXGIFactory2(debugLayer ? DXGI_CREATE_FACTORY_DEBUG : 0u, IID_PPV_ARGS(&factory)),
          "Create DXGI factory");

    for (UINT idx = 0;; ++idx) {
        ComPtr<IDXGIAdapter1> candidate;
        const HRESULT hr = factory->EnumAdapterByGpuPreference(
            idx, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(&candidate));
        if (hr == DXGI_ERROR_NOT_FOUND) break;
        check(hr, "Enumerate DXGI adapters");

        DXGI_ADAPTER_DESC1 desc{};
        check(candidate->GetDesc1(&desc), "Query DXGI adapter description");
        if ((desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0) continue;
        if (desc.VendorId != NVIDIA_VENDOR_ID || desc.DeviceId == 0) continue;

        const std::wstring_view wideName(desc.Description, wcsnlen(desc.Description, 128));
        const std::string name = toUtf8(wideName);
        if (!icontains(name, "RTX 4090") || icontains(name, "laptop") || icontains(name, "software") ||
            icontains(name, "warp") || icontains(name, "basic render")) {
            continue;
        }

        ComPtr<ID3D12Device> dev;
        if (FAILED(D3D12CreateDevice(candidate.Get(), D3D_FEATURE_LEVEL_12_0, IID_PPV_ARGS(&dev)))) {
            continue;
        }
        D3D12_FEATURE_DATA_SHADER_MODEL sm{D3D_SHADER_MODEL_6_5};
        if (FAILED(dev->CheckFeatureSupport(D3D12_FEATURE_SHADER_MODEL, &sm, sizeof(sm))) ||
            sm.HighestShaderModel < D3D_SHADER_MODEL_6_5) {
            continue;
        }
        D3D12_FEATURE_DATA_MULTISAMPLE_QUALITY_LEVELS msaa{};
        msaa.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
        msaa.SampleCount = SAMPLE_COUNT;
        check(dev->CheckFeatureSupport(D3D12_FEATURE_MULTISAMPLE_QUALITY_LEVELS, &msaa,
                                       sizeof(msaa)),
              "Query 4x MSAA support");
        if (msaa.NumQualityLevels == 0) {
            throw std::runtime_error("Adapter lacks 4x MSAA support for R16G16B16A16_FLOAT");
        }

        LARGE_INTEGER umd{};
        check(candidate->CheckInterfaceSupport(__uuidof(IDXGIDevice), &umd),
              "Query DXGI UMD driver version");
        const auto v = static_cast<uint64_t>(umd.QuadPart);
        if (v == 0) throw std::runtime_error("DXGI reported an empty driver version");
        std::string driver = std::format("{}.{}.{}.{}", (v >> 48) & 0xFFFFu, (v >> 32) & 0xFFFFu,
                                         (v >> 16) & 0xFFFFu, v & 0xFFFFu);

        ComPtr<ID3D12InfoQueue> info;
        if (debugLayer) check(dev.As(&info), "Query D3D12 info queue");

        return {std::move(dev), std::move(info), name, std::move(driver),
                desc.VendorId, desc.DeviceId};
    }
    throw std::runtime_error(
        "A real hardware NVIDIA RTX 4090 D3D12 adapter (SM 6.5) is required");
}

int run(int argc, wchar_t** argv) {
    if (argc == 3 && std::wstring_view(argv[1]) == L"--check-request") {
        validateRequest(readBinary(argv[2]));
        return 0; // Offline build check, never enumerate devices.
    }
    const bool debugLayer = argc == 7 && std::wstring_view(argv[6]) == L"--debug";
    if (argc != 6 && !debugLayer)
        throw std::runtime_error("Usage: native.exe vs.dxil ps.dxil cs.dxil request.bin response.bin [--debug]");
    const auto reqBytes = readBinary(argv[4]);
    const auto req = validateRequest(reqBytes);
    const uint32_t pixelCount = req.width * req.height;
    const size_t vec4Bytes = static_cast<size_t>(pixelCount) * 16u;
    const auto vsBytes = readBinary(argv[1]);
    const auto psBytes = readBinary(argv[2]);
    const auto csBytes = readBinary(argv[3]);

    HardwareDevice hw = createRtx4090Device(debugLayer);
    ID3D12Device& dev = *hw.device.Get();

    D3D12_COMMAND_QUEUE_DESC qDesc{};
    qDesc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    ComPtr<ID3D12CommandQueue> queue;
    check(dev.CreateCommandQueue(&qDesc, IID_PPV_ARGS(&queue)), "Create direct command queue");

    ComPtr<ID3D12CommandAllocator> alloc;
    check(dev.CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&alloc)),
          "Create command allocator");
    ComPtr<ID3D12GraphicsCommandList> list;
    check(dev.CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, alloc.Get(), nullptr,
                                IID_PPV_ARGS(&list)),
          "Create command list");
    check(list->Close(), "Close initial command list");

    ComPtr<ID3D12Fence> fence;
    check(dev.CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)), "Create fence");
    EventHandle fenceEvent(CreateEventW(nullptr, FALSE, FALSE, nullptr));
    if (!fenceEvent.handle) throw std::runtime_error("Create fence event failed");
    uint64_t fenceValue = 0;

    auto waitGpu = [&]() {
        const uint64_t target = ++fenceValue;
        check(queue->Signal(fence.Get(), target), "Signal fence");
        if (fence->GetCompletedValue() < target) {
            check(fence->SetEventOnCompletion(target, fenceEvent.handle), "Set fence event");
            const DWORD waitRes = WaitForSingleObject(fenceEvent.handle, FENCE_TIMEOUT_MS);
            if (waitRes != WAIT_OBJECT_0) {
                throw std::runtime_error("GPU fence wait timed out or failed");
            }
        }
        if (fence->GetCompletedValue() == std::numeric_limits<uint64_t>::max()) {
            drainDiagnostics(hw.info.Get());
            check(dev.GetDeviceRemovedReason(), "D3D12 device removed");
        }
        drainDiagnostics(hw.info.Get());
    };

    // Root signatures: b0 root CBV, descriptor tables for SRVs and UAVs.
    const D3D12_DESCRIPTOR_RANGE rasterSrv{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 0, 0, 0};
    std::array<D3D12_ROOT_PARAMETER, 2> rasterParams{};
    rasterParams[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
    rasterParams[0].Descriptor = {0, 0};
    rasterParams[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
    rasterParams[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    rasterParams[1].DescriptorTable = {1, &rasterSrv};
    rasterParams[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
    const auto rasterSig = createRootSig(dev, rasterParams);

    const D3D12_DESCRIPTOR_RANGE compSrvs{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 2, 0, 0, 0};
    const D3D12_DESCRIPTOR_RANGE compUavs{D3D12_DESCRIPTOR_RANGE_TYPE_UAV, 4, 0, 0, 0};
    std::array<D3D12_ROOT_PARAMETER, 3> compParams{};
    compParams[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
    compParams[0].Descriptor = {0, 0};
    compParams[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
    compParams[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    compParams[1].DescriptorTable = {1, &compSrvs};
    compParams[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
    compParams[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    compParams[2].DescriptorTable = {1, &compUavs};
    compParams[2].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
    const auto computeSig = createRootSig(dev, compParams);

    D3D12_GRAPHICS_PIPELINE_STATE_DESC gpso{};
    gpso.pRootSignature = rasterSig.Get();
    gpso.VS = {vsBytes.data(), vsBytes.size()};
    gpso.PS = {psBytes.data(), psBytes.size()};
    gpso.BlendState.RenderTarget[0] = {
        FALSE, FALSE, D3D12_BLEND_ONE, D3D12_BLEND_ZERO, D3D12_BLEND_OP_ADD,
        D3D12_BLEND_ONE, D3D12_BLEND_ZERO, D3D12_BLEND_OP_ADD, D3D12_LOGIC_OP_NOOP,
        D3D12_COLOR_WRITE_ENABLE_ALL
    };
    gpso.SampleMask = 0xFFFFFFFFu;
    gpso.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    gpso.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    gpso.RasterizerState.DepthClipEnable = TRUE;
    gpso.RasterizerState.MultisampleEnable = TRUE;
    gpso.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    gpso.NumRenderTargets = 2;
    gpso.RTVFormats[0] = DXGI_FORMAT_R16G16B16A16_FLOAT;
    gpso.RTVFormats[1] = DXGI_FORMAT_R16G16B16A16_FLOAT;
    gpso.SampleDesc = {SAMPLE_COUNT, 0};
    ComPtr<ID3D12PipelineState> rasterPso;
    check(dev.CreateGraphicsPipelineState(&gpso, IID_PPV_ARGS(&rasterPso)), "Create raster PSO");

    D3D12_COMPUTE_PIPELINE_STATE_DESC cpso{};
    cpso.pRootSignature = computeSig.Get();
    cpso.CS = {csBytes.data(), csBytes.size()};
    ComPtr<ID3D12PipelineState> computePso;
    check(dev.CreateComputePipelineState(&cpso, IID_PPV_ARGS(&computePso)), "Create compute PSO");

    // Resources: 256-byte aligned CBs (colour @ 0, bloom @ 256), stimulus SRV, 2x 4x MSAA RTVs,
    // 4 UAV structured buffers + 4 readback buffers.
    const auto cbUpload = createBuffer(dev, 2u * CB_STRIDE, D3D12_HEAP_TYPE_UPLOAD,
                                       D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_GENERIC_READ);
    std::array<uint8_t, 2u * CB_STRIDE> cbZeros{};
    std::memcpy(cbZeros.data(), reqBytes.data() + sizeof(ReqHeader), PARAMS_BYTES);
    std::memcpy(cbZeros.data() + CB_STRIDE, reqBytes.data() + sizeof(ReqHeader) + PARAMS_BYTES,
                PARAMS_BYTES);
    uploadBytes(*cbUpload.Get(), cbZeros.data(), cbZeros.size());

    const auto stimulusBuf = createBuffer(dev, vec4Bytes, D3D12_HEAP_TYPE_UPLOAD,
                                          D3D12_RESOURCE_FLAG_NONE,
                                          D3D12_RESOURCE_STATE_GENERIC_READ);
    const auto sceneColor = createMsaaTarget(dev, req.width, req.height);
    const auto motionTex = createMsaaTarget(dev, req.width, req.height);

    std::array<ComPtr<ID3D12Resource>, 4> outBufs;
    std::array<ComPtr<ID3D12Resource>, 4> readBufs;
    for (size_t i = 0; i < 4; ++i) {
        outBufs[i] = createBuffer(dev, vec4Bytes, D3D12_HEAP_TYPE_DEFAULT,
                                  D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,
                                  D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        readBufs[i] = createBuffer(dev, vec4Bytes, D3D12_HEAP_TYPE_READBACK,
                                   D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_COPY_DEST);
    }

    D3D12_DESCRIPTOR_HEAP_DESC rtvHeapDesc{D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 2,
                                           D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0};
    ComPtr<ID3D12DescriptorHeap> rtvHeap;
    check(dev.CreateDescriptorHeap(&rtvHeapDesc, IID_PPV_ARGS(&rtvHeap)), "Create RTV heap");
    const UINT rtvStride = dev.GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    const auto rtvCpu = [&](UINT i) -> D3D12_CPU_DESCRIPTOR_HANDLE {
        return {rtvHeap->GetCPUDescriptorHandleForHeapStart().ptr + SIZE_T(i) * rtvStride};
    };
    D3D12_RENDER_TARGET_VIEW_DESC rtvDesc{};
    rtvDesc.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
    rtvDesc.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2DMS;
    dev.CreateRenderTargetView(sceneColor.Get(), &rtvDesc, rtvCpu(0));
    dev.CreateRenderTargetView(motionTex.Get(), &rtvDesc, rtvCpu(1));

    D3D12_DESCRIPTOR_HEAP_DESC srvHeapDesc{D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 7,
                                           D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE, 0};
    ComPtr<ID3D12DescriptorHeap> srvHeap;
    check(dev.CreateDescriptorHeap(&srvHeapDesc, IID_PPV_ARGS(&srvHeap)), "Create SRV/UAV heap");
    const UINT srvStride =
        dev.GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    const auto srvCpu = [&](UINT i) -> D3D12_CPU_DESCRIPTOR_HANDLE {
        return {srvHeap->GetCPUDescriptorHandleForHeapStart().ptr + SIZE_T(i) * srvStride};
    };
    const auto srvGpu = [&](UINT i) -> D3D12_GPU_DESCRIPTOR_HANDLE {
        return {srvHeap->GetGPUDescriptorHandleForHeapStart().ptr + UINT64(i) * srvStride};
    };

    D3D12_SHADER_RESOURCE_VIEW_DESC stimSrv{};
    stimSrv.Format = DXGI_FORMAT_UNKNOWN;
    stimSrv.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
    stimSrv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    stimSrv.Buffer = {0, pixelCount, 16u, D3D12_BUFFER_SRV_FLAG_NONE};
    dev.CreateShaderResourceView(stimulusBuf.Get(), &stimSrv, srvCpu(0));

    D3D12_SHADER_RESOURCE_VIEW_DESC msaaSrv{};
    msaaSrv.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
    msaaSrv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DMS;
    msaaSrv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    dev.CreateShaderResourceView(sceneColor.Get(), &msaaSrv, srvCpu(1));
    dev.CreateShaderResourceView(motionTex.Get(), &msaaSrv, srvCpu(2));

    D3D12_UNORDERED_ACCESS_VIEW_DESC uavDesc{};
    uavDesc.Format = DXGI_FORMAT_UNKNOWN;
    uavDesc.ViewDimension = D3D12_UAV_DIMENSION_BUFFER;
    uavDesc.Buffer = {0, pixelCount, 16u, 0, D3D12_BUFFER_UAV_FLAG_NONE};
    for (UINT i = 0; i < 4; ++i) {
        dev.CreateUnorderedAccessView(outBufs[i].Get(), nullptr, &uavDesc, srvCpu(3 + i));
    }

    const D3D12_VIEWPORT vp{0.0f, 0.0f, static_cast<float>(req.width),
                            static_cast<float>(req.height), 0.0f, 1.0f};
    const D3D12_RECT scissor{0, 0, static_cast<LONG>(req.width), static_cast<LONG>(req.height)};
    const std::array<float, 4> clearZero{0.0f, 0.0f, 0.0f, 0.0f};
    const UINT groupsX = (req.width + 7u) / 8u;
    const UINT groupsY = (req.height + 7u) / 8u;

    auto dispatchCase = [&](const uint8_t* fieldPtr, uint64_t cbOffset,
                            std::span<const size_t> copyIndices) {
        uploadBytes(*stimulusBuf.Get(), fieldPtr, vec4Bytes);
        check(alloc->Reset(), "Reset command allocator");
        check(list->Reset(alloc.Get(), nullptr), "Reset command list");

        const D3D12_CPU_DESCRIPTOR_HANDLE rtv0 = rtvCpu(0);
        list->ClearRenderTargetView(rtvCpu(0), clearZero.data(), 0, nullptr);
        list->ClearRenderTargetView(rtvCpu(1), clearZero.data(), 0, nullptr);
        list->OMSetRenderTargets(2, &rtv0, TRUE, nullptr);
        list->RSSetViewports(1, &vp);
        list->RSSetScissorRects(1, &scissor);

        ID3D12DescriptorHeap* heaps[] = {srvHeap.Get()};
        list->SetDescriptorHeaps(1, heaps);
        list->SetGraphicsRootSignature(rasterSig.Get());
        list->SetGraphicsRootConstantBufferView(0, cbUpload->GetGPUVirtualAddress() + cbOffset);
        list->SetGraphicsRootDescriptorTable(1, srvGpu(0));
        list->SetPipelineState(rasterPso.Get());
        list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        list->DrawInstanced(cbOffset != 0 && req.bloomCount == 256 ? 9 : 3, 1, 0, 0);

        const std::array<D3D12_RESOURCE_BARRIER, 2> toCompute{
            transition(sceneColor.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET,
                       D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE),
            transition(motionTex.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET,
                       D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE),
        };
        list->ResourceBarrier(static_cast<UINT>(toCompute.size()), toCompute.data());

        list->SetComputeRootSignature(computeSig.Get());
        list->SetComputeRootConstantBufferView(0, cbUpload->GetGPUVirtualAddress() + cbOffset);
        list->SetComputeRootDescriptorTable(1, srvGpu(1));
        list->SetComputeRootDescriptorTable(2, srvGpu(3));
        list->SetPipelineState(computePso.Get());
        list->Dispatch(groupsX, groupsY, 1);

        std::vector<D3D12_RESOURCE_BARRIER> postCompute;
        postCompute.reserve(2 + copyIndices.size());
        postCompute.push_back(transition(sceneColor.Get(),
                                         D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
                                         D3D12_RESOURCE_STATE_RENDER_TARGET));
        postCompute.push_back(transition(motionTex.Get(),
                                         D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
                                         D3D12_RESOURCE_STATE_RENDER_TARGET));
        for (const size_t idx : copyIndices) {
            postCompute.push_back(transition(outBufs[idx].Get(),
                                             D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                                             D3D12_RESOURCE_STATE_COPY_SOURCE));
        }
        list->ResourceBarrier(static_cast<UINT>(postCompute.size()), postCompute.data());

        for (const size_t idx : copyIndices) {
            list->CopyBufferRegion(readBufs[idx].Get(), 0, outBufs[idx].Get(), 0, vec4Bytes);
        }

        std::vector<D3D12_RESOURCE_BARRIER> restoreUav;
        restoreUav.reserve(copyIndices.size());
        for (const size_t idx : copyIndices) {
            restoreUav.push_back(transition(outBufs[idx].Get(),
                                            D3D12_RESOURCE_STATE_COPY_SOURCE,
                                            D3D12_RESOURCE_STATE_UNORDERED_ACCESS));
        }
        list->ResourceBarrier(static_cast<UINT>(restoreUav.size()), restoreUav.data());

        check(list->Close(), "Close command list");
        ID3D12CommandList* cmdLists[] = {list.Get()};
        queue->ExecuteCommandLists(1, cmdLists);
        waitGpu();
    };

    const RspHeader rsp{
        RSP_MAGIC,
        PROTOCOL_VERSION,
        req.width,
        req.height,
        sceneColor->GetDesc().SampleDesc.Count,
        req.colourCount,
        req.bloomCount,
        hw.vendorId,
        hw.deviceId,
        static_cast<uint32_t>(hw.adapterName.size()),
        static_cast<uint32_t>(hw.driverVersion.size()),
    };
    const size_t metaBytes = sizeof(RspHeader) + hw.adapterName.size() + hw.driverVersion.size();
    const size_t padBytes = (4u - (metaBytes % 4u)) % 4u;
    const size_t payloadBytes =
        (static_cast<size_t>(req.colourCount) * 3u + static_cast<size_t>(req.bloomCount)) *
        vec4Bytes;

    std::vector<uint8_t> out(metaBytes + padBytes + payloadBytes, 0);
    std::memcpy(out.data(), &rsp, sizeof(RspHeader));
    std::memcpy(out.data() + sizeof(RspHeader), hw.adapterName.data(), hw.adapterName.size());
    std::memcpy(out.data() + sizeof(RspHeader) + hw.adapterName.size(),
                hw.driverVersion.data(), hw.driverVersion.size());

    size_t reqCursor = sizeof(ReqHeader) + 2u * PARAMS_BYTES;
    size_t outCursor = metaBytes + padBytes;

    constexpr std::array<size_t, 3> colourOutputs{0, 1, 2};
    for (uint32_t i = 0; i < req.colourCount; ++i) {
        dispatchCase(reqBytes.data() + reqCursor, 0, colourOutputs);
        reqCursor += vec4Bytes;
        for (const size_t idx : colourOutputs) {
            readbackBytes(*readBufs[idx].Get(), out.data() + outCursor, vec4Bytes);
            if (idx == 0) verifyLanes({out.data() + outCursor, vec4Bytes}, pixelCount);
            outCursor += vec4Bytes;
        }
    }

    constexpr std::array<size_t, 1> bloomOutputs{3};
    for (uint32_t i = 0; i < req.bloomCount; ++i) {
        dispatchCase(reqBytes.data() + reqCursor, CB_STRIDE, bloomOutputs);
        reqCursor += vec4Bytes;
        readbackBytes(*readBufs[3].Get(), out.data() + outCursor, vec4Bytes);
        verifyLanes({out.data() + outCursor, vec4Bytes}, pixelCount);
        outCursor += vec4Bytes;
    }

    if (outCursor != out.size() || reqCursor != reqBytes.size())
        throw std::runtime_error("Probe protocol length mismatch");
    std::ofstream file(std::filesystem::path(argv[5]), std::ios::binary | std::ios::trunc);
    file.write(reinterpret_cast<const char*>(out.data()), static_cast<std::streamsize>(out.size()));
    file.close();
    if (!file) throw std::runtime_error("Failed writing native response");
    return 0;
}

} // namespace

int wmain(int argc, wchar_t** argv) {
    try {
        return run(argc, argv);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "native finish probe error: %s\n", e.what());
        return 1;
    }
}
