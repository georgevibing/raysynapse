#include "pack.hpp"
#include "../render/renderer.hpp"

#include <array>
#include <bit>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <initializer_list>
#include <iostream>
#include <iterator>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace {
using namespace raysynapse::assets;

void check(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}

std::vector<std::byte> readAll(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    check(in.good(), "Cannot open pack fixture");
    const std::string raw(std::istreambuf_iterator<char>(in), {});
    std::vector<std::byte> out(raw.size());
    std::memcpy(out.data(), raw.data(), raw.size());
    return out;
}

void writeU32(std::vector<std::byte>& bytes, size_t offset, uint32_t value) {
    check(offset + 4 <= bytes.size(), "Offset out of range");
    std::memcpy(bytes.data() + offset, &value, 4);
}

void appendU32(std::vector<std::byte>& bytes, uint32_t value) {
    const size_t at = bytes.size();
    bytes.resize(at + 4);
    std::memcpy(bytes.data() + at, &value, 4);
}

std::string expectFailure(auto fn, const char* context) {
    try {
        fn();
    } catch (const std::runtime_error& err) {
        return err.what();
    }
    throw std::runtime_error(std::string("Expected rejection: ") + context);
}

void checkContains(const std::string& text, std::string_view needle, const char* context) {
    if (text.find(needle) == std::string::npos)
        throw std::runtime_error(std::string(context) + ": missing '" + std::string(needle) + "' in: " + text);
}

std::vector<std::byte> withExtension(const std::vector<std::byte>& v2Pack, std::string_view tag,
                                     uint32_t chunkVersion, uint32_t flags,
                                     std::span<const std::byte> payload) {
    check(v2Pack.size() >= 28 && tag.size() == 4, "Invalid extension test input");
    // Replace trailing uint32 extensionCount (last 4 bytes of clean v2 pack).
    std::vector<std::byte> out(v2Pack.begin(), v2Pack.end() - 4);
    appendU32(out, 1u);
    for (char c : tag)
        out.push_back(static_cast<std::byte>(static_cast<unsigned char>(c)));
    appendU32(out, chunkVersion);
    appendU32(out, flags);
    appendU32(out, static_cast<uint32_t>(payload.size()));
    out.insert(out.end(), payload.begin(), payload.end());
    return out;
}

// A LOBE chunk payload, version 1, for material 0: transmission 1, the other factors stock and
// no maps. The layout is raysynapse/assets/lobes.mjs lobeSection.
std::vector<std::byte> lobePayload(float transmission = 1.f, int32_t transmissionMap = -1) {
    std::vector<std::byte> out;
    appendU32(out, 1u); // records
    appendU32(out, 0u); // material
    const std::array<float, 17> factors{transmission, 1.5f, 0, 1, 1, 1, 0, 0, 0, 0, 0, 1, 1, 1, 1, 0, 0};
    for (float f : factors)
        appendU32(out, std::bit_cast<uint32_t>(f));
    appendU32(out, static_cast<uint32_t>(transmissionMap));
    for (int i = 0; i < 5; ++i)
        appendU32(out, 0xffffffffu);
    return out;
}

