#include "pack.hpp"
#include "../render/renderer.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <iostream>
#include <iterator>

namespace {
using namespace engine::assets;

void rejects(auto read) {
    try {
        read();
    } catch (const std::runtime_error&) {
        return;
    }
    throw std::runtime_error("Accepted malformed pack");
}

void verify(const std::filesystem::path& path) {
    auto scene = loadScene(path, {.reserve = {8, 24}, .validateSurface = true});
    require(scene.thin.empty() && loadScene(path, {.deriveThinFeatures = true}).thin.empty(),
            "Ordinary square cards stay unchanged with automatic width derivation");
    require(scene.nodes.size() == 2 && scene.draws.size() == 2 && scene.materials.size() == 2 &&
                scene.textures.size() == 1,
            "Expected two cards and one shared texture");
    require(scene.vertices.capacity() >= scene.vertices.size() + 8 &&
                scene.indices.capacity() >= scene.indices.size() + 24,
            "Missing requested reserve");
    const auto& image = scene.textures.front();
    require(image.width == 4 && image.height == 4 && image.format == engine::render::Format::srgb8 &&
                image.bytes.size() >= 64 && image.bytes[0] == 128 && image.bytes[4] == 255,
            "Wrong texels");
    for (unsigned i = 0; i < 2; ++i) {
        const auto& draw = scene.draws[i];
        const auto& m = scene.materials[draw.material];
        require(draw.indexCount == 6 && m.albedo == 0 && m.normal == -1 && m.orm == -1 && m.doubleSided &&
                    !m.blend && m.base[2 * i] == 1.f && m.base.g < .05f,
                "Wrong binding");
        const auto& node = scene.nodes[draw.node];
        require(std::abs(node.world[3].x - (i == 0 ? -.65f : .65f)) < .0001f, "Lost transform");
    }
    engine::render::Renderer<> renderer(scene);
    const auto& frame =
        renderer.prepare({.camera = {{0, 0, 3}, {0, 0, -1}, 1.f, 1.f, .1f, 20}, .width = 512, .height = 512});
    require(frame.opaque.size() == 2 && frame.transparent.empty(), "Pack failed render preparation");

    rejects([&] { (void)loadScene(path, {.magic = "UNKNOWN1"}); });
    rejects([&] { (void)loadScene(path, {.expectedVertices = 9999}); });
    rejects([&] { (void)loadScene(path, {.minimumTextures = 2}); });
    rejects([&] { (void)loadScene(path, {.coordinateLimit = .25f}); });
    std::ifstream input(path, std::ios::binary);
    std::string bytes(std::istreambuf_iterator<char>(input), {});
    const auto invalid = path.string() + ".invalid";
    auto corrupt = [&](const std::string& data, bool strict = false) {
        std::ofstream(invalid, std::ios::binary)
            .write(data.data(), static_cast<std::streamsize>(data.size()));
        rejects([&] { (void)loadScene(invalid, {.validateSurface = strict}); });
    };
    corrupt(bytes.substr(0, bytes.size() - 1));
    corrupt(bytes + "x");
    auto badCount = [&](size_t offset, uint32_t count) {
        auto bad = bytes;
        std::memcpy(&bad.at(offset), &count, sizeof(count));
        corrupt(bad);
    };
    const auto isV2 = bytes.size() >= 24 && bytes.substr(0, 8) == "SCENE002";
    uint32_t revLen = 0;
    if (isV2)
        std::memcpy(&revLen, &bytes.at(20), sizeof(revLen));
    const size_t countsOffset = isV2 ? 24u + revLen : 8u;
    const size_t recordsOffset = countsOffset + 24u;
    const size_t trailerBytes = isV2 ? 4u : 0u;

    badCount(countsOffset + 0, 65536); // Legal count with nowhere near enough data.
    badCount(countsOffset + 8, 16384);
    badCount(countsOffset + 12, 4097);
    badCount(countsOffset + 16, 16'000'001);
    badCount(countsOffset + 20, 96'000'001);
    // Albedo follows eleven factors. The image table only contains index zero.
    const auto material = bytes.find(scene.materials.front().name, recordsOffset);
    require(material != std::string::npos, "Missing material name");
    const auto map = material + scene.materials.front().name.size() + 11 * sizeof(float);
    bytes.at(map) = 1;
    corrupt(bytes);
    bytes.at(map) = 0;
    // Both generators end the image table with the single shared card map.
    const auto format = bytes.size() - trailerBytes - image.bytes.size() - 8;
    const auto mesh = format - 8 - image.name.size() - 4 - scene.indices.size() * sizeof(uint32_t) -
                      scene.vertices.size() * sizeof(engine::render::Vertex);
    auto replace = [&](size_t offset, const auto& value, bool strict = true) {
        std::string changed = bytes;
        std::memcpy(&changed.at(offset), &value, sizeof(value));
        corrupt(changed, strict);
    };
    replace(format, uint32_t{}); // Albedo cannot be linear here.
    {
        std::string unknownFmt = bytes;
        const uint32_t bogus = 99u;
        std::memcpy(&unknownFmt.at(format), &bogus, sizeof(bogus));
        bool named = false;
        try {
            (void)loadScene(std::as_bytes(std::span(unknownFmt)));
        } catch (const std::runtime_error& e) {
            named = std::string_view(e.what()).find("unknown(99)") != std::string_view::npos;
        }
        require(named, "Unknown texture format must be rejected by name");
    }
    replace(format - 8, 16385u, false);
    replace(format + 4, 33u, false);
    replace(map + 4, int32_t{}); // Normal map cannot point at the sRGB image.
    replace(map - 16, -1.f);     // Roughness.
    replace(mesh, 2.f);          // Position lies outside the declared local AABB.
    replace(mesh + 5 * sizeof(float), 0.f);
    replace(mesh + 11 * sizeof(float), 0.f);
    replace(mesh + 12 * sizeof(float), 2.f);
    for (const auto lane : {3, 6, 9, 15})
        replace(mesh + lane * sizeof(float), std::numeric_limits<float>::quiet_NaN());
    // Make the first node its own parent. Locate the field after the variable-length name.
    const auto nodeName = bytes.find(scene.nodes.front().name, recordsOffset);
    require(nodeName != std::string::npos, "Missing node name");
    std::fill_n(bytes.begin() + nodeName + scene.nodes.front().name.size(), 4, char{});
    corrupt(bytes);
    std::filesystem::remove(invalid);
}
void verifyFiltered(const std::filesystem::path& directory) {
    for (auto file : {"panels-filtered.pack", "dial-filtered.pack", "alias.pack"}) {
        const auto path = directory / file;
        auto scene = loadScene(path, {.validateSurface = true});
        require(scene.textures.size() >= 2 && scene.materials.size() >= 3, "Missing calibrated surface");
        engine::render::Renderer<> renderer(scene);
        const auto& frame =
            renderer.prepare({.camera = {{0, 0, 3}, {0, 0, -1}, .6981317f, 16.f / 9, .01f, 50.f},
                              .width = 1672,
                              .height = 941});
        require(frame.opaque.size() + frame.transparent.size() == scene.draws.size(),
                "Surface lost in frame preparation");
        if (scene.materials.front().name == "Opaque") {
            const auto& colour = scene.textures[scene.materials.front().albedo];
            require(colour.levels == 8 && colour.bytes.at(colour.bytes.size() - 4) == 188,
                    "Opaque mip used unused alpha");
            const auto& satin = scene.materials.at(1);
            require(satin.normal >= 0 && satin.orm >= 0 && satin.roughness == 1,
                    "Missing roughness response");
            const auto& orm = scene.textures[satin.orm];
            require(orm.bytes.at(1) == 54 && orm.bytes.at(orm.bytes.size() - 3) > 54,
                    "Normal variance missing from roughness");
        }
    }
}

void verifyPlain(const std::filesystem::path& path) {
    const auto plain = loadScene(path);
    require(plain.textures.empty() && plain.materials.size() == 1 && plain.materials[0].albedo == -1 &&
                plain.nodes.size() == 2 && plain.nodes[0].world[3].x == 250.f &&
                plain.vertices.front().normal.z == 1.f,
            "Expected an untextured scene with a default material and large coordinates");
    rejects([&] { (void)loadScene(path, {.minimumTextures = 1}); });
    rejects([&] { (void)loadScene(path, {.coordinateLimit = 200.f}); });
}
} // namespace

