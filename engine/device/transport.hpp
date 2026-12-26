#pragma once
#include "pipeline.hpp"
#include "../render/thin.hpp"
#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <bit>

namespace engine::gpu::detail {
// Whole megabytes, rounded so that the need always reads as more than the limit.
inline void requireBuffer(std::uint64_t bytes, std::uint64_t most, const std::string& what) {
    constexpr std::uint64_t mega = 1u << 20;
    if (bytes > most)
        throw std::length_error(what + " need " + std::to_string((bytes + mega - 1) / mega) + " MB. This device allows " +
                                std::to_string(most / mega) + " MB in one buffer");
}

// Matches FieldGraphDispatch in field-graph.slang in a 256-byte aligned constant slot.
struct alignas(16) FieldDispatch {
    std::array<uint32_t, 4> words{};
    std::array<std::array<uint32_t, 4>, FieldNode::maxBindings> bindings{};
};
static_assert(sizeof(FieldDispatch) == 208);
std::vector<FieldDispatch> fieldSchedule(FieldProgram program, const FieldFrame& frame);

struct alignas(16) Constants {
    glm::mat4 vp, previous, sun, inverseSun;
    glm::vec4 eyeTime, ambientExposure, direction, radiance, pointPosition, pointIntensity;
    glm::vec4 screen, filter, bounce, temporal, clear, jitter;
    glm::vec4 reserved[4];
    glm::vec4 finishTone, finishBloom;
    glm::vec4 fog, optics;
    materials::Probes probes;
    glm::vec4 occlusion{}; // Ambient occlusion: x strength or 0, zw field size. Zero while off.
    std::array<CutawayData, maxCutaways> cutaways{}; // The turn of the grain is in shape.w.
    glm::vec4 contact{}; // Contact shadows: first word, width of the view, strength of the sun's, height with those of lamps.
    glm::vec4 contactLamps{-1}, contactStrengths{0}; // The lamps that have them, by their place in the list.
    glm::vec4 rays{0}; // Whether rays shade the sun, whether they shade those lamps, whether the maps still count too.
    glm::vec4 spare[4]{};
};
static_assert(sizeof(Constants) == 1024 && sizeof(Constants) % 256 == 0 &&
              offsetof(Constants, screen) == 352 && offsetof(Constants, finishTone) == 512 &&
              offsetof(Constants, finishBloom) == 528 && offsetof(Constants, occlusion) == 752 &&
              offsetof(Constants, cutaways) == 768);
inline void enableReflections(Constants& frame, const ScreenReflections& settings, bool moving = false) {
    frame.occlusion.y += moving ? 6.f : 2.f;
    // The clear has no alpha in the resolve. Keep the two range limits in
    // this lane for the glass draw, after the opaque copy has been made.
    frame.clear.w = std::bit_cast<float>(glm::packHalf2x16(glm::vec2{settings.maxDistance, settings.maxRoughness}));
}

inline Constants mirrorConstants(Constants frame, const Mirror& m, const ReflectionSource& source = {},
                                 bool cut = false) {
    if (cut || !source.valid || source.plane != m.index || source.extent != m.size || source.moving != m.moving)
        frame.temporal.x = 0;
    // Restore the original front winding. The reader reverses X at lookup.
    glm::mat4 flip(1);
    flip[0].x = -1;
    frame.vp = flip * frame.vp * m.transform;
    frame.previous = flip * frame.previous * m.transform;
    frame.jitter.x = -frame.jitter.x;
    frame.jitter.z = -frame.jitter.z;
    frame.eyeTime = {glm::vec3(m.transform * glm::vec4(glm::vec3(frame.eyeTime), 1)), frame.eyeTime.w};
    const glm::vec2 size(m.size);
    glm::vec2 ratio(0);
    if (m.moving) {
        ratio = size / glm::vec2(frame.screen);
        const auto crop = mirrorCrop(glm::uvec2(frame.screen), m.size);
        frame.vp = crop * frame.vp;
        frame.previous = crop * frame.previous;
        frame.jitter /= glm::vec4(ratio, ratio);
    }
    frame.screen = {size, 1.f / size};
    frame.occlusion = {0, -2, ratio};
    frame.clear = m.equation();
    frame.cutaways = {}; // A mirror shows the whole roof.
    frame.contact = {};  // The shade belongs to the pixels of the view itself.
    frame.rays = {};
    return frame;
}

inline void mirrorTrace(ReflectionConstants& c, const Mirror& m, const Constants& frame, float strength) {
    const auto& p = m.plane;
    // A temporal camera with reconstruction supplies a resolved mirror.
    if (frame.finishBloom.w >= 4 && c.currentForward.w > 0)
        c.currentForward.w = 2;
    if (m.moving)
        c.currentForward.w = 3;
    c.plane = m.equation();
    c.center = {p.center, p.maxRoughness};
    c.tangent = {p.tangent, p.halfExtent.x};
    c.bitangent = {glm::cross(p.normal, p.tangent), p.halfExtent.y};
    c.mirror = {glm::vec2(m.size), 1.f / std::max(1e-8f, frame.reserved[1].x * frame.reserved[1].w), strength};
}

void validateFinish(const Finish& finish);
bool finishEnabled(const Finish& finish) noexcept;
// Whether the resolved history already is the picture the output pass shows, so the resolve need not
// store it twice: no lens or shutter blur, first bloom filter, measurement or inspection view changes it.
bool showsHistory(const Constants& frame) noexcept;
// Finish::bloomFilter pyramid with a visible strength: the output pass draws the glow.
bool pyramidBloom(const Finish& finish) noexcept;
// Finish::sharpen in a finished picture: the output pass sharpens.
bool sharpens(const Finish& finish) noexcept;
Constants constants(const render::FramePacket<1>& packet, const Lighting& lighting, const Effects& effects,
                    unsigned resolution, unsigned firstDraw);
Constants fieldResolve(Constants frame, const FieldFrame& field, FieldProgram program, glm::vec3 ambient);
void validateQuality(const Quality& quality);
// For immediate upload after validateQuality. The texels borrow the sky or the
// caller's temporary storage for a stacked sky and local probe.
struct EnvironmentUpload {
    unsigned width, height;
    std::span<const uint16_t> pixels;
};
EnvironmentUpload environmentUpload(const Quality& quality, std::vector<uint16_t>& storage);
void validateResolve(bool staged, const Effects& effects);
Constants customResolve(Constants frame, const ResolveFrame& request, glm::vec3 ambient);

// What keeps Quality::virtualGeometry from drawing, or null.
const char* geometryObstacle(const Quality& quality, const render::Scene& scene, const std::filesystem::path& shaders);
// What keeps Quality::occlusionCulling from drawing, or null.
const char* cullingObstacle(const Quality& quality, const render::Scene& scene, const std::filesystem::path& shaders);
// Both backends run this before Impl creates a context, a surface or a queue.
Quality& prepareQuality(Quality& quality);
// Called after validating the requested profile, before allocating backend resources.
// Leave required mode strict. Automatic reserves root pages even for omnidirectional lights.
inline void resolveShadowFallback(Quality& q, bool queries) {
    if (!queries && q.tracing == Tracing::automatic && q.photometric && !q.differentialMotion) {
        q.shadowPages = 48;
        q.pageSize = 256;
    }
}
void validatePages(unsigned count, unsigned size, bool directionalRefinement,
                   const render::shadows::Options& options);
inline const char* pageProgram(const Quality& quality) {
    return quality.pageFilter == PageFilter::compact ? "compact-pages"
           : quality.pageFilter == PageFilter::hard  ? "hard-pages"
           : quality.directionalRefinement ? "pages" : "center-pages";
}
// One host surface shader replaces the stock pixel program in the camera, sun map
// and shadow page passes.
inline std::string materialProgram(const std::string& name, const char* pass) {
    return "material-" + name + "-" + pass + "-ps";
}
inline constexpr size_t maxShaders = 16;
// Vertex programs of a host shader staged with VERTEX. Their presence turns materialVertex on.
inline std::string materialVertexProgram(const std::string& name, const char* pass) {
    return "material-" + name + "-" + pass + "-vs";
}
// engine_stage_material leaves this file in a browser build beside a surface shader that never
// discards by itself. Only its draws with an alpha cutoff can then have holes.
inline bool neverDiscards(const std::filesystem::path& directory, const std::string& name) {
    return std::filesystem::exists(directory / ("material-" + name + "-solid.txt"));
}
// engine_stage_material leaves this file beside a shader that reads Quality::hostPictures, with how many it
// needs. Throws before any GPU work when the pipeline has fewer.
inline void checkPicturesRead(const std::filesystem::path& directory, const Quality& quality) {
    for (const auto& name : quality.shaders) {
        std::ifstream file(directory / ("material-" + name + "-pictures.txt"));
        std::size_t needed = 0;
        if (file >> needed && needed > quality.hostPictures.size())
            throw std::invalid_argument("Host shader " + name + " reads hostPicture" + std::to_string(needed - 1) +
                                        ". List " + std::to_string(needed) + (needed == 1 ? " picture" : " pictures") +
                                        " in Quality::hostPictures, not " + std::to_string(quality.hostPictures.size()));
    }
}
// engine_stage_material leaves this file beside a shader that calls behind or behindAlong. Its surfaces draw after
// a copy of the solid scene. One entry per Quality::shaders entry, or empty when none does.
inline std::vector<uint8_t> seeingShaders(const std::filesystem::path& directory, const Quality& quality) {
    std::vector<uint8_t> seeing;
    for (const auto& name : quality.shaders)
        seeing.push_back(std::filesystem::exists(directory / ("material-" + name + "-behind.txt")));
    if (std::ranges::find(seeing, 1) == seeing.end())
        seeing.clear();
    return seeing;
}
// Host shaders staged with LOBES, whose surfaces keep their MaterialLobes. One entry per Quality::shaders entry, or
// empty when none does or without Quality::lobes.
inline std::vector<uint8_t> lobedShaders(const std::filesystem::path& directory, const Quality& quality) {
#ifdef __EMSCRIPTEN__
    const char* const program = "-lobes-scene-ps.wgsl";
#else
    const char* const program = "-lobes-scene-ps.dxil";
#endif
    std::vector<uint8_t> lobed;
    if (quality.lobes)
        for (const auto& name : quality.shaders)
            lobed.push_back(std::filesystem::exists(directory / ("material-" + name + program)));
    if (std::ranges::find(lobed, 1) == lobed.end())
        lobed.clear();
    return lobed;
}
inline bool movesVertices(const std::filesystem::path& directory, const std::string& name) {
#ifdef __EMSCRIPTEN__
    return std::filesystem::exists(directory / (materialVertexProgram(name, "scene") + ".wgsl"));
#else
    return std::filesystem::exists(directory / (materialVertexProgram(name, "scene") + ".dxil"));
#endif
}
// Whether such a shader can also move what Quality::virtualGeometry draws.
inline bool movesClusters(const std::filesystem::path& directory, const std::string& name) {
#ifdef __EMSCRIPTEN__
    const char* const extension = ".wgsl";
#else
    const char* const extension = ".dxil";
#endif
    return std::filesystem::exists(directory / (materialVertexProgram(name, "cluster-scene") + extension)) &&
           std::filesystem::exists(directory / (materialVertexProgram(name, "cluster-page") + extension));
}
// One entry per Quality::shaders entry, or empty when none moves vertices: 1 when it does and 2 when it
// also moves clusters. Throws before any
// GPU work for a combination the vertex programs do not support.
inline std::vector<uint8_t> movingShaders(const std::filesystem::path& directory, const Quality& quality) {
    std::vector<uint8_t> moving;
    bool any = false;
    for (const auto& name : quality.shaders) {
        moving.push_back(!movesVertices(directory, name) ? 0 : movesClusters(directory, name) ? 2 : 1);
        if (moving.back() && quality.computeBend)
            throw std::invalid_argument("Quality::computeBend cannot be combined with host shader " + name +
                                        ", which moves vertices with materialVertex");
        any = any || moving.back();
    }
    if (!any)
        moving.clear();
    return moving;
}

// Throws when a material selects a shader the pipeline does not have.
void checkShaders(const render::Scene& scene, std::size_t count);
// The forward Device: throws naming the material and the MaterialLobes field for transmission,
// ior, sheen or specular, which it would not draw. glTF anisotropy draws as the stock brush.
void checkForwardLobes(const render::Scene& scene);

// Throws when a listed texture is outside the scene or has a size, mip count or block
// layout no device accepts. Byte counts are checked by the device that uploads them.
void checkImages(const render::Scene& scene, std::span<const std::uint32_t> ids);

// Which program draws a material. -1 is the stock one and a host shader has its index in Quality::shaders. With
// Quality::lobes, `stock` is the program of lobed stock materials, behind all of those. The host shaders of
// `hosts`, see lobedShaders, have one each for their lobed materials after it, in the same order.
struct LobeRoute {
    int stock = -1;
    std::span<const uint8_t> hosts;
    LobeRoute(int stockProgram = -1, std::span<const uint8_t> lobedHosts = {}) : stock(stockProgram), hosts(lobedHosts) {}
    // Whether the lobes of a material with this shader can draw at all.
    [[nodiscard]] bool keeps(int shader) const {
        return shader < 0 || (stock >= 0 && size_t(shader) < hosts.size() && hosts[size_t(shader)]);
    }
    [[nodiscard]] int program(const render::Material& m) const {
        return stock >= 0 && keeps(m.shader) && m.lobes.active() ? stock + 1 + m.shader : m.shader;
    }
    [[nodiscard]] bool lobed(int program) const { return stock >= 0 && program >= stock; }
    // The host shader behind a program, or -1.
    [[nodiscard]] int host(int program) const { return lobed(program) ? program - stock - 1 : program; }
};
// Appends the lobes of every such material to the words of the lights, seven for each as render::lobes::pack gives them,
// and tells its draws where: in the first lane of the normal transform, which a host shader has free. See hostLobes in
// material.slang. Returns where they begin, or 0 when no draw has any.
template <class Keeps>
unsigned appendLobes(std::vector<std::uint32_t>& words, const render::Scene& scene, std::span<render::Instance> instances, Keeps&& keeps) {
    std::vector<unsigned> places(scene.materials.size());
    const auto begin = unsigned(words.size());
    for (unsigned id = 0; id < instances.size(); ++id) {
        const auto material = scene.draws[id].material;
        const auto& m = scene.materials[material];
        if (!keeps(m))
            continue;
        if (!places[material]) {
            places[material] = unsigned(words.size());
            const auto packed = render::lobes::pack(m.lobes);
            words.insert(words.end(), packed.words.begin(), packed.words.end());
        }
        auto& lanes = instances[id].inverseTranspose;
        lanes[0][3] = float(places[material]); // A float holds every place within the 4 MiB of the lights.
        lanes[1][3] = lanes[2][3] = 0;
    }
    if (words.size() > render::lights::MAX_BYTES / 4)
        throw std::length_error("The lobes of materials with host shaders and the local light grid exceed 4 MiB. Increase "
                                "lights::Options::tileSize");
    return words.size() > begin ? begin : 0;
}
// Split an ordered pass where the program changes. Instanced runs share a material, so a split never divides one.
// Emit receives the program of LobeRoute.
template <class Emit>
void splitShaders(std::span<const unsigned> ids, const render::Scene& scene, bool custom, const LobeRoute& route, Emit&& emit) {
    if (ids.empty())
        return;
    if (!custom) {
        emit(ids, -1);
        return;
    }
    const auto shader = [&](unsigned id) { return route.program(scene.materials[scene.draws.at(id).material]); };
    size_t first = 0;
    int active = shader(ids.front());
    for (size_t i = 1; i < ids.size(); ++i) {
        const int next = shader(ids[i]);
        if (next != active) {
            emit(ids.subspan(first, i - first), active);
            first = i;
            active = next;
        }
    }
    emit(ids.subspan(first), active);
}
template <class Emit>
void splitShaders(std::span<const unsigned> ids, const render::Scene& scene, bool custom, Emit&& emit) {
    splitShaders(ids, scene, custom, -1, std::forward<Emit>(emit));
}
// Split the blended draws where a filtered emitter (filterEmissiveSphere) starts or ends. Its light is
// integrated over the pixel in every frame, so it must not enter the history of the surface behind it.
template <class Instance, class Emit>
void splitEmitters(std::span<const unsigned> ids, std::span<const Instance> instances, Emit&& emit) {
    size_t first = 0;
    for (size_t i = 1; i <= ids.size(); ++i) {
        const bool emitter = instances[ids[first]].detail.w == 2;
        if (i < ids.size() && (instances[ids[i]].detail.w == 2) == emitter)
            continue;
        emit(ids.subspan(first, i - first), emitter);
        first = i;
    }
}
// Distance of a draw along the view, as DrawQueue sorts the blended ones.
inline float drawDistance(const render::Scene& scene, std::span<const render::Instance> instances, const render::Perspective& camera,
                          unsigned id) {
    const auto& draw = scene.draws.at(id);
    return glm::dot(render::worldBounds(draw.minimum, draw.maximum, instances[id].world).center - camera.eye, camera.forward);
}
// What the volumes of a frame need to know of a view. After reverseDepth and configurePhotometry.
inline VolumePlan::Scene volumeScene(const Constants& frame, const render::Perspective& camera, glm::uvec2 size, unsigned samples,
                                     glm::vec3 ambient, bool fogged, bool shown, bool reduced) {
    return {.vp = frame.vp, .eye = glm::vec3(frame.eyeTime), .ambient = ambient, .size = size, .gain = frame.reserved[1].x,
            .samples = samples, .orthographic = camera.orthographic(), .fog = fogged, .shown = shown,
            .layerScale = reduced ? 2u : 1u, .stepScale = reduced ? 1.6f : 1.f};
}
inline bool transmissive(const render::Material& m, const LobeRoute& route = {}) {
    return m.lobes.transmission > 0 && route.keeps(m.shader);
}
inline bool anyTransmissive(std::span<const unsigned> ids, const render::Scene& scene, const LobeRoute& route = {}) {
    return std::ranges::any_of(ids, [&](unsigned id) { return transmissive(scene.materials[scene.draws.at(id).material], route); });
}
inline bool seesBehind(std::span<const uint8_t> seeing, int shader) {
    return shader >= 0 && size_t(shader) < seeing.size() && seeing[size_t(shader)];
}
// `seeing` is that of seeingShaders.
inline bool anySeeing(std::span<const unsigned> ids, const render::Scene& scene, std::span<const uint8_t> seeing) {
    return !seeing.empty() && std::ranges::any_of(ids, [&](unsigned id) {
        return seesBehind(seeing, scene.materials[scene.draws.at(id).material].shader);
    });
}
// Without a route only those whose light can be blurred. A host shader gets the softer edge alone.
inline bool anyScattering(std::span<const unsigned> ids, const render::Scene& scene, const LobeRoute& route = {}) {
    return std::ranges::any_of(ids, [&](unsigned id) {
        const auto& m = scene.materials[scene.draws.at(id).material];
        return route.keeps(m.shader) && m.lobes.scatter > 0;
    });
}
inline bool anyHair(const render::Scene& scene, const LobeRoute& route = {}) {
    return std::ranges::any_of(scene.materials, [&](const auto& m) { return route.keeps(m.shader) && m.lobes.hair > 0; });
}
// Whether the view shows its scattering surfaces as they are, so that their light may be blurred.
inline bool scatterShown(const Effects& effects) {
    return effects.scatterBlur && !effects.disableLobes && effects.measurement != Measurement::illuminance &&
           !effects.finish.inspectsSurface();
}
// Within a lobe run, emit the surfaces of the opaque pass and keep those of a later one, in their
// original order: the transmissive ones for after the scene-colour copy, and the scattering ones for
// the pass that keeps their light apart. Null keeps none.
template <class Emit>
void holdLobes(std::span<const unsigned> ids, const render::Scene& scene, std::vector<unsigned>* glass,
               std::vector<unsigned>* skin, Emit&& emit) {
    size_t first = 0;
    for (size_t i = 0; i < ids.size(); ++i) {
        const auto& lobes = scene.materials[scene.draws.at(ids[i]).material].lobes;
        auto* const later = lobes.transmission > 0 ? glass : lobes.scatter > 0 ? skin : nullptr;
        if (!later)
            continue;
        if (i > first)
            emit(ids.subspan(first, i - first));
        later->push_back(ids[i]);
        first = i + 1;
    }
    if (first < ids.size())
        emit(ids.subspan(first));
}
// Within a lobe run, tell glass from the rest, in order. What stands behind glass shows through it, so
// glass never writes its depth first.
template <class Emit>
void splitGlass(std::span<const unsigned> ids, const render::Scene& scene, Emit&& emit) {
    const auto glass = [&](unsigned id) { return scene.materials[scene.draws.at(id).material].lobes.transmission > 0; };
    for (size_t first = 0, i = 0; first < ids.size(); first = i) {
        const bool clear = glass(ids[first]);
        while (i < ids.size() && glass(ids[i]) == clear)
            ++i;
        emit(ids.subspan(first, i - first), clear);
    }
}
// What the reflection pass draws of the opaque surfaces. `ahead` marks those with a program for depth
// alone. Of these the ones that reflect nothing are `depth`, and the ones that can reflect are `behind`:
// they shade behind their own depth or write it while they shade. The rest goes `whole`, also what
// reflects nothing, because its program writes the depth that hides a mirror.
struct ReceiverDraws {
    std::vector<std::uint8_t> ahead; // By draw.
    std::vector<unsigned> whole, depth, behind;
    // `receivers` is in the order of `opaque`.
    void split(std::span<const unsigned> opaque, std::span<const unsigned> receivers) {
        whole.clear();
        depth.clear();
        behind.clear();
        auto next = receivers.begin();
        for (const auto id : opaque) {
            const bool receives = next != receivers.end() && *next == id;
            if (receives)
                ++next;
            (!ahead[id] ? whole : receives ? behind : depth).push_back(id);
        }
    }
};
void reverseDepth(Constants& frame, glm::vec2 planes);
// Whether a view wants contact shadows, and which lights with shadows it has that they can add to.
struct ContactLights {
    bool sun = false, lamps = false;
    [[nodiscard]] bool any() const { return sun || lamps; }
};
inline ContactLights contactShown(const Effects& effects, const Constants& frame, std::span<const uint32_t> pages) {
    const auto& c = effects.contactShadows;
    if (!c.enabled || !(c.strength > 0) || effects.jointFiltering || effects.finish.debug == Finish::layers || frame.filter.w < 0)
        return {};
    return {glm::any(glm::greaterThan(glm::vec3(frame.radiance), glm::vec3(0))), c.lamps > 0 && contactPages(pages)};
}
// Fills the constants of the camera and returns what the pass draws. `first` is the first word of the shade.
inline ContactPlan contactView(Constants& frame, const Effects& effects, ContactLights shown, std::span<const uint32_t> lights,
                               std::span<const uint32_t> pages, unsigned width, unsigned height, bool reverse, unsigned first) {
    const auto& settings = effects.contactShadows;
    const glm::vec3 eye(frame.eyeTime);
    const auto lamps = shown.lamps ? contactLamps(lights, pages, frame.vp, eye, width, height, settings.lamps) : ContactLamps{};
    frame.contact = contactShade(settings, first, width, height, shown.sun, shown.lamps);
    for (unsigned i = 0; i < lamps.count; ++i) {
        frame.contactLamps[int(i)] = float(lamps.lamps[i].id);
        frame.contactStrengths[int(i)] = settings.strength * lamps.lamps[i].strength;
    }
    return contactPlan(frame.vp, eye, width, height, reverse, first, glm::vec3(frame.direction), shown.sun, lamps, shown.lamps, settings);
}
// The same for ray-traced shadows, which lie in the same words.
inline ContactLights raysShown(const Effects& effects, const Constants& frame, std::span<const uint32_t> pages) {
    const auto& r = effects.rayShadows;
    if (!r.enabled || effects.jointFiltering || effects.finish.debug == Finish::layers || frame.filter.w < 0)
        return {};
    return {glm::any(glm::greaterThan(glm::vec3(frame.radiance), glm::vec3(0))), r.lamps > 0 && contactPages(pages)};
}
inline RayFrame rayView(Constants& frame, const Effects& effects, ContactLights shown, std::span<const uint32_t> lights,
                        std::span<const uint32_t> pages, unsigned width, unsigned height, bool reverse, unsigned first, bool mapped, unsigned& count) {
    const auto& settings = effects.rayShadows;
    const glm::vec3 eye(frame.eyeTime);
    const auto lamps = shown.lamps ? contactLamps(lights, pages, frame.vp, eye, width, height, settings.lamps) : ContactLamps{};
    auto f = rayFrame(frame.vp, eye, width, height, reverse, first);
    f.settle = {.001f, float(settings.rays), settings.rays > 32 ? 0.f : 1.f, 1};
    auto& n = f.layout.w;
    if (shown.sun) // The width of the sun is that of the soft filter.
        f.lights[n++] = {{glm::normalize(glm::vec3(frame.direction)), 0}, {frame.filter.w / frame.filter.x, 0, 0, 0}};
    count = lamps.count;
    if (!shown.sun && !count)
        return f;
    frame.contact = {float(first), float(width), shown.sun ? 1 : 0, lamps.count ? float(height) : 0};
    frame.rays = {shown.sun ? 1 : 0, lamps.count ? 1 : 0, mapped ? 1 : 0, 0};
    for (unsigned i = 0; i < lamps.count; ++i) {
        const auto& lamp = lamps.lamps[i];
        frame.contactLamps[int(i)] = float(lamp.id);
        frame.contactStrengths[int(i)] = lamp.strength;
        f.lights[n++] = {{lamp.position - eye, 1}, {0, lamp.radius, lamp.range, float(i + 1)}, lamp.cone};
    }
    return f;
}
void configureAtmosphere(Constants& frame, const Effects& effects);
// With `hair` the sun map keeps precise depth. The usual depth steps by a thousandth of the map's range,
// which is many strands of hair.
void configurePhotometry(Constants& frame, const Effects& effects, bool environment, bool local,
                         bool reconstruct = false, bool hair = false);

// Check the count at construction even when the caller has already cleared
// the stream. Adding a draw would otherwise invalidate the cached partition.
inline void checkThinLayout(const render::Scene& scene, size_t uploaded) {
    if (scene.thin.size() != uploaded || (uploaded && scene.vertices.size() != uploaded))
        throw std::invalid_argument("Rebuild the Pipeline after adding, removing or resizing Scene::thin");
}

// Quality::bakedLight: check the entries of the listed vertices. A pipeline without it refuses
// the stream, so a missing setting cannot pass for a dark or a flat bake.
inline void checkBaked(const render::Scene& scene, bool enabled, std::span<const render::SceneEdit::Range> ranges) {
    if (scene.baked.empty())
        return;
    if (!enabled)
        throw std::invalid_argument("Scene::baked needs Quality::bakedLight and engine_stage_baked_light. "
                                    "Set both or clear Scene::baked");
    if (scene.baked.size() > scene.vertices.size())
        throw std::invalid_argument("Scene::baked has " + std::to_string(scene.baked.size()) + " entries for " +
                                    std::to_string(scene.vertices.size()) + " vertices");
    for (const auto& r : ranges) {
        const size_t end = std::min(scene.baked.size(), size_t(r.first) + r.count);
        for (size_t i = r.first; i < end; ++i)
            if (!(scene.baked[i].sky >= 0 && scene.baked[i].sky <= 1))
                throw std::invalid_argument("Scene::baked[" + std::to_string(i) + "].sky must lie in [0, 1]");
    }
}
inline void checkBaked(const render::Scene& scene, bool enabled) {
    const render::SceneEdit::Range all{0, unsigned(scene.baked.size())};
    checkBaked(scene, enabled, std::span(&all, 1));
}

inline std::array<unsigned, 4> thinRange(const render::Draw& draw) {
    return {draw.node, draw.material, draw.firstIndex, draw.indexCount};
}

inline void checkThinLayout(const render::Scene& scene, size_t uploaded, const render::SceneEdit& change,
                            std::span<const std::array<unsigned, 4>> ranges) {
    checkThinLayout(scene, uploaded);
    if (!uploaded)
        return;
    if (!change.vertices.empty() || !change.indices.empty() || scene.draws.size() != ranges.size())
        throw std::invalid_argument("Rebuild the Pipeline after editing Scene::thin geometry");
    // A texture replacement can dirty draws to refresh cached cutout shadows.
    // Accept that notification only if each uploaded range still names the
    // same instance and material. Bounds do not affect the index partition.
    for (const auto& r : change.draws) {
        if (r.first > ranges.size() || r.count > ranges.size() - r.first)
            throw std::invalid_argument("Edited draws are outside the scene");
        for (size_t i = r.first; i < size_t(r.first) + r.count; ++i)
            if (thinRange(scene.draws[i]) != ranges[i])
                throw std::invalid_argument("Rebuild the Pipeline after editing Scene::thin draws");
    }
}

// Compensated silhouettes need the background. Draw them back to front
// after the solids, with ordinary depth tests and their own motion output.
// Keep the original shadow, light and reflection draw lists unchanged.
struct ThinDraws {
    bool solidFallback = false;
    bool radialCoverage = false;