// A COAT chunk payload, version 1, for material 0. The layout is raysynapse/assets/lobes.mjs coatSection.
std::vector<std::byte> coatPayload(float coat = 1.f, float roughness = .25f, int32_t map = -1) {
    std::vector<std::byte> out;
    appendU32(out, 1u); // records
    appendU32(out, 0u); // material
    for (float f : {coat, roughness, .5f})
        appendU32(out, std::bit_cast<uint32_t>(f));
    appendU32(out, static_cast<uint32_t>(map));
    appendU32(out, 0xffffffffu);
    appendU32(out, 0xffffffffu);
    return out;
}
// The COAT chunk (version 1) loads into Material::coat and MaterialLobes, before or after a LOBE
// chunk. Another version is optional. A damaged chunk is refused by name.
void testCoatChunk(const std::vector<std::byte>& bytes) {
    const auto coat = coatPayload(), lobe = lobePayload();
    PackInfo info;
    const auto coated = loadScene(withExtension(bytes, "COAT", 1u, 0, coat), {.validateSurface = true, .info = &info});
    check(info.skippedOptionalExtensions == 0 && coated.materials[0].coat == 1 &&
              coated.materials[0].lobes.coatRoughness == .25f && coated.materials[0].lobes.coatNormalScale == .5f &&
              coated.materials[0].lobes.active(),
          "COAT v1 did not load");
    const auto both = [&](std::string_view first, std::span<const std::byte> a, std::string_view second,
                          std::span<const std::byte> b) {
        auto pack = withExtension(bytes, first, 1u, 0, a);
        writeU32(pack, bytes.size() - 4, 2u);
        for (char c : second)
            pack.push_back(static_cast<std::byte>(c));
        appendU32(pack, 1u);
        appendU32(pack, 0u);
        appendU32(pack, static_cast<uint32_t>(b.size()));
        pack.insert(pack.end(), b.begin(), b.end());
        return pack;
    };
    const auto after = loadScene(both("LOBE", lobe, "COAT", coat)).materials[0];
    const auto before = loadScene(both("COAT", coat, "LOBE", lobe)).materials[0];
    check(after.lobes == before.lobes && after.coat == before.coat && after.lobes.transmission == 1 &&
              after.lobes.coatRoughness == .25f,
          "The order of LOBE and COAT must not matter");
    PackInfo skipped;
    const auto newer = loadScene(withExtension(bytes, "COAT", 2u, 0, coat), {.info = &skipped});
    check(skipped.skippedOptionalExtensions == 1 && newer.materials[0].coat == -1, "Another version of COAT is optional");
    const auto refused = [&](const std::vector<std::byte>& damaged, std::string_view why) {
        const auto err = expectFailure([&] { (void)loadScene(damaged, {.sourceName = "car.pack"}); }, "COAT");
        for (const auto needle : {std::string_view("car.pack"), std::string_view("'COAT' v1"), std::string_view("compile.mjs"), why})
            checkContains(err, needle, "COAT");
    };
    const auto chunk = [&](std::span<const std::byte> payload) { return withExtension(bytes, "COAT", 1u, 0, payload); };
    refused(chunk(std::span(coat).first(3)), "shorter than its record count");
    refused(chunk(std::span(coat).first(coat.size() - 4)), "length does not match");
    refused(chunk(coatPayload(0)), "Material::coat");
    refused(chunk(coatPayload(std::numeric_limits<float>::quiet_NaN())), "Material::coat");
    refused(chunk(coatPayload(1, 2)), "coatRoughness");
    refused(chunk(coatPayload(1, -1)), "coatRoughness");
    refused(chunk(coatPayload(1, .5f, static_cast<int32_t>(coated.textures.size()))), "past the texture count");
    auto none = coat, far = coat;
    writeU32(none, 0, 0u);
    writeU32(far, 4, 4096u);
    refused(chunk(none), "invalid record count");
    refused(chunk(far), "past the material count");
    refused(both("COAT", coat, "COAT", coat), "repeated chunk");
}

// The WETS chunk (version 1) loads into Material::wetting. Without it every material is automatic.
void testWettingChunk(const std::vector<std::byte>& bytes) {
    const auto payload = [](uint32_t records, uint32_t material, uint32_t wetting) {
        std::vector<std::byte> out;
        for (const auto value : {records, material, wetting})
            appendU32(out, value);
        return out;
    };
    const auto chunk = [&](std::span<const std::byte> data, uint32_t version = 1) { return withExtension(bytes, "WETS", version, 0, data); };
    check(loadScene(bytes).materials[0].wetting == raysynapse::render::Wetting::automatic, "A pack that says nothing has an automatic material");
    for (const auto wetting : {raysynapse::render::Wetting::sealed, raysynapse::render::Wetting::porous, raysynapse::render::Wetting::foliage}) {
        PackInfo info;
        const auto stated = loadScene(chunk(payload(1, 0, uint32_t(wetting))), {.validateSurface = true, .info = &info});
        check(info.skippedOptionalExtensions == 0 && stated.materials[0].wetting == wetting, "WETS v1 did not load");
    }
    PackInfo skipped;
    const auto newer = loadScene(chunk(payload(1, 0, 3), 2), {.info = &skipped});
    check(skipped.skippedOptionalExtensions == 1 && newer.materials[0].wetting == raysynapse::render::Wetting::automatic,
          "Another version of WETS is optional");
    const auto refused = [&](std::span<const std::byte> damaged, std::string_view why) {
        const auto err = expectFailure([&] { (void)loadScene(chunk(damaged), {.sourceName = "lawn.pack"}); }, "WETS");
        for (const auto needle : {std::string_view("lawn.pack"), std::string_view("'WETS' v1"), std::string_view("compile.mjs"), why})
            checkContains(err, needle, "WETS");
    };
    const auto lawn = payload(1, 0, 3);
    refused(std::span(lawn).first(3), "shorter than its record count");
    refused(std::span(lawn).first(8), "length does not match");
    refused(payload(0, 0, 3), "invalid record count");
    refused(payload(1, 4096, 3), "past the material count");
    refused(payload(1, 0, 0), "Material::wetting");
    refused(payload(1, 0, 4), "Material::wetting");
}

