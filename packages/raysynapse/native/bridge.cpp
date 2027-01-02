// The renderer as the npm package calls it. The TypeScript in ../src owns the public API, checks
// its inputs and turns a C++ exception into an Error. One module instance serves one renderer.
//
// Options live here, in the structs of the engine. TypeScript reads and writes them in place with
// the layout in options.gen.hpp. A handle crosses as one double: slot + version * 2^32.

#include "options.gen.hpp"
#include "picture.hpp"
#include "scenery.hpp"
#include "skeleton.hpp"

#include <raysynapse/assets/pages.hpp>
#include <raysynapse/device/pipeline.hpp>
#include <raysynapse/device/raster-options.hpp>
#include <raysynapse/materials/environment.hpp>
#include <raysynapse/materials/sky.hpp>
#include <raysynapse/render/mesh.hpp>
#include <raysynapse/render/primitives.hpp>
#include <raysynapse/render/sky-blend.hpp>
#include <raysynapse/render/weather-sky.hpp>
#include <raysynapse/stage/stage.hpp>

#include <emscripten/bind.h>
#include <sys/stat.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <unordered_set>
#include <vector>

// Demangling the type of an exception needs 45 kB of code. ../src only searches for words in that name, which the
// mangled form also contains.
extern "C" char* __cxa_demangle(const char*, char*, std::size_t*, int* status) {
    if (status)
        *status = -2;
    return nullptr;
}

namespace {
using namespace emscripten;
using namespace raysynapse;
using package::Address;

constexpr const char* shaderFolder = "/shaders";

template <class T> std::span<const T> view(Address data, std::size_t count) {
    return {reinterpret_cast<const T*>(data), count};
}
template <class T> Address address(const T& value) { return reinterpret_cast<Address>(&value); }

template <class Handle> double pack(const Handle& handle) {
    return double(handle.slot) + double(handle.version) * 4294967296.;
}

void writeShader(const std::string& name, const std::string& text) {
    ::mkdir(shaderFolder, 0777); // Fails when the folder exists.
    if (name.starts_with("upscaling/")) ::mkdir((std::string(shaderFolder) + "/upscaling").c_str(), 0777);
    std::FILE* out = std::fopen((std::string(shaderFolder) + "/" + name).c_str(), "wb");
    const bool written = out && std::fwrite(text.data(), 1, text.size(), out) == text.size();
    if ((out && std::fclose(out) != 0) || !written)
        throw std::runtime_error("Cannot store the shader " + name);
}
std::string readString(Address text) { return *reinterpret_cast<const std::string*>(text); }
std::string readView(Address text) { return std::string(*reinterpret_cast<const std::string_view*>(text)); }
void writeString(Address text, const std::string& value) { *reinterpret_cast<std::string*>(text) = value; }
Address defaultsOf(unsigned index) { return reinterpret_cast<Address>(package::defaults(index)); }
Address optionalValue(unsigned index, Address at) { return reinterpret_cast<Address>(package::optionalValue(index, reinterpret_cast<const void*>(at))); }
Address optionalSet(unsigned index, Address at, bool present) { return reinterpret_cast<Address>(package::optionalSet(index, reinterpret_cast<void*>(at), present)); }
Address layoutTable() { return address(package::layout); }
unsigned layoutSize() { return unsigned(std::size(package::layout)); }

// Placements that changed since the last frame. src/native.ts writes this layout.
struct Move {
    double object;
    std::uint32_t teleport;
    float position[3], rotation[4], scale[3];
};
static_assert(sizeof(Move) == 56 && offsetof(Move, position) == 12 && offsetof(Move, scale) == 40);
static_assert(sizeof(render::Perspective) == 56 && offsetof(render::Perspective, orthoHeight) == 52);
struct Found {
    double object;
    std::uint32_t part;
    float distance, position[3], normal[3], uv[2];
};
static_assert(sizeof(Found) == 48);

class Renderer : public package::Scenery {
    using Option = gpu::detail::Option;

  public:
    explicit Renderer(bool gpuAnimation) : Scenery(stage, effects), stage(stage::Budget{}, gpuAnimation ? stage::Skin::gpu : stage::Skin::cpu) {}

    // Where an option struct is. The address of a light or a material changes when others arrive.
    Address root(const std::string& name) {
        if (name == "quality")
            return address(quality);
        if (name == "upscale")
            return address(upscaleEdit);
        if (name == "effects")
            return address(effects);
        if (name == "lighting")
            return address(lighting);
        if (name == "view")
            return address(input);
        if (name == "output")
            return address(output);
        if (name == "bodyShade")
            return address(shade);
        if (name == "lightGrid")
            return address(lightGrid);
        if (name == "budget")
            return address(budget);
        if (name == "camera")
            return address(input.camera);
        if (name == "draft")
            return address(draft);
        if (const auto at = sceneryRoot(name))
            return at;
        throw std::invalid_argument("No option struct is called " + name);
    }
    void useBudget() { stage.budget(budget); }
    void clearDraft(const std::string& name) { draft = {.name = name}; }

    // Pipelines. prepare() makes one from the current quality while the active one keeps drawing.
    // adopt() swaps them when preparing() is zero.
    void prepare(const std::string& canvas, unsigned width, unsigned height, bool uncompressed, bool trackMemory) {
        next.reset();
        gpu::Config config{.width = width, .height = height, .shaderDirectory = shaderFolder};
        config.canvas = canvas;
        config.trackMemory = trackMemory;
        config.forceUncompressedTextures = uncompressed;
        auto q = quality;
        q.photometric = true;
        q.environment = light ? &*light : nullptr;
        q.sky = background ? &*background : nullptr;
        q.skinning = stage.skinning();
        q.reflectionPlanes = planes;
        q.hostPictures = pictures;
        reserveScenery(q);
        next = std::make_unique<gpu::Pipeline>(stage.scene(), config, q);
        gpu::detail::resolveCascades(q);
        nextOptions = gpu::detail::rasterOptions(q);
        nextQuality.volumes = q.volumes;
        nextQuality.shaders = q.shaders;
    }
    unsigned preparing() const { return next ? next->compiling() : 0; }
    unsigned compiling() const { return active ? active->compiling() : 0; }
    bool started() const { return bool(active); }
    void cancel() { next.reset(); }
    void adopt() {
        if (!next)
            throw std::logic_error("Prepare a pipeline first");
        active = std::move(next);
        options = nextOptions;
        useScenery(nextQuality);
        for (std::size_t i = 0; i < pictures.size(); ++i) // A new pipeline starts with empty ones.
            (void)active->paint(unsigned(i), {0, 0, pictures[i].width, pictures[i].height}, painted[i]);
        lightsChanged = surfacesChanged = true;
        sentOutput = {};
        shaded = false;
    }
    void select(unsigned cascades, float distance, float reach, unsigned page, unsigned scale, unsigned history, bool reflections) {
        // A level takes what the pipeline reserved. Without Quality::temporalScale every level draws without it.
        gpu::ViewProfile views{.screenReflections = reflections && active->hasScreenReflections()};
        if (options[Option::Quality_temporalScale]) {
            views.temporalScale = gpu::TemporalScale(scale);
            views.temporalHistory = gpu::TemporalHistory(history);
        }
        active->selectViews(views);
        active->selectRaster(active->rasterProfile(), cascades, distance, page, reach);
    }
    void setSunCascades(unsigned cascades, float distance) { active->setSunCascades(cascades, distance); }
    void resetHistory() { active->reset(); }
    void setUpscale() {
        // Validate on the live pipeline before storing the request for later pipelines.
        if (active) active->setUpscale(upscaleEdit);
        if (next) next->setUpscale(upscaleEdit);
        quality.upscale = upscaleEdit;
    }

