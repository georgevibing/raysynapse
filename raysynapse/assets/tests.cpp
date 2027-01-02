#include "pack.hpp"
#include "../render/renderer.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <iostream>
#include <iterator>
#ifndef __EMSCRIPTEN__
#include <chrono>
#include <thread>
#endif

namespace {
using namespace raysynapse::assets;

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
    require(image.width == 4 && image.height == 4 && image.format == raysynapse::render::Format::srgb8 &&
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
    raysynapse::render::Renderer<> renderer(scene);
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
    const auto memory = std::as_bytes(std::span(bytes));
    const ReadOptions defer{.deferTextureBytes = image.bytes.size()};
    require(loadScene(memory, defer).textures.front().bytes == image.bytes, "A borrowed input must remain independent");
    require(loadScene(path, {.deferTextureBytes = image.bytes.size() + 1}).textures.front().bytes == image.bytes,
            "Small textures stay resident");
    auto other = loadScene(path, defer).textures.front();
#ifdef __EMSCRIPTEN__
    require(!other.source && other.bytes == image.bytes, "A browser keeps the complete image");
#else
    require(other.source && other.bytes.empty() && other.byteCount() == image.bytes.size(), "Expected an image source");
    for (int pass = 0; pass < 2; ++pass) {
        auto copy = other;
        copy.materialize();
        require(copy.bytes == image.bytes && !copy.source, "Every mip must survive a repeat upload");
    }
    {
        std::atomic<bool> stop{true};
        CancelScope cancel(stop);
        rejects([&] { other.materialize(); });
        require(other.source && other.bytes.empty(), "Cancelled image must stay reloadable");
    }
    other.materialize();
    require(other.bytes == image.bytes, "Retry after cancellation");
    std::filesystem::copy_file(path, invalid, std::filesystem::copy_options::overwrite_existing);
    auto missed = loadScene(invalid, defer).textures.front();
    std::filesystem::remove(invalid);
    rejects([&] { missed.materialize(); });
    require(missed.source && missed.bytes.empty(), "Failed restore must not replace the source");
#endif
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
#ifndef __EMSCRIPTEN__
    // Vary the mip layout in the same fixture. A four-byte suffix need not be a 1x1 texel.
    using raysynapse::render::Format;
    const auto checkTail = [&](Format kind, uint32_t side, uint32_t levels, bool keep) {
        const std::array<uint32_t, 4> header{side, side, uint32_t(kind), levels};
        const std::array<std::uint8_t, 4> last{31, 93, 227, 7};
        const auto size = std::size_t(raysynapse::render::textureByteSize(kind, side, side, levels));
        auto data = bytes;
        std::memcpy(&data.at(format - 8), header.data(), sizeof(header));
        data.replace(format + 8, image.bytes.size(), size, char{});
        std::memcpy(&data.at(format + 8 + size - last.size()), last.data(), last.size());
        std::ofstream(invalid, std::ios::binary).write(data.data(), static_cast<std::streamsize>(data.size()));
        auto skipped = loadScene(invalid, {.deferTextureBytes = 1}).textures.front();
        require(skipped.source && skipped.source->lastTexel().empty(), "Deferred textures still skip all levels by default");
        auto loaded = loadScene(invalid, {.deferTextureBytes = 1, .keepLastTexel = true}).textures.front();
        const auto source = loaded.source;
        require(source && loaded.bytes.empty() && source->size() == size, "The complete image stays deferred");
        const auto tail = source->lastTexel();
        require(keep ? std::ranges::equal(tail, last) : tail.empty(), "Unexpected deferred last texel");
        loaded.materialize();
        require(loaded.bytes.size() == size && !std::memcmp(loaded.bytes.data(), data.data() + format + 8, size),
                "Caching a texel must preserve all mip bytes and the original file offset");
        std::filesystem::remove(invalid);
        require(keep ? std::ranges::equal(tail, last) : tail.empty(), "The source owns the cached texel");
    };
    checkTail(Format::srgb8, 4, 3, true);
    checkTail(Format::rgba8, 4, 3, true);
    checkTail(Format::rgba8, 1, 1, true);
    checkTail(Format::srgb8, 4, 2, false);
    checkTail(Format::rgba16f, 4, 3, false);
    checkTail(Format::bc7srgb, 4, 3, false);
#endif
    const auto mesh = format - 8 - image.name.size() - 4 - scene.indices.size() * sizeof(uint32_t) -
                      scene.vertices.size() * sizeof(raysynapse::render::Vertex);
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
        raysynapse::render::Renderer<> renderer(scene);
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

void verifyStreamPack(const std::filesystem::path& directory) {
    using raysynapse::render::Format;
    using raysynapse::render::clusters::Source;

    struct TexSpec {
        std::string name;
        uint32_t width, height, levels;
        Format format;
        uint8_t seed;
    };
    struct MatSpec {
        std::string name;
        int32_t albedo, normal, orm;
    };
    const std::vector<TexSpec> texSpecs{
        {"Tex0", 16, 16, 5, Format::srgb8, 1},
        {"T1", 16, 16, 5, Format::rgba8, 2},
        {"B2", 32, 16, 6, Format::bc7srgb, 3},
        {"UnalignedBC7", 12, 12, 4, Format::bc7, 4},
        {"OneLevel", 16, 16, 1, Format::rgba8, 5},
        {"Unused", 16, 16, 5, Format::srgb8, 6},
    };
    const std::vector<MatSpec> matSpecs{
        {"M0", 0, 1, -1},
        {"M1", 2, 3, 4},
    };

    const auto buildPack = [&](bool withLobe, std::vector<std::size_t>& payloadOffsets,
                               std::vector<std::vector<uint8_t>>& expectedTex) {
        std::vector<uint8_t> out;
        const auto pushBytes = [&](const void* ptr, std::size_t n) {
            const auto at = out.size();
            out.resize(at + n);
            if (n)
                std::memcpy(out.data() + at, ptr, n);
        };
        const auto pushU32 = [&](uint32_t v) { pushBytes(&v, sizeof(v)); };
        const auto pushI32 = [&](int32_t v) { pushBytes(&v, sizeof(v)); };
        const auto pushF32 = [&](float v) { pushBytes(&v, sizeof(v)); };
        const auto pushStr = [&](std::string_view s) {
            pushU32(static_cast<uint32_t>(s.size()));
            pushBytes(s.data(), s.size());
        };

        pushBytes("SCENE002", 8);
        pushU32(2u); // version
        pushU32(0u); // requiredFeatures
        pushU32(0u); // headerFlags
        pushStr(""); // toolRevision

        pushU32(1u); // nodes
        pushU32(1u); // draws
        pushU32(static_cast<uint32_t>(matSpecs.size()));
        pushU32(static_cast<uint32_t>(texSpecs.size()));
        pushU32(3u); // vertices
        pushU32(3u); // indices

        // Node 0: odd name length forces odd byte alignment for subsequent texture payloads.
        pushStr("R");
        pushI32(-1);
        const glm::mat4 identity(1.f);
        pushBytes(&identity, sizeof(identity));

        // Draw 0
        const raysynapse::render::Draw draw{0u, 0u, 0u, 3u, glm::vec3(0.f), glm::vec3(1.f, 1.f, 0.f)};
        pushBytes(&draw, sizeof(draw));

        // Materials
        for (const auto& m : matSpecs) {
            pushStr(m.name);
            const glm::vec4 base(1.f);
            const glm::vec3 emissive(0.f);
            pushBytes(&base, sizeof(base));
            pushBytes(&emissive, sizeof(emissive));
            pushF32(0.5f); // roughness
            pushF32(0.f);  // metallic
            pushF32(1.f);  // normalScale
            pushF32(0.f);  // cutoff
            pushI32(m.albedo);
            pushI32(m.normal);
            pushI32(m.orm);
            pushU32(0u); // blend
            pushU32(0u); // doubleSided
        }

        // Vertices and indices
        const std::array<raysynapse::render::Vertex, 3> verts{{
            {{0.f, 0.f, 0.f}, {0.f, 0.f, 1.f}, {0.f, 0.f}, {1.f, 0.f, 0.f, 1.f}, {1.f, 1.f, 1.f, 1.f}},
            {{1.f, 0.f, 0.f}, {0.f, 0.f, 1.f}, {1.f, 0.f}, {1.f, 0.f, 0.f, 1.f}, {1.f, 1.f, 1.f, 1.f}},
            {{0.f, 1.f, 0.f}, {0.f, 0.f, 1.f}, {0.f, 1.f}, {1.f, 0.f, 0.f, 1.f}, {1.f, 1.f, 1.f, 1.f}},
        }};
        pushBytes(verts.data(), sizeof(verts));
        const std::array<uint32_t, 3> indices{0u, 1u, 2u};
        pushBytes(indices.data(), sizeof(indices));

        payloadOffsets.clear();
        expectedTex.clear();
        for (const auto& t : texSpecs) {
            pushStr(t.name);
            pushU32(t.width);
            pushU32(t.height);
            pushU32(static_cast<uint32_t>(t.format));
            pushU32(t.levels);
            payloadOffsets.push_back(out.size());
            const auto size = static_cast<std::size_t>(raysynapse::render::textureByteSize(t.format, t.width, t.height, t.levels));
            std::vector<uint8_t> pixels(size);
            for (std::size_t i = 0; i < size; ++i)
                pixels[i] = static_cast<uint8_t>((i * 131u + static_cast<std::size_t>(t.seed) * 37u + (i >> 8)) & 0xffu);
            pushBytes(pixels.data(), pixels.size());
            expectedTex.push_back(std::move(pixels));
        }

        if (!withLobe) {
            pushU32(0u);
        } else {
            pushU32(2u);
            pushBytes("LOBE", 4);
            pushU32(1u);   // chunkVersion
            pushU32(0u);   // flags
            pushU32(100u); // byteLength: 4 + 96
            pushU32(1u);   // records
            pushU32(0u);   // material 0
            const std::array<float, 17> factors{1.f, 1.5f, 0.f, 1.f, 1.f, 1.f, 0.f, 0.f, 0.f,
                                                0.f, 0.f,  1.f, 1.f, 1.f, 1.f, 0.f, 0.f};
            for (float f : factors)
                pushU32(std::bit_cast<uint32_t>(f));
            pushI32(0); // transmissionMap -> texture 0
            for (int i = 0; i < 5; ++i)
                pushI32(-1);

            pushBytes("COAT", 4);
            pushU32(1u);  // chunkVersion
            pushU32(0u);  // flags
            pushU32(32u); // byteLength: 4 + 28
            pushU32(1u);  // records
            pushU32(0u);  // material 0
            for (float f : {1.f, 0.25f, 1.f})
                pushU32(std::bit_cast<uint32_t>(f));
            pushI32(1); // coatMap -> texture 1
            pushI32(-1);
            pushI32(-1);
        }
        return out;
    };

    const auto writeBytes = [](const std::filesystem::path& file, const std::vector<uint8_t>& data) {
        std::ofstream out(file, std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
        require(out.good(), "Cannot write stream pack test fixture");
    };

    const auto packPath = directory / "raysynapse-stream-inline.pack";
    const auto lobePath = directory / "raysynapse-stream-inline-lobe.pack";
    const auto truncPath = directory / "raysynapse-stream-inline-trunc.pack";
    const auto missingPath = directory / "raysynapse-stream-inline-missing.pack";
    const auto corruptPath = directory / "raysynapse-stream-inline-corrupt.pack";
    const auto replacePath = directory / "raysynapse-stream-inline-replace.pack";
    const auto asidePath = directory / "raysynapse-stream-inline-aside.pack";
    struct Cleanup {
        std::array<std::filesystem::path, 7> files;
        ~Cleanup() {
            std::error_code ec;
            for (const auto& f : files)
                std::filesystem::remove(f, ec);
        }
    } cleanup{{packPath, lobePath, truncPath, missingPath, corruptPath, replacePath, asidePath}};

    std::vector<std::size_t> offsets;
    std::vector<std::vector<uint8_t>> expectedTex;
    const auto packData = buildPack(false, offsets, expectedTex);
    require(offsets.size() == texSpecs.size() && (offsets[0] % 4) == 1 && (offsets[1] % 4) == 3 && (offsets[2] % 4) == 1,
            "Expected odd byte offsets for streamed test textures");
    writeBytes(packPath, packData);

    const auto baseline = loadScene(packPath, {.validateSurface = true});
    require(baseline.textures.size() == texSpecs.size(), "Unexpected texture count in stream fixture");
    for (std::size_t i = 0; i < texSpecs.size(); ++i)
        require(!baseline.textures[i].finer && !baseline.textures[i].source && baseline.textures[i].bytes == expectedTex[i],
                "Default load must keep all textures fully resident");

    // Byte input always keeps owned bytes even when streamTextureBytes is set.
    const auto fromMem = loadScene(std::as_bytes(std::span(packData)), {.validateSurface = true, .streamTextureBytes = 84});
    for (std::size_t i = 0; i < texSpecs.size(); ++i)
        require(!fromMem.textures[i].finer && !fromMem.textures[i].source && fromMem.textures[i].bytes == expectedTex[i],
                "Byte input must keep textures fully resident");

#ifdef __EMSCRIPTEN__
    const auto webScene = loadScene(packPath, {.validateSurface = true, .streamTextureBytes = 84});
    for (std::size_t i = 0; i < texSpecs.size(); ++i)
        require(!webScene.textures[i].finer && !webScene.textures[i].source && webScene.textures[i].bytes == expectedTex[i],
                "Browser build must keep textures fully resident");
#else
    const auto pollRead = [](Source& src, uint64_t at, uint32_t words, std::vector<uint32_t>& out) {
        src.ask(at, words);
        for (int tries = 0; tries < 5000; ++tries) {
            const auto state = src.take(at, out);
            if (state != Source::State::reading)
                return state;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return Source::State::reading;
    };

    const auto restoreExact = [&](const raysynapse::render::Texture& tex) {
        require(tex.finer && tex.finer->source && !tex.source, "Expected streamed texture with FinerLevels");
        const auto& finer = *tex.finer;
        // Queue all levels first to exercise concurrent multi-level async requests on one shared source.
        for (const auto& away : finer.away)
            finer.source->ask(away.at, away.words);
        std::vector<uint8_t> restored;
        for (const auto& away : finer.away) {
            std::vector<uint32_t> words;
            Source::State state = Source::State::reading;
            for (int tries = 0; tries < 5000; ++tries) {
                state = finer.source->take(away.at, words);
                if (state != Source::State::reading)
                    break;
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            require(state == Source::State::ready && words.size() == away.words &&
                        raysynapse::render::clusters::checksum(words) == away.sum,
                    "Streamed mip level did not arrive with matching checksum");
            const auto raw = std::as_bytes(std::span<const uint32_t>(words));
            const auto at = restored.size();
            restored.resize(at + raw.size());
            std::memcpy(restored.data() + at, raw.data(), raw.size());
        }
        restored.insert(restored.end(), tex.bytes.begin(), tex.bytes.end());
        return restored;
    };

    // 1. Two odd-offset uncompressed textures + block-aligned BC7 stream over ONE shared Source;
    //    unaligned BC7, single-level and unreferenced textures stay fully resident.
    {
        const auto streamed = loadScene(packPath, {.validateSurface = true, .streamTextureBytes = 84});
        const auto& t0 = streamed.textures[0];
        const auto& t1 = streamed.textures[1];
        const auto& t2 = streamed.textures[2];
        require(t0.finer && t1.finer && t2.finer && !t0.source && !t1.source && !t2.source,
                "Eligible textures must stream into FinerLevels");
        require(t0.finer->source == t1.finer->source && t0.finer->source == t2.finer->source,
                "Streamed textures from one pack must share one Source");
        require(t0.width == 4 && t0.height == 4 && t0.levels == 3 && t0.bytes.size() == 84 &&
                    t0.finer->width == 16 && t0.finer->height == 16 && t0.finer->levels == 5 &&
                    t0.finer->away.size() == 2 && t0.finer->bc7.empty(),
                "Wrong resident tail or FinerLevels metadata for texture 0");
        require(t1.width == 4 && t1.height == 4 && t1.levels == 3 && t1.bytes.size() == 84 &&
                    t1.finer->width == 16 && t1.finer->height == 16 && t1.finer->levels == 5 &&
                    t1.finer->away.size() == 2 && t1.finer->bc7.empty(),
                "Wrong resident tail or FinerLevels metadata for texture 1");
        require(t2.width == 8 && t2.height == 4 && t2.levels == 4 && t2.bytes.size() == 80 &&
                    t2.finer->width == 32 && t2.finer->height == 16 && t2.finer->levels == 6 &&
                    t2.finer->away.size() == 2,
                "Block texture must keep block-aligned resident tail");
        for (const std::size_t idx : {std::size_t{3}, std::size_t{4}, std::size_t{5}})
            require(!streamed.textures[idx].finer && !streamed.textures[idx].source &&
                        streamed.textures[idx].bytes == expectedTex[idx],
                    "Ineligible texture must stay fully resident");

        require(restoreExact(t0) == expectedTex[0], "Texture 0 roundtrip bytes differ");
        require(restoreExact(t1) == expectedTex[1], "Texture 1 roundtrip bytes differ");
        require(restoreExact(t2) == expectedTex[2], "Texture 2 roundtrip bytes differ");

        // Taken reads are forgotten; dropped reads (including rapid churn) are forgotten; out-of-bounds/wrong-size fail.
        std::vector<uint32_t> scratch;
        require(t0.finer->source->take(t0.finer->away[0].at, scratch) == Source::State::none,
                "Taken range must be forgotten");
        t0.finer->source->drop(999999u); // Dropping an absent key is a safe no-op.
        for (int churn = 0; churn < 128; ++churn) {
            t0.finer->source->ask(t0.finer->away[0].at, t0.finer->away[0].words);
            t1.finer->source->ask(t1.finer->away[0].at, t1.finer->away[0].words);
            t0.finer->source->drop(t0.finer->away[0].at);
            t1.finer->source->drop(t1.finer->away[0].at);
        }
        require(t0.finer->source->take(t0.finer->away[0].at, scratch) == Source::State::none &&
                    t1.finer->source->take(t1.finer->away[0].at, scratch) == Source::State::none,
                "Dropped ranges must be forgotten");
        require(restoreExact(t0) == expectedTex[0] && restoreExact(t1) == expectedTex[1],
                "Ranges must remain readable after repeated drop cancellation");
        require(pollRead(*t0.finer->source, 999999u, 4u, scratch) == Source::State::failed &&
                    !t0.finer->source->error().empty(),
                "Out-of-bounds range must fail");
        require(pollRead(*t0.finer->source, t0.finer->away[0].at, t0.finer->away[0].words + 1u, scratch) ==
                        Source::State::failed &&
                    !t0.finer->source->error().empty(),
                "Mismatched range length must fail");
    }

    // 2. Target of 1 byte releases down to 1x1 for uncompressed and stops at 8x4 for 32x16 BC7.
    {
        const auto tiny = loadScene(packPath, {.streamTextureBytes = 1});
        require(tiny.textures[0].width == 1 && tiny.textures[0].height == 1 && tiny.textures[0].levels == 1 &&
                    tiny.textures[0].bytes.size() == 4 && tiny.textures[0].finer->away.size() == 4,
                "Uncompressed texture should release all mips above 1x1");
        require(tiny.textures[2].width == 8 && tiny.textures[2].height == 4 && tiny.textures[2].levels == 4 &&
                    tiny.textures[2].finer->away.size() == 2,
                "Block texture must not release past block-aligned tail");
        require(restoreExact(tiny.textures[0]) == expectedTex[0], "Full-chain 1x1 tail roundtrip differs");
        require(restoreExact(tiny.textures[2]) == expectedTex[2], "Block-limited tail roundtrip differs");
    }

    // 3. Large target keeps all textures resident; deferTextureBytes and pages take precedence.
    {
        const auto resident = loadScene(packPath, {.streamTextureBytes = 100000});
        for (std::size_t i = 0; i < texSpecs.size(); ++i)
            require(!resident.textures[i].finer && resident.textures[i].bytes == expectedTex[i],
                    "Textures within target must stay resident");

        auto deferred = loadScene(packPath, {.deferTextureBytes = 1, .streamTextureBytes = 84});
        for (std::size_t i = 0; i < texSpecs.size(); ++i) {
            require(deferred.textures[i].source && deferred.textures[i].bytes.empty() && !deferred.textures[i].finer,
                    "deferTextureBytes must remain unaffected when streamTextureBytes is also set");
            deferred.textures[i].materialize();
            require(deferred.textures[i].bytes == expectedTex[i], "Deferred materialize bytes differ");
        }

        struct DummyPages final : Source {
            void ask(uint64_t, uint32_t) override {}
            State take(uint64_t, std::vector<uint32_t>&) override { return State::failed; }
            void drop(uint64_t) override {}
            std::string error() const override { return {}; }
        };
        const auto withPages =
            loadScene(packPath, {.pages = std::make_shared<DummyPages>(), .streamTextureBytes = 84});
        for (std::size_t i = 0; i < texSpecs.size(); ++i)
            require(!withPages.textures[i].finer && !withPages.textures[i].source &&
                        withPages.textures[i].bytes == expectedTex[i],
                    "options.pages must suppress inline pack streaming");
    }

    // 4. LOBE- and COAT-referenced textures are restored fully resident while non-lobe sibling still streams.
    {
        std::vector<std::size_t> lobeOffsets;
        std::vector<std::vector<uint8_t>> lobeExpected;
        const auto lobeData = buildPack(true, lobeOffsets, lobeExpected);
        writeBytes(lobePath, lobeData);
        const auto lobed = loadScene(lobePath, {.streamTextureBytes = 84});
        require(!lobed.textures[0].finer && lobed.textures[0].bytes == lobeExpected[0],
                "Lobe-referenced texture must stay fully resident with original bytes");
        require(!lobed.textures[1].finer && lobed.textures[1].bytes == lobeExpected[1],
                "Coat-referenced texture must stay fully resident with original bytes");
        require(lobed.textures[2].finer && restoreExact(lobed.textures[2]) == lobeExpected[2],
                "Non-lobe sibling texture must still stream cleanly");
    }

    // 5. Truncation and cancellation are honored during initial streaming read.
    {
        std::vector<uint8_t> shortMid(packData.begin(), packData.begin() + static_cast<std::ptrdiff_t>(offsets[0] + 100));
        writeBytes(truncPath, shortMid);
        rejects([&] { (void)loadScene(truncPath, {.streamTextureBytes = 84}); });
        std::vector<uint8_t> shortEnd(packData.begin(), packData.end() - 1);
        writeBytes(truncPath, shortEnd);
        rejects([&] { (void)loadScene(truncPath, {.streamTextureBytes = 84}); });

        std::atomic<bool> stop{true};
        CancelScope cancel(stop);
        bool cancelled = false;
        try {
            (void)loadScene(packPath, {.streamTextureBytes = 84});
        } catch (const Cancelled&) {
            cancelled = true;
        }
        require(cancelled, "Cancellation must interrupt inline streaming pack load");
    }

    // 6. Missing pack file after load fails streaming reads and keeps resident tail intact.
    {
        writeBytes(missingPath, packData);
        const auto scene = loadScene(missingPath, {.streamTextureBytes = 84});
        const auto& t0 = scene.textures[0];
        const auto keptTail = t0.bytes;
        std::filesystem::remove(missingPath);
        std::vector<uint32_t> words;
        require(pollRead(*t0.finer->source, t0.finer->away[0].at, t0.finer->away[0].words, words) ==
                        Source::State::failed &&
                    t0.finer->source->error().find("raysynapse-stream-inline-missing") != std::string::npos,
                "Missing pack must fail streaming read and name the file");
        require(t0.bytes == keptTail, "Failed read must preserve resident tail");
    }

    // 7. In-place byte corruption (same size) and post-load truncation both fail streaming reads.
    {
        writeBytes(corruptPath, packData);
        const auto scene = loadScene(corruptPath, {.streamTextureBytes = 84});
        const auto& t0 = scene.textures[0];
        const auto& t1 = scene.textures[1];
        {
            std::fstream mutate(corruptPath, std::ios::binary | std::ios::in | std::ios::out);
            require(mutate.good(), "Cannot open pack copy for corruption test");
            mutate.seekp(static_cast<std::streamoff>(offsets[1] + 17));
            const char flipped = static_cast<char>(packData[offsets[1] + 17] ^ 0x5au);
            mutate.write(&flipped, 1);
            mutate.flush();
            require(mutate.good(), "Cannot flip byte in pack copy");
        }
        std::vector<uint32_t> words;
        require(pollRead(*t1.finer->source, t1.finer->away[0].at, t1.finer->away[0].words, words) ==
                        Source::State::failed &&
                    !t1.finer->source->error().empty(),
                "Corrupt pack must fail streaming read");

        std::vector<uint8_t> cut(packData.begin(), packData.begin() + static_cast<std::ptrdiff_t>(offsets[0]));
        writeBytes(corruptPath, cut);
        require(pollRead(*t0.finer->source, t0.finer->away[0].at, t0.finer->away[0].words, words) ==
                        Source::State::failed &&
                    !t0.finer->source->error().empty(),
                "Post-load truncated pack must fail streaming read");
    }

    // 8. Renaming the pack aside and placing a same-size, same-timestamp replacement at its path fails identity check.
    {
        std::error_code ec;
        std::filesystem::remove(asidePath, ec);
        writeBytes(replacePath, packData);
        const auto origTime = std::filesystem::last_write_time(replacePath);
        const auto scene = loadScene(replacePath, {.streamTextureBytes = 84});
        const auto& t0 = scene.textures[0];
        const auto keptTail = t0.bytes;
        std::filesystem::rename(replacePath, asidePath);
        auto swapData = packData;
        swapData[offsets[0] + 13] ^= 0xa5u;
        writeBytes(replacePath, swapData);
        std::filesystem::last_write_time(replacePath, origTime);
        require(std::filesystem::file_size(replacePath) == packData.size() &&
                    std::filesystem::last_write_time(replacePath) == origTime,
                "Replacement fixture must preserve size and timestamp");
        std::vector<uint32_t> words;
        require(pollRead(*t0.finer->source, t0.finer->away[0].at, t0.finer->away[0].words, words) ==
                        Source::State::failed &&
                    t0.finer->source->error().find("was changed, moved or deleted after it was opened") != std::string::npos,
                "Same-size same-timestamp path replacement must fail streaming read");
        require(t0.bytes == keptTail, "Failed replacement read must preserve resident tail");
    }
#endif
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
    const auto find = [&](std::string_view name) -> const raysynapse::render::Material& {
        const auto it = std::ranges::find(scene.materials, name, &raysynapse::render::Material::name);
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
        const auto& mappedCloth = std::ranges::find(maps.materials, "Patterned cloth", &raysynapse::render::Material::name)->lobes;
        const auto& lacquer =
            std::ranges::find(maps.materials, "Patterned lacquer", &raysynapse::render::Material::name)->lobes;
        require(mappedCloth.transmissionMap >= 0 && mappedCloth.sheenColourMap >= 0 && mappedCloth.sheenRoughnessMap >= 0 &&
                    lacquer.specularMap >= 0 && lacquer.specularColourMap >= 0 && lacquer.anisotropyMap == -1 &&
                    mappedCloth.specularMap == -1,
                "Lobe maps");
        require(maps.textures[size_t(mappedCloth.sheenColourMap)].format != maps.textures[size_t(mappedCloth.transmissionMap)].format,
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
    raysynapse::assets::require(argc == 2 || argc == 3, "Expected one or two scene pack paths");
    verify(argv[1]);
    verifyStreamPack(std::filesystem::path(argv[1]).parent_path());
    if (argc == 3)
        verifyPlain(argv[2]);
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