// The CLUS chunk (version 1): one cluster of one triangle for the first draw. Read, skipped as another
// version, and refused by name when it is damaged.
void testClusterChunk(const std::vector<std::byte>& bytes) {
    const auto plain = loadScene(bytes, {.sourceName = "scan.pack"});
    const auto real = [](float f) { return std::bit_cast<uint32_t>(f); };
    const auto draws = uint32_t(plain.draws.size());
    // Where the words of the chunk are, for the damaged copies.
    enum : size_t { RECORD = 12 + 1, PAGES = RECORD + 12 + 1, PAGE = PAGES + 1, CORNER = PAGE + 16, TRIANGLE = CORNER + 21 };
    std::vector<uint32_t> words{draws, 0u};
    words.resize(1 + draws, raysynapse::render::clusters::NONE);
    words.push_back(1);
    const auto at = words.size();
    for (const uint32_t w : {real(-1.f), real(0.f), real(2.f), real(.25f), 0u, 1u, 1u, 0u, 1u, 1u, 1u, 0u, // The mesh
                             1u, real(0.f), real(0.f), real(0.f), real(9.f), real(0.f), real(0.f), real(0.f), real(9.f),
                             real(std::numeric_limits<float>::max()), 1u | raysynapse::render::clusters::GROUP, 0u, 0u, // Its group
                             1u, 38u, // Its page
                             real(0.f), real(0.f), real(0.f), real(9.f), real(0.f), real(0.f), real(0.f), real(9.f),
                             real(0.f), 1u | 3u << 16, 16u, 37u, raysynapse::render::clusters::NONE, 0u, 0u, 0u})
        words.push_back(w);
    for (uint32_t i = 0; i < 3; ++i) // Corners 4, 8 and 12 steps along x, all 3 up y and 2,000,000 along z.
        for (const uint32_t w : {4u * (i + 1) | 3u << 21, 2'000'000u << 10 | (i == 1 ? 1u << 31 : 0u), 0u, 32767u, real(float(i)), real(-1.5f), 0xff0000ffu})
            words.push_back(w);
    words.push_back(0u | 1u << 8 | 2u << 16);
    const auto chunk = [](const std::vector<uint32_t>& from) {
        std::vector<std::byte> out;
        for (const auto w : from)
            appendU32(out, w);
        return out;
    };
    const auto good = chunk(words);
    const auto scene = loadScene(withExtension(bytes, "CLUS", 1u, 0, good), {.sourceName = "scan.pack"});
    const auto& set = scene.clusters;
    check(set.meshes.size() == 1 && set.draws[0] == 0 && scene.indices == plain.indices, "CLUS v1 did not load beside the scene's own triangles");
    const auto& mesh = *set.meshes[0];
    check(mesh.records.size() == 1 && mesh.pages.size() == 2 && mesh.words.size() == 38, "A mesh of CLUS v1 lost a part");
    const auto c = raysynapse::render::clusters::cluster(mesh.page(0), 0);
    const auto corner = raysynapse::render::clusters::corner(mesh.head, mesh.page(0), c, 1);
    check(corner.position == glm::vec3(-1 + 8 * .25f, 3 * .25f, 2 + 2'000'000 * .25f) && corner.normal == glm::vec3(0, 0, 1) &&
              corner.tangent == glm::vec3(1, 0, 0) && corner.handed == -1 && corner.uv == glm::vec2(1, -1.5f) && corner.color == glm::vec4(1, 0, 0, 1),
          "A packed corner did not come back");
    check(raysynapse::render::clusters::pick(mesh, [](const glm::vec4&, float error) { return error < 1; }).size() == 1 &&
              raysynapse::render::clusters::pick(mesh, [](const glm::vec4&, float) { return true; }).empty(),
          "The only cluster draws until its own replacement would do");
    check(loadScene(withExtension(bytes, "CLUS", 4u, 0, good), {.sourceName = "scan.pack"}).clusters.empty(),
          "Another version of CLUS is optional");
    const auto joints = expectFailure([&] { (void)loadScene(withExtension(bytes, "CLUS", 3u, 0, good), {.sourceName = "scan.pack"}); }, "CLUS v3");
    checkContains(joints, "scan.pack", "CLUS v3");
    checkContains(joints, "follow joints in a model without any", "CLUS v3");
    const auto refused = [&](std::span<const std::byte> damaged, std::string_view reason) {
        const auto error = expectFailure([&] { (void)loadScene(withExtension(bytes, "CLUS", 1u, 0, damaged), {.sourceName = "scan.pack"}); },
                                        "CLUS");
        for (const auto needle : {std::string_view("scan.pack"), std::string_view("'CLUS' v1"), reason})
            checkContains(error, needle, "CLUS");
    };
    refused(std::span(good).first(2), "shorter than its counts");
    refused(std::span(good).first(good.size() - 4), "length does not match");
    const auto broken = [&](size_t word, uint32_t value) {
        auto copy = words;
        copy[word] = value;
        return chunk(copy);
    };
    refused(broken(1, 7), "a draw names a missing mesh");
    refused(broken(at + 3, real(0.f)), "a grid without a step");
    refused(broken(at + 5, 2), "roots outside the records");
    refused(broken(at + RECORD + 8, real(-1.f)), "a record without a size");
    refused(broken(at + RECORD + 8, real(3.f)), "no coarsest version");
    refused(broken(at + RECORD + 9, 1), "a node outside its tree");
    refused(broken(at + RECORD + 10, 1), "a group in a missing page");
    refused(broken(at + RECORD + 11, 3), "a group outside its page");
    refused(broken(at + PAGE + 9, 1 | 200u << 16), "a cluster outside its page");
    refused(broken(at + PAGE + 12, 5), "a finer version in a missing page");
    refused(broken(at + TRIANGLE, 3), "a triangle with a missing corner");
}

