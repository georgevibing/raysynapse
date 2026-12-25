#pragma once
// Read a level that engine/animation/level.mjs compiled from a glTF scene, and put it on a
// Stage: one load for each model, a copy for every placement, a light list for
// Pipeline::setLights, the sun and the named cameras. The host decides what a node's custom
// properties mean, for example where the player starts. See docs/levels.md.
//
// Nothing here reads files or keeps a device. readLevel takes bytes the host read. Level::build
// adds the level to a stage, a few models at a time if the host wants, and Level::clear takes
// it away again. The rest of the stage is never touched.

#include "stage.hpp"
#include "../render/camera-shots.hpp"
#include "../render/camera.hpp"
#include "../render/lights.hpp"
#include "../render/mips.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <limits>
#include <memory>
#include <numbers>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace engine::stage {

// The level file format. engine/animation/level.mjs writes it and describes every field.
inline constexpr std::string_view kLevelMagic = "LEVEL001";
inline constexpr std::uint32_t kLevelVersion = 1;
namespace LevelFeature {
inline constexpr std::uint32_t sharedTextures = 1u << 0; // The level holds the textures of its models, each once.
inline constexpr std::uint32_t knownMask = sharedTextures;
}
namespace LevelExtensionFlag {
inline constexpr std::uint32_t required = 1u << 0, knownMask = 1u << 0;
}
// What a level may hold. A larger value is refused as damage before anything is allocated.
struct LevelLimits {
    static constexpr std::uint32_t name = 256, text = 4096, toolRevision = 128, models = 4096,
                                   packBytes = 1u << 30, textures = 65536, textureBytes = 512u << 20,
                                   modelTextures = 4096, lights = 65536, cameras = 4096, nodes = 1u << 20,
                                   properties = 256, numbers = 16, localLights = render::lights::MAX_LIGHTS,
                                   extensions = 64, extensionBytes = 64u << 20, shots = 4096, shotKeys = 1u << 20;
};

// A custom property of a node. Blender writes them as glTF extras. A group is kept with dotted
// names, so {"collider": {"shape": "box"}} becomes the key "collider.shape".
struct LevelProperty {
    enum class Type : std::uint32_t { flag, number, text, numbers };
    std::string key;
    Type type = Type::flag;
    bool flag = false;
    double number = 0;
    std::string text;
    std::vector<double> numbers; // One to sixteen.
};

// A light as KHR_lights_punctual defines it. Directional intensity is lux. Point and spot
// intensity is candela. range 0 means no cut. Cone half-angles are radians from the axis.
struct LevelLight {
    enum class Type : std::uint32_t { directional, point, spot };
    std::string name;
    Type type = Type::point;
    glm::vec3 colour{1};
    float intensity = 1, range = 0, inner = 0, outer = 0;
};

// A glTF camera. yfov is radians. aspect 0 means the window's. zfar 0 means none.
// xmag and ymag are the half width and half height of an orthographic view in metres.
struct LevelCamera {
    enum class Type : std::uint32_t { perspective, orthographic };
    std::string name;
    Type type = Type::perspective;
    float yfov = 0, aspect = 0, znear = 0, zfar = 0, xmag = 0, ymag = 0;
};

// One node of the scene, parents before children. world already includes every parent.
// model, light and camera are indices into LevelFile's lists, or -1.
struct LevelNode {
    std::string name;
    std::int32_t parent = -1;
    glm::mat4 local{1}, world{1};
    std::int32_t model = -1, light = -1, camera = -1;
    std::vector<LevelProperty> properties;

    [[nodiscard]] const LevelProperty* property(std::string_view key) const noexcept {
        for (const auto& p : properties)
            if (p.key == key)
                return &p;
        return nullptr;
    }
    // True when the property is text equal to value, for example property("spawn", "player").
    [[nodiscard]] bool is(std::string_view key, std::string_view value) const noexcept {
        const auto* p = property(key);
        return p && p->type == LevelProperty::Type::text && p->text == value;
    }
    // A transform with a negative determinant. The stage draws such a copy as a mirror image.
    [[nodiscard]] bool mirrored() const noexcept { return glm::determinant(glm::mat3(world)) < 0; }
    [[nodiscard]] glm::vec3 position() const noexcept { return glm::vec3(world[3]); }
};