    // What the current effects and materials need that the active pipeline did not reserve.
    // Names of Quality fields with commas between them.
    std::string missing(bool reflections) {
        std::string out;
        const auto add = [&](std::string_view name) {
            name.remove_prefix(std::min(name.size(), std::string_view("Quality::").size()));
            if (("," + out + ",").find("," + std::string(name) + ",") == std::string::npos)
                out += (out.empty() ? "" : ",") + std::string(name);
        };
        auto& have = active ? options : nextOptions;
        const auto asked = gpu::detail::frameOptions(have, effects, false);
        for (const auto& [option, needed, recovery] : gpu::detail::requirements)
            if (option >= Option::Effects_center && asked.active[unsigned(option)] && reserved(needed) &&
                !have.active[unsigned(needed)] && option != Option::Effects_disableLobes)
                add(gpu::detail::optionNames[unsigned(needed)]);
        if (effects.finish.bloom > 0 && effects.finish.bloomFilter == gpu::BloomFilter::pyramid && !have[Option::Quality_bloomPyramid])
            add("Quality::bloomPyramid");
        const auto uses = [&](auto&& test) { return std::ranges::any_of(stage.scene().materials, test); };
        if (!have[Option::Quality_lobes] && uses([](const auto& m) { return m.lobes.active(); }))
            add("Quality::lobes");
        if (!have[Option::Quality_scatterBlur] && effects.scatterBlur && !effects.disableLobes && uses([](const auto& m) { return m.lobes.scatter > 0; }))
            add("Quality::scatterBlur");
        const float cutoff = effects.screenReflections.maxRoughness;
        if (reflections && !have[Option::Quality_screenReflections] && uses([&](const auto& m) {
                const bool coated = m.coat > 0 && m.lobes.coatRoughness >= 0 && m.lobes.coatRoughness < cutoff;
                return m.name != "free" && !m.unlit && (m.orm >= 0 || m.roughness < cutoff || coated);
            }))
            add("Quality::screenReflections");
        if (firesWanted())
            add("Quality::volumes");
        return out;
    }
    unsigned firesToReserve() const { return firesWanted(); }

    // The pictures that surface shaders read. What the page paints is kept for the next pipeline.
    void addPicture(unsigned width, unsigned height, bool single) {
        auto all = pictures;
        all.push_back({width, height, single ? gpu::Picture::r8 : gpu::Picture::rgba8});
        gpu::detail::checkPictures(all);
        painted.emplace_back(std::size_t(width) * height * gpu::detail::texelBytes(all.back().format));
        pictures = std::move(all);
    }
    void paint(unsigned picture, unsigned x, unsigned y, unsigned width, unsigned height, Address pixels, unsigned bytes, unsigned stride) {
        const auto given = view<std::uint8_t>(pixels, bytes);
        const std::size_t row = gpu::detail::checkPaint(pictures, picture, {x, y, width, height}, bytes, stride);
        const std::size_t texel = gpu::detail::texelBytes(pictures[picture].format), whole = pictures[picture].width;
        for (std::size_t line = 0; line < height; ++line)
            std::ranges::copy(given.subspan(line * row * texel, width * texel), painted[picture].begin() + std::ptrdiff_t(((y + line) * whole + x) * texel));
        if (active)
            (void)active->paint(picture, {x, y, width, height}, given, stride);
    }

    // Linear radiance, three floats a texel, twice as wide as high, +Y up.
    void setSky(unsigned width, unsigned height, Address pixels, float turn, bool visible) {
        const auto radiance = view<glm::vec3>(pixels, std::size_t(width) * height);
        materials::Panorama picture{.width = width, .height = height, .pixels = {radiance.begin(), radiance.end()}};
        useSky(std::move(picture), turn, visible);
    }
    // The bytes of a Radiance .hdr file.
    void setSkyFile(Address data, std::size_t bytes, const std::string& name, float turn, bool visible) {
        useSky(materials::readRadianceHdr(view<std::byte>(data, bytes), name), turn, visible);
    }
    bool drawsSky() const { return bool(background); }
    // Sun, moon and stars of Effects::openSky as they stand over a place on the earth.
    void placeSky(double latitude, double longitude, float x, float y, float z, int year, int month, int day, double hour) {
        render::placeSky(effects.openSky, {latitude, longitude, {x, y, z}}, {year, month, day, hour});
    }
    // Whether Effects::weather derives the fields that Effects::openSky leaves open, in each frame.
    void followWeather(bool on) { follows = on; }
    [[nodiscard]] render::OpenSky skyOfWeather() const { return follows ? render::weatherSky(effects.openSky, effects.weather, effects.groundWater) : effects.openSky; }
    void settleGround(double seconds, float pace) { effects.groundWater = render::weather::settle(effects.groundWater, effects.weather, seconds, {.pace = pace}); }
    // Two skies with their weather, to go from the first to the second. Each keeps the clouds that its weather needs.
    void keepSky(unsigned slot) { moods.at(slot) = {render::weatherSky(effects.openSky, effects.weather, effects.groundWater), effects.weather, effects.groundWater}; }
    void blendSky(float sky, float weather) {
        const auto& [a, b] = moods;
        effects.openSky = render::blend(a.sky, b.sky, sky);
        effects.weather = render::weather::blend(a.weather, b.weather, weather);
        effects.groundWater = {std::lerp(a.ground.wetness, b.ground.wetness, weather), std::lerp(a.ground.puddles, b.ground.puddles, weather),
                               std::lerp(a.ground.snowWater, b.ground.snowWater, weather), std::lerp(a.ground.dustCover, b.ground.dustCover, weather)};
    }
    // Conflicts between the weather and its sky, one line each.
    std::string inspectWeather() const {
        std::string lines;
        for (const auto& line : effects.openSky.enabled() ? render::weather::inspect(effects.weather, skyOfWeather()) : render::weather::inspect(effects.weather))
            lines += (lines.empty() ? "" : "\n") + line;
        return lines;
    }
    void clearSky() {
        light.reset();
        background.reset();
    }