// The LODS chunk (version 1): simpler triangles for the first draw. Read, skipped as another version,
// and refused by name when it is damaged.
void testLevelChunk(const std::vector<std::byte>& bytes) {
    const auto plain = loadScene(bytes, {.sourceName = "far.pack"});
    const auto vertex = plain.indices.front();
    const auto payload = [&](uint32_t draw, uint32_t count, float error, uint32_t index) {
        std::vector<std::byte> out;
        appendU32(out, 1u);
        for (const uint32_t value : {draw, 0u, count, std::bit_cast<uint32_t>(error), 3u, vertex, vertex, index})
            appendU32(out, value);
        return out;
    };
    const auto good = payload(0, 3, .25f, vertex);
    const auto scene = loadScene(withExtension(bytes, "LODS", 1u, 0, good), {.sourceName = "far.pack"});
    check(scene.levels.size() == 1 && scene.levels[0].draw == 0 && scene.levels[0].indexCount == 3 &&
              scene.levels[0].error == .25f && scene.levelIndices.size() == 3 && scene.indices == plain.indices,
          "LODS v1 did not load beside the scene's own triangles");
    check(loadScene(withExtension(bytes, "LODS", 2u, 0, good), {.sourceName = "far.pack"}).levels.empty(),
          "Another version of LODS is optional");
    const auto refused = [&](std::span<const std::byte> chunk, std::string_view reason) {
        const auto error = expectFailure([&] { (void)loadScene(withExtension(bytes, "LODS", 1u, 0, chunk), {.sourceName = "far.pack"}); },
                                        "LODS");
        for (const auto needle : {std::string_view("far.pack"), std::string_view("'LODS' v1"), reason})
            checkContains(error, needle, "LODS");
    };
    refused(std::span(good).first(4), "shorter than its counts");
    refused(std::span(good).first(good.size() - 4), "length does not match");
    refused(payload(1u << 20, 3, .25f, vertex), "Invalid simpler version");
    refused(payload(0, 6, .25f, vertex), "Invalid simpler version");
    refused(payload(0, 3, -1.f, vertex), "Invalid simpler version");
    refused(payload(0, 3, .25f, UINT32_MAX), "missing vertex");
}