struct LevelModel {
    std::string name;
    std::vector<std::byte> pack; // A SCENE002 pack. Load it with LevelFile::scene, which adds the textures.
    std::vector<std::uint32_t> textures; // In LevelFile::textures, one for each texture of the pack, or empty.
};

struct LevelInfo {
    std::string magic, toolRevision;
    std::uint32_t version = 0, requiredFeatures = 0, headerFlags = 0, skippedOptionalExtensions = 0;
};

// A camera that moves in the scene, as a shot of a film. engine/animation/shots.mjs makes it.
struct LevelShot {
    std::string name;       // Of the camera's node.
    std::uint32_t node = 0; // That node.
    std::vector<camera::Key> keys;
    float seconds = 0, handheld = 0, frame = 0; // As in camera::Shot.

    [[nodiscard]] camera::Shot shot() const { return {.keys = keys, .seconds = seconds, .handheld = handheld, .frame = frame}; }
};

struct LevelFile {
    std::string name;
    std::vector<LevelModel> models;
    std::vector<render::Texture> textures; // Each once, whatever number of models use it.
    std::vector<LevelLight> lights;
    std::vector<LevelCamera> cameras;
    std::vector<LevelNode> nodes;
    std::vector<LevelShot> shots; // In the order they begin on the timeline.
    LevelInfo info;
    std::shared_ptr<render::clusters::Source> pages; // What readLevel was given, for models that stream.

    // One model as a mesh for Stage::load, with its textures. Throws std::runtime_error for a damaged pack.
    [[nodiscard]] render::Scene scene(std::size_t model) const {
        const auto& source = models.at(model);
        auto out = assets::loadScene(source.pack, {.sourceName = source.name, .pages = pages});
        if (source.textures.empty())
            return out;
        if (out.textures.size() != source.textures.size())
            throw std::runtime_error("The model " + source.name + " names " + std::to_string(source.textures.size()) +
                                     " textures and its pack has " + std::to_string(out.textures.size()) +
                                     ". Import the level again from its .glb");
        for (std::size_t i = 0; i < out.textures.size(); ++i)
            out.textures[i] = textures.at(source.textures[i]);
        return out;
    }

    // The first node with this name, or null.
    [[nodiscard]] const LevelNode* node(std::string_view nodeName) const noexcept {
        for (const auto& n : nodes)
            if (n.name == nodeName)
                return &n;
        return nullptr;
    }
};

namespace level_detail {
inline std::string label(std::string_view source) { return source.empty() ? std::string("level") : std::string(source); }
inline constexpr std::string_view rebuild =
    "Import the level again from its .glb: node engine/animation/level.mjs <level.glb> <out.level>, or ./dev build in a game";

class Reader {
    std::span<const std::byte> bytes;
    std::size_t at = 0;
    std::string source;

