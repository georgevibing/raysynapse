#pragma once
#include "upscaling.hpp"
// On-demand JSON state snapshot for automated checks and ./dev shot.
// Normal play leaves Observed::active false, so nothing is counted or serialized.

#include "world.hpp"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace host {

// Escape a UTF-8 string as a JSON string literal.
inline void appendJsonString(std::string& out, std::string_view text) {
    out.push_back('"');
    for (const unsigned char c : text) {
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\b': out += "\\b"; break;
        case '\f': out += "\\f"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (c < 0x20) {
                char buf[7];
                std::snprintf(buf, sizeof(buf), "\\u%04x", unsigned(c));
                out += buf;
            } else {
                out.push_back(char(c));
            }
        }
    }
    out.push_back('"');
}

inline void appendJsonNumber(std::string& out, double value) {
    if (!std::isfinite(value)) {
        out += "null";
        return;
    }
    if (std::abs(value) < 1e-12)
        value = 0.0;
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%.9g", value);
    // Normalise MSVC exponent zero-padding (e.g. "1e-07" -> "1e-7") so D3D12 and WebGPU match byte-for-byte.
    std::string text(buf);
    if (const auto e = text.find_first_of("eE"); e != text.npos && e + 2 < text.size()) {
        std::size_t exp = e + 1;
        if (text[exp] == '+' || text[exp] == '-')
            ++exp;
        while (exp + 1 < text.size() && text[exp] == '0')
            text.erase(exp, 1);
    }
    out += text;
}

inline void appendJsonVec3(std::string& out, glm::vec3 v) {
    out.push_back('[');
    appendJsonNumber(out, v.x);
    out.push_back(',');
    appendJsonNumber(out, v.y);
    out.push_back(',');
    appendJsonNumber(out, v.z);
    out.push_back(']');
}

// Passed to Game::state(StateWriter&) so a game can expose its own fields (score, health, ...).
class StateWriter {
    std::string body;
    bool first = true;

    void key(std::string_view name) {
        if (!first)
            body.push_back(',');
        first = false;
        appendJsonString(body, name);
        body.push_back(':');
    }

  public:
    void number(std::string_view name, double value) {
        key(name);
        appendJsonNumber(body, value);
    }
    void integer(std::string_view name, std::int64_t value) {
        key(name);
        body += std::to_string(value);
    }
    void flag(std::string_view name, bool value) {
        key(name);
        body += value ? "true" : "false";
    }
    void text(std::string_view name, std::string_view value) {
        key(name);
        appendJsonString(body, value);
    }
    void vec3(std::string_view name, glm::vec3 value) {
        key(name);
        appendJsonVec3(body, value);
    }
    // A part that writes its own JSON, for example raysynapse::sound::Mixer::json().
    void json(std::string_view name, std::string_view value) {
        key(name);
        body += value;
    }
    [[nodiscard]] std::string finish() const { return "{" + body + "}"; }
};

struct ObjectState {
    std::string handle;
    std::string name;
    std::string model;
    glm::vec3 position{0};
    float yaw = 0;
    glm::vec3 scale{1};
    bool visible = true;
    bool hasClip = false;
    std::string clip;
    bool hasGraphState = false;
    std::string graphState;
};

struct StateSnapshot {
    bool hasCamera = false;
    raysynapse::render::Perspective camera{};
    std::string cameraWhy; // Name of the active camera and why it was selected, or empty.
    raysynapse::gpu::Lighting lighting{};
    raysynapse::gpu::FrameStats::Totals stats{};
    std::uint32_t localLights = 0;
    unsigned cascades = 0;
    bool autoExposure = false;
    bool ambientOcclusion = false;
    bool screenReflections = false;
    bool fog = false;
    bool hostOverlay = false;
    bool problemChannel = false;
    std::vector<std::string> hudLines;
    std::vector<ObjectState> objects;
    // The level game.json names. levelCamera is the name of the level camera in use, or empty.
    bool hasLevel = false;
    std::string levelName, levelCamera;
    std::uint32_t levelModels = 0, levelPlacements = 0, levelLights = 0, levelCameras = 0;
    raysynapse::stage::ImageState images; // State of image detail that models stream from a file.
};