// The LOBE chunk (version 1): loads into Material::lobes; read as an unknown tag (a reader
// without lobes) or with a newer version it is skipped, counted and the base material drawn;
// damaged chunks are refused naming the file, the chunk, its version and the rebuild command.
void testLobeChunk(const std::vector<std::byte>& bytes) {
    const auto payload = lobePayload();
    const auto pack = withExtension(bytes, "LOBE", 1u, ExtensionFlag::none, payload);
    PackInfo info;
    const auto lobed = loadScene(pack, {.validateSurface = true, .info = &info});
    check(info.skippedOptionalExtensions == 0 && lobed.materials[0].lobes.transmission == 1.f &&
              lobed.materials[0].lobes.active(),
          "LOBE v1 chunk did not load into Material::lobes");
    // A reader without lobes support takes the unknown-tag path: skipped, counted, base material.
    for (const auto& [tag, version, flags] : {std::tuple{"XOBE", 1u, 0u}, std::tuple{"LOBE", 2u, 0u}}) {
        PackInfo skipped;
        const auto base = loadScene(withExtension(bytes, tag, version, flags, payload), {.info = &skipped});
        check(skipped.skippedOptionalExtensions == 1 && !base.materials[0].lobes.active() &&
                  base.materials[0].lobes == raysynapse::render::MaterialLobes{},
              "An unread optional LOBE chunk must be skipped, counted and leave the base material");
    }
    // The known version is read even when marked required; a required newer version is refused.
    (void)loadScene(withExtension(bytes, "LOBE", 1u, ExtensionFlag::required, payload));
    {
        const auto err = expectFailure(
            [&] { (void)loadScene(withExtension(bytes, "LOBE", 2u, ExtensionFlag::required, payload),
                                  {.sourceName = "future.pack"}); },
            "required LOBE v2");
        for (const auto* needle : {"future.pack", "'LOBE' v2", "compile.mjs"})
            checkContains(err, needle, "required LOBE v2");
    }
    const auto refused = [&](const std::vector<std::byte>& damaged, std::string_view why, const char* context) {
        const auto err = expectFailure([&] { (void)loadScene(damaged, {.sourceName = "glass.pack"}); }, context);
        for (const auto needle : {std::string_view("glass.pack"), std::string_view("'LOBE' v1"),
                                  std::string_view("compile.mjs"), why})
            checkContains(err, needle, context);
    };
    // Truncated: the chunk says 3 bytes, shorter than its record count.
    refused(withExtension(bytes, "LOBE", 1u, 0, std::span(payload).first(3)), "shorter than its record count",
            "LOBE truncated");
    // A record cut short: the length no longer matches the records.
    refused(withExtension(bytes, "LOBE", 1u, 0, std::span(payload).first(payload.size() - 4)),
            "length does not match", "LOBE short record");
    // Length past the file.
    {
        auto past = pack;
        writeU32(past, pack.size() - payload.size() - 4, static_cast<uint32_t>(payload.size() + 64));
        refused(past, "longer than the file", "LOBE length past the file");
    }
    // A map index past the texture count; the last texture is the control.
    const auto textures = static_cast<int32_t>(lobed.textures.size());
    refused(withExtension(bytes, "LOBE", 1u, 0, lobePayload(1.f, textures)), "past the texture count",
            "LOBE map index");
    if (textures > 0)
        check(loadScene(withExtension(bytes, "LOBE", 1u, 0, lobePayload(1.f, textures - 1)))
                      .materials[0].lobes.transmissionMap == textures - 1,
              "The last texture is a valid lobe map");
    // NaN and out-of-range factors fail lobes::validate, named by the material and field.
    refused(withExtension(bytes, "LOBE", 1u, 0, lobePayload(std::numeric_limits<float>::quiet_NaN())),
            "MaterialLobes::transmission", "LOBE NaN factor");
    refused(withExtension(bytes, "LOBE", 1u, 0, lobePayload(2.f)), "MaterialLobes::transmission",
            "LOBE factor out of range");
    // Record count 0 and a material index past the materials.
    {
        auto none = payload;
        writeU32(none, 0, 0u);
        refused(withExtension(bytes, "LOBE", 1u, 0, none), "invalid record count", "LOBE zero records");
        auto far = payload;
        writeU32(far, 4, 4096u);
        refused(withExtension(bytes, "LOBE", 1u, 0, far), "past the material count", "LOBE material index");
    }
    // Two LOBE v1 chunks.
    {
        auto twice = pack;
        writeU32(twice, bytes.size() - 4, 2u);
        for (char c : std::string_view("LOBE"))
            twice.push_back(static_cast<std::byte>(c));
        appendU32(twice, 1u);
        appendU32(twice, 0u);
        appendU32(twice, static_cast<uint32_t>(payload.size()));
        twice.insert(twice.end(), payload.begin(), payload.end());
        refused(twice, "repeated chunk", "LOBE repeated");
    }
}

