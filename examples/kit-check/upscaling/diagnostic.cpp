// SPDX-License-Identifier: MIT
// Test host: starter-authored scene, caller-owned camera/loop, no public starter changes.
#include "host/world.hpp"
#include <raysynapse/device/pipeline.hpp>
#include <raysynapse/render/profile.hpp>
#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
#else
#define EMSCRIPTEN_KEEPALIVE
#endif
#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <string>
#include "effects.hpp"

namespace {
using namespace raysynapse;
std::unique_ptr<host::World> world;
std::unique_ptr<gpu::Pipeline> pipeline;
std::unique_ptr<render::Profiler> profiler;
materials::Environment sky;
gpu::FrameStats::Totals draws;
std::string report, failure;
bool prepared = false, target = false;
bool recording = false, recordingReference = false;
unsigned targetSide = 320;
const EffectScene* effect = nullptr; // Of the next Pipeline.
gpu::UpscaleTechnique technique = gpu::UpscaleTechnique::automatic;
#ifndef __EMSCRIPTEN__
std::filesystem::path nativeRoot;
bool nativeDebug = false, nativeSoftware = false;
#endif

template<class F> int checked(F&& body) {
    try { body(); failure.clear(); return 1; }
    catch(const std::exception& error) { failure = error.what(); return 0; }
}
std::string jsonString(std::string_view text) {
    std::string out;
    render::detail::appendQuoted(out, text);
    return out;
}
std::string state(const gpu::UpscaleState& s) {
    constexpr const char* active[]{"off","dlss","fsr4","fsr31Runtime","fsr31","temporal","stock","single"};
    constexpr const char* reasons[]{"none","notPrepared","notBuilt","backendUnavailable","filesMissing","signatureRejected",
        "versionRejected","identityMissing","startupTooLate","driverUnsupported","hardwareUnsupported","providerUnknown",
        "providerSelected","viewLimit","sessionMismatch","noPresentChain","programMissing","limits","viewSizeUnsupported",
        "memoryBudget","memoryRefused","evaluationFailed","deviceLost","projectionUnsupported","jitterDisabled","samplingUnsupported",
        "combinationUnsupported","thinForegroundUnsupported","requiresNativeSize","inspection","historyUnavailable"};
    const auto availability = [&](const gpu::UpscaleAvailability& a) {
        return "{\"available\":" + std::string(a.available ? "true" : "false") + ",\"reason\":" + jsonString(reasons[unsigned(a.reason)]) +
               ",\"detail\":" + jsonString(a.detail) + "}";
    };
    return "{\"requestedMode\":" + std::to_string(unsigned(s.requested.mode)) + ",\"active\":" + jsonString(active[unsigned(s.active)]) +
        ",\"reason\":" + jsonString(reasons[unsigned(s.reason)]) + ",\"detail\":" + jsonString(s.detail) +
        ",\"width\":" + std::to_string(s.width) + ",\"height\":" + std::to_string(s.height) +
        ",\"outputWidth\":" + std::to_string(s.outputWidth) + ",\"outputHeight\":" + std::to_string(s.outputHeight) +
        ",\"sceneSamples\":" + std::to_string(s.sceneSamples) + ",\"requestedSamples\":" + std::to_string(s.requestedSamples) +
        ",\"formatTier\":" + std::to_string(unsigned(s.formatTier)) + ",\"historyFrames\":" + std::to_string(s.historyFrames) +
        ",\"reset\":" + (s.reset ? "true" : "false") + ",\"preparing\":" + (s.preparing ? "true" : "false") +
        ",\"heldLastPicture\":" + (s.heldLastPicture ? "true" : "false") + ",\"gpuBytes\":" + std::to_string(s.gpuBytes) +
        ",\"support\":{\"fsr\":" + availability(s.support.fsr) + ",\"dlss\":" + availability(s.support.dlss) +
        ",\"fsrRuntime\":" + availability(s.support.fsrRuntime) + ",\"temporal\":" + availability(s.support.temporal) + "}}";
}
void begin(int mode, unsigned width, unsigned height) {
        if(mode < -2 || mode > 5) throw std::invalid_argument("diagnostic mode");
        profiler.reset();
        if(!pipeline || !prepared || mode < 0) {
            pipeline.reset();
#ifdef __EMSCRIPTEN__
            world = std::make_unique<host::World>("/content");
#else
            world = std::make_unique<host::World>(nativeRoot / "content");
#endif
            sky = host::makeSky();
            if(effect && effect->build) effect->build(*world);
#ifndef __EMSCRIPTEN__
            // In a picture this small, a model that FSR's smaller scene drew simpler stays so for a while after Off.
            // The comparison is about upscaling, so every triangle is drawn.
            if(nativeSoftware) world->stage.detail(0);
#endif
            gpu::Config config{.width=width, .height=height};
#ifdef __EMSCRIPTEN__
            config.shaderDirectory = "/shaders";
#else
            config.shaderDirectory = nativeRoot / "shaders"; config.debug = nativeDebug; config.softwareAdapter = nativeSoftware;
#endif
            config.trackMemory = true; config.repeatable = true;
            gpu::Quality quality{.shadowResolution=512, .sceneSamples=mode == -2 ? 1u : 4u, .photometric=true, .environment=&sky};
            quality.virtualGeometry = 0;
            quality.temporalScale = gpu::TemporalScale::native;
            quality.temporalHistory = gpu::TemporalHistory::output;
            if(mode >= 0) quality.upscale = gpu::Upscale{.mode=gpu::UpscaleMode(mode),
                .technique=recording ? gpu::UpscaleTechnique::fsr : technique};
            if(effect && effect->quality) effect->quality(quality);
            pipeline = std::make_unique<gpu::Pipeline>(world->stage.scene(), config, quality);
            prepared = mode >= 0; target = false;
            if(effect && effect->ready) effect->ready(*pipeline,*world);
        } else {
            pipeline->setUpscale({.mode=gpu::UpscaleMode(mode)});
            pipeline->reset();
        }
        profiler = std::make_unique<render::Profiler>(); profiler->start();
}
// Read after a draw: cloud preparation may outlive the camera programs. Both
// hosts keep drawing the same first frame until this and their quiet count hold.
bool diagnosticReady() {
    if(!pipeline) return false;
    const auto state = pipeline->upscaleState();
    return !pipeline->compiling() && !state.preparing && !state.heldLastPicture &&
           !pipeline->openSkyState().cloudsComing;
}
}

