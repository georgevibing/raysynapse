// SPDX-License-Identifier: MIT
// Windows test host. The game scene and every exported diagnostic operation are
// shared with the browser diagnostic. No vendor files, custom shaders or loop enter raysynapse/.
#include <windows.h>
#include <d3d12.h>
#include <d3d12sdklayers.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>
// The headers of Windows define these words. Members and variables of the engine and the scene have them as names.
#undef near
#undef far
#undef small
#include "diagnostic.cpp"

namespace {
using Microsoft::WRL::ComPtr;
namespace fs = std::filesystem;
constexpr std::uint64_t memoryLimit = 1024ull * 1024 * 1024;
bool effectsRequested = false;
std::string softwarePart = "all";
double secondsSince(std::chrono::steady_clock::time_point began) {
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count();
}
std::string formatSeconds(double seconds) {
    char buffer[32];
    std::snprintf(buffer, sizeof(buffer), "%.2f", seconds);
    return buffer;
}
// Test-host instrumentation follows kit-check/refusals.cpp. ID3D12Device's
// published vtable slots are shared with the device created by Pipeline.
struct Observe {
    using Create = HRESULT(STDMETHODCALLTYPE*)(ID3D12Device*, const D3D12_HEAP_PROPERTIES*, D3D12_HEAP_FLAGS,
        const D3D12_RESOURCE_DESC*, D3D12_RESOURCE_STATES, const D3D12_CLEAR_VALUE*, REFIID, void**);
    using Compute = HRESULT(STDMETHODCALLTYPE*)(ID3D12Device*, const D3D12_COMPUTE_PIPELINE_STATE_DESC*, REFIID, void**);
    using Graphics = HRESULT(STDMETHODCALLTYPE*)(ID3D12Device*, const D3D12_GRAPHICS_PIPELINE_STATE_DESC*, REFIID, void**);
    using Root = HRESULT(STDMETHODCALLTYPE*)(ID3D12Device*, UINT, const void*, SIZE_T, REFIID, void**);
    static inline Create create = nullptr;
    static inline Compute compute = nullptr;
    static inline Graphics graphics = nullptr;
    static inline Root root = nullptr;
    static inline std::atomic<unsigned> allocations{0}, programs{0}, roots{0}, fourSamplePrograms{0};
    static inline bool refuse = false;
    static inline unsigned refused = 0;
    static inline std::atomic<unsigned> debugMessages{0};
    static inline ComPtr<ID3D12InfoQueue> messages;
    static HRESULT STDMETHODCALLTYPE make(ID3D12Device* self, const D3D12_HEAP_PROPERTIES* heap, D3D12_HEAP_FLAGS flags,
        const D3D12_RESOURCE_DESC* desc, D3D12_RESOURCE_STATES state, const D3D12_CLEAR_VALUE* clear, REFIID id, void** out) {
        ++allocations;
        if(!messages && nativeDebug) (void)self->QueryInterface(IID_PPV_ARGS(&messages));
        if(refuse && heap->Type == D3D12_HEAP_TYPE_DEFAULT) {
            refuse = false; ++refused; if(out) *out = nullptr; return E_OUTOFMEMORY;
        }
        return create(self,heap,flags,desc,state,clear,id,out);
    }
    static HRESULT STDMETHODCALLTYPE makeCompute(ID3D12Device* self,const D3D12_COMPUTE_PIPELINE_STATE_DESC* desc,REFIID id,void** out) {
        ++programs; return compute(self,desc,id,out);
    }
    static HRESULT STDMETHODCALLTYPE makeGraphics(ID3D12Device* self,const D3D12_GRAPHICS_PIPELINE_STATE_DESC* desc,REFIID id,void** out) {
        ++programs; if(desc->SampleDesc.Count == 4) ++fourSamplePrograms; return graphics(self,desc,id,out);
    }
    static HRESULT STDMETHODCALLTYPE makeRoot(ID3D12Device* self,UINT node,const void* bytes,SIZE_T length,REFIID id,void** out) {
        ++roots; return root(self,node,bytes,length,id,out);
    }
    static void install() {
        if(nativeDebug) {
            ComPtr<ID3D12Debug> debug;
            if(FAILED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug)))) throw std::runtime_error("D3D12 debug layer is unavailable");
            debug->EnableDebugLayer();
        }
        ComPtr<IDXGIFactory6> factory; ComPtr<IDXGIAdapter1> adapter; ComPtr<ID3D12Device> device;
        if(FAILED(CreateDXGIFactory2(0,IID_PPV_ARGS(&factory))) ||
           FAILED(nativeSoftware ? factory->EnumWarpAdapter(IID_PPV_ARGS(&adapter)) :
               factory->EnumAdapterByGpuPreference(0,DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE,IID_PPV_ARGS(&adapter))) ||
           FAILED(D3D12CreateDevice(adapter.Get(),D3D_FEATURE_LEVEL_12_0,IID_PPV_ARGS(&device))))
            throw std::runtime_error("No D3D12 device for the diagnostic");
        const auto hook=[&]<class F>(unsigned index,F& old,F replacement) {
            auto** entry=&(*reinterpret_cast<void***>(device.Get()))[index]; DWORD protection=0,ignored=0;
            if(!VirtualProtect(entry,sizeof(void*),PAGE_READWRITE,&protection)) throw std::runtime_error("Cannot observe D3D12 calls");
            old=reinterpret_cast<F>(*entry); *entry=reinterpret_cast<void*>(replacement);
            if(!VirtualProtect(entry,sizeof(void*),protection,&ignored)) throw std::runtime_error("Cannot restore D3D12 table protection");
        };
        hook(10,graphics,&makeGraphics); hook(11,compute,&makeCompute); hook(16,root,&makeRoot); hook(27,create,&make);
    }
    static void validation() {
        if(debugMessages) throw std::runtime_error("The D3D12 debug layer reported a message; see the native log");
        if(!messages) { if(nativeDebug && pipeline) throw std::runtime_error("No debug message queue was observed"); return; }
        const auto count=messages->GetNumStoredMessagesAllowedByRetrievalFilter();
        for(UINT64 i=0;i<count;++i) {
            SIZE_T size=0; (void)messages->GetMessage(i,nullptr,&size); std::vector<std::byte> bytes(size);
            auto* message=reinterpret_cast<D3D12_MESSAGE*>(bytes.data());
            if(SUCCEEDED(messages->GetMessage(i,message,&size)))
                throw std::runtime_error(std::string("D3D12 validation: ")+message->pDescription);
        }
        messages->ClearStoredMessages();
    }
};
unsigned viewWidth() { return nativeSoftware ? 480u : 1920u; }
unsigned viewHeight() { return nativeSoftware ? 270u : 1080u; }
unsigned frameCount() { return nativeSoftware ? (effectsRequested ? 24u : 12u) : 40u; }
// Authored geometry goes through the camera, resolve and FSR, before the HUD.
// A red panel above a blue panel gives the CPU an independent upright reference;
// it cannot agree with a vertically flipped stock capture by accident.
void orientationScene(host::World& sceneWorld) {
    const glm::vec3 focus(0,.8f,0), eye=focus+glm::vec3(std::sin(.563f)*4,1.3f,std::cos(.563f)*4);
    const auto forward=glm::normalize(focus-eye), right=glm::normalize(glm::cross(forward,glm::vec3(0,1,0)));
    const auto up=glm::cross(right,forward);
    constexpr float distance=.75f;
    const float span=distance*std::tan(.8f/2);
    render::MeshBuilder builder;
    for(unsigned i=0;i<2;++i) {
        const float y=i ? -.65f : .65f;
        render::Geometry panel;
        for(const auto corner : {glm::vec2(-.14f,-.14f),glm::vec2(.14f,-.14f),glm::vec2(.14f,.14f),glm::vec2(-.14f,.14f)})
            panel.vertices.push_back({eye+forward*distance+right*((-.55f+corner.x)*span)+up*((y+corner.y)*span),
                -forward,{0,0},{right,1},{1,1,1,1}});
        panel.indices={0,1,2,0,2,3};
        const auto material=builder.material({.name=i ? "Upright blue lower marker" : "Upright red upper marker",
            .base=i ? glm::vec4(0,0,1,1) : glm::vec4(1,0,0,1),.doubleSided=true,.unlit=true});
        builder.mesh(std::move(panel),material);
    }
    (void)sceneWorld.stage.spawn(sceneWorld.stage.load(builder.finish(),"software diagnostic orientation reference"));
}
void require(bool ok,std::string_view error) { if(!ok) throw std::runtime_error(std::string(error)); }
void call(int ok) { if(!ok) throw std::runtime_error(diagnosticError()); }
void write(const fs::path& path,std::string_view text) {
    std::ofstream out(path,std::ios::binary); out.write(text.data(),std::streamsize(text.size()));
    if(!out) throw std::runtime_error("Cannot write "+path.string());
}
void memory() {
    const auto value=pipeline->memory();
    require(value.tracked && value.bytes <= memoryLimit && value.peak <= memoryLimit,"Tracked GPU memory exceeds 1 GiB");
    // A software adapter may expose no local-memory budget. Keep that value
    // absent in the report; the renderer's committed bytes/peak stay mandatory.
    require(nativeSoftware || value.used.has_value(),"DXGI did not report process GPU memory");
    if(value.used) require(*value.used <= memoryLimit,"DXGI process GPU memory exceeds 1 GiB");
    Observe::validation();
}
// What the check does now, for the message at the deadline. That thread reads it while this one may be stuck.
struct Doing {
    static inline char now[900]="starting";
    static void say(const std::string& what) { std::snprintf(now,sizeof(now),"%s",what.c_str()); }
};
struct Receipt { std::string firstState, refusalState = "null"; unsigned preparationPolls = 0; };
Receipt frame(unsigned number,unsigned width,unsigned height,unsigned flags,const fs::path& picture={}) {
    call(diagnosticFrame(number,width,height,flags));
    Receipt receipt{state(pipeline->upscaleState())};
    const auto rememberRefusal=[&] {
        const auto status=pipeline->upscaleState();
        if(status.reason==gpu::UpscaleReason::memoryRefused) receipt.refusalState=state(status);
    };
    rememberRefusal();
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(nativeSoftware ? 45 : 5);
    const auto ready=[&] {
        const auto status=pipeline->upscaleState();
        const bool finished=draws.views==1 || (!status.preparing && status.heldLastPicture);
        const auto targetState=target ? pipeline->upscaleState(0) : gpu::UpscaleState{};
        const bool targetReady=!target || (flags & 2) ||
            (!targetState.preparing && (targetState.outputWidth>0 || targetState.heldLastPicture));
        return finished && targetReady;
    };
    memory();
    while(!ready()) {
        require(receipt.preparationPolls<(nativeSoftware ? 22500u : 2500u) && std::chrono::steady_clock::now()<deadline,
                "Native logical frame exceeded its preparation deadline");
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
        if(receipt.preparationPolls%64==0)
            Doing::say("frame "+std::to_string(number)+" waits, poll "+std::to_string(receipt.preparationPolls)+": "+state(pipeline->upscaleState()));
        // Observe::refuse is one-shot. It stays armed only if no allocation has
        // reached it yet; retries never reset its counter or re-arm the failure.
        call(diagnosticRepeat(number,width,height,flags));
        ++receipt.preparationPolls; rememberRefusal(); memory();
    }
    // Never capture an unrendered cold view. A legitimate terminal refusal may
    // retain a completed picture and reports that in both first/final states.
    if(!picture.empty()) pipeline->capture(picture);
    memory(); return receipt;
}
void saveAdapter(const fs::path& out) {
    if(!pipeline) return;
    write(out/"adapter.json","{\"adapter\":"+jsonString(pipeline->adapter())+",\"debug\":"+(nativeDebug?"true":"false")+
        ",\"softwareAdapter\":"+(nativeSoftware?"true":"false")+",\"width\":"+std::to_string(viewWidth())+
        ",\"height\":"+std::to_string(viewHeight())+",\"frames\":"+std::to_string(frameCount())+",\"formatTier\":1}");
}
void settle(int mode,const fs::path& out,const char* label="warmup") {
    const auto began=std::chrono::steady_clock::now();
    unsigned quiet=0,known=Observe::programs;
    for(unsigned warm=0;warm<300;++warm) {
        Doing::say(std::string(label)+" draws preparation frame "+std::to_string(warm)+", compiling "+std::to_string(diagnosticCompiling())+
            ", programs "+std::to_string(unsigned(Observe::programs))+": "+state(pipeline->upscaleState()));
        frame(0,viewWidth(),viewHeight(),warm==0?1u:0u);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
        const auto s=pipeline->upscaleState();
        const bool ready=!diagnosticCompiling() && !s.preparing && (mode<=0 || s.active==gpu::UpscaleActive::fsr31);
        const unsigned now=Observe::programs; quiet=ready && now==known ? quiet+1 : 0; known=now;
        if(quiet==(nativeSoftware ? 2u : 30u)) {
            const auto file=nativeSoftware ? out/(std::string(label)+"-warmup.png") : out/"warmup.png";
            Doing::say(std::string(label)+" saves its first settled picture");
            pipeline->capture(file); memory();
            std::cout<<"SETTLED "<<label<<" elapsed="<<formatSeconds(secondsSince(began))<<"s warm="<<(warm+1)<<std::endl;
            return;
        }
    }
    throw std::runtime_error("Programs did not finish the required quiet preparation frames in 300 polls");
}
std::string sampled(unsigned frameNumber,unsigned width,unsigned height,unsigned flags,const fs::path& picture) {
    const unsigned allocations=Observe::allocations,programs=Observe::programs,roots=Observe::roots;
    const auto receipt=frame(frameNumber,width,height,flags);
    std::string result=diagnosticReport(); result.pop_back();
    result+=",\"firstState\":"+receipt.firstState+",\"refusalState\":"+receipt.refusalState+",\"preparationPolls\":"+std::to_string(receipt.preparationPolls)+",\"allocations\":"+std::to_string(unsigned(Observe::allocations)-allocations)+
        ",\"compilations\":"+std::to_string(unsigned(Observe::programs)-programs)+
        ",\"rootSignatures\":"+std::to_string(unsigned(Observe::roots)-roots)+"}";
    if(!picture.empty()) pipeline->capture(picture);
    memory(); return result;
}
void scenario(const fs::path& out,const char* name,int mode) {
    const auto began=std::chrono::steady_clock::now();
    std::cout<<"BEGIN "<<name<<std::endl;
    const unsigned before=Observe::programs,rootBefore=Observe::roots;
    if(!pipeline || !prepared || mode<0) { Observe::validation(); Observe::messages.Reset(); }
    call(diagnosticBegin(mode)); saveAdapter(out); settle(mode,out,name); call(diagnosticMeasure());
    write(out/(std::string(name)+"-programs.json"),"{\"created\":{\"pipelines\":"+std::to_string(unsigned(Observe::programs)-before)+
        ",\"rootSignatures\":"+std::to_string(unsigned(Observe::roots)-rootBefore)+"},\"total\":{\"pipelines\":"+std::to_string(unsigned(Observe::programs))+"}}");
    std::string frames="[";
    for(unsigned i=1;i<=frameCount();++i) {
        const bool keep=nativeSoftware || mode<=0 || i==1 || i==8 || i==40;
        const auto picture=out/(keep ? std::string(name)+"-"+std::to_string(i)+".png" : "sync.png");
        if(i>1) frames+=",";
        frames+=sampled(i,viewWidth(),viewHeight(),i==1?1u:0u,picture);
        if(keep) std::cout<<"PICTURE "<<name<<' '<<i<<" elapsed="<<formatSeconds(secondsSince(began))<<"s"<<std::endl;
    }
    // Each measured frame above has completed. This draw collects its last GPU times.
    frame(frameCount(),viewWidth(),viewHeight(),0,out/"sync.png");
    write(out/(std::string(name)+"-frames.json"),frames+"]");
    write(out/(std::string(name)+"-trace.json"),diagnosticTrace());
    std::cout << "MODE " << name << " elapsed=" << formatSeconds(secondsSince(began)) << "s " << diagnosticReport() << std::endl;
}
void changes(const fs::path& out) {
    const auto began=std::chrono::steady_clock::now();
    std::cout<<"BEGIN changes"<<std::endl;
    call(diagnosticFsrMode(2)); call(diagnosticTarget(320,2,1));
    std::string rows="[";
    for(unsigned i=1;i<=40;++i) {
        if((i-1)%5==0) call(diagnosticMode(1+(i-1)/5%5));
        if(i==21) call(diagnosticTarget(384,2,1));
        const unsigned width=i<11?1920u:i<21?1919u:i<31?1280u:1920u;
        const unsigned height=i<11?1080u:i<21?1079u:i<31?720u:1080u;
        const unsigned flags=(i==1 || i==17?1u:0u) | (i>=16 && i<=18?2u:0u);
        if(i>1) rows+=","; rows+=sampled(i,width,height,flags,out/("switch-"+std::to_string(i)+".png"));
    }
    write(out/"switches.json",rows+"]"); call(diagnosticTarget(0,0,0));
    // A view below FSR's documented 64-pixel render edge exercises the native
    // size refusal; D3D12's fixed limits cannot be lowered like WebGPU device.limits.
    call(diagnosticFsrMode(1));
    write(out/"size-refused.json",sampled(41,63,63,1,out/"size-refused.png"));
    call(diagnosticFsrMode(0)); frame(42,1920,1080,1,out/"sync.png");
    call(diagnosticFsrMode(2)); settle(2,out,"ordinary-quality");
    write(out/"ordinary-quality.json",sampled(43,1920,1080,1,out/"sync.png"));
    // A new native-size graph asks for optional memory before opening its slot.
    // Its very first DEFAULT allocation is refused once. Named/each-allocation
    // coverage lives in kit-check-refusals, not in this short smoke test.
    call(diagnosticFsrMode(1)); Observe::refuse=true;
    const auto refusal=sampled(44,1920,1080,0,out/"memory-refused.png");
    Observe::refuse=false; require(Observe::refused==1,"The memory fault did not reach an allocation");
    write(out/"memory-refused.json",refusal);
    call(diagnosticFsrMode(0)); frame(45,1920,1080,1,out/"sync.png");
    call(diagnosticFsrMode(2)); settle(2,out,"recovery");
    rows="[";
    for(unsigned i=46;i<54;++i) { if(i>46) rows+=","; rows+=sampled(i,1920,1080,0,out/"recovered.png"); }
    write(out/"recovery.json",rows+"]");
    std::cout<<"MODE changes elapsed="<<formatSeconds(secondsSince(began))<<"s"<<std::endl;
}