    // The projected centre line must have two sides. A radial stream on
    // a closed rod instead turns around its circumference. Never estimate
    // its coverage from distances to two parallel edges.
    static bool stripAxes(const render::Scene& scene, const render::Draw& draw) {
        const auto src = render::detail::thinIndices(scene, draw);
        for (size_t i = 0; i < src.size(); i += 3) {
            const auto& a = scene.thin[src[i]];
            if (!a.across.w)
                continue;
            for (size_t j = 1; j < 3; ++j) {
                const auto& b = scene.thin[src[i + j]];
                if (std::abs(glm::dot(glm::vec3(a.across), glm::vec3(b.across))) < .9999f ||
                    (a.secondary.w && std::abs(glm::dot(glm::vec3(a.secondary), glm::vec3(b.secondary))) < .9999f))
                    return false;
            }
        }
        return true;
    }

    std::vector<std::uint8_t> enabled;
    std::vector<unsigned> solids, features, remainders;
    std::vector<render::Draw> foreground, background;

    // Mixed batches stay instanced. Separate only the camera index ranges,
    // preserving draw IDs, vertices, material and the original caster list.
    // The returned staging data is released immediately after upload.
    std::vector<std::uint32_t> splitIndices(const render::Scene& scene) {
        const auto marked = [&](unsigned i) { return scene.thin[i].across.w > 0; };
        bool mixed = false;
        for (size_t id = 0; id < enabled.size(); ++id)
            if (enabled[id] && !std::ranges::all_of(render::detail::thinIndices(scene, scene.draws[id]), marked)) {
                mixed = true;
                break;
            }
        if (!mixed)
            return {};

        std::vector<std::uint32_t> indices;
        std::map<std::pair<unsigned, unsigned>, size_t> copies;
        foreground = background = scene.draws;
        remainders.reserve(enabled.size());
        for (size_t id = 0; id < enabled.size(); ++id) {
            if (!enabled[id])
                continue;
            const auto& draw = scene.draws[id];
            auto& wide = background[id];
            auto& thin = foreground[id];
            const auto [it, unique] = copies.emplace(std::pair{draw.firstIndex, draw.indexCount}, id);
            if (!unique) {
                const auto source = it->second;
                wide.firstIndex = background[source].firstIndex;
                wide.indexCount = background[source].indexCount;
                thin.firstIndex = foreground[source].firstIndex;
                thin.indexCount = foreground[source].indexCount;
                continue;
            }
            if (indices.size() + draw.indexCount > UINT32_MAX / sizeof(std::uint32_t))
                throw std::length_error("Scene::thin camera indices exceed the buffer size");
            const auto src = render::detail::thinIndices(scene, draw);
            // Validation guarantees that all corners agree. Stable copies keep
            // winding, provoking vertices and within-surface order intact.
            wide.firstIndex = unsigned(indices.size());
            std::ranges::copy_if(src, std::back_inserter(indices), [&](auto i) { return !marked(i); });
            thin.firstIndex = unsigned(indices.size());
            std::ranges::copy_if(src, std::back_inserter(indices), marked);
            wide.indexCount = thin.firstIndex - wide.firstIndex;
            thin.indexCount = draw.indexCount - wide.indexCount;
        }
        return indices;
    }

