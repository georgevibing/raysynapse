// Signed AMD FSR reference on recorded input. Windows-only, opt-in, no window.
#include "host.hpp"
#include "passes.hpp"
#include "recorded.hpp"
#include <ffx_api.h>
#include <ffx_upscale.h>
#include <dx12/ffx_api_dx12.h>
#include <wintrust.h>
#include <softpub.h>
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <limits>
#include <map>
#include <memory>
#include <regex>
#include <stdexcept>
#include <thread>

namespace upscale_reference {
namespace fs = std::filesystem;
using raysynapse::gpu::upscaling::Extent;
namespace {
void require(bool value, const std::string& message) { if (!value) throw std::runtime_error(message); }
void ffxCheck(ffxReturnCode_t value, const char* operation) {
    if (value != FFX_API_RETURN_OK) throw std::runtime_error(std::string(operation) + ": FFX code " + std::to_string(value));
}
struct Options {
    std::string mode = "runtime", expectedVersion, sequence, optimization = "-O3";
    fs::path dlls, input, output, sdk = UPSCALING_FFX_KITS, dxc, source = UPSCALING_SOURCE_ROOT;
    bool software = false, debug = false;
};
Options arguments(int argc, wchar_t** argv) {
    Options result;
    for (int i = 1; i < argc; i += 2) {
        require(i + 1 < argc, "each option needs a value");
        const std::wstring name = argv[i]; const fs::path value = argv[i + 1];
        if (name == L"--mode") result.mode = value.string();
        else if (name == L"--dll-dir") result.dlls = value;
        else if (name == L"--input") result.input = value;
        else if (name == L"--output") result.output = value;
        else if (name == L"--expected-version") result.expectedVersion = value.string();
        else if (name == L"--sequence") result.sequence = value.string();
        else if (name == L"--sdk") result.sdk = value;
        else if (name == L"--dxc") result.dxc = value;
        else if (name == L"--adapter") {
            require(value == L"hardware" || value == L"software", "--adapter must be hardware or software");
            result.software = value == L"software";
        }
        else if (name == L"--dxc-optimization") {
            require(value == L"-O3" || value == L"-O1" || value == L"-O0" || value == L"-Od", "--dxc-optimization must be -O3, -O1, -O0 or -Od");
            result.optimization = value.string();
        }
        else if (name == L"--debug") {
            require(value == L"on" || value == L"off", "--debug must be on or off");
            result.debug = value == L"on";
        }
        else throw std::runtime_error("unknown option: " + fs::path(name).string());
    }
    require(result.mode == "runtime" || result.mode == "passes", "--mode must be runtime or passes");
    require(!result.input.empty() && !result.output.empty(), "supply --input and --output folders");
    result.input = fs::canonical(result.input); result.output = fs::weakly_canonical(fs::absolute(result.output));
    const auto within = [](const fs::path& child, const fs::path& parent) {
        // Windows paths compare case-insensitively; lexical path equality alone
        // could allow an output spelling that overwrites its own input tree.
        auto item = child.begin();
        for (auto part = parent.begin(); part != parent.end(); ++part, ++item)
            if (item == child.end() || _wcsicmp(item->c_str(),part->c_str()) != 0) return false;
        return true;
    };
    require(!within(result.input,result.output) && !within(result.output,result.input), "input and output folders must not overlap");
    if (result.mode == "runtime") {
        require(!result.dlls.empty(), "runtime mode needs --dll-dir");
        require(std::regex_match(result.expectedVersion,std::regex(R"(3\.1\.[0-9]+)")), "--expected-version must name the exact FSR 3.1 patch, for example 3.1.6");
    } else require(!result.dxc.empty(), "passes mode needs --dxc pointing to the local DXC executable");
    return result;
}
struct Sequence { std::string name; std::vector<fs::path> frames; };
std::vector<Sequence> sequences(const Options& options) {
    std::vector<Sequence> result;
    for (const auto& entry : fs::directory_iterator(options.input)) {
        if (!entry.is_directory()) continue;
        const auto name = entry.path().filename().string();
        if (!options.sequence.empty() && name != options.sequence) continue;
        Sequence sequence{name,{}};
        for (const auto& file : fs::directory_iterator(entry.path())) {
            if (file.path().extension() != L".rsup") continue;
            require(file.is_regular_file() && std::regex_match(file.path().stem().string(),std::regex("[0-9]{4}")), "input frames must be named 0001.rsup through 9999.rsup");
            sequence.frames.push_back(file.path());
        }
        if (sequence.frames.empty()) continue;
        std::sort(sequence.frames.begin(),sequence.frames.end());
        require(sequence.frames.size() <= 240, "reference sequence exceeds 240 frames");
        for (std::size_t i = 0; i < sequence.frames.size(); ++i)
            require(std::stoul(sequence.frames[i].stem().string()) == i + 1, "sequence must contain contiguous 1-based frames: " + name);
        result.push_back(std::move(sequence));
    }
    std::sort(result.begin(),result.end(),[](const auto& a, const auto& b) { return a.name < b.name; });
    require(!result.empty(), "no recorded sequences matched --input/--sequence");
    return result;
}
// Whole-command and per-sequence guards also cover stalled driver/provider calls.
class DeadlineGuard {
    std::mutex mutex; std::condition_variable cv; bool finished = false;
    std::thread watchdog;
  public:
    Deadline value;
    DeadlineGuard(std::chrono::seconds budget,UINT exitCode):value(std::chrono::steady_clock::now()+budget) {
      watchdog=std::thread([this,exitCode] {
        std::unique_lock lock(mutex);
        if (!cv.wait_until(lock,value,[this] { return finished; })) {
            // Do not write to stdout/stderr here: a blocked pipe or stream lock
            // must not delay termination. Exit124=command, exit2=sequence.
            TerminateProcess(GetCurrentProcess(),exitCode);
        }
    }); }
    ~DeadlineGuard() { { std::lock_guard lock(mutex); finished = true; } cv.notify_all(); watchdog.join(); }
};
struct FileHandle {
    HANDLE value = INVALID_HANDLE_VALUE;
    ~FileHandle() { if (value != INVALID_HANDLE_VALUE) CloseHandle(value); }
};
bool signedByAmd(const fs::path& path, HANDLE handle) {
    // Same cache-only WinVerifyTrust + signer-subject approach as the existing
    // D3D12 optional vendor adapter. Open handles deny replacement until unload.
    WINTRUST_FILE_INFO file{}; file.cbStruct=sizeof(file); file.pcwszFilePath=path.c_str(); file.hFile=handle;
    WINTRUST_DATA data{}; data.cbStruct=sizeof(data); data.dwUIChoice=WTD_UI_NONE; data.fdwRevocationChecks=WTD_REVOKE_NONE;
    data.dwUnionChoice=WTD_CHOICE_FILE; data.pFile=&file; data.dwStateAction=WTD_STATEACTION_VERIFY;
    data.dwProvFlags=WTD_CACHE_ONLY_URL_RETRIEVAL;
    GUID policy=WINTRUST_ACTION_GENERIC_VERIFY_V2; bool valid=false;
    if (WinVerifyTrust(nullptr,&policy,&data)==ERROR_SUCCESS) {
        auto* state=WTHelperProvDataFromStateData(data.hWVTStateData);
        auto* signer=state?WTHelperGetProvSignerFromChain(state,0,FALSE,0):nullptr;
        auto* cert=signer?WTHelperGetProvCertFromChain(signer,0):nullptr;
        wchar_t subject[256]{};
        if (cert && cert->pCert && CertGetNameStringW(cert->pCert,CERT_NAME_SIMPLE_DISPLAY_TYPE,0,nullptr,subject,256)>1)
            valid=wcscmp(subject,L"Advanced Micro Devices")==0; // As in the certificate of SDK 2.4.0.
    }
    data.dwStateAction=WTD_STATEACTION_CLOSE; WinVerifyTrust(nullptr,&policy,&data);
    return valid;
}
class Runtime {
    std::array<FileHandle,2> held;
    HMODULE loader=nullptr, provider=nullptr;
    DLL_DIRECTORY_COOKIE directory=nullptr;
    void unload() noexcept {
        if(loader) { FreeLibrary(loader); loader=nullptr; }
        if(provider) { FreeLibrary(provider); provider=nullptr; }
        if(directory) { RemoveDllDirectory(directory); directory=nullptr; }
    }
  public:
    PfnFfxCreateContext create=nullptr; PfnFfxDestroyContext destroy=nullptr;
    PfnFfxQuery query=nullptr; PfnFfxDispatch dispatch=nullptr;
    std::uint64_t versionId=0; std::string versionName;
    Runtime(Device& gpu, const Options& options) {
      try {
        const auto folder=fs::absolute(options.dlls).lexically_normal();
        require(folder.is_absolute() && !folder.native().starts_with(L"\\\\") && GetDriveTypeW(folder.root_path().c_str())==DRIVE_FIXED,"DLL folder must be a local fixed drive");
        auto part=folder.root_path();
        for (const auto& name : folder.relative_path()) {
            part/=name; const auto attributes=GetFileAttributesW(part.c_str());
            require(attributes!=INVALID_FILE_ATTRIBUTES && !(attributes&FILE_ATTRIBUTE_REPARSE_POINT),"DLL path must not contain a reparse point");
        }
        constexpr std::array names{L"amd_fidelityfx_upscaler_dx12.dll",L"amd_fidelityfx_loader_dx12.dll"};
        for (const auto& entry : fs::directory_iterator(folder)) if (_wcsicmp(entry.path().extension().c_str(),L".dll")==0)
            require(std::any_of(names.begin(),names.end(),[&](const auto* name) { return _wcsicmp(entry.path().filename().c_str(),name)==0; }),"dedicated runtime folder contains an unexpected DLL");
        for (unsigned i=0;i<names.size();++i) {
            const auto path=folder/names[i];
            const auto attributes=GetFileAttributesW(path.c_str());
            require(attributes!=INVALID_FILE_ATTRIBUTES && !(attributes&(FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_DIRECTORY)),"missing or redirected AMD DLL");
            held[i].value=CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
            require(held[i].value!=INVALID_HANDLE_VALUE && signedByAmd(path,held[i].value),"AMD DLL signature verification failed: "+path.filename().string());
        }
        require(SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32|LOAD_LIBRARY_SEARCH_USER_DIRS)!=FALSE,"SetDefaultDllDirectories failed");
        directory=AddDllDirectory(folder.c_str()); require(directory!=nullptr,"AddDllDirectory failed");
        provider=LoadLibraryExW((folder/names[0]).c_str(),nullptr,LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR|LOAD_LIBRARY_SEARCH_SYSTEM32);
        loader=LoadLibraryExW((folder/names[1]).c_str(),nullptr,LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR|LOAD_LIBRARY_SEARCH_SYSTEM32);
        require(provider && loader,"verified AMD runtime could not load");
        create=reinterpret_cast<PfnFfxCreateContext>(GetProcAddress(loader,"ffxCreateContext"));
        destroy=reinterpret_cast<PfnFfxDestroyContext>(GetProcAddress(loader,"ffxDestroyContext"));
        query=reinterpret_cast<PfnFfxQuery>(GetProcAddress(loader,"ffxQuery"));
        dispatch=reinterpret_cast<PfnFfxDispatch>(GetProcAddress(loader,"ffxDispatch"));
        require(create && destroy && query && dispatch,"AMD runtime exports are incomplete");
        std::uint64_t count=0;
        ffxQueryDescGetVersions versions{}; versions.header.type=FFX_API_QUERY_DESC_TYPE_GET_VERSIONS;
        versions.createDescType=FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE; versions.device=gpu.device.Get(); versions.outputCount=&count;
        ffxCheck(query(nullptr,&versions.header),"ffxQuery versions count");
        require(count>0 && count<=64,"invalid AMD version count");
        std::vector<std::uint64_t> ids(static_cast<std::size_t>(count)); std::vector<const char*> labels(ids.size());
        versions.versionIds=ids.data(); versions.versionNames=labels.data();
        ffxCheck(query(nullptr,&versions.header),"ffxQuery versions"); require(count<=ids.size(),"AMD version count grew during query");
        const std::regex version("(^|[^0-9.])"+std::regex_replace(options.expectedVersion,std::regex("\\."),"\\.")+"([^0-9.]|$)");
        unsigned matched=0;
        for (std::size_t i=0;i<count;++i) {
            require(labels[i]!=nullptr,"AMD returned a null provider name");
            std::cout << "PROVIDER available id=" << ids[i] << " name=" << labels[i] << '\n';
            if (std::regex_search(labels[i],version)) { versionId=ids[i]; versionName=labels[i]; ++matched; }
        }
        require(matched==1,"exact requested FSR 3.1 provider was absent or ambiguous");
      } catch(...) { unload(); throw; }
    }
    ~Runtime() { unload(); }
};

// FFX's DX12 callbacks have no user pointer. This single-device test host owns
// exactly one context and routes every callback through its active allocator.
class ProviderAllocator {
    static inline ProviderAllocator* active=nullptr;
    Device& gpu;
    std::mutex mutex;
    std::map<ID3D12Resource*,std::uint64_t> resources;
    std::map<ID3D12Heap*,std::uint64_t> heaps;
  public:
    explicit ProviderAllocator(Device& device):gpu(device) { require(active==nullptr,"one AMD context allocator at a time"); active=this; }
    ~ProviderAllocator() {
        for(auto [resource,bytes]:resources) { resource->Release(); gpu.release(bytes); }
        for(auto [heap,bytes]:heaps) { heap->Release(); gpu.release(bytes); }
        active=nullptr;
    }
    static ffxReturnCode_t resource(std::uint32_t,D3D12_RESOURCE_STATES state,const D3D12_HEAP_PROPERTIES* props,const D3D12_RESOURCE_DESC* wanted,const FfxApiResourceDescription*,const D3D12_CLEAR_VALUE* clear,ID3D12Resource** out) {
        if(!active || !props || !wanted || !out)return FFX_API_RETURN_ERROR_PARAMETER;
        auto larger=*wanted; const auto* desc=&larger;
        if(larger.Dimension==D3D12_RESOURCE_DIMENSION_BUFFER && props->Type==D3D12_HEAP_TYPE_UPLOAD)larger.Width+=active->gpu.reach();
        *out=nullptr; std::uint64_t bytes=0; bool reserved=false;
        try {
            auto& a=*active; std::lock_guard lock(a.mutex);
            bytes=a.gpu.device->GetResourceAllocationInfo(0,1,desc).SizeInBytes;
            a.gpu.reserve(bytes); reserved=true;
            check(a.gpu.device->CreateCommittedResource(props,D3D12_HEAP_FLAG_NONE,desc,state,clear,IID_PPV_ARGS(out)),"AMD resource allocation");
            a.resources.emplace(*out,bytes); return FFX_API_RETURN_OK;
        } catch(...) { if(*out) { (*out)->Release(); *out=nullptr; } if(reserved)active->gpu.release(bytes); return FFX_API_RETURN_ERROR_MEMORY; }
    }
    static ffxReturnCode_t freeResource(std::uint32_t,ID3D12Resource* resource) {
        if(!active)return FFX_API_RETURN_ERROR_PARAMETER;
        if(!resource)return FFX_API_RETURN_OK;
        auto& a=*active; std::lock_guard lock(a.mutex); const auto it=a.resources.find(resource);
        if(it==a.resources.end())return FFX_API_RETURN_ERROR_PARAMETER;
        resource->Release(); a.gpu.release(it->second); a.resources.erase(it); return FFX_API_RETURN_OK;
    }
    static ffxReturnCode_t heap(std::uint32_t,const D3D12_HEAP_DESC* desc,bool,ID3D12Heap** out,std::uint64_t* offset) {
        if(!active || !desc || !out || !offset)return FFX_API_RETURN_ERROR_PARAMETER;
        *out=nullptr; bool reserved=false;
        try {
            auto& a=*active; std::lock_guard lock(a.mutex); a.gpu.reserve(desc->SizeInBytes); reserved=true;
            check(a.gpu.device->CreateHeap(desc,IID_PPV_ARGS(out)),"AMD heap allocation");
            a.heaps.emplace(*out,desc->SizeInBytes); *offset=0; return FFX_API_RETURN_OK;
        } catch(...) { if(*out){(*out)->Release();*out=nullptr;} if(reserved)active->gpu.release(desc->SizeInBytes); return FFX_API_RETURN_ERROR_MEMORY; }
    }
    static ffxReturnCode_t freeHeap(std::uint32_t,ID3D12Heap* heap,std::uint64_t,std::uint64_t) {
        if(!active)return FFX_API_RETURN_ERROR_PARAMETER;
        if(!heap)return FFX_API_RETURN_OK;
        auto& a=*active; std::lock_guard lock(a.mutex); const auto it=a.heaps.find(heap);
        if(it==a.heaps.end())return FFX_API_RETURN_ERROR_PARAMETER;
        heap->Release(); a.gpu.release(it->second); a.heaps.erase(it); return FFX_API_RETURN_OK;
    }
};
struct Resource {
    Device* gpu=nullptr; ComPtr<ID3D12Resource> value; std::uint64_t bytes=0;
    D3D12_RESOURCE_STATES state=D3D12_RESOURCE_STATE_COMMON;
    Resource()=default; Resource(const Resource&)=delete; Resource& operator=(const Resource&)=delete;
    Resource(Resource&& other) noexcept:gpu(other.gpu),value(std::move(other.value)),bytes(other.bytes),state(other.state){other.gpu=nullptr;}
    ~Resource(){value.Reset();if(gpu)gpu->release(bytes);}
};
Resource allocate(Device& gpu,D3D12_RESOURCE_DESC desc,D3D12_HEAP_TYPE type,D3D12_RESOURCE_STATES state) {
    Resource r; r.state=state; r.bytes=gpu.device->GetResourceAllocationInfo(0,1,&desc).SizeInBytes;
    gpu.reserve(r.bytes); r.gpu=&gpu; D3D12_HEAP_PROPERTIES props{}; props.Type=type; props.CreationNodeMask=props.VisibleNodeMask=1;
    check(gpu.device->CreateCommittedResource(&props,D3D12_HEAP_FLAG_NONE,&desc,state,nullptr,IID_PPV_ARGS(&r.value)),"host resource allocation");
    return r;
}
Resource texture(Device& gpu,Extent size,DXGI_FORMAT format,bool output=false) {
    D3D12_RESOURCE_DESC desc{};desc.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D;desc.Width=size.width;desc.Height=size.height;
    desc.DepthOrArraySize=1;desc.MipLevels=1;desc.Format=format;desc.SampleDesc.Count=1;
    desc.Flags=output?D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS:D3D12_RESOURCE_FLAG_NONE;
    return allocate(gpu,desc,D3D12_HEAP_TYPE_DEFAULT,output?D3D12_RESOURCE_STATE_UNORDERED_ACCESS:D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
}
Resource buffer(Device& gpu,std::uint64_t bytes,D3D12_HEAP_TYPE heap) {
    D3D12_RESOURCE_DESC desc{};desc.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;desc.Width=bytes;desc.Height=1;
    desc.DepthOrArraySize=1;desc.MipLevels=1;desc.SampleDesc.Count=1;desc.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    return allocate(gpu,desc,heap,heap==D3D12_HEAP_TYPE_UPLOAD?D3D12_RESOURCE_STATE_GENERIC_READ:D3D12_RESOURCE_STATE_COPY_DEST);
}
void transition(Device& gpu,Resource& r,D3D12_RESOURCE_STATES state) {
    if(r.state==state)return;
    D3D12_RESOURCE_BARRIER b{};b.Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition={r.value.Get(),D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,r.state,state};
    gpu.list->ResourceBarrier(1,&b);r.state=state;
}
Resource upload(Device& gpu,Resource& texture,std::span<const std::byte> data,unsigned bytesPerPixel) {
    const auto desc=texture.value->GetDesc();D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};std::uint64_t bytes=0;
    gpu.device->GetCopyableFootprints(&desc,0,1,0,&footprint,nullptr,nullptr,&bytes);
    require(data.size()==desc.Width*desc.Height*bytesPerPixel,"upload plane byte count");
    auto staging=buffer(gpu,bytes,D3D12_HEAP_TYPE_UPLOAD);void* mapped=nullptr;D3D12_RANGE empty{};
    check(staging.value->Map(0,&empty,&mapped),"upload Map");
    for(unsigned y=0;y<desc.Height;++y)std::memcpy(static_cast<std::byte*>(mapped)+std::size_t(y)*footprint.Footprint.RowPitch,data.data()+std::size_t(y)*desc.Width*bytesPerPixel,std::size_t(desc.Width)*bytesPerPixel);
    staging.value->Unmap(0,nullptr);transition(gpu,texture,D3D12_RESOURCE_STATE_COPY_DEST);
    D3D12_TEXTURE_COPY_LOCATION to{};to.pResource=texture.value.Get();to.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    D3D12_TEXTURE_COPY_LOCATION from{};from.pResource=staging.value.Get();from.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;from.PlacedFootprint=footprint;
    gpu.list->CopyTextureRegion(&to,0,0,0,&from,nullptr);transition(gpu,texture,D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);return staging;
}
struct Projection { float nearPlane,farPlane,verticalFov; };
Projection projection(const RecordedFrame& f) {
    const auto a=f.deviceToViewDepth[0],b=f.deviceToViewDepth[1];
    const float z0=b/-a,z1=b/(1-a);Projection p{std::min(z0,z1),std::max(z0,z1),2*std::atan(f.deviceToViewDepth[3])};
    require(std::isfinite(p.nearPlane)&&std::isfinite(p.farPlane)&&p.nearPlane>0&&p.farPlane>p.nearPlane,"recorded perspective must have recoverable finite near/far planes");
    require((f.invertedDepth?z1:z0)==p.nearPlane,"recorded depth inversion does not match projection");
    const auto close=[](float x,float y){return std::abs(x-y)<=2e-6f*std::max(1.f,std::abs(y));};
    // AMD stores horizontal tanHalfFOV in its constants while its dispatch API
    // receives vertical FOV; depth.z/depth.w hold horizontal/vertical tangents.
    require(close(f.deviceToViewDepth[2],f.tanHalfFov)&&close(f.deviceToViewDepth[3]*float(f.renderSize.width)/float(f.renderSize.height),f.tanHalfFov),"recorded perspective xy/FOV/aspect are inconsistent");
    return p;
}
class RuntimeSequence {
    Device& gpu;Runtime& api;ProviderAllocator allocations;
    ffxContext context=nullptr;
    ffxCreateContextDescUpscale create{};ffxCreateBackendDX12Desc backend{};ffxCreateContextDescUpscaleVersion apiVersion{};
    ffxCreateBackendDX12AllocationCallbacksDesc callbacks{};ffxOverrideVersion overrideVersion{};
    Extent render,output,scene;bool inverted;
    Resource color,depth,motion,reactive,transparency,exposure,result;
  public:
    RuntimeSequence(Device& device,Runtime& runtime,const RecordedFrame& f):gpu(device),api(runtime),allocations(device),render(f.renderSize),output(f.outputSize),scene(f.sceneSize),inverted(f.invertedDepth),
        color(texture(gpu,render,DXGI_FORMAT_R16G16B16A16_FLOAT)),depth(texture(gpu,render,DXGI_FORMAT_R32_FLOAT)),motion(texture(gpu,render,DXGI_FORMAT_R16G16_FLOAT)),
        reactive(texture(gpu,scene,DXGI_FORMAT_R8_UNORM)),transparency(texture(gpu,scene,DXGI_FORMAT_R8_UNORM)),exposure(texture(gpu,{1,1},DXGI_FORMAT_R32_FLOAT)),result(texture(gpu,output,DXGI_FORMAT_R16G16B16A16_FLOAT,true)) {
        (void)projection(f);
        overrideVersion.header.type=FFX_API_DESC_TYPE_OVERRIDE_VERSION;overrideVersion.versionId=api.versionId;
        callbacks.header={FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_DX12_ALLOCATION_CALLBACKS,&overrideVersion.header};
        callbacks.pfnFfxResourceAllocator=ProviderAllocator::resource;callbacks.pfnFfxResourceDeallocator=ProviderAllocator::freeResource;
        callbacks.pfnFfxHeapAllocator=ProviderAllocator::heap;callbacks.pfnFfxHeapDeallocator=ProviderAllocator::freeHeap;
        apiVersion.header={FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE_VERSION,&callbacks.header};apiVersion.version=FFX_UPSCALER_VERSION;
        backend.header={FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_DX12,&apiVersion.header};backend.device=gpu.device.Get();
        create.header={FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE,&backend.header};
        create.flags=FFX_UPSCALE_ENABLE_HIGH_DYNAMIC_RANGE|(inverted?FFX_UPSCALE_ENABLE_DEPTH_INVERTED:0);
        create.maxRenderSize={render.width,render.height};create.maxUpscaleSize={output.width,output.height};
        FfxApiEffectMemoryUsage estimate{};ffxQueryDescUpscaleGetGPUMemoryUsageV2 query{};
        query.header={FFX_API_QUERY_DESC_TYPE_UPSCALE_GPU_MEMORY_USAGE_V2,&overrideVersion.header};query.device=gpu.device.Get();
        query.maxRenderSize=create.maxRenderSize;query.maxUpscaleSize=create.maxUpscaleSize;query.flags=create.flags;query.gpuMemoryUsageUpscaler=&estimate;
        ffxCheck(api.query(nullptr,&query.header),"AMD pre-create memory query");
        require(estimate.totalUsageInBytes<=memoryLimit-gpu.memoryBytes(),"AMD context estimate exceeds 512 MiB with host resources");
        try {
            ffxCheck(api.create(&context,&create.header,nullptr),"ffxCreateContext");
            ffxQueryGetProviderVersion selected{};selected.header.type=FFX_API_QUERY_DESC_TYPE_GET_PROVIDER_VERSION;
            ffxCheck(api.query(&context,&selected.header),"AMD selected provider query");
            require(selected.versionId==api.versionId&&selected.versionName&&api.versionName==selected.versionName,"AMD context selected a different provider");
            std::cout<<"PROVIDER selected id="<<selected.versionId<<" name="<<selected.versionName<<'\n';gpu.checkMemory();
        } catch(...) { if(context)api.destroy(&context,nullptr);throw; }
    }
    ~RuntimeSequence(){if(context)api.destroy(&context,nullptr);}
    std::vector<std::uint16_t> run(const RecordedFrame& f,float preExposure,Deadline deadline) {
        require(f.renderSize==render&&f.outputSize==output&&f.sceneSize==scene&&f.invertedDepth==inverted,"sequence changes resource size or depth convention; split it into another sequence");
        const auto p=projection(f);const auto r=std::size_t(render.width)*render.height,d=std::size_t(scene.width)*scene.height;
        std::vector<float> z(r);std::vector<std::uint16_t> mv(2*r);std::vector<std::uint8_t> react(d),trans(d);
        for(unsigned y=0;y<render.height;++y)for(unsigned x=0;x<render.width;++x){const auto to=std::size_t(y)*render.width+x,from=std::size_t(y)*scene.width+x;z[to]=f.depth[from];mv[2*to]=f.motion[4*from];mv[2*to+1]=f.motion[4*from+1];}
        for(std::size_t i=0;i<d;++i){react[i]=f.masks[2*i];trans[i]=f.masks[2*i+1];}
        gpu.begin();std::vector<Resource> staging;staging.reserve(7);
        staging.push_back(upload(gpu,color,std::as_bytes(std::span(f.color)),8));staging.push_back(upload(gpu,depth,std::as_bytes(std::span(z)),4));
        staging.push_back(upload(gpu,motion,std::as_bytes(std::span(mv)),4));staging.push_back(upload(gpu,reactive,std::as_bytes(std::span(react)),1));
        staging.push_back(upload(gpu,transparency,std::as_bytes(std::span(trans)),1));staging.push_back(upload(gpu,exposure,std::as_bytes(std::span(&f.exposure,1)),4));
        ffxDispatchDescUpscale dispatch{};dispatch.header.type=FFX_API_DISPATCH_DESC_TYPE_UPSCALE;dispatch.commandList=gpu.list.Get();
        dispatch.color=ffxApiGetResourceDX12(color.value.Get());dispatch.depth=ffxApiGetResourceDX12(depth.value.Get());dispatch.motionVectors=ffxApiGetResourceDX12(motion.value.Get());
        dispatch.exposure=ffxApiGetResourceDX12(exposure.value.Get());dispatch.reactive=ffxApiGetResourceDX12(reactive.value.Get());dispatch.transparencyAndComposition=ffxApiGetResourceDX12(transparency.value.Get());
        dispatch.output=ffxApiGetResourceDX12(result.value.Get(),FFX_API_RESOURCE_STATE_UNORDERED_ACCESS);
        dispatch.jitterOffset={f.jitter[0],f.jitter[1]};dispatch.motionVectorScale={float(render.width),float(render.height)};
        dispatch.renderSize={render.width,render.height};dispatch.upscaleSize={output.width,output.height};
        dispatch.enableSharpening=false;dispatch.sharpness=0;dispatch.frameTimeDelta=f.deltaTime*1000;dispatch.preExposure=preExposure;dispatch.reset=f.reset;
        dispatch.cameraNear=p.nearPlane;dispatch.cameraFar=p.farPlane;dispatch.cameraFovAngleVertical=p.verticalFov;dispatch.viewSpaceToMetersFactor=f.viewSpaceToMeters;dispatch.flags=0;
        ffxCheck(api.dispatch(&context,&dispatch.header),"ffxDispatch");
        transition(gpu,result,D3D12_RESOURCE_STATE_COPY_SOURCE);const auto desc=result.value->GetDesc();D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};std::uint64_t bytes=0;
        gpu.device->GetCopyableFootprints(&desc,0,1,0,&footprint,nullptr,nullptr,&bytes);auto readback=buffer(gpu,bytes,D3D12_HEAP_TYPE_READBACK);
        D3D12_TEXTURE_COPY_LOCATION from{};from.pResource=result.value.Get();from.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        D3D12_TEXTURE_COPY_LOCATION to{};to.pResource=readback.value.Get();to.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;to.PlacedFootprint=footprint;
        gpu.list->CopyTextureRegion(&to,0,0,0,&from,nullptr);transition(gpu,result,D3D12_RESOURCE_STATE_UNORDERED_ACCESS);gpu.submitAndWait(deadline);
        std::vector<std::uint16_t> pixels(std::size_t(output.width)*output.height*4);void* mapped=nullptr;D3D12_RANGE range{0,static_cast<SIZE_T>(bytes)};
        check(readback.value->Map(0,&range,&mapped),"readback Map");
        for(unsigned y=0;y<output.height;++y)std::memcpy(pixels.data()+std::size_t(y)*output.width*4,static_cast<std::byte*>(mapped)+std::size_t(y)*footprint.Footprint.RowPitch,std::size_t(output.width)*8);
        D3D12_RANGE empty{};readback.value->Unmap(0,&empty);return pixels;
    }
};
std::string jsonString(const std::string& value) {
    std::string result="\"";constexpr char hex[]="0123456789abcdef";
    for(const unsigned char c:value) {
        if(c=='\"'||c=='\\'){result+='\\';result+=static_cast<char>(c);}
        else if(c<32){result+="\\u00";result+=hex[c>>4];result+=hex[c&15];}
        else result+=static_cast<char>(c);
    }
    return result+'\"';
}
void provenance(const Options& options,const Device& gpu,const Runtime* api) {
    const auto apiVersion=std::to_string(FFX_UPSCALER_VERSION_MAJOR)+'.'+std::to_string(FFX_UPSCALER_VERSION_MINOR)+'.'+std::to_string(FFX_UPSCALER_VERSION_PATCH);
    const auto& desc = gpu.adapterDescription();
    const auto adapterIdentity = "{\"vendorId\":" + std::to_string(desc.VendorId) + ",\"deviceId\":" + std::to_string(desc.DeviceId) +
        ",\"subSysId\":" + std::to_string(desc.SubSysId) + ",\"revision\":" + std::to_string(desc.Revision) +
        ",\"luid\":{\"low\":" + std::to_string(desc.AdapterLuid.LowPart) + ",\"high\":" + std::to_string(desc.AdapterLuid.HighPart) + "}}";
    const std::string text="{\n  \"schema\": 1,\n  \"mode\": "+jsonString(options.mode)+",\n  \"backend\": \"Direct3D12\",\n  \"adapter\": "+jsonString(gpu.adapterName())+
        ",\n  \"adapterIdentity\": " + adapterIdentity + ",\n  \"softwareAdapter\": " + (options.software ? "true" : "false") +
        ",\n  \"expectedVersion\": "+jsonString(options.expectedVersion)+",\n  \"provider\": {\"id\": "+jsonString(api?std::to_string(api->versionId):"")+", \"name\": "+jsonString(api?api->versionName:"AMD original HLSL")+
        "},\n  \"sdk\": {\"configured\": true, \"headers\": \"external Kits/FidelityFX\", \"apiVersion\": "+jsonString(apiVersion)+"},\n  \"automaticExposure\": false,\n  \"sharpening\": false,\n  \"debug\": " + (options.debug ? "true" : "false") + "\n}\n";
    writeBytes(options.output/"reference.json",std::as_bytes(std::span(text.data(),text.size())));
}
} // namespace