extern "C" {
// -2 is the one-sample stock timing baseline; -1 leaves the four-sample option
// absent. 0..5 are the public UpscaleMode values with four samples requested.
EMSCRIPTEN_KEEPALIVE int diagnosticBegin(int mode) {
    return checked([&] {
        recording = recordingReference = false;
#ifdef __EMSCRIPTEN__
        begin(mode,1920,1080);
#else
        begin(mode,nativeSoftware ? 480u : 1920u,nativeSoftware ? 270u : 1080u);
#endif
    });
}
// The recorder starts from the provider's first encoded frame, with no hidden
// FSR warmup. Its independent stock reference never prepares the option.
EMSCRIPTEN_KEEPALIVE int diagnosticRecordBegin(int reference) {
    return checked([&] {
        if(reference != 0 && reference != 1) throw std::invalid_argument("recording reference");
        profiler.reset(); pipeline.reset(); world.reset(); prepared = false;
        recording = true; recordingReference = reference != 0;
        begin(reference ? -1 : 2,960,540);
    });
}
// Chooses the scene and the technique of the Pipelines that follow. -1 is the plain scene.
EMSCRIPTEN_KEEPALIVE int diagnosticEffect(int index, unsigned wanted) {
    return checked([&] {
        const auto& all = effectScenes();
        if(index >= int(all.size()) || wanted > unsigned(gpu::UpscaleTechnique::temporal)) throw std::invalid_argument("diagnostic effect");
        profiler.reset(); pipeline.reset(); world.reset(); prepared = false;
        effect = index < 0 ? nullptr : &all[unsigned(index)];
        technique = gpu::UpscaleTechnique(wanted);
    });
}
EMSCRIPTEN_KEEPALIVE const char* diagnosticEffects() {
    report = "[";
    for(const auto& scene : effectScenes()) {
        if(report.size() > 1) report += ",";
        report += "{\"name\":" + jsonString(scene.name) + ",\"fallback\":" + (scene.fallback ? jsonString(scene.fallback) : "null") + "}";
    }
    report += "]";
    return report.c_str();
}
// Lazy preparation is measured separately. Start a fresh trace only once its
// programs have stopped changing; the first measured frame also cuts history.
EMSCRIPTEN_KEEPALIVE int diagnosticMeasure() {
    return checked([&] {
        if(!pipeline || !profiler) throw std::logic_error("diagnostic not started");
        pipeline->reset(); profiler->stop(); profiler->start();
    });
}
EMSCRIPTEN_KEEPALIVE const char* diagnosticTrace() {
    report = profiler ? profiler->trace() : "{}";
    return report.c_str();
}
// Target replacement is explicit. Zero removes it. The fixed HUD box makes the
// target's retained picture observable when a frame leaves that view out.
EMSCRIPTEN_KEEPALIVE int diagnosticTarget(unsigned side, unsigned mode, unsigned shown) {
    return checked([&] {
        if(side > 512 || mode > 5 || shown > 1) throw std::invalid_argument("diagnostic target side, mode or visibility");
        if(!side || !shown) pipeline->setHud({});
        if(side) { const std::array targets{gpu::RenderTarget{side,side}}; pipeline->setTargets(targets); }
        else pipeline->setTargets({});
        target = side != 0; targetSide = side;
        if(target) {
            if(prepared) pipeline->setUpscale(0,{.mode=gpu::UpscaleMode(mode)});
            if(shown) { gpu::Hud hud; hud.target(0,{24,24,256,256}); pipeline->setHud(hud); }
        }
    });
}
EMSCRIPTEN_KEEPALIVE int diagnosticTargetMode(unsigned mode) {
    return checked([&] {
        if(mode > 5) throw std::invalid_argument("diagnostic target mode");
        pipeline->setUpscale(0,{.mode=gpu::UpscaleMode(mode)});
    });
}
// Change only the window request; an offscreen target keeps its own request/history.
EMSCRIPTEN_KEEPALIVE int diagnosticMode(unsigned mode) {
    return checked([&] {
        if(mode>5) throw std::invalid_argument("diagnostic mode");
        pipeline->setUpscale({.mode=gpu::UpscaleMode(mode)});
    });
}
// Fault controls select the portable provider so the injected reason is primary.
EMSCRIPTEN_KEEPALIVE int diagnosticFsrMode(unsigned mode) {
    return checked([&] {
        if(mode>5) throw std::invalid_argument("diagnostic mode");
        pipeline->setUpscale({.mode=gpu::UpscaleMode(mode),.technique=gpu::UpscaleTechnique::fsr});
    });
}
// Flags: cut=1, skip target=2, single sample=4, no jitter=8, orthographic=16.
static int diagnosticDraw(unsigned frame, unsigned width, unsigned height, unsigned flags, bool synchronize) {
    return checked([&] {
        if(!pipeline || frame > 240 || width > 3840 || height > 2160 || !width || !height) throw std::invalid_argument("diagnostic frame");
        profiler->frame();
        const float turn = .55f + float(recording ? std::min(frame,19u) : frame) * .002f;
        const glm::vec3 focus(0,.8f,0), eye = focus + glm::vec3(std::sin(turn)*4,1.3f,std::cos(turn)*4);
        render::Perspective camera{eye,glm::normalize(focus-eye),.8f,float(width)/float(height),.05f,80};
        if(flags & 16) camera.orthoHeight = 4;
        render::ViewInput view{.camera=camera,.width=width,.height=height,.time=float(frame)/60,
            .sampling=(flags & 4) ? render::Sampling::single : render::Sampling::temporal,.jitter=!(flags & 8),.cut=bool(flags & 1),.shot=1};
        gpu::Lighting light;
        light.clear = glm::vec4(world->sky,1); light.direction = glm::normalize(world->sunToward); light.radiance = world->sunLight;
        gpu::Effects effects;
        effects.center={0,0,0}; effects.extent=12; effects.environmentScale=.6f;
        effects.packedMotion = true;
        if(effect && effect->frame) { EffectFrame now{frame,view,light,effects,*pipeline,*world}; effect->frame(now); }
        if(synchronize) {
            pipeline->resize(width,height);
            (void)world->sync(*pipeline);
        }
        if(target && !(flags & 2)) {
            auto square=view; square.width=square.height=targetSide; square.camera.aspect=1; // Windows' headers define `small`.
            pipeline->renderTo(0,square,light,effects,world->stage.policy());
        }
        pipeline->draw(view,light,effects,world->stage.policy(),nullptr,&draws);
    });
}
EMSCRIPTEN_KEEPALIVE int diagnosticFrame(unsigned frame, unsigned width, unsigned height, unsigned flags) {
    return diagnosticDraw(frame,width,height,flags,true);
}
#ifndef __EMSCRIPTEN__
// Poll only the same submitted view after asynchronous preparation. The host
// does not advance its scene, repeat an edit, change a cut or re-arm a fault.
static int diagnosticRepeat(unsigned frame, unsigned width, unsigned height, unsigned flags) {
    return diagnosticDraw(frame,width,height,flags,false);
}
#endif
EMSCRIPTEN_KEEPALIVE int diagnosticRecordFrame(unsigned frame) {
    if(!recording || frame >= 40) return checked([] { throw std::invalid_argument("recording frame"); });
    return diagnosticFrame(frame,960,540,(frame == 0 ? 1u : 0u) | (recordingReference ? 12u : 0u));
}
EMSCRIPTEN_KEEPALIVE unsigned diagnosticCompiling() { return pipeline ? pipeline->compiling() : 0; }
EMSCRIPTEN_KEEPALIVE const char* diagnosticReport() {
    if(!pipeline) return "{}";
    report = "{\"state\":" + state(pipeline->upscaleState()) + ",\"rasterSamples\":" + std::to_string(pipeline->rasterProfile().sceneSamples) +
        ",\"ready\":" + (diagnosticReady() ? "true" : "false") +
        ",\"cloudsComing\":" + (pipeline->openSkyState().cloudsComing ? "true" : "false") +
        ",\"cloudReason\":" + jsonString(pipeline->openSkyState().reason) +
        ",\"memory\":" + pipeline->memory().json() +
        ",\"draws\":" + std::to_string(draws.opaque.calls+draws.transparent.calls) + ",\"timings\":" + profiler->json();
    if(target) report += ",\"target\":" + state(pipeline->upscaleState(0));
    if(effect && (std::string_view(effect->name).find("mirror") != std::string_view::npos ||
                  std::string_view(effect->name) == "screen-reflections")) {
        const auto reflection = pipeline->reflectionState();
        report += ",\"reflection\":{\"technique\":" + jsonString(gpu::reflectionName(reflection.technique)) +
            ",\"plane\":" + std::to_string(reflection.plane) + ",\"movingMirror\":" + (reflection.movingMirror ? "true" : "false") +
            ",\"draws\":" + std::to_string(reflection.draws) + ",\"triangles\":" + std::to_string(reflection.triangles) + "}";
        if(const auto reading = pipeline->exposure()) report += ",\"exposureGain\":" + std::to_string(reading->gain);
    }
    report += "}";
    return report.c_str();
}
EMSCRIPTEN_KEEPALIVE const char* diagnosticError() { return failure.c_str(); }
EMSCRIPTEN_KEEPALIVE void diagnosticEnd() { profiler.reset(); pipeline.reset(); world.reset(); recording = recordingReference = false; }
}