void testMetadataAndErrors(const std::filesystem::path& path, const std::vector<std::byte>& bytes) {
    PackInfo info;
    const auto baseline = loadScene(path, {.validateSurface = true, .info = &info});
    check(info.magic == "SCENE002" && info.version == 2 && info.requiredFeatures == 0 &&
              info.headerFlags == 0 && info.toolRevision == kToolRevision &&
              info.skippedOptionalExtensions == 0,
          "Unexpected SCENE002 header metadata");

    // 0. A path that is no file names itself.
    for (const auto& none : {path.parent_path() / "no-such.pack", path.parent_path()}) {
        const auto err = expectFailure([&] { (void)loadScene(none); }, "no file");
        checkContains(err, "Cannot read asset pack: " + none.string(), "no file");
    }

    // 1. Newer magic version (SCENE003) must fail naming file, version, reader version, rebuild hint.
    {
        auto newer = bytes;
        std::memcpy(newer.data(), "SCENE003", 8);
        const auto err = expectFailure([&] { (void)loadScene(newer, {.sourceName = "hero.pack"}); }, "SCENE003");
        checkContains(err, "hero.pack", "SCENE003");
        checkContains(err, "v3", "SCENE003");
        checkContains(err, "v1..v2", "SCENE003");
        checkContains(err, "compile.mjs", "SCENE003");
    }

    // 2. SCENE002 with mismatched/newer inner version (3) and invalid version (0).
    {
        auto newer = bytes;
        writeU32(newer, 8, 3u);
        const auto err = expectFailure([&] { (void)loadScene(newer, {.sourceName = "level.pack"}); }, "inner v3");
        checkContains(err, "level.pack", "inner v3");
        checkContains(err, "v3", "inner v3");
        checkContains(err, "v1..v2", "inner v3");
        checkContains(err, "compile.mjs", "inner v3");

        auto zero = bytes;
        std::memcpy(zero.data(), "SCENE000", 8);
        const auto err0 = expectFailure([&] { (void)loadScene(zero, {.sourceName = "zero.pack"}); }, "SCENE000");
        checkContains(err0, "zero.pack", "SCENE000");
        checkContains(err0, "v0", "SCENE000");
        checkContains(err0, "v1..v2", "SCENE000");
    }

    // 3. Unknown requiredFeatures bit (e.g., future material-lobe feature bit 1<<2).
    {
        auto unknownFeat = bytes;
        writeU32(unknownFeat, 12, 1u << 2);
        const auto err =
            expectFailure([&] { (void)loadScene(unknownFeat, {.sourceName = "glass.pack"}); }, "unknown feature");
        checkContains(err, "glass.pack", "unknown feature");
        checkContains(err, "v2", "unknown feature");
        checkContains(err, "0x00000004", "unknown feature");
        checkContains(err, "v1..v2", "unknown feature");
        checkContains(err, "compile.mjs", "unknown feature");

        auto highBit = bytes;
        writeU32(highBit, 12, 1u << 31);
        const auto errHigh =
            expectFailure([&] { (void)loadScene(highBit, {.sourceName = "future.pack"}); }, "high feature bit");
        checkContains(errHigh, "0x80000000", "high feature bit");
    }

    // 4. Known feature bits (uastcTextures, mobileBlockTextures) are accepted cleanly.
    {
        auto known = bytes;
        writeU32(known, 12, SceneFeature::uastcTextures | SceneFeature::mobileBlockTextures);
        PackInfo knownInfo;
        const auto decoded = loadScene(known, {.info = &knownInfo});
        check(knownInfo.requiredFeatures == (SceneFeature::uastcTextures | SceneFeature::mobileBlockTextures) &&
                  decoded.draws.size() == baseline.draws.size(),
              "Known feature bits rejected");
    }

    // 5. Nonzero headerFlags and damaged-file source naming (M1, M2).
    {
        auto badHeaderFlags = bytes;
        writeU32(badHeaderFlags, 16, 0xdeadbeefu);
        const auto err = expectFailure([&] { (void)loadScene(badHeaderFlags, {.sourceName = "flags.pack"}); },
                                       "nonzero headerFlags");
        checkContains(err, "flags.pack", "nonzero headerFlags");
        checkContains(err, "headerFlags", "nonzero headerFlags");
        checkContains(err, "0xdeadbeef", "nonzero headerFlags");
        checkContains(err, "v1..v2", "nonzero headerFlags");
        checkContains(err, "compile.mjs", "nonzero headerFlags");

        const auto truncErr = expectFailure(
            [&] { (void)loadScene(std::span(bytes).first(12), {.sourceName = "broken.pack"}); },
            "damaged sourceName");
        checkContains(truncErr, "broken.pack", "damaged sourceName");
        checkContains(truncErr, "Truncated asset pack", "damaged sourceName");
    }

    // 6. Additive extension compatibility (material lobes: LOBE chunk with tag, version, flags, length).
    {
        // Simulated additive per-material lobe payload (16 bytes).
        const std::array<float, 4> lobes{0.8f, 0.25f, 0.5f, 0.1f};
        const auto payload = std::as_bytes(std::span(lobes));

        // Optional additive chunk (flags = 0, version = 2): older v2 reader skips safely and loads base PBR.
        const auto optionalPack = withExtension(bytes, "LOBE", 2u, ExtensionFlag::none, payload);
        PackInfo optInfo;
        const auto decoded = loadScene(optionalPack, {.validateSurface = true, .info = &optInfo});
        check(optInfo.skippedOptionalExtensions == 1 && decoded.nodes.size() == baseline.nodes.size() &&
                  decoded.draws.size() == baseline.draws.size() &&
                  decoded.materials.size() == baseline.materials.size() &&
                  decoded.vertices.size() == baseline.vertices.size() &&
                  decoded.indices == baseline.indices,
              "Optional additive LOBE extension broke v2 reader");

        // Required additive chunk (flags = required): older v2 reader rejects by name.
        const auto requiredPack = withExtension(bytes, "LOBE", 2u, ExtensionFlag::required, payload);
        const auto err =
            expectFailure([&] { (void)loadScene(requiredPack, {.sourceName = "lobes.pack"}); }, "required LOBE");
        checkContains(err, "lobes.pack", "required LOBE");
        checkContains(err, "v2", "required LOBE");
        checkContains(err, "LOBE", "required LOBE");
        checkContains(err, "v1..v2", "required LOBE");
        checkContains(err, "compile.mjs", "required LOBE");

        // Unknown chunk flag bits (e.g. bit 1) and chunk version 0 must be rejected by name (M1).
        const auto badFlagsPack = withExtension(bytes, "LOBE", 2u, 1u << 1, payload);
        const auto errFlags = expectFailure(
            [&] { (void)loadScene(badFlagsPack, {.sourceName = "badflag.pack"}); }, "unknown chunk flags");
        checkContains(errFlags, "badflag.pack", "unknown chunk flags");
        checkContains(errFlags, "LOBE", "unknown chunk flags");
        checkContains(errFlags, "extension flags", "unknown chunk flags");
        checkContains(errFlags, "0x00000002", "unknown chunk flags");

        const auto zeroVerPack = withExtension(bytes, "LOBE", 0u, ExtensionFlag::none, payload);
        const auto errZero = expectFailure(
            [&] { (void)loadScene(zeroVerPack, {.sourceName = "zerover.pack"}); }, "chunk version 0");
        checkContains(errZero, "zerover.pack", "chunk version 0");
        checkContains(errZero, "LOBE", "chunk version 0");

        // Truncated optional extension payload must fail cleanly.
        const auto truncExt = std::span(optionalPack).first(optionalPack.size() - 1);
        (void)expectFailure([&] { (void)loadScene(truncExt); }, "truncated extension payload");
    }
}