  public:
    Reader(std::span<const std::byte> data, std::string_view name) : bytes(data), source(label(name)) {}
    [[noreturn]] void fail(const std::string& what) const {
        throw std::runtime_error(source + ": " + what + ". " + std::string(rebuild));
    }
    void need(std::uint64_t count) const {
        if (count > bytes.size() - at)
            fail("the level file is truncated");
    }
    template <class T> T scalar() {
        need(sizeof(T));
        T value;
        std::memcpy(&value, bytes.data() + at, sizeof(T));
        at += sizeof(T);
        return value;
    }
    std::uint32_t count(std::uint32_t limit, const char* what) {
        const auto n = scalar<std::uint32_t>();
        if (n > limit)
            fail(std::string(what) + " count " + std::to_string(n) + " is over " + std::to_string(limit));
        return n;
    }
    std::string string(std::uint32_t limit, const char* what) {
        const auto n = count(limit, what);
        need(n);
        std::string text(reinterpret_cast<const char*>(bytes.data() + at), n);
        at += n;
        if (text.find('\0') != text.npos)
            fail(std::string(what) + " holds a NUL");
        return text;
    }
    void read(void* to, std::uint32_t n) {
        need(n);
        if (n)
            std::memcpy(to, bytes.data() + at, n);
        at += n;
    }
    std::vector<std::byte> blob(std::uint32_t n) {
        need(n);
        std::vector<std::byte> out(bytes.begin() + std::ptrdiff_t(at), bytes.begin() + std::ptrdiff_t(at + n));
        at += n;
        return out;
    }
    glm::mat4 matrix() {
        glm::mat4 m;
        for (int c = 0; c < 4; ++c)
            for (int r = 0; r < 4; ++r)
                m[c][r] = scalar<float>();
        return m;
    }
    void skip(std::uint32_t n) {
        need(n);
        at += n;
    }
    [[nodiscard]] bool done() const noexcept { return at == bytes.size(); }
    [[nodiscard]] std::size_t place() const noexcept { return at; }
    [[nodiscard]] const std::string& name() const noexcept { return source; }
};

// The film shots of a level, version 1. The chunk is optional, but a damaged one is refused.
inline void readShots(Reader& in, LevelFile& out) {
    const LevelLimits L;
    out.shots.resize(in.count(L.shots, "film shot"));
    for (auto& shot : out.shots) {
        shot.name = in.string(L.name, "the name of a film shot");
        shot.node = in.scalar<std::uint32_t>();
        for (float* field : {&shot.seconds, &shot.handheld, &shot.frame})
            *field = in.scalar<float>();
        const auto keys = in.count(L.shotKeys, "film key");
        in.need(std::uint64_t(keys) * 40);
        shot.keys.resize(keys);
        const auto camera = shot.node < out.nodes.size() ? out.nodes[shot.node].camera : -1;
        bool ok = keys && camera >= 0 && out.cameras[std::size_t(camera)].type == LevelCamera::Type::perspective &&
                  std::min({shot.seconds, shot.handheld, shot.frame}) >= 0 && std::max({shot.seconds, shot.handheld, shot.frame}) <= 1e6f;
        float before = 0;
        for (auto& key : shot.keys) {
            for (float* field : {&key.at, &key.eye.x, &key.eye.y, &key.eye.z, &key.target.x, &key.target.y, &key.target.z, &key.roll,
                                 &key.focal, &key.stop})
                ok = std::abs(*field = in.scalar<float>()) <= 1e6f && ok; // Also false for a number that is none.
            ok = ok && key.focal >= .01f && key.stop >= 0 && glm::distance(key.eye, key.target) > 1e-6f && (&key == shot.keys.data() ? key.at == 0 : key.at > before);
            before = key.at;
        }
        if (!ok || !(shot.seconds > 0 || before > 0))
            in.fail("the film shot " + shot.name + " has keys or a length a camera cannot follow");
    }
}

inline bool finite(float x) { return std::isfinite(x); }
inline bool affine(const glm::mat4& m) {
    for (int c = 0; c < 4; ++c)
        for (int r = 0; r < 4; ++r)
            if (!std::isfinite(m[c][r]) || std::abs(m[c][r]) > 1e15f)
                return false;
    if (m[0][3] != 0 || m[1][3] != 0 || m[2][3] != 0 || m[3][3] != 1)
        return false;
    const auto d = glm::determinant(glm::mat3(m));
    return std::isfinite(d) && std::abs(d) >= 1e-30f;
}
} // namespace level_detail