    // `pages` is the address of the detail that a pack leaves in another file, or empty.
    double load(Address data, std::size_t bytes, const std::string& name, const std::string& pages) {
        return keep(stage.load(view<std::byte>(data, bytes), name, pages.empty() ? nullptr : assets::openPages(pages)));
    }
    double createMesh(const std::string& name, unsigned vertices, Address positions, Address normals, Address uvs,
                      Address colours, unsigned indices, Address index) {
        const auto some = [&]<class T>(Address data, T) { return data ? view<T>(data, vertices) : std::span<const T>{}; };
        const auto places = view<glm::vec3>(positions, vertices);
        const auto corners = view<std::uint32_t>(index, index ? indices : 0);
        return build(normals ? withNormals(places, view<glm::vec3>(normals, vertices), corners, some(uvs, glm::vec2()), some(colours, glm::vec4()), name)
                             : render::triangles(places, corners, some(uvs, glm::vec2()), some(colours, glm::vec4())),
                     name);
    }
    // Triangles with the page's own normals. render::triangles() refuses vertices that nothing uses and
    // triangles without an area, because it cannot work out their normals. Spheres of other libraries
    // have both at their poles.
    static render::Geometry withNormals(std::span<const glm::vec3> positions, std::span<const glm::vec3> normals, std::span<const std::uint32_t> indices,
                                   std::span<const glm::vec2> uvs, std::span<const glm::vec4> colours, const std::string& name) {
        const auto count = indices.empty() ? positions.size() : indices.size();
        render::mesh_detail::sizes(positions.size(), count);
        struct Sum {
            glm::dvec3 u{0}, v{0};
            bool used = false;
        };
        std::vector<Sum> sums(positions.size());
        for (std::size_t i = 0; i < count; i += 3) {
            std::array<std::size_t, 3> at;
            for (std::size_t k = 0; k < 3; ++k) {
                at[k] = indices.empty() ? i + k : indices[i + k];
                if (at[k] >= positions.size())
                    throw std::invalid_argument("Index " + std::to_string(i + k) + " of " + name + " asks for vertex " + std::to_string(at[k]) + ". There are " + std::to_string(positions.size()));
            }
            const glm::dvec3 p = positions[at[0]], e = glm::dvec3(positions[at[1]]) - p, f = glm::dvec3(positions[at[2]]) - p;
            const auto area = glm::cross(e, f);
            if (!(glm::dot(area, area) > 0))
                continue;
            const auto uv = [&](std::size_t k) { return uvs.empty() ? glm::dvec2(0) : glm::dvec2(uvs[at[k]]); };
            const auto s = uv(1) - uv(0), t = uv(2) - uv(0);
            const double det = s.x * t.y - s.y * t.x;
            for (const auto k : at) {
                sums[k].used = true;
                if (det != 0) {
                    sums[k].u += (e * t.y - f * s.y) / det;
                    sums[k].v += (f * s.x - e * t.x) / det;
                }
            }
        }
        render::Geometry mesh;
        mesh.vertices.reserve(positions.size());
        for (std::size_t i = 0; i < positions.size(); ++i) {
            const auto& sum = sums[i];
            const double length = glm::length(glm::dvec3(normals[i]));
            const bool given = length > 0 && std::isfinite(length);
            if (!given && sum.used)
                throw std::invalid_argument("Normal " + std::to_string(i) + " of " + name +
                                            " has no direction. It is zero or not a number, as at the tip of a cone or in a flat triangle. Give it one, such as 0, 1, 0");
            const auto n = given ? glm::dvec3(normals[i]) / length : glm::dvec3(0, 1, 0);
            auto u = sum.u - n * glm::dot(sum.u, n);
            if (!(glm::dot(u, u) > 1e-12 * glm::dot(sum.u, sum.u)))
                u = glm::cross(n, std::abs(n.x) < .8 ? glm::dvec3(1, 0, 0) : glm::dvec3(0, 1, 0));
            u = glm::normalize(u);
            mesh.vertices.push_back({positions[i], glm::vec3(n), uvs.empty() ? glm::vec2(0) : uvs[i],
                                     glm::vec4(glm::vec3(u), glm::dot(glm::cross(n, u), sum.v) < 0 ? -1.f : 1.f), colours.empty() ? glm::vec4(1) : colours[i]});
        }
        mesh.indices.assign(indices.begin(), indices.end()); // Without any, the builder counts up.
        return mesh;
    }
    // Sizes in metres. n is a count of segments, or 0 for the default.
    double createShape(const std::string& shape, const std::string& name, float a, float b, float c, unsigned n) {
        const auto count = [&](unsigned fallback) { return n ? n : fallback; };
        if (shape == "box")
            return build(render::box(a, b, c), name);
        if (shape == "plane")
            return build(render::plane(a, b, count(1), count(1)), name);
        if (shape == "sphere")
            return build(render::sphere(a, count(32), std::max(2u, count(32) / 2)), name);
        if (shape == "cylinder")
            return build(render::cylinder(a, b, c, count(32)), name);
        if (shape == "cone")
            return build(render::cone(a, b, count(32)), name);
        if (shape == "capsule")
            return build(render::capsule(a, b, count(32)), name);
        if (shape == "torus")
            return build(render::torus(a, b, count(48)), name);
        if (shape == "ring")
            return build(render::ring(a, b, count(32)), name);
        if (shape == "circle")
            return build(render::circle(a, count(32)), name);
        if (shape == "tetrahedron")
            return build(render::tetrahedron(a, n), name);
        if (shape == "octahedron")
            return build(render::octahedron(a, n), name);
        if (shape == "icosahedron")
            return build(render::icosahedron(a, n), name);
        if (shape == "dodecahedron")
            return build(render::dodecahedron(a, n), name);
        throw std::invalid_argument("No shape is called " + shape);
    }
    bool unload(double id) { return stage.unload(model(id)); }
    void reserve(double vertexBytes, unsigned draws) { stage.reserve(std::uint64_t(vertexBytes), draws); }
    val materialNames(double id) {
        auto out = val::array();
        for (const auto& m : stage.materials(model(id)))
            out.call<void>("push", m.name);
        return out;
    }
    Address materialAt(double id, unsigned index) {
        const auto all = stage.materials(model(id));
        return index < all.size() ? address(all[index]) : 0;
    }
    val clipNames(double id) {
        auto out = val::array();
        for (std::size_t i = 0; i < stage.clips(model(id)); ++i)
            out.call<void>("push", std::string(stage.clipName(model(id), int(i))));
        return out;
    }
    double duration(double id, int clip) const { return stage.duration(model(id), clip); }
    bool animated(double id) const { return stage.animated(model(id)); }
    bool shareClips(double id, double library, float scale) { return stage.shareClips(model(id), model(library), scale); }
    bool fitBodyShade(double id, unsigned most) { return stage.fitBodyShade(model(id), most); }
    val triangles(double id) const {
        std::vector<glm::vec3> corners;
        if (!stage.faces(model(id), [&](glm::vec3 a, glm::vec3 b, glm::vec3 c, std::uint32_t) { corners.insert(corners.end(), {a, b, c}); }))
            return val::null();
        return val::global("Float32Array").new_(typed_memory_view(corners.size() * 3, &corners.data()->x));
    }
    bool reshape(double id, unsigned first, unsigned count, Address positions, Address normals, Address uvs, Address colours) {
        const auto asked = model(id);
        std::vector<render::Vertex> vertices(count);
        // What the page leaves out stays as the model was made.
        const auto old = original(id);
        if (first > old.size() || count > old.size() - first)
            throw std::invalid_argument("The new vertices lie outside the " + std::to_string(old.size()) + " of the model");
        for (unsigned i = 0; i < count; ++i) {
            vertices[i] = old[first + i];
            vertices[i].position = view<glm::vec3>(positions, count)[i];
            if (normals)
                vertices[i].normal = view<glm::vec3>(normals, count)[i];
            if (uvs)
                vertices[i].uv = view<glm::vec2>(uvs, count)[i];
            if (colours)
                vertices[i].color = view<glm::vec4>(colours, count)[i];
        }
        return stage.reshape(asked, first, vertices);
    }
    bool setTexture(double id, const std::string& material, unsigned map, unsigned width, unsigned height, Address pixels) {
        return stage.retexture(model(id), material, package::picture(material, width, height, pixels, stage::Map(map)), stage::Map(map));
    }
    bool bakeThickness(double id, const std::string& material, float most, unsigned size) { return stage.bakeThickness(model(id), material, most, size); }
    bool fitCornea(double id, const std::string& material) { return stage.fitCornea(model(id), material); }
    // Six floats, or 0. clip -1 asks for the model as it was made.
    Address bounds(double id, int clip, double seconds) {
        glm::vec3 low, high;
        if (!(clip < 0 ? stage.bounds(model(id), low, high) : stage.bounds(model(id), clip, seconds, low, high)))
            return 0;
        box = {low, high};
        return address(box);
    }