// Packs from lobes-tests.mjs: the LOBE chunk loads into Material::lobes, a stock pack has
// none, and a damaged chunk is refused. Damaged synthetic chunks are in stability-tests.cpp.
static void verifyLobes(const std::filesystem::path& dir) {
    // The LOBE chunk header: tag, version 1, flags 0. No fixture name contains these bytes.
    const std::string lobeHeader("LOBE\x01\0\0\0\0\0\0\0", 12);
    const auto scene = loadScene(dir / "all.pack");
    const auto find = [&](std::string_view name) -> const engine::render::Material& {
        const auto it = std::ranges::find(scene.materials, name, &engine::render::Material::name);
        require(it != scene.materials.end(), "Missing lobe fixture material");
        return *it;
    };
    const auto& glass = find("Glass").lobes;
    require(glass.transmission == 1 && std::abs(glass.ior - 1.33f) < 1e-6f && glass.thickness == .5f &&
                std::abs(glass.attenuationDistance - .4f) < 1e-6f && glass.attenuationColour.g == .5f,
            "Glass lobes");
    const auto& cloth = find("Cloth").lobes;
    require(std::abs(cloth.sheenColour.r - .9f) < 1e-6f && std::abs(cloth.sheenRoughness - .6f) < 1e-6f &&
                cloth.transmission == 0,
            "Cloth lobes");
    const auto& metal = find("Brushed metal").lobes;
    require(std::abs(metal.anisotropy - .8f) < 1e-6f && metal.anisotropyRotation == .5f, "Brushed lobes");
    require(!find("Floor").lobes.active(), "The floor is stock");
    // The COAT chunk beside the LOBE chunk, and alone.
    const auto& every = find("Every lobe");
    require(every.coat == .75f && every.lobes.coatRoughness == .125f && every.lobes.transmission == 1 &&
                every.lobes.sheenColour.r > 0,
            "A coat over other lobes");
    require(find("Glass").coat == -1 && glass.coatRoughness == -1, "Glass has no coat");
    const auto painted = loadScene(dir / "paint.pack");
    const auto& paint = painted.materials.at(0);
    require(paint.name == "Paint" && paint.coat == 1 && paint.lobes.active() && paint.lobes.coatRoughness == .25f &&
                paint.lobes.coatNormalScale == .5f && paint.lobes.coatMap >= 0 && paint.lobes.coatRoughnessMap >= 0 &&
                paint.lobes.coatNormalMap >= 0,
            "Paint coat");
    require(painted.materials.at(1).coat == .5f && painted.materials.at(1).lobes.coatRoughness == 0 &&
                painted.materials.at(1).lobes.coatMap == -1,
            "Varnish coat");
    require(painted.materials.at(2).coat == -1 && !painted.materials.at(2).lobes.active(), "A coat of strength 0");
    // The maps of the patterned materials, uncompressed and UASTC. The anisotropy map
    // is on UV1 and stays -1.
    for (const auto* name : {"maps-fast.pack", "maps-compressed.pack"}) {
        const auto maps = loadScene(dir / name);
        const auto& cloth = std::ranges::find(maps.materials, "Patterned cloth", &engine::render::Material::name)->lobes;
        const auto& lacquer =
            std::ranges::find(maps.materials, "Patterned lacquer", &engine::render::Material::name)->lobes;
        require(cloth.transmissionMap >= 0 && cloth.sheenColourMap >= 0 && cloth.sheenRoughnessMap >= 0 &&
                    lacquer.specularMap >= 0 && lacquer.specularColourMap >= 0 && lacquer.anisotropyMap == -1 &&
                    cloth.specularMap == -1,
                "Lobe maps");
        require(maps.textures[size_t(cloth.sheenColourMap)].format != maps.textures[size_t(cloth.transmissionMap)].format,
                "Colour and linear lobe maps share a format");
        std::ifstream input(dir / name, std::ios::binary);
        std::string bytes(std::istreambuf_iterator<char>(input), {});
        const auto at = bytes.find(lobeHeader);
        require(at != std::string::npos, "Missing LOBE chunk");
        const int32_t outside = int32_t(maps.textures.size());
        std::memcpy(bytes.data() + at + 20 + 4 + 17 * 4, &outside, 4); // First record's transmission map.
        const auto invalid = (dir / "maps.invalid").string();
        std::ofstream(invalid, std::ios::binary).write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        rejects([&] { (void)loadScene(invalid); });
    }
    const auto plain = loadScene(dir / "plain.pack");
    require(!plain.materials.front().lobes.active(), "A stock pack has no lobes");

    std::ifstream input(dir / "all.pack", std::ios::binary);
    const std::string bytes(std::istreambuf_iterator<char>(input), {});
    const auto at = bytes.find(lobeHeader);
    require(at != std::string::npos, "Missing LOBE chunk");
    const size_t record = at + 20; // After the 16-byte chunk header and the record count.
    const auto invalid = (dir / "all.invalid").string();
    const auto corrupt = [&](std::string data) {
        std::ofstream(invalid, std::ios::binary).write(data.data(), static_cast<std::streamsize>(data.size()));
        rejects([&] { (void)loadScene(invalid); });
    };
    corrupt(bytes.substr(0, bytes.size() - 1)); // Truncated
    corrupt(bytes + "x");                       // Trailing data after the table
    auto repeated = bytes; // The second record names the first record's material.
    std::memcpy(repeated.data() + record + 96, repeated.data() + record, 4);
    corrupt(repeated);
    auto ior = bytes; // ior 0.5 in the first record
    const float half = .5f;
    std::memcpy(ior.data() + record + 4 + 4, &half, 4);
    corrupt(ior);
    // Negative control: an unchanged copy loads.
    std::ofstream(invalid, std::ios::binary).write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    (void)loadScene(invalid);
    std::filesystem::remove(invalid);
}

int main(int argc, char** argv) try {
    if (argc == 3 && std::string_view(argv[1]) == "--lobes") {
        verifyLobes(argv[2]);
        return 0;
    }
    if (argc == 3 && std::string_view(argv[1]) == "--surfaces") {
        verifyFiltered(argv[2]);
        return 0;
    }
    engine::assets::require(argc == 2 || argc == 3, "Expected one or two scene pack paths");
    verify(argv[1]);
    if (argc == 3)
        verifyPlain(argv[2]);
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