// Decode a level file. Refuses a newer version, an unknown feature bit or required chunk,
// a truncated or damaged file and references that point nowhere, with an exception that names
// the file, what is wrong and the command that rebuilds it. Copies what it keeps. A level that was imported with
// --stream also needs its .pages file, from assets::openPages(). Building it fails without.
inline LevelFile readLevel(std::span<const std::byte> bytes, std::string_view sourceName = {},
                           std::shared_ptr<render::clusters::Source> pages = {}) {
    using level_detail::Reader;
    const LevelLimits L;
    Reader in(bytes, sourceName);
    LevelFile out;
    out.pages = std::move(pages);
    in.need(8);
    std::string magic(8, ' ');
    for (auto& c : magic)
        c = char(in.scalar<std::uint8_t>());
    out.info.magic = magic;
    std::uint32_t version = 0;
    bool digits = magic.compare(0, 5, "LEVEL") == 0;
    for (std::size_t i = 5; i < 8 && digits; ++i)
        digits = magic[i] >= '0' && magic[i] <= '9', version = version * 10 + std::uint32_t(magic[i] - '0');
    if (!digits)
        in.fail("it is not a level file");
    const auto range = std::string(" (reader supports v1..v") + std::to_string(kLevelVersion) + ")";
    if (version != kLevelVersion)
        in.fail("level file format v" + std::to_string(version) +
                (version > kLevelVersion ? " is newer than this reader" : " is not supported by this reader") + range);
    if (in.scalar<std::uint32_t>() != version)
        in.fail("the header version does not match the signature " + magic);
    out.info.version = version;
    out.info.requiredFeatures = in.scalar<std::uint32_t>();
    if (const auto unknown = out.info.requiredFeatures & ~LevelFeature::knownMask) {
        char hex[11];
        std::snprintf(hex, sizeof(hex), "0x%08x", unknown);
        in.fail("level file v1 requires unsupported feature bits " + std::string(hex) + range);
    }
    out.info.headerFlags = in.scalar<std::uint32_t>();
    if (out.info.headerFlags != 0) {
        char hex[11];
        std::snprintf(hex, sizeof(hex), "0x%08x", out.info.headerFlags);
        in.fail("level file v1 has unsupported headerFlags " + std::string(hex) + range);
    }
    out.info.toolRevision = in.string(L.toolRevision, "the tool revision");
    if (out.info.toolRevision.empty())
        in.fail("the tool revision is empty");
    out.name = in.string(L.name, "the level name");

    const auto models = in.count(L.models, "model");
    in.need(std::uint64_t(models) * 9);
    out.models.resize(models);
    for (auto& model : out.models) {
        model.name = in.string(L.name, "a model name");
        const auto length = in.count(L.packBytes, "pack byte");
        if (!length)
            in.fail("the model " + model.name + " is empty");
        model.pack = in.blob(length);
    }
    if (out.info.requiredFeatures & LevelFeature::sharedTextures) {
        const auto textures = in.count(L.textures, "texture");
        in.need(std::uint64_t(textures) * 24);
        out.textures.resize(textures);
        for (auto& texture : out.textures) {
            texture.name = in.string(L.text, "a texture name");
            texture.width = in.scalar<std::uint32_t>();
            texture.height = in.scalar<std::uint32_t>();
            texture.levels = in.scalar<std::uint32_t>();
            texture.format = render::Format(in.scalar<std::uint32_t>());
            const auto length = in.count(L.textureBytes, "texture byte");
            in.need(length);
            texture.bytes.resize(length);
            in.read(texture.bytes.data(), length);
            try {
                (void)render::map_detail::charge(texture); // Checks the size, the format and the mip bytes.
            } catch (const std::invalid_argument&) {
                in.fail("the texture " + texture.name + " has a size, format or byte count a texture cannot have");
            }
        }
        for (auto& model : out.models) {
            model.textures.resize(in.count(L.modelTextures, "model texture"));
            for (auto& index : model.textures)
                if ((index = in.scalar<std::uint32_t>()) >= textures)
                    in.fail("the model " + model.name + " uses texture " + std::to_string(index) + ", which the level does not have");
        }
    }
    const auto lights = in.count(L.lights, "light");
    in.need(std::uint64_t(lights) * 36);
    out.lights.resize(lights);
    for (auto& light : out.lights) {
        light.name = in.string(L.name, "a light name");
        const auto type = in.scalar<std::uint32_t>();
        if (type > 2)
            in.fail("the light " + light.name + " has unknown type " + std::to_string(type));
        light.type = LevelLight::Type(type);
        light.colour = {in.scalar<float>(), in.scalar<float>(), in.scalar<float>()};
        light.intensity = in.scalar<float>();
        light.range = in.scalar<float>();
        light.inner = in.scalar<float>();
        light.outer = in.scalar<float>();
        const bool spot = light.type == LevelLight::Type::spot;
        if (!(glm::all(glm::greaterThanEqual(light.colour, glm::vec3(0))) && level_detail::finite(light.colour.x + light.colour.y + light.colour.z) &&
              light.intensity >= 0 && light.intensity <= 1e12f && light.range >= 0 && level_detail::finite(light.range) &&
              (light.range == 0 || light.range >= 1e-4f) &&
              (spot ? light.inner >= 0 && light.inner < light.outer && light.outer <= std::numbers::pi_v<float> / 2 &&
                          std::cos(light.inner) > std::cos(light.outer)
                    : light.inner == 0 && light.outer == 0)))
            in.fail("the light " + light.name + " has a colour, intensity, range or cone a light cannot have");
    }
    const auto cameras = in.count(L.cameras, "camera");
    in.need(std::uint64_t(cameras) * 32);
    out.cameras.resize(cameras);
    for (auto& camera : out.cameras) {
        camera.name = in.string(L.name, "a camera name");
        const auto type = in.scalar<std::uint32_t>();
        if (type > 1)
            in.fail("the camera " + camera.name + " has unknown type " + std::to_string(type));
        camera.type = LevelCamera::Type(type);
        for (float* field : {&camera.yfov, &camera.aspect, &camera.znear, &camera.zfar, &camera.xmag, &camera.ymag})
            *field = in.scalar<float>();
        const bool ok = camera.type == LevelCamera::Type::perspective
                            ? camera.yfov > 0 && camera.yfov < std::numbers::pi_v<float> && camera.znear > 0 &&
                                  std::isfinite(camera.znear) && camera.aspect >= 0 && std::isfinite(camera.aspect) &&
                                  (camera.zfar == 0 || (camera.zfar > camera.znear && std::isfinite(camera.zfar)))
                            : camera.xmag != 0 && camera.ymag != 0 && std::isfinite(camera.xmag) &&
                                  std::isfinite(camera.ymag) && camera.znear >= 0 && camera.zfar > camera.znear &&
                                  std::isfinite(camera.zfar);
        if (!ok)
            in.fail("the camera " + camera.name + " has a lens or clip planes a camera cannot use");
    }
    const auto nodes = in.count(L.nodes, "node");
    in.need(std::uint64_t(nodes) * 152);
    out.nodes.resize(nodes);
    std::uint32_t localLights = 0;
    for (std::size_t i = 0; i < out.nodes.size(); ++i) {
        auto& node = out.nodes[i];
        node.name = in.string(L.name, "a node name");
        node.parent = in.scalar<std::int32_t>();
        if (node.parent < -1 || node.parent >= std::int32_t(i))
            in.fail("the node " + node.name + " has a parent that does not come before it");
        node.local = in.matrix();
        node.world = in.matrix();
        if (!level_detail::affine(node.local) || !level_detail::affine(node.world))
            in.fail("the node " + node.name + " has a transform that is not finite, not affine or squashes it flat");
        // Refuse a world transform that does not follow from the parent and the local one.
        const auto expected = node.parent < 0 ? node.local : out.nodes[std::size_t(node.parent)].world * node.local;
        float largest = 1, error = 0;
        for (int c = 0; c < 4; ++c)
            for (int r = 0; r < 3; ++r)
                largest = std::max(largest, std::abs(expected[c][r])), error = std::max(error, std::abs(expected[c][r] - node.world[c][r]));
        if (!(error <= 1e-3f * largest))
            in.fail("the node " + node.name + " has a world transform that does not follow its parent");
        const auto ref = [&](std::size_t size, const char* what) {
            const auto v = in.scalar<std::int32_t>();
            if (v < -1 || v >= std::int32_t(size))
                in.fail("the node " + node.name + " uses " + what + " " + std::to_string(v) + ", which the level does not have");
            return v;
        };
        node.model = ref(out.models.size(), "model");
        node.light = ref(out.lights.size(), "light");
        node.camera = ref(out.cameras.size(), "camera");
        if (node.light >= 0 && out.lights[std::size_t(node.light)].type != LevelLight::Type::directional &&
            ++localLights > L.localLights)
            in.fail("the level has more than " + std::to_string(L.localLights) + " point and spot lights");
        node.properties.resize(in.count(L.properties, "property"));
        for (auto& p : node.properties) {
            p.key = in.string(L.name, "a property name");
            if (p.key.empty())
                in.fail("the node " + node.name + " has a property without a name");
            const auto type = in.scalar<std::uint32_t>();
            if (type > 3)
                in.fail("the property " + p.key + " of " + node.name + " has unknown type " + std::to_string(type));
            p.type = LevelProperty::Type(type);
            switch (p.type) {
            case LevelProperty::Type::flag: {
                const auto v = in.scalar<std::uint32_t>();
                if (v > 1)
                    in.fail("the property " + p.key + " of " + node.name + " is not 0 or 1");
                p.flag = v == 1;
                break;
            }
            case LevelProperty::Type::number:
                p.number = in.scalar<double>();
                if (!std::isfinite(p.number))
                    in.fail("the property " + p.key + " of " + node.name + " is not finite");
                break;
            case LevelProperty::Type::text:
                p.text = in.string(L.text, "a property text");
                break;
            case LevelProperty::Type::numbers: {
                const auto n = in.count(L.numbers, "property number");
                if (!n)
                    in.fail("the property " + p.key + " of " + node.name + " holds no numbers");
                p.numbers.resize(n);
                for (auto& x : p.numbers)
                    if (!std::isfinite(x = in.scalar<double>()))
                        in.fail("the property " + p.key + " of " + node.name + " is not finite");
                break;
            }
            }
        }
    }
    const auto extensions = in.count(L.extensions, "extension");
    in.need(std::uint64_t(extensions) * 16);
    for (std::uint32_t i = 0; i < extensions; ++i) {
        std::string tag(4, ' ');
        for (auto& c : tag) {
            c = char(in.scalar<std::uint8_t>());
            if (c < 0x21 || c > 0x7e)
                in.fail("an extension tag is invalid");
        }
        const auto chunkVersion = in.scalar<std::uint32_t>(), flags = in.scalar<std::uint32_t>();
        const auto length = in.count(L.extensionBytes, "extension byte");
        if (chunkVersion == 0)
            in.fail("level file v1 extension '" + tag + "' has invalid chunk version 0");
        if (flags & ~LevelExtensionFlag::knownMask)
            in.fail("level file v1 extension '" + tag + "' has unsupported extension flags" + range);
        in.need(length);
        if (tag == "SHOT" && chunkVersion == 1) {
            const auto end = in.place() + length;
            level_detail::readShots(in, out);
            if (in.place() != end)
                in.fail("its film shots do not fill their part of the file");
            continue;
        }
        if (tag == "MIPS" && chunkVersion == 1) {
            try {
                render::readMips(in.blob(length), out.textures, out.pages);
            } catch (const std::runtime_error& error) {
                in.fail(error.what());
            }
            continue;
        }
        if (flags & LevelExtensionFlag::required)
            in.fail("level file v1 requires unsupported extension '" + tag + "' v" + std::to_string(chunkVersion) + range);
        in.skip(length);
        ++out.info.skippedOptionalExtensions;
    }
    if (!in.done())
        in.fail("the level file has bytes after its last section");
    return out;
}