    double spawn(double id) {
        const auto made = stage.spawn(model(id));
        owner = made.owner;
        return pack(made);
    }
    bool remove(double id) { return stage.remove(object(id)); }
    bool alive(double id) const { return stage.alive(object(id)); }
    bool loaded(double id) const { return stage.loaded(model(id)); }
    Address moves(unsigned count) {
        moved.resize(std::max<std::size_t>(moved.size(), count));
        return reinterpret_cast<Address>(moved.data());
    }
    void applyMoves(unsigned count) {
        for (const auto& m : std::span(moved).first(count)) {
            const glm::quat turn(m.rotation[3], m.rotation[0], m.rotation[1], m.rotation[2]);
            auto at = glm::mat4(glm::mat3_cast(turn));
            for (int i = 0; i < 3; ++i)
                at[i] *= m.scale[i];
            at[3] = glm::vec4(m.position[0], m.position[1], m.position[2], 1);
            (void)stage.move(object(m.object), at, m.teleport ? stage::Motion::teleport : stage::Motion::continuous);
        }
    }
    bool tint(double id, float r, float g, float b) { return stage.tint(object(id), {r, g, b}); }
    bool glow(double id, float r, float g, float b) { return stage.glow(object(id), {r, g, b}); }
    bool layers(double id, unsigned mask) { return stage.layers(object(id), mask); }
    bool outline(double id, unsigned number) { return stage.outline(object(id), number); }
    bool cutaway(double id, bool opens) { return stage.cutaway(object(id), opens); }
    bool weathers(double id, bool takes) { return stage.weathers(object(id), takes); }
    bool opacity(double id, float value) { return stage.opacity(object(id), value); }
    bool parameters(double id, bool own, float x, float y, float z, float w) {
        return stage.parameters(object(id), own ? std::optional(glm::vec4(x, y, z, w)) : std::nullopt);
    }
    void pickable(double id, bool on) {
        if (on)
            unpicked.erase(id);
        else
            unpicked.insert(id);
    }
    bool show(double id, bool visible) { return stage.show(object(id), visible); }
    bool showPart(double id, unsigned part, bool visible) { return stage.show(object(id), part, visible); }
    bool play(double id, int clip, bool loop, float fade) { return stage.play(object(id), clip, loop, fade); }
    bool seek(double id, double seconds) {
        auto* player = stage.player(object(id));
        return player && player->seek(seconds);
    }
    int clip(double id) {
        const auto* player = stage.player(object(id));
        return player ? player->clip() : -1;
    }
    double clipTime(double id) {
        const auto* player = stage.player(object(id));
        return player ? player->time() : 0;
    }
    bool clipFinished(double id) {
        const auto* player = stage.player(object(id));
        return player && player->finished();
    }
    // Joints and clips for the other modules, and the poses that they send back.
    val jointNames(double id) {
        auto out = val::array();
        if (const auto* rig = stage.rig(model(id)))
            for (const auto& bone : rig->bones)
                out.call<void>("push", bone.name);
        return out;
    }
    val skeleton(double id) {
        const auto* rig = stage.rig(model(id));
        if (!rig)
            return val::null();
        const auto bytes = package::writeSkeleton(*rig, stage.limbs(model(id)));
        return val::global("Uint8Array").new_(typed_memory_view(bytes.size(), reinterpret_cast<const unsigned char*>(bytes.data())));
    }
    bool pose(double id, Address joints, unsigned count, Address weights, unsigned morphs) {
        auto* player = stage.player(object(id));
        return player && player->drive(view<animation::Transform>(joints, count), view<float>(weights, morphs));
    }
    // A column for each axis and then the place, in the space of the model. 0 without such a joint.
    Address joint(double id, unsigned index) {
        const auto* player = stage.player(object(id));
        if (!player || index >= player->joints().size())
            return 0;
        jointAt = player->joints()[index];
        return address(jointAt);
    }

