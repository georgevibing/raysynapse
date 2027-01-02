#include "../raysynapse/animation/import.hpp"
#include "../raysynapse/assets/pack.hpp"
#include "../raysynapse/materials/environment.hpp"
#include "../raysynapse/render/renderer.hpp"
#include "../raysynapse/stage/level.hpp"
#include "../raysynapse/stage/stage.hpp"
#ifdef GOLDEN_MATERIAL_IO
#include "../raysynapse/materials/io.hpp"
#endif

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {
using namespace raysynapse;

void check(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}

void checkContains(const std::string& text, std::string_view needle, const char* context) {
    if (text.find(needle) == std::string::npos)
        throw std::runtime_error(std::string(context) + ": missing '" + std::string(needle) + "' in: " + text);
}

bool close(glm::vec3 a, glm::vec3 b, float eps = 1e-4f) {
    return glm::length(a - b) < eps;
}

std::vector<std::byte> readFile(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    check(in.good(), "Cannot open golden fixture");
    const std::string raw(std::istreambuf_iterator<char>(in), {});
    std::vector<std::byte> out(raw.size());
    std::memcpy(out.data(), raw.data(), raw.size());
    return out;
}

void writeFile(const std::filesystem::path& path, std::span<const std::byte> bytes) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    check(out.good(), "Cannot write golden fixture");
}

void writeTextFile(const std::filesystem::path& path, std::string_view text) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
    check(out.good(), "Cannot write golden text fixture");
}

// Self-contained SHA-256 for hashing decoded records in a canonical form. A vertex shift of 1 mm or a single-bit change
// of a texel changes the digest.
class Sha256 {
    static constexpr std::array<uint32_t, 64> K = {
        0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
        0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
        0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
        0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
        0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
        0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
        0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
        0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u,
    };
    std::array<uint32_t, 8> h = {
        0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
        0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u,
    };
    std::array<uint8_t, 64> block{};
    size_t buffered = 0;
    uint64_t totalBits = 0;

    static uint32_t rotr(uint32_t x, uint32_t n) { return (x >> n) | (x << (32u - n)); }