// The sun of a level, as gpu::Lighting takes it: a unit direction toward the sun, and its
// colour times its illuminance in lux.
struct LevelSun {
    glm::vec3 toward{0, 1, 0};
    glm::vec3 light{0};
};

// KHR_lights_punctual to the renderer. A light shines along the -Z axis of its node, and the
// node's scale does not change it. Point and spot lights keep their candela: intensity is
// colour times candela, range and cone angles are unchanged. Throws std::invalid_argument
// that names the light for a directional light or a light the renderer cannot take.
inline render::lights::Light localLight(const LevelLight& light, const glm::mat4& world) {
    if (light.type == LevelLight::Type::directional)
        throw std::invalid_argument("The light " + light.name + " is directional. Use levelSun");
    render::lights::Light out;
    out.position = glm::vec3(world[3]);
    out.range = light.range;
    out.intensity = light.colour * light.intensity;
    out.direction = glm::normalize(glm::mat3(world) * glm::vec3(0, 0, -1));
    if (light.type == LevelLight::Type::spot)
        out.outer = light.outer, out.inner = light.inner;
    try {
        render::lights::detail::validate(out);
    } catch (const std::invalid_argument& error) {
        throw std::invalid_argument("The light " + light.name + " cannot be drawn: " + error.what());
    }
    return out;
}
inline LevelSun levelSun(const LevelLight& light, const glm::mat4& world) {
    if (light.type != LevelLight::Type::directional)
        throw std::invalid_argument("The light " + light.name + " is not directional");
    return {glm::normalize(glm::mat3(world) * glm::vec3(0, 0, 1)), light.colour * light.intensity};
}
// A glTF camera looks along the -Z axis of its node, with +Y up. The window gives the aspect.
// A camera without a far plane draws to farWithout metres.
inline render::Perspective levelView(const LevelCamera& camera, const glm::mat4& world, float aspect,
                                     float farWithout = 10000) {
    render::Perspective view{glm::vec3(world[3]), glm::normalize(glm::mat3(world) * glm::vec3(0, 0, -1)),
                             camera.yfov, aspect, camera.znear, camera.zfar > 0 ? camera.zfar : farWithout};
    view.up = glm::normalize(glm::mat3(world) * glm::vec3(0, 1, 0));
    if (camera.type == LevelCamera::Type::orthographic) {
        view.orthoHeight = 2 * std::abs(camera.ymag);
        view.fovY = 1;
        view.nearClip = std::max(camera.znear, 1e-3f);
    }
    return view;
}