    static bool supported(const render::Material& m) {
        return !m.blend && !m.wireframe && m.cutoff <= 0 && m.shader < 0 && !m.lobes.active();
    }

    bool prepare(const render::Scene& scene, const Quality& quality) {
        if (scene.thin.empty())
            return false;
        render::validateThinFeatures(scene);
        if (!quality.photometric || quality.atmosphere || quality.tracing != Tracing::raster ||
            quality.alternateRaster || quality.computeBend)
            throw std::invalid_argument("Scene::thin requires photometric raster without atmosphere, alternate raster or bend");
        if (scene.thin.size() > UINT32_MAX / sizeof(render::ThinFeature))
            throw std::length_error("Scene::thin vertex stream exceeds the buffer size");
        enabled.reserve(scene.draws.size());
        for (const auto& draw : scene.draws) {
            const bool use = render::hasThinFeatures(scene, draw);
            if (use) {
                const auto& m = scene.materials.at(draw.material);
                if (!supported(m) ||
                    (!quality.skinning && enabled.size() >= scene.deform.firstDraw))
                    throw std::invalid_argument("Scene::thin needs a rigid, opaque standard material on each enabled draw");
            }
            const bool solid = use && quality.sceneSamples == 1 && quality.temporalScale != TemporalScale::off &&
                               !stripAxes(scene, draw);
            // Keep a mixed cap and shaft together in the camera depth test.
            // A completely marked rigid draw has no unmarked cap to split.
            const bool radial = solid && std::ranges::all_of(render::detail::thinIndices(scene, draw), [&](auto i) {
                return i < scene.deform.firstVertex && scene.thin[i].across.w > 0;
            });
            radialCoverage |= radial;
            solidFallback |= solid && !radial;
            enabled.push_back(use && (!solid || radial));
        }
        solids.reserve(enabled.size());
        features.reserve(enabled.size());
        return true;
    }