struct Counts {
    uint32_t nodes = 1, draws = 1, materials = 1, textures = 0, indices = 3;
};

// A SCENE002 pack of one triangle with this many records of each kind. Every draw has all indices.
std::vector<std::byte> packOf(const Counts& of) {
    std::vector<std::byte> out;
    const auto raw = [&](std::string_view s) {
        for (char c : s)
            out.push_back(static_cast<std::byte>(c));
    };
    const auto text = [&](std::string_view s) {
        appendU32(out, static_cast<uint32_t>(s.size()));
        raw(s);
    };
    const auto numbers = [&](std::initializer_list<float> values) {
        for (float f : values)
            appendU32(out, std::bit_cast<uint32_t>(f));
    };
    raw("SCENE002");
    for (uint32_t word : {2u, 0u, 0u})
        appendU32(out, word);
    text("test");
    for (uint32_t count : {of.nodes, of.draws, of.materials, of.textures, 3u, of.indices})
        appendU32(out, count);
    for (uint32_t i = 0; i < of.nodes; ++i) {
        text("n");
        appendU32(out, 0xffffffffu);
        numbers({1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1});
    }
    for (uint32_t i = 0; i < of.draws; ++i) {
        for (uint32_t word : {i % of.nodes, i % of.materials, 0u, of.indices})
            appendU32(out, word);
        numbers({0, 0, 0, 1, 1, 0});
    }
    for (uint32_t i = 0; i < of.materials; ++i) {
        text("m");
        numbers({1, 1, 1, 1, 0, 0, 0, .5f, 0, 1, 0});
        for (uint32_t word : {0xffffffffu, 0xffffffffu, 0xffffffffu, 0u, 0u})
            appendU32(out, word);
    }
    for (const auto& [x, y] : {std::pair{0.f, 0.f}, std::pair{1.f, 0.f}, std::pair{0.f, 1.f}})
        numbers({x, y, 0, 0, 0, 1, x, y, 1, 0, 0, 1, 1, 1, 1, 1});
    for (uint32_t i = 0; i < of.indices; ++i)
        appendU32(out, i % 3);
    for (uint32_t i = 0; i < of.textures; ++i) {
        text("t");
        for (uint32_t word : {1u, 1u, static_cast<uint32_t>(raysynapse::render::Format::rgba8), 1u, 0xffffffffu})
            appendU32(out, word);
    }
    appendU32(out, 0u);
    return out;
}

// Only the length of the file and the width of the stored numbers limit the counts of a pack.
void testCounts() {
    const auto large = loadScene(packOf({.nodes = 65537, .draws = 65537, .materials = 16385, .textures = 4097}), {.validateSurface = true});
    check(large.nodes.size() == 65537 && large.draws.size() == 65537 && large.materials.size() == 16385 && large.textures.size() == 4097,
          "A large pack did not load");
    const auto small = packOf({});
    (void)loadScene(small);
    // After the signature, three words and the tool revision. "Truncated" means that the check against the length of the
    // file refused the count, which comes before any allocation.
    constexpr size_t counts = 8 + 12 + 4 + 4;
    constexpr std::array<uint32_t, 6> largest{0x7fffffffu, 0xffffffffu, 0xffffffffu, 0x7fffffffu, 0xffffffffu, 0xffffffffu};
    for (size_t count = 0; count < largest.size(); ++count) {
        auto damaged = small;
        writeU32(damaged, counts + 4 * count, largest[count]);
        checkContains(expectFailure([&] { (void)loadScene(damaged); }, "count near 2^32"), "Truncated asset pack", "count near 2^32");
    }
    for (const size_t count : {size_t{0}, size_t{3}}) { // Nodes and textures have signed references.
        auto damaged = small;
        writeU32(damaged, counts + 4 * count, 0xffffffffu);
        checkContains(expectFailure([&] { (void)loadScene(damaged); }, "signed count"), "Invalid asset pack count", "signed count");
    }
    auto chunks = small;
    writeU32(chunks, chunks.size() - 4, 0xffffffffu);
    checkContains(expectFailure([&] { (void)loadScene(chunks); }, "extension count"), "Truncated asset pack", "extension count");
    // The last words are the size, format and level count of an image, its only pixel and the number of extensions. The
    // largest image needs 1 GiB, or 2 GiB with half floats. Only the length of the file refuses it.
    for (const auto format : {raysynapse::render::Format::rgba8, raysynapse::render::Format::rgba16f}) {
        auto image = packOf({.textures = 1});
        const auto at = image.size() - 24;
        writeU32(image, at, 16384), writeU32(image, at + 4, 16384), writeU32(image, at + 8, static_cast<uint32_t>(format));
        checkContains(expectFailure([&] { (void)loadScene(image); }, "image larger than its file"), "Truncated asset pack", "image larger than its file");
    }
    // 65537 draws of the same 65538 indices.
    checkContains(expectFailure([&] { (void)loadScene(packOf({.draws = 65537, .indices = 65538})); }, "index total"),
                  "more than 4294967295 indices together", "index total");
}