inline void fillState(StateSnapshot& out, const World& world, const Observed& observed,
                      std::string_view playerGraphState = {}, std::string_view cameraWhy = {}) {
    out.hasCamera = observed.hasCamera;
    out.cameraWhy = cameraWhy;
    out.camera = observed.camera;
    out.lighting = observed.lighting;
    out.stats = observed.stats;
    out.localLights = observed.localLights;
    out.cascades = observed.cascades;
    out.autoExposure = observed.autoExposure;
    out.ambientOcclusion = observed.ambientOcclusion;
    out.screenReflections = observed.screenReflections;
    out.fog = observed.fog;
    out.images = world.stage.images();
    out.hostOverlay = detail::observedHud().hostOverlay;
    out.problemChannel = detail::observedHud().problemChannel;
    out.hudLines = detail::observedHud().lines;
    out.hasLevel = world.level != nullptr;
    out.levelName = world.levelName;
    out.levelCamera.clear();
    if (world.level) {
        out.levelModels = std::uint32_t(world.level->models().size());
        out.levelPlacements = world.level->placements();
        out.levelLights = std::uint32_t(world.level->lights().size() + (world.level->sun() ? 1 : 0));
        out.levelCameras = std::uint32_t(world.level->cameras());
        if (world.view > 0 && world.view <= world.level->cameras())
            out.levelCamera = world.level->cameraNode(world.view - 1).name;
    }
    out.objects.clear();
    const auto live = world.stage.objects();
    out.objects.reserve(live.size());
    for (const auto& info : live) {
        ObjectState entry;
        entry.handle = std::to_string(info.object.slot) + ":" + std::to_string(info.object.version);
        entry.model = std::string(info.modelName);
        entry.name = entry.model;
        glm::vec3 foot{0};
        bool matchedObject = false;
        // Match exact stage object first so repeated placements of the same GLB keep their names.
        for (std::size_t i = 0; i < world.models.size(); ++i) {
            if (world.models[i].object == info.object) {
                foot = world.models[i].foot;
                matchedObject = true;
                if (i == 0) {
                    entry.name = "player";
                    if (!playerGraphState.empty()) {
                        entry.hasGraphState = true;
                        entry.graphState = std::string(playerGraphState);
                    }
                } else {
                    entry.name = world.models[i].name;
                }
                break;
            }
        }
        if (!matchedObject && world.level) {
            // A level's placement is named after its node, for example "Crate.003".
            if (const auto node = world.level->nodeOf(info.object)) {
                entry.name = world.level->nodes()[*node].name;
                matchedObject = true;
            }
        }
        if (!matchedObject) {
            for (const auto& m : world.models) {
                if (m.model == info.model) {
                    foot = m.foot;
                    break;
                }
            }
        }
        entry.position = glm::vec3(info.world * glm::vec4(foot, 1));
        entry.yaw = std::atan2(info.world[2][0], info.world[2][2]);
        entry.scale = {glm::length(glm::vec3(info.world[0])), glm::length(glm::vec3(info.world[1])),
                       glm::length(glm::vec3(info.world[2]))};
        entry.visible = info.visible;
        if (info.animated && !info.driven && !info.clipName.empty()) {
            entry.hasClip = true;
            entry.clip = std::string(info.clipName);
        }
        out.objects.push_back(std::move(entry));
    }
}

inline const char* presetName(Preset value) noexcept {
    switch (value) {
    case Preset::low: return "low";
    case Preset::medium: return "medium";
    case Preset::high: return "high";
    }
    return "high";
}