// A level on a stage. Build it, then read its lights, sun, cameras and objects. Handles are
// those of the stage it was built on. The level holds a copy of its file, model packs
// included, until it is destroyed.
class Level {
    LevelFile file_;
    std::vector<Model> models_;
    std::vector<Object> objects_; // One for each node. Empty for a node without a model.
    std::vector<render::lights::Light> lights_;
    std::vector<std::uint32_t> lightNodes_, cameraNodes_;
    std::optional<LevelSun> sun_;
    std::uint32_t next_ = 0, placed_ = 0;
    const Stage* stage_ = nullptr;

  public:
    Level() = default;
    // Takes the decoded file and converts its lights. Throws std::invalid_argument that names a
    // light the renderer cannot draw. Nothing is on a stage yet.
    explicit Level(LevelFile file) : file_(std::move(file)) {
        objects_.resize(file_.nodes.size());
        for (std::uint32_t i = 0; i < file_.nodes.size(); ++i) {
            const auto& node = file_.nodes[i];
            if (node.camera >= 0)
                cameraNodes_.push_back(i);
            if (node.light < 0)
                continue;
            const auto& light = file_.lights[std::size_t(node.light)];
            if (light.type == LevelLight::Type::directional) {
                if (!sun_)
                    sun_ = levelSun(light, node.world); // The first sun lights the level.
                continue;
            }
            lights_.push_back(localLight(light, node.world));
            lightNodes_.push_back(i);
        }
    }