int run(int argc,wchar_t** argv) {
    static_assert(std::endian::native==std::endian::little);
    const auto options=arguments(argc,argv);DeadlineGuard commandTimer(std::chrono::seconds(options.software?1200:295),124);const auto input=sequences(options);Device gpu(options.software,options.debug);
    std::unique_ptr<Runtime> api;if(options.mode=="runtime")api=std::make_unique<Runtime>(gpu,options);
    for(const auto& sequence:input) {
        const auto destination=options.output/sequence.name;
        gpu.resetStats();
        std::unique_ptr<Passes> passes;
        if(options.mode=="passes")passes=std::make_unique<Passes>(gpu,options.sdk,options.dxc,options.source,destination,options.optimization);
        DeadlineGuard timer(gpu.slower(std::chrono::seconds(55)),2);const auto started=std::chrono::steady_clock::now();std::unique_ptr<RuntimeSequence> runtime;float preExposure=1;
        std::array<float,2> previousJitter{};
        for(std::size_t index=0;index<sequence.frames.size();++index) {
            const auto& path=sequence.frames[index];const auto stem=path.stem().string();
            const auto bytes=readBytes(path);const auto frame=decodeRecorded(bytes);
            require(index!=0||(frame.reset&&frame.deltaPreExposure==1),"first sequence frame must reset with deltaPreExposure=1");
            require(frame.previousJitter==previousJitter,"recorded previousJitter must match the preceding frame (zero on the first frame)");
            previousJitter=frame.jitter;
            if(index)preExposure*=frame.deltaPreExposure;
            require(std::isfinite(preExposure)&&preExposure>0,"recorded cumulative preExposure overflow or underflow");
            const auto exact=readBytes(path.parent_path()/(stem+".reference.rgb32f"));
            require(exact.size()==std::uint64_t(frame.outputSize.width)*frame.outputSize.height*12,"reference.rgb32f dimensions do not match recorded output");
            std::vector<std::uint16_t> output;
            if(passes)output=passes->run(frame,stem,preExposure,timer.value);
            else {if(!runtime)runtime=std::make_unique<RuntimeSequence>(gpu,*api,frame);output=runtime->run(frame,preExposure,timer.value);}
            if(index==0)provenance(options,gpu,api.get());
            require(output.size()==std::uint64_t(frame.outputSize.width)*frame.outputSize.height*4,"reference output dimensions");
            writeBytes(destination/(stem+".rsup"),bytes);writeBytes(destination/(stem+".reference.rgb32f"),exact);
            writeBytes(destination/(stem+".rgba16f"),std::as_bytes(std::span(output)));
            std::cout<<"CHECK PASS: "<<sequence.name<<'/'<<stem<<" mode="<<options.mode<<" bytes="<<gpu.memoryBytes()<<'\n';
        }
        runtime.reset();passes.reset();
        const auto seconds=std::chrono::duration<double>(std::chrono::steady_clock::now()-started).count();
        std::cout<<"SEQUENCE "<<sequence.name<<" frames="<<sequence.frames.size()<<" seconds="<<seconds<<" peak_accounted_bytes="<<gpu.peakBytes()<<" peak_observed_local_bytes="<<gpu.observedPeakBytes()<<'\n';
    }
    return 0;
}
} // namespace upscale_reference
// A crash inside a driver leaves no message. Name the module and the place, the pictures show the rest.
LONG WINAPI crashed(EXCEPTION_POINTERS* now) {
    static LONG once=0; if(InterlockedExchange(&once,1))return EXCEPTION_EXECUTE_HANDLER;
    const auto& record=*now->ExceptionRecord; auto context=*now->ContextRecord;
    std::fprintf(stderr,"CRASH code=%08lx",record.ExceptionCode);
    if(record.ExceptionCode==EXCEPTION_ACCESS_VIOLATION && record.NumberParameters>1)
        std::fprintf(stderr," %s %p",record.ExceptionInformation[0]?"writes":"reads",reinterpret_cast<void*>(record.ExceptionInformation[1]));
    std::fputc('\n',stderr);
    for(unsigned depth=0;depth<24 && context.Rip;++depth) {
        HMODULE module=nullptr; wchar_t path[MAX_PATH]=L"program made at run time";
        if(GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,reinterpret_cast<LPCWSTR>(context.Rip),&module))GetModuleFileNameW(module,path,MAX_PATH);
        std::fprintf(stderr,"  %ls + %llx\n",path,static_cast<unsigned long long>(context.Rip-reinterpret_cast<DWORD64>(module)));
        DWORD64 base=0,frame=0; void* data=nullptr;
        const auto* entry=RtlLookupFunctionEntry(context.Rip,&base,nullptr);
        if(!entry)break;
        RtlVirtualUnwind(UNW_FLAG_NHANDLER,base,context.Rip,const_cast<PRUNTIME_FUNCTION>(entry),&context,&data,&frame,nullptr);
    }
    std::fflush(stderr); return EXCEPTION_EXECUTE_HANDLER;
}
int wmain(int argc,wchar_t** argv) {
    std::cout<<std::unitbuf; SetUnhandledExceptionFilter(crashed);
    try {return upscale_reference::run(argc,argv);}
    catch(const std::exception& e){std::cerr<<"CHECK FAIL: "<<e.what()<<'\n';return 1;}
}