    // Encode only the GPU copy of single-joint axes in bind tangent space.
    // The existing posed normal and tangent rotate that direction each frame.
    static std::span<const render::ThinFeature> upload(const render::Scene& scene, const Quality& quality,
                                                       std::vector<render::ThinFeature>& packed) {
        const auto* skin = quality.skinning;
        if (scene.deform.firstVertex >= scene.thin.size())
            return scene.thin;
        if (skin)
            skin->associate(scene);
        for (const auto& draw : scene.draws) {
            unsigned joint = UINT32_MAX;
            const auto indices = render::detail::thinIndices(scene, draw);
            for (size_t i = 0; i < indices.size(); ++i) {
                const auto id = indices[i];
                if (scene.thin[id].across.w == 0)
                    continue;
                const bool moving = id >= scene.deform.firstVertex;
                const auto bone = skin && moving ? render::detail::thinJoint(*skin, id) : UINT32_MAX;
                if ((moving && bone == UINT32_MAX) || (i % 3 && joint != bone))
                    throw std::invalid_argument("A posed thin triangle needs a single shared joint");
                joint = bone;
                if (!moving)
                    continue;
                const auto& v = skin->rest()[id - skin->firstVertex()];
                if (!render::detail::thinFrame(v))
                    throw std::invalid_argument("A posed thin vertex needs a unit tangent frame");
                if (packed.empty())
                    packed = scene.thin;
                const glm::vec3 t(v.tangent);
                const auto basis = glm::transpose(glm::mat3(t, glm::cross(v.normal, t) * v.tangent.w, v.normal));
                const auto encode = [&](glm::vec4 axis) {
                    return axis.w > 0 ? glm::vec4(basis * glm::vec3(axis), -axis.w) : axis;
                };
                packed[id] = {encode(scene.thin[id].across), encode(scene.thin[id].secondary)};
            }
        }
        return packed.empty() ? std::span(scene.thin) : std::span<const render::ThinFeature>(packed);
    }