    // Load the level's models and spawn every placement, at most `models` models and all their
    // copies in one call, so a large level can arrive over several frames. Each model's copies
    // are spawned one after another, so the renderer draws them in one run. True once the
    // whole level is on the stage. A load or spawn that throws, for example stage::Full, takes
    // everything this level had added off the stage again before the exception passes on.
    bool build(Stage& stage, std::uint32_t models = UINT32_MAX) {
        if (stage_ && stage_ != &stage)
            throw std::logic_error("This level is on another stage. Clear it there first");
        stage_ = &stage;
        try {
            for (std::uint32_t done = 0; next_ < file_.models.size() && done < models; ++next_, ++done) {
                const auto& model = file_.models[next_];
                models_.push_back(stage.load(file_.scene(next_), model.name));
                for (std::size_t i = 0; i < file_.nodes.size(); ++i)
                    if (file_.nodes[i].model == std::int32_t(next_)) {
                        objects_[i] = stage.spawn(models_.back(), file_.nodes[i].world);
                        ++placed_;
                    }
            }
        } catch (...) {
            (void)clear(stage);
            throw;
        }
        return built();
    }
    [[nodiscard]] bool built() const noexcept { return next_ == file_.models.size(); }

    // Take the level's models and every copy of them off the stage. Copies the game spawned
    // from those models go too. Other models stay. The level can be built again afterwards.
    std::uint32_t clear(Stage& stage) {
        if (stage_ && stage_ != &stage)
            throw std::logic_error("This level is on another stage");
        std::uint32_t removed = 0;
        for (const auto model : models_)
            removed += stage.unload(model) ? 1 : 0;
        models_.clear();
        std::ranges::fill(objects_, Object{});
        next_ = placed_ = 0;
        stage_ = nullptr;
        return removed;
    }