    void compress(const uint8_t* p) {
        uint32_t w[64];
        for (int i = 0; i < 16; ++i)
            w[i] = (uint32_t(p[4 * i]) << 24) | (uint32_t(p[4 * i + 1]) << 16) |
                   (uint32_t(p[4 * i + 2]) << 8) | uint32_t(p[4 * i + 3]);
        for (int i = 16; i < 64; ++i) {
            const uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
            const uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        auto [a, b, c, d, e, f, g, hh] = h;
        for (int i = 0; i < 64; ++i) {
            const uint32_t s1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
            const uint32_t ch = (e & f) ^ ((~e) & g);
            const uint32_t t1 = hh + s1 + ch + K[i] + w[i];
            const uint32_t s0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
            const uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
            const uint32_t t2 = s0 + maj;
            hh = g;
            g = f;
            f = e;
            e = d + t1;
            d = c;
            c = b;
            b = a;
            a = t1 + t2;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d;
        h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
    }

  public:
    void update(const void* data, size_t size) {
        const auto* bytes = static_cast<const uint8_t*>(data);
        totalBits += uint64_t(size) * 8u;
        while (size > 0) {
            const size_t take = std::min(size, 64 - buffered);
            std::memcpy(block.data() + buffered, bytes, take);
            buffered += take;
            bytes += take;
            size -= take;
            if (buffered == 64) {
                compress(block.data());
                buffered = 0;
            }
        }
    }
    void u32(uint32_t v) { update(&v, sizeof(v)); }
    void i32(int32_t v) { update(&v, sizeof(v)); }
    void f32(float v) {
        // Normalize -0.0f to +0.0f for canonical hashing across platforms.
        const uint32_t bits = v == 0.f ? 0u : std::bit_cast<uint32_t>(v);
        u32(bits);
    }
    void str(std::string_view s) {
        u32(static_cast<uint32_t>(s.size()));
        update(s.data(), s.size());
    }
    void vec3(const glm::vec3& v) { f32(v.x); f32(v.y); f32(v.z); }
    void vec4(const glm::vec4& v) { f32(v.x); f32(v.y); f32(v.z); f32(v.w); }
    void mat4(const glm::mat4& m) {
        for (int c = 0; c < 4; ++c)
            vec4(m[c]);
    }
    std::string hex() {
        const uint64_t bits = totalBits;
        const uint8_t pad = 0x80u;
        update(&pad, 1);
        const uint8_t zero = 0u;
        while (buffered != 56)
            update(&zero, 1);
        uint8_t lenBytes[8];
        for (int i = 0; i < 8; ++i)
            lenBytes[i] = static_cast<uint8_t>((bits >> (56 - 8 * i)) & 0xffu);
        update(lenBytes, 8);
        std::string out;
        out.reserve(64);
        for (uint32_t word : h) {
            char buf[9];
            std::snprintf(buf, sizeof(buf), "%08x", word);
            out.append(buf, 8);
        }
        return out;
    }
};

void hashSceneInto(Sha256& h, const render::Scene& s) {
    h.u32(static_cast<uint32_t>(s.nodes.size()));
    for (const auto& n : s.nodes) {
        h.str(n.name);
        h.i32(n.parent);
        h.mat4(n.local);
        h.mat4(n.world);
        h.u32(n.visible ? 1u : 0u);
    }
    h.u32(static_cast<uint32_t>(s.draws.size()));
    for (const auto& d : s.draws) {
        h.u32(d.node);
        h.u32(d.material);
        h.u32(d.firstIndex);
        h.u32(d.indexCount);
        h.vec3(d.minimum);
        h.vec3(d.maximum);
    }
    h.u32(static_cast<uint32_t>(s.materials.size()));
    for (const auto& m : s.materials) {
        h.str(m.name);
        h.vec4(m.base);
        h.vec3(m.emissive);
        h.f32(m.roughness);
        h.f32(m.metallic);
        h.f32(m.normalScale);
        h.f32(m.cutoff);
        h.i32(m.albedo);
        h.i32(m.normal);
        h.i32(m.orm);
        h.u32(m.blend ? 1u : 0u);
        h.u32(m.doubleSided ? 1u : 0u);
        // Lobes only where a material has them, so the stock fixtures keep their digests.
        if (m.lobes != render::MaterialLobes{}) {
            const auto& l = m.lobes;
            for (float f : {l.transmission, l.ior, l.thickness, l.attenuationDistance, l.sheenRoughness, l.specular,
                            l.anisotropy, l.anisotropyRotation})
                h.f32(f);
            h.vec3(l.attenuationColour);
            h.vec3(l.sheenColour);
            h.vec3(l.specularColour);
            // The maps of the LOBE chunk. A clear coat adds to the hash only where there is one.
            const auto maps = l.maps();
            for (std::size_t i = 0; i < 6; ++i)
                h.i32(maps[i]);
            if (l.coatRoughness >= 0) {
                h.f32(l.coatRoughness);
                h.f32(l.coatNormalScale);
                for (std::size_t i = 6; i < 9; ++i)
                    h.i32(maps[i]);
            }
            // Packs do not store skin parameters. They are hashed only when set, so the digests of the fixtures stay
            // valid.
            if (l.scatter > 0) {
                h.f32(l.scatter);
                h.vec3(l.scatterDistance);
                h.i32(maps[9]);
            }
            // The same for eye parameters.
            if (l.iris > 0) {
                for (float f : {l.iris, l.irisCentre.x, l.irisCentre.y, l.irisDepth, l.pupilPainted, l.pupil, l.limbus})
                    h.f32(f);
                h.vec3(l.corneaShape);
            }
            // The same for hair parameters.
            if (l.hair > 0)
                for (float f : {l.hair, l.hairAcross, l.hairTilt, l.hairRotation})
                    h.f32(f);
        }
    }
    h.u32(static_cast<uint32_t>(s.vertices.size()));
    for (const auto& v : s.vertices) {
        h.vec3(v.position);
        h.vec3(v.normal);
        h.f32(v.uv.x);
        h.f32(v.uv.y);
        h.vec4(v.tangent);
        h.vec4(v.color);
    }
    h.u32(static_cast<uint32_t>(s.indices.size()));
    for (uint32_t idx : s.indices)
        h.u32(idx);
    h.u32(static_cast<uint32_t>(s.textures.size()));
    for (const auto& t : s.textures) {
        h.str(t.name);
        h.u32(t.width);
        h.u32(t.height);
        h.u32(static_cast<uint32_t>(t.format));
        h.u32(t.levels);
        h.u32(static_cast<uint32_t>(t.bytes.size()));
        if (!t.bytes.empty())
            h.update(t.bytes.data(), t.bytes.size());
    }
}

std::string hashScene(const render::Scene& s) {
    Sha256 h;
    hashSceneInto(h, s);
    return h.hex();
}

std::string hashRig(const animation::Rig& r, const render::Scene& s) {
    Sha256 h;
    h.u32(static_cast<uint32_t>(r.bones.size()));
    for (const auto& b : r.bones) {
        h.str(b.name);
        h.i32(b.parent);
        h.vec3(b.rest.translation);
        h.f32(b.rest.rotation.x);
        h.f32(b.rest.rotation.y);
        h.f32(b.rest.rotation.z);
        h.f32(b.rest.rotation.w);
        h.vec3(b.rest.scale);
    }
    h.u32(static_cast<uint32_t>(r.bindings.size()));
    for (const auto& bind : r.bindings) {
        h.u32(bind.bone);
        h.mat4(bind.inverseBind);
    }
    h.u32(static_cast<uint32_t>(r.influences.size()));
    for (const auto& inf : r.influences) {
        for (uint32_t j : inf.bindings)
            h.u32(j);
        for (float w : inf.weights)
            h.f32(w);
    }
    h.u32(static_cast<uint32_t>(r.morphs.size()));
    for (const auto& m : r.morphs) {
        h.str(m.name);
        h.f32(m.rest);
        h.u32(static_cast<uint32_t>(m.deltas.size()));
        for (const auto& d : m.deltas) {
            h.u32(d.vertex);
            h.vec3(d.position);
            h.vec3(d.normal);
            h.vec3(d.tangent);
        }
    }
    h.u32(static_cast<uint32_t>(r.clips.size()));
    for (const auto& c : r.clips) {
        h.str(c.name);
        h.f32(c.duration);
        h.u32(static_cast<uint32_t>(c.tracks.size()));
        for (const auto& t : c.tracks) {
            h.u32(static_cast<uint32_t>(t.channel));
            h.u32(t.target);
            h.u32(static_cast<uint32_t>(t.interpolation));
            h.u32(static_cast<uint32_t>(t.times.size()));
            for (float tm : t.times)
                h.f32(tm);
            h.u32(static_cast<uint32_t>(t.values.size()));
            for (const auto& v : t.values)
                h.vec4(v);
        }
    }
    hashSceneInto(h, s);
    return h.hex();
}

std::string hashEnvironment(const materials::Environment& env) {
    Sha256 h;
    h.u32(env.width);
    h.u32(env.height);
    h.u32(static_cast<uint32_t>(env.rgba16f.size()));
    if (!env.rgba16f.empty())
        h.update(env.rgba16f.data(), env.rgba16f.size() * sizeof(uint16_t));
    return h.hex();
}

materials::Environment makeDeterministicEnvironment() {
    constexpr uint32_t tile = 32, width = 4 * tile, height = 3 * tile;
    materials::Environment env{width, height, std::vector<uint16_t>(4 * width * height, 0x3c00)};
    materials::validateEnvironment(env);
    return env;
}

// Expected canonical SHA-256 digests of the full decoded records (every vertex, index,
// texel, node, draw, material, bone, binding, influence, morph delta and clip key).
constexpr std::string_view kExpectedStudioDigest =
    "f71cffa9586b059473b751562e51cea3826473ccdbef6a6871abc94aeef064fe";
constexpr std::string_view kExpectedUastcDigest =
    "360e0c9549f4666e5da780a8beb19a55ef259a167a3eb08f870e2df14ac995fd";
constexpr std::string_view kExpectedRibbonDigest =
    "3e4a474daa945bd63c18f0abd24395268259845f7bbda029b37bdbb7141c539c";
constexpr std::string_view kExpectedLobedPackDigest =
    "432b74a2e53f152b516519b74bd7c351f1af5e35161163c04c747f233f4a125b";
constexpr std::string_view kExpectedLobedRigDigest =
    "8d18e2d3ce5c0612e19870656ef65521283fc1ea0528db0a464e946051afb9c6";
constexpr std::string_view kExpectedEnvDigest =
    "6f58def86d0143c8ed8f833067bf1c875119d8e1b5bc1e7c7b603812816c9ae7";

void checkFrozenRevision(std::string_view rev, const std::filesystem::path& path) {
    const std::string name = path.filename().string();
    const bool printable = !rev.empty() && rev.size() <= 128 && rev.starts_with("raysynapse ") &&
                           std::all_of(rev.begin(), rev.end(), [](unsigned char c) { return c >= 0x20 && c <= 0x7e; });
    if (!printable)
        throw std::runtime_error(name + ": invalid frozen toolRevision '" + std::string(rev) +
                                 "' (expected non-empty printable 'raysynapse <version>' <= 128 bytes)");
}

std::string verifyStudioGolden(const std::filesystem::path& path, std::string_view expectedMagic,
                               uint32_t expectedVersion, const char* label) {
    assets::PackInfo info;
    const auto scene = assets::loadScene(path, {.validateSurface = true, .info = &info});
    check(info.magic == expectedMagic && info.version == expectedVersion && info.requiredFeatures == 0 &&
              info.headerFlags == 0 && info.skippedOptionalExtensions == 0,
          label);
    if (expectedVersion >= 2)
        checkFrozenRevision(info.toolRevision, path);
    render::Renderer<> renderer(scene);
    const auto& frame =
        renderer.prepare({.camera = {{0, 0, 3}, {0, 0, -1}, 1.f, 1.f, .1f, 20}, .width = 512, .height = 512});
    check(frame.opaque.size() == 2 && frame.transparent.empty(), "Golden studio render failed");

    stage::Stage world;
    const auto model = world.load(readFile(path), path.filename().string());
    check(world.loaded(model), "Stage rejected golden studio pack");
    return hashScene(scene);
}

std::string verifyUastcGolden(const std::filesystem::path& path, std::string_view expectedMagic,
                              uint32_t expectedVersion, uint32_t expectedFeatures) {
    assets::PackInfo info;
    const auto scene = assets::loadScene(path, {.validateSurface = true, .info = &info});
    check(info.magic == expectedMagic && info.version == expectedVersion &&
              info.requiredFeatures == expectedFeatures && info.headerFlags == 0,
          "Golden UASTC header mismatch");
    if (expectedVersion >= 2)
        checkFrozenRevision(info.toolRevision, path);
    stage::Stage world;
    const auto model = world.load(readFile(path), path.filename().string());
    check(world.loaded(model), "Stage rejected golden UASTC pack");
    return hashScene(scene);
}

std::string verifyRibbonGolden(const std::filesystem::path& path, std::string_view expectedRigMagic,
                               std::string_view expectedSceneMagic, uint32_t expectedVersion,
                               const char* label) {
    render::Scene scene;
    animation::RigPackInfo info;
    const auto actor = animation::appendActor(scene, path, {.info = &info});
    check(info.rig.magic == expectedRigMagic && info.rig.version == expectedVersion &&
              info.mesh.magic == expectedSceneMagic && info.mesh.version == expectedVersion &&
              info.rig.headerFlags == 0 && info.mesh.headerFlags == 0,
          label);
    if (expectedVersion >= 2) {
        checkFrozenRevision(info.rig.toolRevision, path);
        checkFrozenRevision(info.mesh.toolRevision, path);
        check(info.rig.toolRevision == info.mesh.toolRevision, "v2 ribbon rig/scene toolRevision mismatch");
    }
    const std::string restDigest = hashRig(actor.rig, scene);

    animation::Player player;
    check(player.bind(actor.rig) && player.play(actor.rig.clip("bend"), false) && player.seek(1.0) &&
              actor.skin(scene, player),
          "Golden ribbon playback failed");
    check(close(scene.draws[0].minimum, {-.27f, -.65f, .3f}) &&
              close(scene.draws[0].maximum, {1.11f, .77f, .3f}),
          "Golden ribbon posed bounds mismatch");

    stage::Stage world;
    const auto model = world.load(readFile(path), path.filename().string());
    check(world.loaded(model) && world.clip(model, "bend") == 0, "Stage rejected golden ribbon rig");
    return restDigest;
}

// v2-lobed.pack and v2-lobed.rig: the LOBE chunk loads into Material::lobes through the scene
// reader, the rig reader and Stage, with the maps on the pack's textures. Read with the tag
// renamed (a reader without lobes) the chunk is skipped, counted and the base material kept.
std::string verifyLobedPackGolden(const std::filesystem::path& path) {
    assets::PackInfo info;
    const auto scene = assets::loadScene(path, {.validateSurface = true, .info = &info});
    check(info.magic == "SCENE002" && info.version == 2 && info.skippedOptionalExtensions == 0,
          "Golden lobed pack header mismatch");
    checkFrozenRevision(info.toolRevision, path);
    const auto& l = scene.materials.at(0).lobes;
    check(l.transmission == .5f && l.ior == 1.4f && l.sheenColour == glm::vec3(.9f, .7f, .8f) && l.anisotropy == .6f &&
              l.attenuationDistance == .75f && l.sheenColourMap >= 0 && l.transmissionMap >= 0 &&
              l.sheenColourMap != l.transmissionMap && l.specularMap == -1,
          "Golden lobed pack lobes mismatch");
    auto bytes = readFile(path);
    const std::string_view header("LOBE\x01\0\0\0", 8);
    const std::string_view text(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    const auto at = text.find(header);
    check(at != std::string_view::npos && text.find(header, at + 1) == std::string_view::npos,
          "Golden lobed pack has one LOBE chunk");
    bytes[at] = std::byte{'X'};
    assets::PackInfo skipped;
    const auto base = assets::loadScene(bytes, {.info = &skipped});
    check(skipped.skippedOptionalExtensions == 1 && base.materials.at(0).lobes == render::MaterialLobes{},
          "A reader without lobes must skip the LOBE chunk and keep the base material");
    stage::Stage world;
    const auto model = world.load(readFile(path), path.filename().string());
    check(world.loaded(model), "Stage rejected golden lobed pack");
    return hashScene(scene);
}

std::string verifyLobedRigGolden(const std::filesystem::path& path) {
    render::Scene scene;
    animation::RigPackInfo info;
    const auto actor = animation::appendActor(scene, path, {.info = &info});
    check(info.rig.magic == "SKIN0002" && info.mesh.magic == "SCENE002" && info.mesh.skippedOptionalExtensions == 0,
          "Golden lobed rig header mismatch");
    checkFrozenRevision(info.mesh.toolRevision, path);
    const auto& l = scene.materials.at(0).lobes;
    check(l.sheenColour == glm::vec3(1) && l.sheenColourMap == 0 && l.anisotropyMap == 1,
          "Golden lobed rig lobes or map indices mismatch");
    stage::Stage world;
    const auto model = world.load(readFile(path), path.filename().string());
    check(world.loaded(model), "Stage rejected golden lobed rig");
    return hashRig(actor.rig, scene);
}

void verifyEnvironmentGolden(const std::filesystem::path& dir) {
    const auto expected = makeDeterministicEnvironment();
    const std::string expectedDigest = hashEnvironment(expected);
    check(expectedDigest == kExpectedEnvDigest, "Deterministic environment digest mismatch");

    // 1. v1 RSE1 constructed in memory must decode to the exact canonical digest.
    std::vector<std::byte> rse1(16 + 2 * expected.rgba16f.size());
    auto word = [&](size_t o, uint32_t v) {
        for (uint32_t i = 0; i < 4; ++i)
            rse1[o + i] = std::byte((v >> (i * 8)) & 255u);
    };
    word(0, 0x31455352u); // "RSE1"
    word(4, expected.width);
    word(8, expected.height);
    for (size_t i = 0; i < expected.rgba16f.size(); ++i) {
        rse1[16 + 2 * i] = std::byte(expected.rgba16f[i] & 255u);
        rse1[17 + 2 * i] = std::byte(expected.rgba16f[i] >> 8);
    }
    word(12, materials::ibl::checksum(std::span(rse1).subspan(16)));
    materials::EnvironmentInfo v1Info;
    const auto decodedV1 = materials::decodeEnvironment(rse1, "alpha3.rse1", &v1Info);
    check(v1Info.magic == "RSE1" && v1Info.version == 1 && hashEnvironment(decodedV1) == expectedDigest,
          "Golden RSE1 environment decode mismatch");

    // 2. Frozen v2-env.rse on disk must decode identically and match encodeEnvironment byte for byte.
    const auto v2Path = dir / "v2-env.rse";
    const auto v2Bytes = readFile(v2Path);
    materials::EnvironmentInfo v2Info;
    const auto decodedV2 = materials::decodeEnvironment(v2Bytes, "v2-env.rse", &v2Info);
    check(v2Info.magic == "RSE2" && v2Info.version == 2 && v2Info.requiredFeatures == 0 && v2Info.headerFlags == 0,
          "Golden RSE2 header mismatch");
    checkFrozenRevision(v2Info.toolRevision, v2Path);
    check(hashEnvironment(decodedV2) == expectedDigest, "Golden RSE2 decoded content mismatch");
    const auto reencoded = materials::encodeEnvironment(decodedV2, v2Info.toolRevision);
    check(reencoded == v2Bytes, "RSE2 writer output drifted from frozen tests/fixtures/golden/v2-env.rse");
}

void verifyMaterialGolden(const std::filesystem::path& dir) {
    const auto v1LibRaw = readFile(dir / "alpha3-materials.json");
    const auto v1SnapRaw = readFile(dir / "alpha3-snapshot.json");
    const auto v2LibRaw = readFile(dir / "v2-materials.json");
    const auto v2SnapRaw = readFile(dir / "v2-snapshot.json");
    check(!v1LibRaw.empty() && !v1SnapRaw.empty() && !v2LibRaw.empty() && !v2SnapRaw.empty(),
          "Missing golden material JSON fixtures");
#ifdef GOLDEN_MATERIAL_IO
    auto asText = [](const std::vector<std::byte>& raw) {
        return std::string(reinterpret_cast<const char*>(raw.data()), raw.size());
    };
    const std::string v1LibText = asText(v1LibRaw);
    const std::string v1SnapText = asText(v1SnapRaw);
    const std::string v2LibText = asText(v2LibRaw);
    const std::string v2SnapText = asText(v2SnapRaw);

    materials::MaterialDocInfo v1LibInfo, v2LibInfo;
    const auto v1Lib = materials::parseLibrary(v1LibText, {"golden", "cards"}, "alpha3-materials.json", &v1LibInfo);
    const auto v2Lib = materials::parseLibrary(v2LibText, {"golden", "cards"}, "v2-materials.json", &v2LibInfo);
    check(v1LibInfo.format == "engine.materials.v1" && v1LibInfo.version == 1, "Golden v1 library version mismatch");
    check(v2LibInfo.format == "engine.materials.v2" && v2LibInfo.version == 2, "Golden v2 library header mismatch");
    checkFrozenRevision(v2LibInfo.toolRevision, dir / "v2-materials.json");
    check(v1Lib.resolve("Pigment0") == v2Lib.resolve("Pigment0") &&
              v1Lib.resolve("Pigment1") == v2Lib.resolve("Pigment1"),
          "Golden v1 and v2 material libraries decoded differently");
    // Freeze check: serializeLibrary with the frozen file's revision must match v2-materials.json byte-for-byte.
    check(materials::serializeLibrary(v2Lib, {"golden", "cards"}, v2LibInfo.toolRevision) == v2LibText,
          "Material library v2 serializer drifted from frozen v2-materials.json");

    auto scene1 = assets::loadScene(dir / "alpha3-studio.pack");
    materials::Policy policy1(scene1);
    auto scene2 = assets::loadScene(dir / "v2-studio.pack");
    materials::Policy policy2(scene2);
    const std::array<std::string, 2> drawIds{"card/left", "card/right"};
    materials::MaterialDocInfo v1SnapInfo, v2SnapInfo;
    materials::restoreSnapshot(policy1, v1SnapText, {"golden", "cards"}, drawIds, "alpha3-snapshot.json", &v1SnapInfo);
    materials::restoreSnapshot(policy2, v2SnapText, {"golden", "cards"}, drawIds, "v2-snapshot.json", &v2SnapInfo);
    check(v1SnapInfo.format == "engine.material-snapshot.v1" && v1SnapInfo.version == 1,
          "Golden v1 snapshot version mismatch");
    check(v2SnapInfo.format == "engine.material-snapshot.v2" && v2SnapInfo.version == 2,
          "Golden v2 snapshot header mismatch");
    checkFrozenRevision(v2SnapInfo.toolRevision, dir / "v2-snapshot.json");
    check(scene1.materials.size() == 3 && scene2.materials.size() == 3, "Golden snapshot material count mismatch");
    for (size_t i = 0; i < 3; ++i)
        check(policy1.read(i) == policy2.read(i), "Golden v1 and v2 snapshots decoded differently");
    // Freeze check: serializeSnapshot with the frozen file's revision must match v2-snapshot.json byte-for-byte.
    check(materials::serializeSnapshot(policy2, {"golden", "cards"}, drawIds, v2SnapInfo.toolRevision) == v2SnapText,
          "Material snapshot v2 serializer drifted from frozen v2-snapshot.json");
#else
    std::cout << "NOTE: golden-assets-tests built without GOLDEN_MATERIAL_IO (nlohmann_json 3.12.0 unavailable); "
                 "material library and snapshot v1/v2 goldens were not checked.\n";
#endif
}

// Stage::load must keep the file name of the caller in the errors for SCENE003, SKIN0003 and damaged files.
void verifyStageErrorNaming(const std::filesystem::path& dir) {
    const auto studioBytes = readFile(dir / "v2-studio.pack");
    const auto ribbonBytes = readFile(dir / "v2-ribbon.rig");
    stage::Stage world;

    auto scene3 = studioBytes;
    std::memcpy(scene3.data(), "SCENE003", 8);
    {
        std::string msg;
        try {
            (void)world.load(scene3, "level.pack");
        } catch (const std::runtime_error& e) {
            msg = e.what();
        }
        checkContains(msg, "level.pack", "Stage::load SCENE003");
        checkContains(msg, "v3", "Stage::load SCENE003");
        checkContains(msg, "v1..v2", "Stage::load SCENE003");
        checkContains(msg, "compile.mjs", "Stage::load SCENE003");
    }

    auto skin3 = ribbonBytes;
    std::memcpy(skin3.data(), "SKIN0003", 8);
    {
        std::string msg;
        try {
            (void)world.load(skin3, "hero.rig");
        } catch (const std::runtime_error& e) {
            msg = e.what();
        }
        checkContains(msg, "hero.rig", "Stage::load SKIN0003");
        checkContains(msg, "v3", "Stage::load SKIN0003");
        checkContains(msg, "v1..v2", "Stage::load SKIN0003");
        checkContains(msg, "raysynapse/animation/compile.mjs", "Stage::load SKIN0003");
    }

    {
        std::string msg;
        try {
            (void)world.load(std::span(studioBytes).first(12), "damaged.pack");
        } catch (const std::runtime_error& e) {
            msg = e.what();
        }
        checkContains(msg, "damaged.pack: ", "Stage::load truncated scene");
        checkContains(msg, "Truncated asset pack", "Stage::load truncated scene");
    }
    {
        std::string msg;
        try {
            (void)world.load(std::span(ribbonBytes).first(12), "damaged.rig");
        } catch (const std::runtime_error& e) {
            msg = e.what();
        }
        checkContains(msg, "damaged.rig: ", "Stage::load truncated rig");
        checkContains(msg, "Truncated asset pack", "Stage::load truncated rig");
    }
}

// LEVEL001: the frozen fixture decodes to what tools/golden-level.mjs wrote, its models are the
// frozen studio pack, it builds on a stage, and damage, truncation and newer versions are refused
// by name.
void verifyLevelGolden(const std::filesystem::path& dir) {
    const auto bytes = readFile(dir / "v1-level.level");
    const auto studio = readFile(dir / "v2-studio.pack");
    const auto level = stage::readLevel(bytes, "v1-level.level");
    checkFrozenRevision(level.info.toolRevision, dir / "v1-level.level");
    check(level.info.magic == "LEVEL001" && level.info.version == 1 && level.info.requiredFeatures == 0 &&
              level.name == "Golden yard",
          "v1-level.level: header");
    check(level.models.size() == 2 && level.models[0].pack == studio && level.models[1].pack == studio,
          "v1-level.level: the embedded models are v2-studio.pack");
    check(level.nodes.size() == 10 && level.lights.size() == 3 && level.cameras.size() == 2, "v1-level.level: counts");
    check(level.nodes[2].mirrored() && level.nodes[2].world[3][0] == 10.f && level.nodes[2].world[0][0] == -2.f,
          "v1-level.level: the mirrored placement is under its scaled parent");
    const auto* spawn = level.node("Spawn");
    check(spawn && spawn->is("spawn", "player") && spawn->property("enabled")->flag &&
              spawn->property("radius")->number == 2.5 && spawn->property("tint")->numbers.size() == 3,
          "v1-level.level: properties of all four kinds");
    check(level.lights[2].type == stage::LevelLight::Type::spot && level.lights[2].inner == .3f &&
              level.lights[2].outer == .5f && level.cameras[1].type == stage::LevelCamera::Type::orthographic,
          "v1-level.level: lights and cameras");
    const auto pack = assets::loadScene(level.models[0].pack, {.sourceName = "v1-level.level/Studio", .validateSurface = true});
    check(hashScene(pack) == kExpectedStudioDigest, "v1-level.level: the embedded studio decodes to the frozen digest");

    stage::Stage world;
    stage::Level yard(level);
    check(yard.build(world) && world.stats().models == 2 && world.stats().objects == 3 && yard.lights().size() == 2 &&
              yard.sun() && yard.cameras() == 2,
          "v1-level.level: builds on a stage with one load per model");

    const auto refused = [&](std::vector<std::byte> damaged, std::string_view needle, const char* context) {
        std::string msg;
        try {
            (void)stage::readLevel(damaged, "v1-level.level");
        } catch (const std::runtime_error& e) {
            msg = e.what();
        }
        checkContains(msg, "v1-level.level: ", context);
        checkContains(msg, needle, context);
        checkContains(msg, "raysynapse/animation/level.mjs", context);
    };
    auto newer = bytes;
    std::memcpy(newer.data(), "LEVEL002", 8);
    refused(newer, "v2 is newer than this reader (reader supports v1..v1)", "LEVEL002");
    auto feature = bytes;
    feature[12] = std::byte{8};
    refused(feature, "unsupported feature bits 0x00000008", "LEVEL001 feature bit");
    auto flags = bytes;
    flags[16] = std::byte{1};
    refused(flags, "headerFlags 0x00000001", "LEVEL001 headerFlags");
    auto required = std::vector<std::byte>(bytes.begin(), bytes.end() - 4);
    for (const unsigned char c : std::to_array<unsigned char>({1, 0, 0, 0, 'N', 'E', 'X', 'T', 1, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0}))
        required.push_back(std::byte{c});
    refused(required, "requires unsupported extension 'NEXT' v1", "LEVEL001 required chunk");
    auto optional = required;
    optional[optional.size() - 8] = std::byte{0};
    check(stage::readLevel(optional, "v1-level.level").info.skippedOptionalExtensions == 1,
          "v1-level.level: an optional chunk is skipped");
    for (std::size_t cut = 0; cut < bytes.size(); ++cut)
        refused(std::vector<std::byte>(bytes.begin(), bytes.begin() + std::ptrdiff_t(cut)), "", "LEVEL001 truncation");
    // A file with any single bit flipped is either read or refused with an error that has the file name.
    auto mutated = bytes;
    for (std::size_t i = 0; i < bytes.size(); ++i)
        for (int b = 0; b < 8; ++b) {
            mutated[i] = bytes[i] ^ std::byte(1u << b);
            try {
                (void)stage::readLevel(mutated, "v1-level.level");
            } catch (const std::runtime_error& e) {
                checkContains(e.what(), "v1-level.level: ", "LEVEL001 bit flip");
            }
            mutated[i] = bytes[i];
        }
}

// The film shots of a level: the frozen fixture gives a film, a later version of the chunk is skipped, and
// damage is refused by name.
void verifyShotsGolden(const std::filesystem::path& dir) {
    const auto bytes = readFile(dir / "v1-shots.level");
    const stage::Level level(stage::readLevel(bytes, "v1-shots.level"));
    checkFrozenRevision(level.file().info.toolRevision, dir / "v1-shots.level");
    check(level.shots().size() == 2 && level.shots()[0].name == "Arrive" && level.shots()[0].keys.size() == 3 &&
              level.shots()[0].keys[1].focal == 50 && level.shots()[0].keys[1].stop == 2.8f && level.shots()[0].keys[2].roll == .25f &&
              level.shots()[0].handheld == .5f && level.shots()[1].seconds == 2 && level.shots()[1].node == 1,
          "v1-shots.level: shots and keys");
    camera::Film film;
    {
        const stage::Level gone(level);
        film = gone.film({"Hold", "Arrive"});
    }
    film.play(3.5f); // The film keeps its keys after the level is gone.
    const auto state = film.state();
    check(film.length() == 5 && film.shot() == 1 && glm::distance(state.eye, glm::vec3(2, 1.75f, 4)) < 1e-5f &&
              std::abs(state.lens.focal - 50) < 1e-3f && std::abs(state.lens.stop - 2.8f) < 1e-3f && level.film().length() == 5,
          "v1-shots.level: a film of named shots");
    try {
        (void)level.film({"Nobody"});
        check(false, "v1-shots.level: a shot that is not there is refused");
    } catch (const std::invalid_argument& e) {
        checkContains(e.what(), "no film shot \"Nobody\"", "v1-shots.level");
    }
    auto later = bytes;
    const std::array tag{std::byte{'S'}, std::byte{'H'}, std::byte{'O'}, std::byte{'T'}};
    *(std::ranges::search(later, tag).begin() + 4) = std::byte{2};
    const auto skipped = stage::readLevel(later, "v1-shots.level");
    check(skipped.shots.empty() && skipped.info.skippedOptionalExtensions == 1, "v1-shots.level: a later version of the chunk is skipped");
    const auto named = [&](std::span<const std::byte> damaged, const char* context) {
        try {
            const stage::Level read(stage::readLevel(damaged, "v1-shots.level"));
            for (float t = 0; t < 6 && !read.shots().empty(); t += .7f)
                (void)camera::sample(read.shots()[0].keys, t); // What is read can be played.
        } catch (const std::runtime_error& e) {
            checkContains(e.what(), "v1-shots.level: ", context);
        }
    };
    for (std::size_t cut = 0; cut < bytes.size(); ++cut)
        named(std::span(bytes).first(cut), "film shot truncation");
    auto mutated = bytes;
    for (std::size_t i = 0; i < bytes.size(); ++i)
        for (int b = 0; b < 8; ++b) {
            mutated[i] = bytes[i] ^ std::byte(1u << b);
            named(mutated, "film shot bit flip");
            mutated[i] = bytes[i];
        }
}

void writeV2FixturesAndPrintDigests(const std::filesystem::path& dir) {
    // 1. Write v2-env.rse
    const auto env = makeDeterministicEnvironment();
    writeFile(dir / "v2-env.rse", materials::encodeEnvironment(env));
    std::cout << "ENV_DIGEST=" << hashEnvironment(env) << '\n';

    // 2. Print canonical decoded digests of studio, uastc and ribbon
    std::cout << "STUDIO_DIGEST=" << hashScene(assets::loadScene(dir / "v2-studio.pack", {.validateSurface = true}))
              << '\n';
    std::cout << "UASTC_DIGEST=" << hashScene(assets::loadScene(dir / "v2-uastc.pack", {.validateSurface = true}))
              << '\n';
    {
        render::Scene s;
        const auto actor = animation::appendActor(s, dir / "v2-ribbon.rig");
        std::cout << "RIBBON_DIGEST=" << hashRig(actor.rig, s) << '\n';
    }

#ifdef GOLDEN_MATERIAL_IO
    // 3. Write v2-materials.json and v2-snapshot.json from the exact decoded v1 golden documents
    auto asText = [](const std::vector<std::byte>& raw) {
        return std::string(reinterpret_cast<const char*>(raw.data()), raw.size());
    };
    const auto v1Lib = materials::parseLibrary(asText(readFile(dir / "alpha3-materials.json")), {"golden", "cards"});
    writeTextFile(dir / "v2-materials.json", materials::serializeLibrary(v1Lib, {"golden", "cards"}));

    auto scene = assets::loadScene(dir / "v2-studio.pack");
    materials::Policy policy(scene);
    const std::array<std::string, 2> drawIds{"card/left", "card/right"};
    materials::restoreSnapshot(policy, asText(readFile(dir / "alpha3-snapshot.json")), {"golden", "cards"}, drawIds);
    writeTextFile(dir / "v2-snapshot.json", materials::serializeSnapshot(policy, {"golden", "cards"}, drawIds));
    std::cout << "WROTE_V2_MATERIALS=1\n";
#endif
}
} // namespace

int main(int argc, char** argv) try {
    if (argc == 3 && std::string_view(argv[1]) == "--write-v2") {
        writeV2FixturesAndPrintDigests(argv[2]);
        return 0;
    }
    if (argc == 3 && std::string_view(argv[1]) == "--material-io-only") {
#ifdef GOLDEN_MATERIAL_IO
        verifyMaterialGolden(argv[2]);
        return 0;
#else
        std::cout << "SKIP: golden-material-io-tests skipped (built without GOLDEN_MATERIAL_IO / nlohmann_json 3.12.0)\n";
        return 0;
#endif
    }
    check(argc == 2, "Usage: golden-assets-tests <tests/fixtures/golden>");
    const std::filesystem::path dir(argv[1]);

    const std::string a3Studio = verifyStudioGolden(dir / "alpha3-studio.pack", "SCENE001", 1, "alpha3 SCENE001");
    const std::string blStudio = verifyStudioGolden(dir / "baseline-studio.pack", "SCENE001", 1, "baseline SCENE001");
    const std::string v2Studio = verifyStudioGolden(dir / "v2-studio.pack", "SCENE002", 2, "v2 SCENE002");
    check(a3Studio == kExpectedStudioDigest && blStudio == kExpectedStudioDigest && v2Studio == kExpectedStudioDigest,
          "Golden studio full decoded SHA-256 mismatch (v1 vs v2 vs expected)");

    const std::string blUastc = verifyUastcGolden(dir / "baseline-uastc.pack", "SCENE001", 1, 0);
    const std::string v2Uastc =
        verifyUastcGolden(dir / "v2-uastc.pack", "SCENE002", 2, assets::SceneFeature::uastcTextures);
    check(blUastc == kExpectedUastcDigest && v2Uastc == kExpectedUastcDigest,
          "Golden UASTC full decoded SHA-256 mismatch (v1 vs v2 vs expected)");

    const std::string a3Ribbon =
        verifyRibbonGolden(dir / "alpha3-ribbon.rig", "SKIN0001", "SCENE001", 1, "alpha3 SKIN0001");
    const std::string blRibbon =
        verifyRibbonGolden(dir / "baseline-ribbon.rig", "SKIN0001", "SCENE001", 1, "baseline SKIN0001");
    const std::string v2Ribbon =
        verifyRibbonGolden(dir / "v2-ribbon.rig", "SKIN0002", "SCENE002", 2, "v2 SKIN0002");
    check(a3Ribbon == kExpectedRibbonDigest && blRibbon == kExpectedRibbonDigest && v2Ribbon == kExpectedRibbonDigest,
          "Golden ribbon full decoded SHA-256 mismatch (v1 vs v2 vs expected)");

    const std::string lobedPack = verifyLobedPackGolden(dir / "v2-lobed.pack");
    const std::string lobedRig = verifyLobedRigGolden(dir / "v2-lobed.rig");
    if (lobedPack != kExpectedLobedPackDigest || lobedRig != kExpectedLobedRigDigest)
        throw std::runtime_error("Golden lobed full decoded SHA-256 mismatch: pack " + lobedPack + ", rig " + lobedRig);

    verifyEnvironmentGolden(dir);
    verifyMaterialGolden(dir);
    verifyStageErrorNaming(dir);
    verifyLevelGolden(dir);
    verifyShotsGolden(dir);
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