    // Shapes and words over the scene. The numbers of a call lie in one list: the style first and then the shape.
    Address debugAt(unsigned count) {
        debugNumbers.resize(std::max<std::size_t>(debugNumbers.size(), count));
        return reinterpret_cast<Address>(debugNumbers.data());
    }
    void debugShape(unsigned kind, unsigned count, unsigned channel) { // In the order of `kinds` in ../src/debug.ts.
        static_assert(sizeof(glm::vec3) == 12);
        const auto* n = debugNumbers.data() + 9;
        const auto style = debugStyle(channel);
        const auto at = [&](unsigned i) { return glm::vec3(n[i], n[i + 1], n[i + 2]); };
        const std::span points(reinterpret_cast<const glm::vec3*>(n + 1), (count - 1) / 3);
        const auto place = [&](unsigned i) {
            auto out = glm::mat4(glm::mat3_cast(glm::quat(n[i + 6], n[i + 3], n[i + 4], n[i + 5])));
            for (int k = 0; k < 3; ++k)
                out[k] *= n[i + 7 + unsigned(k)];
            out[3] = glm::vec4(at(i), 1);
            return out;
        };
        effects.debugDraw = &debug;
        switch (kind) {
        case 0: debug.line(at(0), at(3), style); break;
        case 1: debug.lines(points, n[0] != 0, style); break;
        case 2: debug.arrow(at(0), at(3), style, n[6]); break;
        case 3: debug.ray(at(0), at(3), n[6] != 0 ? std::optional(at(7)) : std::nullopt, at(10), style); break;
        case 4: debug.cross(at(0), n[3], style); break;
        case 5: debug.axes(place(0), n[10], style); break;
        case 6: debug.grid(at(0), at(3), n[6], unsigned(n[7]), style); break;
        case 7: debug.polygon(points, style); break;
        case 8: debug.box(at(0), at(3), place(6), style); break;
        case 9: debug.frustum({at(0), at(3), n[6], n[7], n[8], n[9], at(10), n[13]}, n[14], style); break;
        case 10: debug.arc(at(0), at(3), at(6), n[9], n[10], style); break;
        case 11: debug.circle(at(0), at(3), n[6], style); break;
        case 12: debug.plane(at(0), at(3), n[6], style); break;
        case 13: debug.sphere(at(0), n[3], style); break;
        case 14: debug.capsule(at(0), at(3), n[6], style); break;
        case 15: debug.cylinder(at(0), at(3), n[6], style, n[7]); break;
        case 16: debug.screenLine(at(0), at(3), style); break;
        case 17: debug.screenBox(at(0), at(3), style); break;
        default: throw std::invalid_argument("No debug shape has this number");
        }
    }
    void debugMesh(Address points, unsigned count, Address indices, unsigned corners, unsigned channel) {
        const auto* n = debugNumbers.data() + 9;
        auto world = glm::mat4(glm::mat3_cast(glm::quat(n[6], n[3], n[4], n[5])));
        for (int k = 0; k < 3; ++k)
            world[k] *= n[7 + k];
        world[3] = glm::vec4(n[0], n[1], n[2], 1);
        debug.mesh(view<glm::vec3>(points, count), view<std::uint32_t>(indices, corners), world, debugStyle(channel));
        effects.debugDraw = &debug;
    }
    void debugText(const std::string& words, bool screen, unsigned channel) {
        const auto* n = debugNumbers.data() + 9;
        const auto style = debugStyle(channel);
        if (screen)
            debug.screenText({n[0], n[1]}, words, style, n[3]);
        else
            debug.text({n[0], n[1], n[2]}, words, style, n[3]);
        effects.debugDraw = &debug;
    }
    void debugPut(Address records, unsigned count, unsigned channel) {
        debug.put(view<render::DebugRecord>(records, count), {}, {.channel = channel});
        effects.debugDraw = &debug;
    }
    void debugFrame(float seconds) { debug.frame(seconds); }
    void debugStep(bool begins) {
        debugStepping.reset();
        if (begins)
            debugStepping.emplace(debug.step());
    }
    void debugSet(bool on, bool frozen) { debug.enable(on), debug.freeze(frozen); }
    void debugClear() { debug.clear(); }
    unsigned debugChannel(const std::string& name) { return debug.channel(name); }
    bool debugShow(unsigned channel, bool shown) { return debug.show(channel, shown); }

    float detail() const { return stage.detail(); }
    void setDetail(float pixels) { stage.detail(pixels); }

    Address lightsAt(unsigned count) {
        lights.resize(count);
        lightsChanged = true;
        return reinterpret_cast<Address>(lights.data());
    }
    void changeLights() { lightsChanged = true; }
    void setShadeDistance(float metres) { shadeDistance = metres; }
    Address surfacesAt(unsigned count) {
        surfaces.assign(count, {});
        surfacesChanged = true;
        return reinterpret_cast<Address>(surfaces.data());
    }
    Address planesAt(unsigned count) {
        planes.assign(count, {});
        return reinterpret_cast<Address>(planes.data());
    }