void fuzzScenePack(const std::vector<std::byte>& valid) {
    auto tryLoad = [](std::span<const std::byte> data) {
        try {
            auto scene = loadScene(data);
            // If a mutated pack still validates as legal, verify all references stay in bounds.
            for (const auto& draw : scene.draws) {
                check(draw.node < scene.nodes.size() && draw.material < scene.materials.size(),
                      "Fuzz draw out of range");
                check(draw.firstIndex <= scene.indices.size() &&
                          draw.indexCount <= scene.indices.size() - draw.firstIndex,
                      "Fuzz draw index range out of bounds");
            }
            for (const auto idx : scene.indices)
                check(idx < scene.vertices.size(), "Fuzz index out of range");
            for (const auto& material : scene.materials)
                for (const int map : material.lobes.maps())
                    check(map >= -1 && map < static_cast<int>(scene.textures.size()), "Fuzz lobe map out of range");
        } catch (const std::runtime_error&) {
            // Expected rejection.
        }
    };

    // Exhaustive prefix truncations: every length 0..size-1 must reject cleanly.
    for (size_t len = 0; len < valid.size(); ++len) {
        (void)expectFailure([&] { (void)loadScene(std::span(valid).first(len)); }, "prefix truncation");
    }

    // Single-bit flips: all 8 bits at every byte offset across the entire pack (M6).
    std::vector<std::byte> mutated = valid;
    for (size_t i = 0; i < valid.size(); ++i) {
        for (int b = 0; b < 8; ++b) {
            mutated[i] = valid[i] ^ static_cast<std::byte>(1u << b);
            tryLoad(mutated);
            mutated[i] = valid[i];
        }
    }

    // Deterministic PRNG multi-byte mutations, count overflows, and trailing junk.
    uint64_t rng = 0x52415953594e4150ULL;
    auto next = [&]() {
        rng ^= rng << 13;
        rng ^= rng >> 7;
        rng ^= rng << 17;
        return rng;
    };
    for (int trial = 0; trial < 2000; ++trial) {
        mutated = valid;
        const auto mode = next() % 5;
        if (mode == 0) {
            const size_t flips = 1 + (next() % 6);
            for (size_t f = 0; f < flips; ++f) {
                const size_t pos = static_cast<size_t>(next() % mutated.size());
                mutated[pos] ^= static_cast<std::byte>(1u << (next() % 8));
            }
        } else if (mode == 1) {
            // Overwrite a 4-byte word with extreme boundary counts or NaN.
            const size_t pos = static_cast<size_t>(next() % (mutated.size() - 3));
            constexpr std::array<uint32_t, 5> extremes{0u, 1u, 0x7fffffffu, 0xffffffffu, 0x7fc00000u};
            writeU32(mutated, pos, extremes[static_cast<size_t>(next() % extremes.size())]);
        } else if (mode == 2) {
            const size_t cut = static_cast<size_t>(next() % mutated.size());
            mutated.resize(cut);
        } else if (mode == 3) {
            const size_t extra = 1 + static_cast<size_t>(next() % 32);
            for (size_t e = 0; e < extra; ++e)
                mutated.push_back(static_cast<std::byte>(next() & 0xffu));
        } else {
            // Mutate header version / feature / toolRevision length bytes specifically.
            const size_t pos = static_cast<size_t>(next() % std::min<size_t>(mutated.size(), 48));
            mutated[pos] = static_cast<std::byte>(next() & 0xffu);
        }
        tryLoad(mutated);
    }
}
} // namespace

int main(int argc, char** argv) try {
    check(argc == 2, "Usage: raysynapse-pack-stability-tests <studio.pack>");
    const std::filesystem::path path(argv[1]);
    const auto bytes = readAll(path);
    testMetadataAndErrors(path, bytes);
    testCounts();
    fuzzScenePack(bytes);
    fuzzScenePack(packOf({.nodes = 2, .draws = 2, .materials = 2, .textures = 2}));
    const std::array<float, 4> lobes{0.5f, 0.2f, 0.3f, 0.1f};
    fuzzScenePack(withExtension(bytes, "LOBE", 2u, ExtensionFlag::none, std::as_bytes(std::span(lobes))));
    testLobeChunk(bytes);
    testCoatChunk(bytes);
    testWettingChunk(bytes);
    testLevelChunk(bytes);
    testClusterChunk(bytes);
    fuzzScenePack(withExtension(bytes, "LOBE", 1u, ExtensionFlag::none, lobePayload()));
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