    std::span<const unsigned> partition(std::span<const unsigned> opaque, bool inspect,
                                        const render::Scene& scene) {
        features.clear();
        remainders.clear();
        if (enabled.empty() || inspect)
            return opaque;
        solids.clear();
        for (auto id : opaque) {
            // A runtime material edit can give the draw to a host shader or
            // another surface program. Keep its complete original index range.
            if (!enabled[id] || !supported(scene.materials[scene.draws[id].material])) {
                solids.push_back(id);
                continue;
            }
            features.push_back(id);
            if (!background.empty() && background[id].indexCount)
                remainders.push_back(id);
        }
        std::ranges::reverse(features);
        return solids;
    }
};

// Whether a lamp or the built-in point light has shadow pages. Takes the words of render::shadows::Set.
inline bool localPages(std::span<const uint32_t> words) {
    constexpr size_t point = 5, count = 6, first = render::shadows::detail::HEADER;
    return words.size() > first &&
           (words[point] != 0 || std::ranges::any_of(words.subspan(first, std::min<size_t>(words[count], words.size() - first)),
                                                     [](uint32_t entry) { return entry != 0; }));
}

// Whether the sun's cascades are fitted to the view and one page each, as shadows::Options::sun
// makes them, with or without the wide maps. fittedSun in shadow-pages.slang reads only those.
inline bool wholeSun(std::span<const uint32_t> words) {
    using namespace render::shadows::detail;
    if (words.size() <= HEADER || words[4] == 0 || words[4] + size_t(SOURCE) > words.size())
        return false;
    const size_t source = words[4], count = words[source + 1], stride = words[7];
    if (words[source] != DIRECTIONAL || words[source + 4] == 0 || words[source + 4] > 1 + render::shadows::WIDE_MAPS ||
        count > render::shadows::MAX_FITTED + words[source + 4] - 1 ||
        stride < FACE || source + SOURCE + count * stride > words.size())
        return false;
    for (size_t face = source + SOURCE; face < source + SOURCE + count * stride; face += stride)
        if (words[face + 19] != 1)
            return false;
    return true;
}

// What a camera program holds, one bit each. All but PART_BODIES match constants.slang.
enum CameraPart : unsigned {
    // An inspection view, the light meter, a parallel camera, filtered normals, widened thin
    // features, the built-in point light, or a sun without shadow pages in a view that has them.
    PART_RARE = 1,
    PART_REFLECT = 2,    // Reflection captures and what reads them.
    PART_LAMP_PAGES = 4, // Shadows of lamps.
    PART_SPOTS = 8,      // The short loop for spots without shadows.
    PART_BOUNCE = 16,    // One bounce from the light's own map.
    PART_BODIES = 32,    // Shade behind characters. See body-shade.slang.
    PART_SUN_PAGES = 64, // Sun cascades that are nested or refined.
    PART_LAMP_LISTS = 128, // Lamp lists that need more than their tiles. See lights::detail::general.
    PART_COATS = 256,      // Clear coat and brushed grain.
    PART_EFFECTS = 512,    // Fog, ambient occlusion and the reflection box of a room.
    PART_DETAIL = 1024,    // What the resolve reads to rebuild fine detail, and the tint of widened views.
    PART_PROBES = 2048,    // The search for probes at every pixel. Without it the light points are read.
    PART_CUTAWAYS = 8192,  // Soft holes in what hides a place from the camera.
    PART_CONTACT = 16384,  // Contact shadows of the sun.
    PART_CONTACT_LAMPS = 32768, // And those of lamps.
    // Wet, snowy and dusty surfaces with Effects::weather. Outside PART_ALL: a program has it only for a frame that needs it.
    PART_WEATHER = 65536,
    // The clear air, clouds and weather in front of surfaces and in the sun. Outside PART_ALL, for games with an open sky
    // or with weather only.
    PART_AIR = 131072,
    PART_ALL = 4095 | PART_CUTAWAYS | PART_CONTACT | PART_CONTACT_LAMPS,
    // The reflection pass alone: the program ends with the surface that it records. No camera has it.
    PART_SURFACE = 4096,
    // A layer of the picture. In a browser only the programs of ScenePass::layered have it. With
    // PART_SURFACE the program ends with the layer and has no light. See PictureLayer.
    PART_LAYERS = 32768
};
// The parts of the programs that show a layer, for a frame that needs `camera`. Zero without one, and for
// the three layers of the surfaces that every program with PART_RARE has.
inline unsigned layerParts(unsigned camera, int debug) {
    if (debug <= Finish::layers)
        return 0;
    if (debug < int(PictureLayer::light))
        return (camera & (PART_COATS | PART_DETAIL | PART_CUTAWAYS | PART_WEATHER | PART_AIR)) | PART_RARE | PART_SURFACE | PART_LAYERS;
    return camera | PART_RARE | PART_LAYERS;
}
// The parts that lead to the surface of a pixel, of those a frame needs.
inline unsigned surfaceParts(unsigned camera) {
    return (camera & (PART_RARE | PART_COATS | PART_DETAIL | PART_CUTAWAYS | PART_WEATHER | PART_AIR)) | PART_REFLECT | PART_SURFACE;
}
// The parts a frame needs. A program without the others draws the same picture.
// `pages` is the shadow page table the frame reads, or null for a program without pages.
// `lamps` is lights::detail::general of the list it reads. `coats` says that a surface of the scene
// has a clear coat or grain, `fog` that the frame may have volumetric fog. `probes` says that the
// frame has probe light. Drop PART_PROBES for surfaces that the light points stand for. `weather` says that the air
// buffer holds the state of the ground, `air` that the pipeline has an open sky or weather.
inline unsigned cameraParts(const Constants& frame, const std::span<const uint32_t>* pages, bool bodies, bool lamps,
                            bool coats, bool fog, bool probes, bool weather = false, bool air = false) {
    const bool parallel = frame.vp[0].w == 0 && frame.vp[1].w == 0 && frame.vp[2].w == 0;
    const bool point = glm::any(glm::greaterThan(glm::vec3(frame.pointIntensity), glm::vec3(0)));
    const bool sun = pages && pages->size() > 4 && (*pages)[4] != 0;
    const bool rare = (frame.finishBloom.y >= Finish::shadedNormals && frame.finishBloom.y <= Finish::layers) || frame.reserved[0].y == 1 || parallel || frame.reserved[1].z > 0 ||
                      point || (pages && !sun);
    const bool reflect = frame.occlusion.y < 0 || frame.occlusion.y >= 2;
    const bool bounce = frame.bounce.x > 0 && frame.bounce.y > 0 && frame.bounce.w >= 0;
    const bool effects = fog || frame.fog.w > 0 || frame.occlusion.x > 0 || frame.probes.center.w > 0;
    // A mirrored eye reads every lamp. A receiver moved to its triangle's plane may be in another slice.
    const bool lists = lamps || frame.occlusion.y == -2 || frame.reserved[3].z > 0;
    return (rare ? PART_RARE : 0u) | (reflect ? PART_REFLECT : 0u) |
           (pages && localPages(*pages) ? PART_LAMP_PAGES : 0u) | (sun && !wholeSun(*pages) ? PART_SUN_PAGES : 0u) |
           (frame.reserved[0].x > 1 ? PART_SPOTS : 0u) | (bounce ? PART_BOUNCE : 0u) | (bodies ? PART_BODIES : 0u) |
           (lists ? PART_LAMP_LISTS : 0u) | (coats ? PART_COATS : 0u) | (effects ? PART_EFFECTS : 0u) |
           (frame.finishBloom.w >= 4 || frame.reserved[3].w != 0 ? PART_DETAIL : 0u) | (probes ? PART_PROBES : 0u) |
           (frame.cutaways[0].place.w > 0 ? PART_CUTAWAYS : 0u) | (frame.contact.z > 0 ? PART_CONTACT : 0u) |
           (frame.contact.w > 0 ? PART_CONTACT_LAMPS : 0u) | (weather ? PART_WEATHER : 0u) | (weather || air ? PART_AIR : 0u);
}

// Whether drawing the depth of solid surfaces before their colour costs less than it saves: their
// triangles go through twice, and in return no hidden pixel is shaded. The two were even at about
// one triangle a pixel on an RTX 4090 with D3D12.
// In the browser nothing tests depth before the program otherwise, so there it pays for longer.
inline bool depthPays(std::span<const unsigned> ids, std::span<const render::Draw> draws, size_t width, size_t height,
                      float perPixel = .75f) {
    size_t triangles = 0;
    for (const auto id : ids)
        triangles += draws[id].indexCount / 3;
    return float(triangles) < perPixel * float(width * height);
}

// The same choice for the reflection pass, whose short program costs less. On an RTX 4090 the depth first
// gained 0.5 ms of 11 where many surfaces with several textures overlap at one triangle a pixel, and lost
// up to 0.1 ms where they do not.
constexpr float SURFACE_PAYS = 2;

// Which draws a program with an alpha test has to draw: those with a cutoff and, while a view opens
// Effects::cutaways, those with DrawStyle::cutaway.
class Holes {
    std::span<const render::Instance> instances;
    bool cutaways;