    [[nodiscard]] const LevelFile& file() const noexcept { return file_; }
    [[nodiscard]] std::span<const LevelNode> nodes() const noexcept { return file_.nodes; }
    // Point and spot lights in node order, in world space, for Pipeline::setLights.
    [[nodiscard]] std::span<const render::lights::Light> lights() const noexcept { return lights_; }
    // The node of lights()[i].
    [[nodiscard]] const LevelNode& lightNode(std::size_t i) const { return file_.nodes.at(lightNodes_.at(i)); }
    // The first directional light, or nothing.
    [[nodiscard]] const std::optional<LevelSun>& sun() const noexcept { return sun_; }
    // Nodes with a camera, in node order.
    [[nodiscard]] std::size_t cameras() const noexcept { return cameraNodes_.size(); }
    [[nodiscard]] const LevelNode& cameraNode(std::size_t i) const { return file_.nodes.at(cameraNodes_.at(i)); }
    [[nodiscard]] render::Perspective camera(std::size_t i, float aspect) const {
        const auto& node = cameraNode(i);
        return levelView(file_.cameras[std::size_t(node.camera)], node.world, aspect);
    }
    // The cameras that move, as film shots in the order they begin on the timeline.
    [[nodiscard]] std::span<const LevelShot> shots() const noexcept { return file_.shots; }
    // A film of all of them, or of those named, in that order. It keeps a copy of the keys, so it may
    // outlive the level. Throws std::invalid_argument for a name no shot has.
    [[nodiscard]] camera::Film film(std::initializer_list<std::string_view> names = {}) const {
        auto kept = std::make_shared<std::vector<LevelShot>>();
        for (const auto name : names) {
            const auto found = std::ranges::find(file_.shots, name, &LevelShot::name);
            if (found == file_.shots.end())
                throw std::invalid_argument("The level has no film shot \"" + std::string(name) + "\". Its camera must move or have the property seconds");
            kept->push_back(*found);
        }
        if (!names.size())
            *kept = file_.shots;
        std::vector<camera::Shot> list;
        for (const auto& shot : *kept)
            list.push_back(shot.shot());
        return camera::Film(list, std::move(kept));
    }
    // The index of the first node with this name, or nothing.
    [[nodiscard]] std::optional<std::size_t> find(std::string_view name) const noexcept {
        for (std::size_t i = 0; i < file_.nodes.size(); ++i)
            if (file_.nodes[i].name == name)
                return i;
        return std::nullopt;
    }
    // Indices of every node with this custom property, in node order.
    [[nodiscard]] std::vector<std::size_t> having(std::string_view key) const {
        std::vector<std::size_t> out;
        for (std::size_t i = 0; i < file_.nodes.size(); ++i)
            if (file_.nodes[i].property(key))
                out.push_back(i);
        return out;
    }
    // The copy placed for a node. Empty for a node without a model or before build placed it.
    [[nodiscard]] Object object(std::size_t node) const { return objects_.at(node); }
    // The node a copy was placed for, or nothing.
    [[nodiscard]] std::optional<std::size_t> nodeOf(Object object) const noexcept {
        for (std::size_t i = 0; i < objects_.size(); ++i)
            if (objects_[i] == object && object.slot != UINT32_MAX)
                return i;
        return std::nullopt;
    }
    // Loaded models in file order. Fewer than file().models while the level is being built.
    [[nodiscard]] std::span<const Model> models() const noexcept { return models_; }
    [[nodiscard]] std::uint32_t placements() const noexcept { return placed_; }
};
} // namespace engine::stage