    // Advance every animation. Returns an empty text, or the problem of the first copy that could not be posed.
    std::string advance(float seconds) {
        input.time += seconds;
        passed += seconds; // Until a frame is drawn. The commands of the package leave some out.
        return std::string(stage.update(seconds).message());
    }
    void draw(unsigned width, unsigned height, bool cut, double shot) {
        auto& p = *active;
        p.resize(width, height);
        input.width = width;
        input.height = height;
        input.cut = cut;
        input.shot = std::uint64_t(shot);
        if (lightsChanged || !(sentGrid == lightGrid)) {
            p.setLights(lights, lightGrid);
            sentGrid = lightGrid;
            lightsChanged = false;
        }
        if (surfacesChanged && options[Option::Quality_indirectSurfaces]) {
            p.setIndirectSurfaces(surfaces);
            surfacesChanged = false;
        }
        if (output.hdr != sentOutput.hdr || output.paperWhite != sentOutput.paperWhite || output.peak != sentOutput.peak) {
            p.setOutput(output);
            sentOutput = output;
        }
        if (shadeDistance > 0)
            p.setBodyShade(stage.bodyShade(input.camera.eye, shadeDistance), shade);
        else if (shaded)
            p.setBodyShade({});
        shaded = shadeDistance > 0;
        // A pipeline in preparation took the scene when it was made. Send it every later edit too.
        struct Both {
            gpu::Pipeline& shown;
            gpu::Pipeline* waiting;
            gpu::SceneStorage edit(const render::SceneEdit& change) {
                if (waiting)
                    (void)waiting->edit(change);
                return shown.edit(change);
            }
            render::CompressionSupport compressionSupport() const { return shown.compressionSupport(); }
            render::Texture prepareTexture(const render::Texture& image) const { return shown.prepareTexture(image); }
            bool editable() const { return shown.editable(); }
            gpu::DeviceLimits limits() const { return shown.limits(); }
        } both{p, next.get()};
        updateScenery(input.camera, height);
        (void)stage.sync(both);
        drawScenery(p, passed, lights.size());
        auto fx = possible();
        // Automatic exposure adapts with the time of the game, unless the game gives another.
        if (fx.exposure.seconds == 0)
            fx.exposure.seconds = passed;
        passed = 0;
        p.draw(input, lighting, fx, stage.policy());
    }

    Address pick(float u, float v) {
        const auto ray = input.camera.ray(u, v);
        return ray ? raycast(*ray) : 0;
    }
    Address cast(float x, float y, float z, float dx, float dy, float dz, float reach) {
        return raycast({{x, y, z}, {dx, dy, dz}, reach});
    }
    // u, v and depth, then 1 inside the image or 0. No address when the point is behind the camera.
    Address project(float x, float y, float z) {
        const auto at = input.camera.project({x, y, z});
        if (!at)
            return 0;
        placed = {at->uv.x, at->uv.y, at->depth, at->inside ? 1.f : 0.f};
        return address(placed);
    }

    // The newest results, copied out. The structs are listed as states in bindings.mjs.
    Address state(const std::string& name) {
        const auto put = [](auto& slot, auto value) {
            slot = std::move(value);
            return address(slot);
        };
        if (name == "stage")
            return put(states.stage, stage.stats());
        if (name == "images")
            return put(states.images, stage.images());
        if (name == "upscale")
            return active ? put(states.upscale, active->upscaleState()) : next ? put(states.upscale, next->upscaleState()) : 0;
        if (!active)
            return 0;
        if (name == "lights")
            return put(states.lights, active->lightStats());
        if (name == "shadows")
            return put(states.shadows, active->shadowStats());
        if (name == "bodyShade")
            return put(states.shade, active->bodyShadeStats());
        if (name == "temporal")
            return put(states.temporal, active->temporalState());
        if (name == "reflections")
            return put(states.reflections, active->reflectionState());
        if (name == "outlines")
            return put(states.outlines, active->outlineState());
        if (name == "geometry")
            return put(states.geometry, active->virtualGeometry());
        if (name == "culling")
            return put(states.culling, active->occlusionCulling());
        if (name == "lightPoints")
            return put(states.points, active->lightPoints());
        if (name == "output")
            return put(states.output, active->output());
        if (name == "storage")
            return put(states.storage, active->rasterStorage());
        if (name == "textures")
            return put(states.textures, active->textureStats());
        if (name == "programs")
            return put(states.programs, active->programState());
        if (name == "openSky")
            return put(states.sky, active->openSkyState());
        if (name == "weather")
            return put(states.weather, active->weatherState());
        if (name == "volumes")
            return put(states.volumes, active->volumeState());
        if (name == "debug")
            return put(states.debug, active->debugDrawStats());
        if (name == "exposure") {
            const auto reading = active->exposure();
            return reading ? put(states.exposure, *reading) : 0;
        }
        throw std::invalid_argument("No state is called " + name);
    }
    std::string memory() const { return active ? active->memory().json() : ""; }
    std::string diffuseTechnique() const {
        constexpr const char* names[]{"off", "surface", "rayTraced", "probes", "hardwareProbes"};
        return active ? names[unsigned(active->diffuseLight())] : "off";
    }
    std::string scatterMode() const {
        constexpr const char* names[]{"none", "edge", "blur"};
        return active ? names[unsigned(active->scatterMode())] : "none";
    }
    std::string focusBlur() const {
        constexpr const char* names[]{"none", "compact", "layered"};
        return active ? names[unsigned(active->focusBlur())] : "none";
    }
    bool diffuseLimited() const { return active && active->diffuseLimited(); }
    double diffuseBytes() const { return active ? double(active->diffuseBytes()) : 0; }
    bool occlusionTraced() const { return active && active->occlusionTraced(); }
    bool contactShadows() const { return active && active->contactShadows(); }
    unsigned contactLamps() const { return active ? active->contactLamps() : 0; }
    bool coatMapsLimited() const { return active && active->coatMapsLimited(); }