  public:
    template <class Range>
        requires std::convertible_to<Range&&, std::span<const render::Instance>>
    Holes(Range&& all, bool open = false) : instances(std::forward<Range>(all)), cutaways(open) {}
    Holes(std::span<const render::Instance> all, const Constants& frame) : Holes(all, frame.cutaways[0].place.w > 0) {}
    [[nodiscard]] bool operator()(unsigned id) const {
        if (id >= instances.size())
            throw std::out_of_range("Invalid opaque draw ID");
        return instances[id].surface.w > 0 || (cutaways && render::detail::packedCutaway(instances[id].emissive.w));
    }
};

// Choose from the resolved instances each frame. Preserve sorted draw IDs and
// split before the backend can batch consecutive draws by material alone.
template <class States, class Emit>
void drawOpaque(std::span<const unsigned> ids, const Holes& masked,
                const States& ordinary, const std::optional<States>& cutouts, Emit&& emit,
                const std::type_identity_t<States>* integrated = nullptr,
                const std::type_identity_t<States>* uncut = nullptr) {
    if (ids.empty())
        return;
    if (!cutouts && !integrated && !uncut) {
        emit(ids, ordinary);
        return;
    }
    // Alpha testing always retains its own pipeline, including legacy pixel-frequency masks.
    // uncut holds the states for draws without a cutoff, where the backend has its own for them.
    const auto& solid = integrated ? *integrated : uncut ? *uncut : ordinary;
    const auto& coverage = cutouts ? *cutouts : ordinary;
    size_t first = 0;
    bool active = masked(ids.front());
    for (size_t i = 1; i < ids.size(); ++i) {
        const bool next = masked(ids[i]);
        if (next != active) {
            emit(ids.subspan(first, i - first), active ? coverage : solid);
            first = i;
            active = next;
        }
    }
    emit(ids.subspan(first), active ? coverage : solid);
}

// One offset-aligned uniform per resident depth layer in the current submission.
struct alignas(16) PageFrame {
    glm::mat4 matrix;
    glm::vec4 motion;
    std::byte padding[176]{};
};
static_assert(sizeof(PageFrame) == 256 && offsetof(PageFrame, motion) == 64);

// The topology stays fixed. Each backend uploads only changed vertices in the declared tail.
class SkinUpload {
    const render::Scene& scene;
    size_t count, draws;
    unsigned first, draw;
    uint64_t revision;