void warmSoftwareFsrHud(const fs::path& out,const char* label) {
    if(!pipeline || !prepared) {
        Observe::validation(); Observe::messages.Reset();
        call(diagnosticBegin(2)); saveAdapter(out);
    }
    // HUD has an independent lazy program. Warm it before measuring whether a
    // new FSR view reuses the already prepared camera/FSR programs.
    gpu::Hud transparent; transparent.rect({0,0,1,1},{0,0,0,0}); pipeline->setHud(transparent);
    call(diagnosticFsrMode(2)); settle(2,out,label);
}
void softwareModeChange(const fs::path& out) {
    const auto began=std::chrono::steady_clock::now();
    std::cout<<"BEGIN mode-change"<<std::endl;
    warmSoftwareFsrHud(out,"mode-change");
    call(diagnosticMeasure());
    std::string rows="[";
    for(unsigned i=1;i<=12;++i) {
        if(i==7) call(diagnosticFsrMode(1)); // A live edit, no scene reset or hidden warmup.
        if(i>1) rows+=",";
        rows+=sampled(i,480,270,i==1?1u:0u,out/("mode-change-"+std::to_string(i)+".png"));
        std::cout<<"PICTURE mode-change "<<i<<" elapsed="<<formatSeconds(secondsSince(began))<<"s"<<std::endl;
    }
    write(out/"mode-change-frames.json",rows+"]");
    write(out/"mode-change-trace.json",diagnosticTrace());
    std::cout<<"MODE mode-change elapsed="<<formatSeconds(secondsSince(began))<<"s "<<diagnosticReport()<<std::endl;
}
void softwareTarget(const fs::path& out) {
    const auto began=std::chrono::steady_clock::now();
    std::cout<<"BEGIN target"<<std::endl;
    warmSoftwareFsrHud(out,"target");
    call(diagnosticFsrMode(2));
    const unsigned programsBefore=Observe::programs,rootsBefore=Observe::roots;
    call(diagnosticTarget(160,2,0));
    gpu::Hud inset; inset.target(0,{312,12,160,160}); pipeline->setHud(inset);
    call(diagnosticMeasure());
    std::string rows="[";
    for(unsigned i=1;i<=12;++i) {
        if(i>1) rows+=",";
        rows+=sampled(i,480,270,i==1?1u:0u,out/("target-"+std::to_string(i)+".png"));
        std::cout<<"PICTURE target "<<i<<" elapsed="<<formatSeconds(secondsSince(began))<<"s"<<std::endl;
        if(i==1) {
            const unsigned programs=unsigned(Observe::programs)-programsBefore,roots=unsigned(Observe::roots)-rootsBefore;
            write(out/"target-programs.json","{\"created\":{\"pipelines\":"+std::to_string(programs)+
                ",\"rootSignatures\":"+std::to_string(roots)+"},\"scope\":\"target edit through first completed frame\"}");
            require(!programs && !roots,"A new target recreated prepared camera or FSR programs");
        }
    }
    write(out/"target-frames.json",rows+"]");
    write(out/"target-trace.json",diagnosticTrace());
    std::cout<<"MODE target elapsed="<<formatSeconds(secondsSince(began))<<"s "<<diagnosticReport()<<std::endl;
}