inline std::string serializeStateJson(Game& game, unsigned frame, double elapsedSeconds, unsigned width,
                                      unsigned height) {
    StateSnapshot snap;
    game.inspect(snap);
    StateWriter custom;
    game.state(custom);
    const auto uploadedFormats = game.renderer().textureStats().uploadedFormats();

    std::string out;
    out.reserve(1024);
    out += "{\"frame\":";
    out += std::to_string(frame);
    out += ",\"elapsedSeconds\":";
    appendJsonNumber(out, elapsedSeconds);
    out += ",\"quality\":";
    appendJsonString(out, presetName(preset));
    out += ",\"locale\":";
    appendJsonString(out, locale);
    out += ",\"rendering\":{\"cascades\":";
    out += std::to_string(snap.cascades);
    const auto upscale = game.renderer().upscaleState();
    out += ",\"upscale\":{\"active\":";
    appendJsonString(out, upscaling::active(upscale.active));
    out += ",\"reason\":";
    appendJsonString(out, upscaling::reason(upscale.reason));
    out += ",\"detail\":";
    appendJsonString(out, upscale.detail);
    out += ",\"mode\":";
    appendJsonString(out, upscaling::modes[unsigned(upscale.requested.mode)]);
    out += ",\"technique\":";
    appendJsonString(out, upscaling::techniques[unsigned(upscale.requested.technique)]);
    out += ",\"width\":" + std::to_string(upscale.width) + ",\"height\":" + std::to_string(upscale.height) +
           ",\"outputWidth\":" + std::to_string(upscale.outputWidth) + ",\"outputHeight\":" + std::to_string(upscale.outputHeight) +
           ",\"heldLastPicture\":" + (upscale.heldLastPicture ? "true" : "false") + "}";
    out += ",\"autoExposure\":";
    out += snap.autoExposure ? "true" : "false";
    out += ",\"ambientOcclusion\":";
    out += snap.ambientOcclusion ? "true" : "false";
    out += ",\"contactShadows\":";
    out += game.renderer().contactShadows() ? "true" : "false";
    out += ",\"contactLamps\":";
    out += std::to_string(game.renderer().contactLamps());
    const auto& rays = game.renderer().rayShadows();
    out += ",\"rayShadows\":";
    out += rays.drawn ? "true" : "false";
    out += ",\"rayShadowsReason\":";
    appendJsonString(out, rays.reason);
    out += ",\"screenReflections\":";
    out += snap.screenReflections ? "true" : "false";
    const auto reflection = game.renderer().reflectionState();
    out += ",\"reflectionTechnique\":";
    appendJsonString(out, raysynapse::gpu::reflectionName(reflection.technique));
    out += ",\"reflectionPlane\":";
    out += reflection.plane == UINT32_MAX ? "null" : std::to_string(reflection.plane);
    out += ",\"reflectionProbe\":";
    out += reflection.probe ? "true" : "false";
    out += ",\"roughFallback\":";
    out += reflection.roughFallback ? "true" : "false";
    out += ",\"movingMirror\":";
    out += reflection.movingMirror ? "true" : "false";
    out += ",\"glassFallback\":";
    out += reflection.glassFallback ? "true" : "false";
    out += ",\"plainLobes\":"; // Specialised materials (skin, glass, cloth, hair, clear coat) drawn as plain surfaces.
    out += game.renderer().plainLobes() ? "true" : "false";
    using Scatter = raysynapse::gpu::ScatterMode;
    const auto scatter = game.renderer().scatterMode();
    out += ",\"scatterMode\":"; // Technique that drew subsurface scattering in the last view.
    appendJsonString(out, scatter == Scatter::blur ? "blur" : scatter == Scatter::edge ? "edge" : "none");
    // Filter that drew defocus blur.
    constexpr const char* blurs[]{"none", "compact", "layered"};
    out += ",\"focusBlur\":";
    appendJsonString(out, blurs[unsigned(game.renderer().focusBlur())]);
    // Which technique drew bounce light in the last view.
    constexpr const char* bounces[]{"off", "surface", "rayTraced", "probes", "hardwareProbes"};
    out += ",\"bounceLight\":";
    appendJsonString(out, bounces[std::size_t(game.renderer().diffuseLight())]);
    using Geometry = raysynapse::gpu::GeometryTechnique;
    const auto geometry = game.renderer().virtualGeometry();
    out += ",\"geometry\":"; // State of Quality::virtualGeometry and the reason when it is inactive.
    appendJsonString(out, geometry.technique == Geometry::clusters ? "clusters" : geometry.technique == Geometry::levels ? "levels" : "off");
    out += ",\"geometryReason\":";
    appendJsonString(out, geometry.reason.empty() ? geometry.error : geometry.reason);
    const auto culling = game.renderer().occlusionCulling();
    out += ",\"culling\":"; // State of occlusion culling and the reason when it is inactive.
    appendJsonString(out, culling.technique == raysynapse::gpu::CullingTechnique::occlusion ? "occlusion" : "view");
    out += ",\"cullingReason\":";
    appendJsonString(out, culling.reason);
    out += ",\"fog\":";
    out += snap.fog ? "true" : "false";
    const auto& sky = game.renderer().openSkyState();
    constexpr const char* tiers[]{"off", "low", "medium", "high"};
    out += ",\"openSky\":"; // Sky tier that was drawn and the reason when it differs from the requested one.
    appendJsonString(out, tiers[std::size_t(sky.tier)]);
    out += ",\"openSkyReason\":";
    appendJsonString(out, sky.reason);
    out += ",\"cloudsComing\":";
    out += sky.cloudsComing ? "true" : "false";
    const auto& weather = game.renderer().weatherState();
    out += ",\"weather\":{\"drops\":" + std::to_string(weather.drops) + ",\"sheltered\":" + (weather.sheltered ? "true" : "false") + ",\"reason\":";
    appendJsonString(out, weather.reason);
    out += '}';
    out += ",\"textureFormats\":";
    appendJsonString(out, uploadedFormats);
    out += ",\"images\":{\"streaming\":" + std::to_string(snap.images.images) + ",\"waiting\":" + std::to_string(snap.images.waiting) +
           ",\"failed\":" + std::to_string(snap.images.failed) + ",\"error\":";
    appendJsonString(out, snap.images.error);
    out += '}';
    const auto temporal = game.renderer().temporalState();
    using Technique = raysynapse::gpu::TemporalTechnique;
    out += ",\"temporal\":";
    appendJsonString(out, temporal.technique == Technique::supersampled ? "supersampled" :
                          temporal.technique == Technique::shared ? "shared" :
                          temporal.technique == Technique::stock ? "stock" : "single");
    using Coverage = raysynapse::gpu::TemporalCoverage;
    out += ",\"temporalCoverage\":";
    appendJsonString(out, temporal.coverage == Coverage::samples ? "samples" :
                          temporal.coverage == Coverage::estimated ? "estimated" : "none");
    out += ",\"receiverHistory\":";
    out += temporal.receiverHistory ? "true" : "false";
    out += ",\"splitCoverage\":";
    out += temporal.splitCoverage ? "true" : "false";
    out += ",\"solidFallback\":";
    out += temporal.solidFallback ? "true" : "false";
    out += ",\"radialCoverage\":";
    out += temporal.radialCoverage ? "true" : "false";
    out += ",\"recovering\":";
    out += temporal.recovering ? "true" : "false";
    out += ",\"historyFrames\":";
    out += std::to_string(temporal.historyFrames);
    out += ",\"internalSize\":{\"width\":";
    out += std::to_string(temporal.width);
    out += ",\"height\":";
    out += std::to_string(temporal.height);
    out += "},\"imageBytes\":"; // Memory of the views, histories and shadow maps that the renderer holds now.
    out += std::to_string(game.renderer().rasterStorage().total());
    out += "},\"renderSize\":{\"width\":";
    out += std::to_string(width);
    out += ",\"height\":";
    out += std::to_string(height);
    out += "},\"camera\":";
    if (snap.hasCamera) {
        out += "{\"eye\":";
        appendJsonVec3(out, snap.camera.eye);
        out += ",\"direction\":";
        appendJsonVec3(out, snap.camera.forward);
        out += ",\"fovY\":";
        appendJsonNumber(out, snap.camera.fovY);
        out += ",\"aspect\":";
        appendJsonNumber(out, snap.camera.aspect);
        out += ",\"near\":";
        appendJsonNumber(out, snap.camera.nearClip);
        out += ",\"far\":";
        appendJsonNumber(out, snap.camera.farClip);
        if (!snap.cameraWhy.empty()) {
            out += ",\"why\":";
            appendJsonString(out, snap.cameraWhy);
        }
        out += '}';
    } else {
        out += "null";
    }
    const auto draws = snap.stats.opaque.calls + snap.stats.transparent.calls;
    const auto triangles = snap.stats.opaque.triangles + snap.stats.transparent.triangles;
    const auto instances = snap.stats.opaque.instances + snap.stats.transparent.instances;
    out += ",\"stats\":{\"draws\":";
    out += std::to_string(draws);
    out += ",\"triangles\":";
    out += std::to_string(triangles);
    out += ",\"opaqueCalls\":";
    out += std::to_string(snap.stats.opaque.calls);
    out += ",\"opaqueTriangles\":";
    out += std::to_string(snap.stats.opaque.triangles);
    out += ",\"transparentCalls\":";
    out += std::to_string(snap.stats.transparent.calls);
    out += ",\"transparentTriangles\":";
    out += std::to_string(snap.stats.transparent.triangles);
    out += ",\"instances\":";
    out += std::to_string(instances);
    out += "},\"lights\":{\"sky\":";
    appendJsonVec3(out, glm::vec3(snap.lighting.clear));
    out += ",\"sun\":{\"direction\":";
    const bool shines = sky.tier != raysynapse::render::SkyTier::off; // With an open sky the sun comes from the sky.
    appendJsonVec3(out, shines ? sky.light.direction : snap.lighting.direction);
    out += ",\"radiance\":";
    appendJsonVec3(out, shines ? sky.light.radiance : snap.lighting.radiance);
    out += "},\"localCount\":";
    out += std::to_string(snap.localLights);
    out += "},\"objects\":[";
    for (std::size_t i = 0; i < snap.objects.size(); ++i) {
        if (i)
            out.push_back(',');
        const auto& obj = snap.objects[i];
        out += "{\"handle\":";
        appendJsonString(out, obj.handle);
        out += ",\"name\":";
        appendJsonString(out, obj.name);
        out += ",\"model\":";
        appendJsonString(out, obj.model);
        out += ",\"position\":";
        appendJsonVec3(out, obj.position);
        out += ",\"yaw\":";
        appendJsonNumber(out, obj.yaw);
        out += ",\"scale\":";
        appendJsonVec3(out, obj.scale);
        out += ",\"visible\":";
        out += obj.visible ? "true" : "false";
        out += ",\"clip\":";
        if (obj.hasClip)
            appendJsonString(out, obj.clip);
        else
            out += "null";
        out += ",\"graphState\":";
        if (obj.hasGraphState)
            appendJsonString(out, obj.graphState);
        else
            out += "null";
        out.push_back('}');
    }
    out += "],\"level\":";
    if (snap.hasLevel) {
        out += "{\"name\":";
        appendJsonString(out, snap.levelName);
        out += ",\"models\":";
        out += std::to_string(snap.levelModels);
        out += ",\"placements\":";
        out += std::to_string(snap.levelPlacements);
        out += ",\"lights\":";
        out += std::to_string(snap.levelLights);
        out += ",\"cameras\":";
        out += std::to_string(snap.levelCameras);
        out += ",\"camera\":";
        if (snap.levelCamera.empty())
            out += "null";
        else
            appendJsonString(out, snap.levelCamera);
        out.push_back('}');
    } else {
        out += "null";
    }
    out += ",\"hud\":{\"hostOverlay\":";
    out += snap.hostOverlay ? "true" : "false";
    out += ",\"problemChannel\":";
    out += snap.problemChannel ? "true" : "false";
    out += ",\"lines\":[";
    for (std::size_t i = 0; i < snap.hudLines.size(); ++i) {
        if (i)
            out.push_back(',');
        appendJsonString(out, snap.hudLines[i]);
    }
    out += "]},\"game\":";
    out += custom.finish();
    out.push_back('}');
    return out;
}

} // namespace host