  public:
    // One queued copy: destination byte offset in the vertex buffer and source bytes.
    struct Range {
        size_t offset;
        std::span<const std::byte> bytes;
    };
    // Sorted, disjoint, non-adjacent copies since this device's last commit. The
    // closest ranges merge beyond MAX_RANGES; unrecorded, overwritten or invalid
    // history yields the single whole tail returned by changed().
    static constexpr size_t MAX_RANGES = 8;
    struct Ranges {
        std::array<Range, MAX_RANGES> items{};
        size_t count = 0, bytes = 0; // copies and total bytes
        // Grow geometrically, capped at the complete immutable tail. The
        // packed source contains no gaps between disjoint destination ranges.
        size_t stagingCapacity(size_t tailBytes) const {
            if (!bytes)
                return 0;
            if (bytes > tailBytes)
                throw std::invalid_argument("Vertex uploads exceed their deformation tail");
            return bytes > std::bit_floor(tailBytes) ? tailBytes : std::bit_ceil(bytes);
        }
        bool empty() const { return count == 0; }
        size_t size() const { return count; }
        const Range* begin() const { return items.data(); }
        const Range* end() const { return items.data() + count; }
    };

    explicit SkinUpload(const render::Scene& source);
    std::span<const std::byte> changed() const;
    Ranges ranges() const;
    std::span<const render::Vertex> bindPose() const;
    unsigned firstDraw() const { return draw; }
    size_t offset() const { return size_t(first) * sizeof(render::Vertex); }
    void committed() { revision = scene.deform.revision; }
    // Accept a scene that grew or moved the start of its tail. Unsent revisions stay queued.
    // Vertices the tail now covers must already be on the device.
    void rebind();
};
} // namespace engine::gpu::detail