  private:
    // Chosen when a pipeline is made. The rest can change every frame.
    static constexpr bool reserved(Option option) { return option < Option::Effects_center; }
    stage::Model model(double id) const { return {std::uint32_t(std::fmod(id, 4294967296.)), std::uint32_t(id / 4294967296.), owner}; }
    stage::Object object(double id) const { return {std::uint32_t(std::fmod(id, 4294967296.)), std::uint32_t(id / 4294967296.), owner}; }
    render::DebugStyle debugStyle(unsigned channel) const {
        const auto* n = debugNumbers.data();
        return {.color = {n[0], n[1], n[2], n[3]}, .width = n[4], .fill = n[5], .depth = render::DebugDepth(n[6]), .seconds = n[7], .channel = channel};
    }
    void useSky(materials::Panorama&& picture, float turn, bool visible) {
        if (turn != 0)
            materials::turnPanorama(picture, turn);
        std::optional<materials::SkyPicture> seen;
        if (visible)
            seen = materials::makeSkyPicture(picture);
        // Diffuse light needs no fine detail. Averaging keeps its energy and saves seconds on a large picture.
        while (picture.width > 1024 && picture.width % 4 == 0 && picture.height % 2 == 0) {
            const auto w = picture.width / 2, h = picture.height / 2;
            for (unsigned y = 0; y < h; ++y)
                for (unsigned x = 0; x < w; ++x) {
                    const auto* row = &picture.pixels[std::size_t(y) * 2 * picture.width + x * 2];
                    picture.pixels[std::size_t(y) * w + x] = (row[0] + row[1] + row[picture.width] + row[picture.width + 1]) / 4.f;
                }
            picture.width = w;
            picture.height = h;
            picture.pixels.resize(std::size_t(w) * h);
        }
        const bool small = picture.width <= 128; // A gradient or a few colours.
        auto baked = materials::bakeEnvironment(picture.width, picture.height, picture.pixels, small ? 32 : 128, small ? 64 : 128);
        light = std::move(baked);
        background = std::move(seen);
    }
    double keep(stage::Model made) {
        owner = made.owner;
        return pack(made);
    }
    double build(render::Geometry&& mesh, const std::string& name) {
        render::MeshBuilder builder;
        const auto finish = builder.material(draft);
        shapes.push_back({});
        auto rest = mesh.vertices;
        builder.mesh(std::move(mesh), finish, glm::mat4(1), {}, name);
        const auto id = keep(stage.load(builder.finish(), name));
        shapes.back() = {id, std::move(rest)};
        return id;
    }
    std::span<const render::Vertex> original(double id) const {
        for (const auto& [owned, vertices] : shapes)
            if (owned == id)
                return vertices;
        throw std::invalid_argument("Only a mesh made with createMesh or createShape takes new vertices");
    }
    Address raycast(const render::Ray& ray) {
        std::erase_if(unpicked, [&](double id) { return !stage.alive(object(id)); });
        const auto hit = stage.pick(ray, [&](stage::Object one) { return unpicked.empty() || !unpicked.contains(pack(one)); });
        if (!hit)
            return 0;
        found = {pack(hit->object), hit->part, hit->distance, {hit->position.x, hit->position.y, hit->position.z},
                 {hit->normal.x, hit->normal.y, hit->normal.z}, {hit->uv.x, hit->uv.y}};
        return address(found);
    }
    // The effects without what waits for a pipeline in preparation. missing() names those.
    gpu::Effects possible() const {
        auto fx = effects;
        fx.openSky = skyOfWeather();
        const auto asked = gpu::detail::frameOptions(options, effects, false);
        const auto waits = [&](Option option) {
            return asked.active[unsigned(option)] && std::ranges::any_of(gpu::detail::requirements, [&](const auto& rule) {
                return rule.option == option && reserved(rule.needed) && !options.active[unsigned(rule.needed)];
            });
        };
        static const gpu::Effects off{};
#define PACKAGE_RESET_Quality(field)
#define PACKAGE_RESET_Pipeline(field)
#define PACKAGE_RESET_Effects(field) \
    if (waits(Option::Effects_##field)) \
        fx.field = off.field;
#define RS_OPTION(owner, field, value, use) PACKAGE_RESET_##owner(field)
#define RS_CONFLICT(a, b)
#include <raysynapse/device/raster-options.def>
#undef RS_OPTION
#undef RS_CONFLICT
#undef PACKAGE_RESET_Effects
#undef PACKAGE_RESET_Pipeline
#undef PACKAGE_RESET_Quality
        if (fx.finish.bloomFilter == gpu::BloomFilter::pyramid && !options.active[unsigned(Option::Quality_bloomPyramid)]) {
            fx.finish.bloomFilter = gpu::BloomFilter::local;
            fx.finish.bloom = 0;
        }
        return fx;
    }

    // The pipelines at the end reference the scene, the sky and the skeletons, so they are declared last and
    // destroyed first.
    stage::Stage stage;
    std::optional<materials::Environment> light;
    std::optional<materials::SkyPicture> background;
    gpu::Quality quality;
    gpu::Upscale upscaleEdit;
    gpu::Effects effects;
    gpu::Lighting lighting;
    render::ViewInput input{.camera = {{0, 0, 5}, {0, 0, -1}, .8f, 1, .05f, 1000}, .width = 1, .height = 1, .sampling = render::Sampling::temporal};
    gpu::Output output, sentOutput;
    render::shade::Options shade;
    render::lights::Options lightGrid, sentGrid;
    stage::Budget budget;
    std::vector<render::lights::Light> lights;
    std::vector<gpu::IndirectSurface> surfaces;
    std::vector<gpu::ReflectionPlane> planes;
    std::vector<std::pair<double, std::vector<render::Vertex>>> shapes;
    std::vector<Move> moved;
    std::unordered_set<double> unpicked; // Copies that picking ignores.
    Found found{};
    glm::vec4 placed{};
    std::array<glm::vec3, 2> box{};
    glm::mat4 jointAt{1};
    std::vector<float> debugNumbers = std::vector<float>(64);
    render::DebugDraw debug;
    std::optional<render::DebugDraw::Step> debugStepping;
    bool lightsChanged = false, surfacesChanged = false, shaded = false, follows = false;
    float shadeDistance = 0;
    struct Mood {
        render::OpenSky sky;
        render::Weather weather;
        render::GroundWater ground;
    };
    std::array<Mood, 2> moods;
    struct {
        stage::Stats stage;
        stage::ImageState images;
        render::lights::Stats lights;
        render::shadows::Stats shadows;
        render::shade::Stats shade;
        gpu::TemporalState temporal;
        gpu::UpscaleState upscale;
        gpu::ReflectionState reflections;
        gpu::LightPointState points;
        gpu::OutlineState outlines;
        gpu::GeometryState geometry;
        gpu::CullingState culling;
        gpu::OutputState output;
        gpu::ExposureReading exposure;
        gpu::RasterStorage storage;
        gpu::TextureStats textures;
        render::DebugDrawStats debug;
        gpu::VolumeState volumes;
        gpu::OpenSkyState sky;
        gpu::WeatherState weather;
        gpu::ProgramState programs;
    } states;
    gpu::detail::RasterOptions options, nextOptions;
    gpu::Quality nextQuality;
    std::vector<gpu::HostPicture> pictures;
    std::vector<std::vector<std::uint8_t>> painted;
    float passed = 0; // Seconds since the last frame.
    std::unique_ptr<gpu::Pipeline> active, next;
};
} // namespace

EMSCRIPTEN_BINDINGS(raysynapse) {
    function("writeShader", &writeShader);
    function("readString", &readString);
    function("readView", &readView);
    function("writeString", &writeString);
    function("defaultsOf", &defaultsOf);
    function("optionalValue", &optionalValue);
    function("optionalSet", &optionalSet);
    function("layoutTable", &layoutTable);
    function("layoutSize", &layoutSize);
#define METHOD(name) .function(#name, &Renderer::name)
    // Embind files a method under the class that declares it, so the base is a class too.
    class_<package::Cameras>("Cameras")
        METHOD(makeOrbit) METHOD(orbitAt) METHOD(bodiesAt) METHOD(updateOrbit) METHOD(makeFilm) METHOD(filmShot) METHOD(filmKeys) METHOD(finishFilm)
        METHOD(filmTime) METHOD(filmShown) METHOD(filmPlays) METHOD(playFilm) METHOD(stopFilm) METHOD(updateFilm) METHOD(filmPassed) METHOD(filmState)
        METHOD(makeRail) METHOD(railLength) METHOD(railAt) METHOD(railNearest) METHOD(lookAt) METHOD(withinPlace)
        METHOD(nameCamera) METHOD(offerCamera) METHOD(ignoreWalls) METHOD(setWalls) METHOD(stepCameras) METHOD(shakeCamera) METHOD(cutCameras)
        METHOD(shownCamera) METHOD(cameraLives) METHOD(cameraProgress) METHOD(cameraChange) METHOD(cameraPulled) METHOD(cameraDistance) METHOD(whyCamera);
    class_<package::Living, base<package::Cameras>>("Living")
        METHOD(faceNames) METHOD(faceSet) METHOD(faceClear) METHOD(faceAmount) METHOD(faceHas) METHOD(faceLook) METHOD(faceAhead) METHOD(faceLooks) METHOD(faceBlink) METHOD(faceMouth) METHOD(faceSpeak) METHOD(faceBlinking) METHOD(faceGaze) METHOD(faceSpeech) METHOD(setFaceSpeech)
        METHOD(draftFace) METHOD(faceExpression) METHOD(faceKeys) METHOD(faceKey) METHOD(faceJoint) METHOD(useFace) METHOD(swingAt) METHOD(swing) METHOD(swingWind) METHOD(setSwingWind) METHOD(swingAir) METHOD(setSwingAir) METHOD(swingRest);
    class_<package::Scenery, base<package::Living>>("Scenery")
        METHOD(makeFire) METHOD(fireAt) METHOD(firePart) METHOD(firePattern) METHOD(fireLamps) METHOD(removeFire) METHOD(checkFire)
        METHOD(addShader) METHOD(clearLayers) METHOD(addLayer) METHOD(layerMap) METHOD(wantLayers) METHOD(layersReady) METHOD(makeGround) METHOD(groundModel) METHOD(groundObject) METHOD(editGround) METHOD(paintGround)
        METHOD(groundHeight) METHOD(groundRay) METHOD(groundCost) METHOD(groundHeights) METHOD(removeGround)
        METHOD(readLevel) METHOD(buildLevel) METHOD(levelNodes) METHOD(levelShots) METHOD(levelLights) METHOD(levelLightCount) METHOD(levelSun) METHOD(levelCamera) METHOD(levelKeys) METHOD(clearLevel) METHOD(removeLevel);
    class_<Renderer, base<package::Scenery>>("Renderer")
        .constructor<bool>()
        METHOD(root) METHOD(useBudget) METHOD(clearDraft)
        METHOD(prepare) METHOD(preparing) METHOD(compiling) METHOD(started) METHOD(cancel) METHOD(adopt) METHOD(select)
        METHOD(setSunCascades) METHOD(resetHistory) METHOD(setUpscale) METHOD(missing) METHOD(firesToReserve) METHOD(setSky) METHOD(setSkyFile) METHOD(clearSky) METHOD(drawsSky)
        METHOD(addPicture) METHOD(paint)
        METHOD(placeSky) METHOD(followWeather) METHOD(settleGround) METHOD(inspectWeather) METHOD(keepSky) METHOD(blendSky)
        METHOD(load) METHOD(createMesh) METHOD(createShape) METHOD(unload) METHOD(reserve) METHOD(materialNames) METHOD(materialAt)
        METHOD(clipNames) METHOD(duration) METHOD(animated) METHOD(shareClips) METHOD(fitBodyShade) METHOD(triangles) METHOD(reshape) METHOD(setTexture) METHOD(bakeThickness) METHOD(fitCornea) METHOD(bounds)
        METHOD(spawn) METHOD(remove) METHOD(alive) METHOD(loaded) METHOD(moves) METHOD(applyMoves) METHOD(tint) METHOD(glow) METHOD(layers) METHOD(outline) METHOD(cutaway) METHOD(weathers) METHOD(opacity) METHOD(parameters) METHOD(pickable)
        METHOD(jointNames) METHOD(skeleton) METHOD(pose) METHOD(joint)
        METHOD(debugAt) METHOD(debugShape) METHOD(debugMesh) METHOD(debugText) METHOD(debugPut) METHOD(debugFrame) METHOD(debugStep) METHOD(debugSet) METHOD(debugClear) METHOD(debugChannel) METHOD(debugShow)
        METHOD(show) METHOD(showPart) METHOD(play) METHOD(seek) METHOD(clip) METHOD(clipTime) METHOD(clipFinished) METHOD(detail) METHOD(setDetail)
        METHOD(lightsAt) METHOD(changeLights) METHOD(setShadeDistance) METHOD(surfacesAt) METHOD(planesAt)
        METHOD(advance) METHOD(draw) METHOD(pick) METHOD(cast) METHOD(project)
        METHOD(state) METHOD(memory) METHOD(diffuseTechnique) METHOD(scatterMode) METHOD(focusBlur) METHOD(diffuseLimited) METHOD(diffuseBytes) METHOD(occlusionTraced) METHOD(contactShadows) METHOD(contactLamps) METHOD(coatMapsLimited);
#undef METHOD
}