std::vector<unsigned> selectEffects(std::string_view names) {
    require(!names.empty(),"--effect needs one or more comma-separated effect names");
    const auto& all=effectScenes();
    std::vector<unsigned> selected;
    for(std::size_t start=0;start<=names.size();) {
        const auto comma=names.find(',',start),stop=comma==names.npos ? names.size() : comma;
        const auto name=names.substr(start,stop-start);
        const auto found=std::ranges::find_if(all,[&](const auto& scene) { return name==scene.name; });
        require(!name.empty() && found!=all.end(),"Unknown effect: "+std::string(name));
        const auto index=unsigned(found-all.begin());
        require(std::ranges::find(selected,index)==selected.end(),"Repeated effect: "+std::string(name));
        selected.push_back(index);
        if(comma==names.npos) break;
        start=comma+1;
    }
    return selected;
}
struct EffectObservation { std::string json; bool held=false, submitted=false; };
EffectObservation effectFrame(unsigned number,unsigned flags,const fs::path& picture) {
    const unsigned allocations=Observe::allocations,programs=Observe::programs,roots=Observe::roots;
    // One authored step and one draw. A measured held frame remains observable;
    // only the preparation loop repeats frame 1 before measurement starts.
    call(diagnosticFrame(number,viewWidth(),viewHeight(),flags));
    const auto status=pipeline->upscaleState();
    const unsigned frameAllocations=unsigned(Observe::allocations)-allocations;
    // capture is the public native completion fence. It also keeps first-use
    // WARP translation inside the process deadline. A cold skipped view has no PNG.
    if(draws.views==1 || status.outputWidth) pipeline->capture(picture);
    memory();
    // Count asynchronous program preparation through the fence. PNG capture's
    // temporary readback resource is outside the renderer's allocation count.
    std::string row=diagnosticReport(); row.pop_back();
    row+=",\"frame\":"+std::to_string(number)+",\"views\":"+std::to_string(draws.views)+
        ",\"cloudsComing\":"+(pipeline->openSkyState().cloudsComing ? "true" : "false")+
        ",\"allocations\":"+std::to_string(frameAllocations)+
        ",\"compilations\":"+std::to_string(unsigned(Observe::programs)-programs)+
        ",\"rootSignatures\":"+std::to_string(unsigned(Observe::roots)-roots)+"}";
    return {std::move(row),status.heldLastPicture,draws.views==1};
}
void effectScenarios(const fs::path& out,const std::vector<unsigned>& selected) {
    write(out/"effects.json",diagnosticEffects());
    struct Kind { const char* name; int mode; gpu::UpscaleTechnique technique; };
    constexpr Kind kinds[]{{"samples",-1,gpu::UpscaleTechnique::automatic},
        {"temporal",2,gpu::UpscaleTechnique::temporal},{"fsr",2,gpu::UpscaleTechnique::fsr}};
    for(const auto index:selected) {
        const auto& scene=effectScenes().at(index);
        for(const auto& kind:kinds) {
            const auto began=std::chrono::steady_clock::now();
            std::cout<<"BEGIN EFFECT "<<scene.name<<' '<<kind.name<<std::endl;
            Observe::validation();
            call(diagnosticEffect(int(index),unsigned(kind.technique)));
            Observe::messages.Reset();
            call(diagnosticBegin(kind.mode));
            saveAdapter(out);
            const std::string stem="effect-"+std::string(scene.name)+"-"+kind.name;
            const auto synchronization=out/(stem+"-sync.png");
            const unsigned quietTarget=nativeSoftware ? 4u : 12u;
            unsigned quiet=0,known=Observe::programs,warm=0;
            // The process watchdog bounds all selected effects together. A cold
            // software compiler may use most of that budget on its first draw.
            const auto preparationLimit=std::chrono::steady_clock::now()+std::chrono::seconds(250);
            for(;quiet<quietTarget && std::chrono::steady_clock::now()<preparationLimit;++warm) {
                const auto row=effectFrame(1,warm==0 ? 1u : 0u,synchronization);
                const auto status=pipeline->upscaleState();
                const unsigned now=Observe::programs;
                const bool ready=row.submitted && !row.held && !status.preparing && !diagnosticCompiling() &&
                    !pipeline->openSkyState().cloudsComing && now==known;
                quiet=ready ? quiet+1 : 0; known=now;
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
            }
            require(quiet==quietTarget,"Effect preparation did not settle: "+std::string(scene.name)+" "+kind.name);
            std::cout<<"SETTLED EFFECT "<<scene.name<<' '<<kind.name<<" elapsed="<<formatSeconds(secondsSince(began))<<"s warm="<<warm<<std::endl;
            // Match the browser's scene state; frame 1 supplies its history cut.
            profiler->stop(); profiler->start();
            unsigned held=0; std::string frames="[",last;
            for(unsigned number=1;number<=frameCount();++number) {
                const bool keep=number==8 || number==24 || (!nativeSoftware && number==40);
                const auto picture=keep ? out/(stem+"-"+(number<10 ? "0" : "")+std::to_string(number)+".png") : synchronization;
                auto row=effectFrame(number,number==1 ? 1u : 0u,picture);
                if(keep) std::cout<<"PICTURE "<<stem<<' '<<number<<" elapsed="<<formatSeconds(secondsSince(began))<<"s"<<std::endl;
                held+=row.held;
                if(number>1) frames+=",";
                frames+=row.json; last=std::move(row.json);
            }
            write(out/(stem+"-frames.json"),frames+"]");
            const auto elapsed=secondsSince(began);
            last.pop_back();last+=",\"warm\":"+std::to_string(warm)+",\"held\":"+std::to_string(held)+
                ",\"elapsedMs\":"+std::to_string(unsigned(elapsed*1000.))+"}";
            write(out/(stem+".json"),last);
            write(out/(stem+"-trace.json"),diagnosticTrace());
            std::cout<<"EFFECT "<<scene.name<<' '<<kind.name<<" elapsed="<<formatSeconds(elapsed)<<"s "<<last<<std::endl;
        }
    }
}
// Return addresses of a thread, innermost first. Addresses in the player are found in playtest.map beside it.
unsigned calls(CONTEXT context,DWORD64 (&found)[24]) {
    unsigned depth=0;
    while(depth<24 && context.Rip) {
        found[depth++]=context.Rip;
        DWORD64 base=0,frame=0; void* data=nullptr;
        const auto* entry=RtlLookupFunctionEntry(context.Rip,&base,nullptr);
        if(!entry) break;
        RtlVirtualUnwind(UNW_FLAG_NHANDLER,base,context.Rip,const_cast<PRUNTIME_FUNCTION>(entry),&context,&data,&frame,nullptr);
    }
    return depth;
}
void printCalls(const DWORD64* found,unsigned count) {
    for(unsigned i=0;i<count;++i) {
        HMODULE module=nullptr; wchar_t path[MAX_PATH]=L"program made at run time";
        if(GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,reinterpret_cast<LPCWSTR>(found[i]),&module))
            GetModuleFileNameW(module,path,MAX_PATH);
        std::fprintf(stderr,"  %ls + %llx\n",path,static_cast<unsigned long long>(found[i]-reinterpret_cast<DWORD64>(module)));
    }
}
// Three looks a second apart tell a thread that is stuck in one call from one that is only slow.
void reportStuck(HANDLE thread) {
    std::fprintf(stderr,"Native diagnostic deadline\nDOING %s\n",Doing::now);
    for(unsigned look=0;look<3;++look) {
        if(look) Sleep(1000);
        CONTEXT context{}; context.ContextFlags=CONTEXT_FULL; DWORD64 found[24]; unsigned count=0;
        if(!thread || SuspendThread(thread)==DWORD(-1)) { std::fputs("  The thread could not be read\n",stderr); break; }
        if(GetThreadContext(thread,&context)) count=calls(context,found);
        ResumeThread(thread); // Before printing: the stopped thread may hold the lock of the output.
        std::fprintf(stderr,"LOOK %u, programs %u, allocations %u\n",look+1,unsigned(Observe::programs),unsigned(Observe::allocations));
        printCalls(found,count);
    }
    std::fflush(stderr);
}
LONG WINAPI crashed(EXCEPTION_POINTERS* now) {
    static LONG once=0; if(InterlockedExchange(&once,1)) return EXCEPTION_EXECUTE_HANDLER;
    const auto& record=*now->ExceptionRecord;
    std::fprintf(stderr,"CRASH code=%08lx",record.ExceptionCode);
    if(record.ExceptionCode==EXCEPTION_ACCESS_VIOLATION && record.NumberParameters>1)
        std::fprintf(stderr," %s %p",record.ExceptionInformation[0] ? "writes" : "reads",reinterpret_cast<void*>(record.ExceptionInformation[1]));
    std::fputc('\n',stderr);
    DWORD64 found[24]; const unsigned count=calls(*now->ContextRecord,found);
    printCalls(found,count);
    std::fflush(stderr); return EXCEPTION_EXECUTE_HANDLER;
}
}
int wmain(int argc,wchar_t** argv) try {
    SetUnhandledExceptionFilter(crashed);
    require(argc>=3,"Usage: playtest.exe <player folder> <new output folder> [--debug] [--software] [--part all|off|native|quality|mode-change|target] [--effect name,name]");
    nativeRoot=fs::absolute(argv[1]); const auto out=fs::absolute(argv[2]);
    std::string wantedEffects;
    bool partRequested=false;
    for(int i=3;i<argc;++i) {
        const std::wstring_view arg=argv[i];
        if(arg==L"--debug") nativeDebug=true;
        else if(arg==L"--software") nativeSoftware=true;
        else if(arg==L"--part") {
            require(++i<argc && !partRequested,"Use --part once with all, off, native, quality, mode-change or target");
            partRequested=true; softwarePart.clear();
            for(const auto c:std::wstring_view(argv[i])) {
                require((c>=L'a' && c<=L'z') || c==L'-',"Invalid part name");
                softwarePart+=char(c);
            }
            require(softwarePart=="all" || softwarePart=="off" || softwarePart=="native" ||
                    softwarePart=="quality" || softwarePart=="mode-change" || softwarePart=="target",
                    "Unknown diagnostic part: "+softwarePart);
        }
        else if(arg==L"--effect") {
            require(++i<argc && !effectsRequested,"Use --effect once with comma-separated names");
            effectsRequested=true;
            for(const auto c:std::wstring_view(argv[i])) {
                require((c>=L'a' && c<=L'z') || (c>=L'0' && c<=L'9') || c==L'-' || c==L',',"Invalid effect name");
                wantedEffects+=char(c);
            }
        }
        else throw std::invalid_argument("Unknown diagnostic option");
    }
    require(!(effectsRequested && partRequested),"Do not combine --effect with --part");
    require(softwarePart=="all" || nativeSoftware,"--part requires --software");
    const auto selected=effectsRequested ? selectEffects(wantedEffects) : std::vector<unsigned>{};
    if(nativeSoftware) {
        // Bound the proof to at most two available CPUs, including WARP/compiler threads.
        DWORD_PTR available=0,system=0,chosen=0;
        require(GetProcessAffinityMask(GetCurrentProcess(),&available,&system)!=0,"Cannot read process CPU affinity");
        for(unsigned n=0;n<2 && available;++n) { const auto bit=available & (~available+1); chosen|=bit; available&=~bit; }
        require(chosen && SetProcessAffinityMask(GetCurrentProcess(),chosen),"Cannot restrict software diagnostic to two CPUs");
        static const EffectScene reference{.name="software orientation reference",.build=orientationScene};
        if(!effectsRequested) effect=&reference;
    }
    require(fs::create_directories(out),"Choose a fresh diagnostic output folder");
    // Leave time for the launcher's verification/cleanup within the CI step.
    const DWORD limit=effectsRequested ? 280000u : nativeSoftware ? (softwarePart=="all" ? 280000u : 235000u) : 84000u;
    const HANDLE done=CreateEventW(nullptr,TRUE,FALSE,nullptr);
    require(done!=nullptr,"Cannot create diagnostic deadline event");
    HANDLE drawing=nullptr; // This thread, for the report at the deadline.
    DuplicateHandle(GetCurrentProcess(),GetCurrentThread(),GetCurrentProcess(),&drawing,THREAD_GET_CONTEXT | THREAD_SUSPEND_RESUME | THREAD_QUERY_INFORMATION,FALSE,0);
    std::jthread deadline([done,limit,drawing] { if(WaitForSingleObject(done,limit)==WAIT_TIMEOUT) { reportStuck(drawing); ExitProcess(3); } });
    struct End { HANDLE done; ~End() { SetEvent(done); } } end{done};
    render::Log diagnostics; diagnostics.show(render::LogLevel::detail);
    diagnostics.pass([](const render::LogLine& line) {
        if(line.topic=="gpu" && line.text.starts_with("D3D12 [")) {
            ++Observe::debugMessages; std::cerr<<line.text<<'\n';
        }
    });
    diagnostics.start(); Observe::install();
    if(effectsRequested) effectScenarios(out,selected);
    else if(nativeSoftware) {
        if(softwarePart=="all") {
            // Two Pipeline lifetimes: absent, then the prepared provider and all edits.
            // Reusing the prepared Pipeline avoids repeated WARP shader translation.
            scenario(out,"absent",-1);
            const unsigned fourBefore=Observe::fourSamplePrograms;
            scenario(out,"native",1);
            require(Observe::fourSamplePrograms==fourBefore,"Initial-on compiled a four-sample program");
            scenario(out,"quality",2);
            scenario(out,"off-after-quality",0);
            softwareModeChange(out);
            softwareTarget(out);
        } else if(softwarePart=="off") {
            scenario(out,"absent",-1);
            const unsigned fourBefore=Observe::fourSamplePrograms;
            Observe::validation(); Observe::messages.Reset();
            call(diagnosticBegin(2)); saveAdapter(out); settle(2,out,"quality-before-off");
            require(Observe::fourSamplePrograms==fourBefore,"Initial-on compiled a four-sample program");
            scenario(out,"off-after-quality",0);
        } else if(softwarePart=="native") {
            const unsigned fourBefore=Observe::fourSamplePrograms;
            scenario(out,"native",1);
            require(Observe::fourSamplePrograms==fourBefore,"Initial-on compiled a four-sample program");
        } else if(softwarePart=="quality") {
            const unsigned fourBefore=Observe::fourSamplePrograms;
            scenario(out,"quality",2);
            require(Observe::fourSamplePrograms==fourBefore,"Initial-on compiled a four-sample program");
        } else if(softwarePart=="mode-change") {
            softwareModeChange(out);
        } else if(softwarePart=="target") {
            softwareTarget(out);
        }
    } else {
        // Initial-on must prepare only one-sample camera pipelines.
        call(diagnosticBegin(2)); saveAdapter(out); settle(2,out,"initial-on");
        require(Observe::fourSamplePrograms==0,"Initial-on compiled a four-sample program");
        Observe::validation(); diagnosticEnd(); Observe::messages.Reset();
        constexpr std::pair<const char*,int> modes[]{{"stock-one-sample",-2},{"absent",-1},{"off",0},{"native",1},{"quality",2},
            {"off-after-quality",0},{"balanced",3},{"performance",4},{"ultraPerformance",5}};
        for(const auto& [name,mode]:modes) scenario(out,name,mode);
        changes(out);
    }
    require(Observe::allocations>0 && Observe::programs>0 && Observe::roots>0,"Native allocation/program instrumentation did not observe the renderer");
    saveAdapter(out);
    std::cout<<"ADAPTER "<<pipeline->adapter()<<" D3D12 narrow debug="<<nativeDebug<<" software="<<nativeSoftware<<std::endl;
    Observe::validation(); diagnosticEnd(); Observe::validation(); Observe::messages.Reset();
    write(out/"complete.json","{\"complete\":true,\"memoryLimit\":1073741824,\"debugMessages\":0}");
    std::cout<<"CHECK PASS: native functional run; AMD image qualification remains pending\n";
    return 0;
} catch(const std::exception& error) { Observe::refuse=false; std::cerr<<"CHECK FAIL: "<<error.what()<<'\n'; return 1; }
