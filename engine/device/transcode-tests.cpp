// SPDX-License-Identifier: MIT
// Unit test for engine::gpu::detail::resolveTexture and plannedTextureFormat.
// Exercises both ENGINE_BASIS_TRANSCODER=ON (transcoding UASTC 4x4 to BC7, ASTC 4x4,
// ETC2 RGBA8 and RGBA8) and ENGINE_BASIS_TRANSCODER=OFF (refusal naming format + option).
#include "transcode.hpp"

#include <array>
#include <chrono>
#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using namespace engine::render;
using namespace engine::gpu::detail;

int failures = 0;

void check(bool condition, const char* what) {
    if (!condition) {
        std::cerr << "FAIL: " << what << '\n';
        ++failures;
    }
}

template <class Fn>
void rejectsContaining(Fn&& fn, std::string_view a, std::string_view b, const char* what) {
    try {
        fn();
    } catch (const std::invalid_argument& e) {
        const std::string msg = e.what();
        if (msg.find(a) != std::string::npos && msg.find(b) != std::string::npos)
            return;
        std::cerr << "FAIL: " << what << " threw \"" << msg << "\" without \"" << a << "\" and \"" << b << "\"\n";
        ++failures;
        return;
    }
    std::cerr << "FAIL: " << what << " did not throw\n";
    ++failures;
}

// Solid-color UASTC 4x4 block (mode 8) representing RGBA = (200, 100, 50, 255).
Texture makeSolidUastc(Format fmt) {
    constexpr std::array<std::uint8_t, 16> solidBlock{23, 153, 76, 230, 63, 181, 138, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    Texture t;
    t.name = "solid_uastc";
    t.width = 4;
    t.height = 4;
    t.levels = 3; // 4x4, 2x2, 1x1 -> 3 blocks
    t.format = fmt;
    t.bytes.resize(48, 0);
    for (size_t b = 0; b < 3; ++b)
        std::copy(solidBlock.begin(), solidBlock.end(), t.bytes.begin() + b * 16);
    return t;
}
} // namespace

int main() {
    // Representative non-solid multi-mode UASTC 4x4 blocks (modes 12, 19, 27, 28, 31) for m4 throughput check.
    constexpr std::array<std::array<std::uint8_t, 16>, 16> variedBlocks{{
        {60, 137, 91, 170, 0, 2, 138, 88, 200, 229, 93, 110, 229, 246, 110, 127},
        {60, 137, 123, 176, 224, 139, 170, 90, 200, 213, 92, 110, 229, 246, 110, 127},
        {60, 137, 155, 145, 244, 25, 119, 91, 200, 213, 92, 109, 229, 246, 110, 127},
        {127, 144, 21, 55, 58, 195, 213, 92, 119, 51, 222, 191, 40, 134, 45, 7},
        {44, 138, 27, 178, 248, 242, 138, 88, 200, 213, 92, 109, 229, 246, 110, 127},
        {44, 138, 123, 156, 228, 120, 86, 89, 200, 213, 92, 110, 229, 246, 110, 127},
        {255, 56, 21, 119, 61, 135, 36, 44, 162, 38, 222, 255, 109, 215, 125, 7},
        {127, 178, 24, 119, 186, 67, 247, 230, 198, 4, 222, 191, 44, 134, 45, 7},
        {219, 37, 111, 138, 32, 32, 128, 128, 65, 217, 20, 173, 233, 114, 174, 55},
        {219, 19, 239, 83, 32, 63, 177, 144, 67, 217, 20, 173, 233, 114, 174, 55},
        {219, 147, 239, 9, 179, 155, 210, 191, 66, 217, 20, 173, 233, 114, 174, 55},
        {19, 36, 173, 16, 53, 110, 119, 33, 27, 196, 94, 228, 53, 135, 7, 0},
        {219, 164, 226, 115, 160, 180, 220, 144, 67, 217, 20, 173, 233, 114, 174, 55},
        {219, 162, 39, 9, 192, 43, 190, 128, 65, 217, 20, 173, 233, 114, 174, 55},
        {147, 147, 115, 64, 144, 235, 108, 121, 211, 206, 111, 228, 117, 215, 115, 0},
        {147, 150, 157, 34, 117, 26, 17, 250, 250, 224, 255, 13, 34, 210, 116, 0},
    }};
    if (hasBasisTranscoder()) {
        // Measure first-use cost (includes one-time basisu_transcoder_init) before any other transcode.
        Texture firstTex{"first", 4, 4, 1, Format::uastc,
                         std::vector<std::uint8_t>(variedBlocks[0].begin(), variedBlocks[0].end())};
        const auto t0 = std::chrono::steady_clock::now();
        const auto r0 = resolveTexture(firstTex, {.bc = true}, "first-use");
        const auto firstMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        check(r0.transcoded, "First-use transcode ran");
        std::cout << "First-use UASTC init + 1 block -> bc7: " << firstMs << " ms\n";
    }
    const Texture bc{"bc", 4, 4, 1, Format::bc7, std::vector<std::uint8_t>(16, 0)};
    const Texture astc{"astc", 4, 4, 1, Format::astc4x4, std::vector<std::uint8_t>(16, 0)};
    const Texture etc2{"etc2", 4, 4, 1, Format::etc2, std::vector<std::uint8_t>(16, 0)};

    // Native format support checks and refusals naming format + path.
    check(!resolveTexture(bc, {.bc = true}, "test path").transcoded, "Native BC7 borrows without copy");
    check(!resolveTexture(astc, {.astc = true}, "test path").transcoded, "Native ASTC borrows without copy");
    check(!resolveTexture(etc2, {.etc2 = true}, "test path").transcoded, "Native ETC2 borrows without copy");
    rejectsContaining([&] { (void)resolveTexture(astc, {.bc = true}, "D3D12 scene upload"); }, "astc4x4",
                      "D3D12 scene upload", "ASTC rejected on BC-only device");
    rejectsContaining([&] { (void)resolveTexture(bc, {.astc = true}, "WebGPU scene upload"); }, "bc7",
                      "WebGPU scene upload", "BC7 rejected on ASTC-only device");
    rejectsContaining([&] { (void)resolveTexture(etc2, {.bc = true}, "D3D12 setMaterialMaps"); }, "etc2",
                      "D3D12 setMaterialMaps", "ETC2 rejected on BC-only device");

    const Texture uastcLinear = makeSolidUastc(Format::uastc);
    const Texture uastcSrgb = makeSolidUastc(Format::uastcsrgb);

    if (hasBasisTranscoder()) {
        // BC only -> BC7
        const auto rBc = resolveTexture(uastcSrgb, {.bc = true}, "test");
        check(rBc.transcoded && rBc.texture().format == Format::bc7srgb && rBc.texture().bytes.size() == 48,
              "UASTC sRGB -> BC7 sRGB");

        // ASTC only -> ASTC 4x4
        const auto rAstc = resolveTexture(uastcLinear, {.astc = true}, "test");
        check(rAstc.transcoded && rAstc.texture().format == Format::astc4x4 && rAstc.texture().bytes.size() == 48,
              "UASTC linear -> ASTC 4x4");

        // ETC2 only -> falls back to uncompressed RGBA8 because 4 bpp ETC2 misses quality bar on mipmaps (I2)
        const auto rEtc = resolveTexture(uastcLinear, {.etc2 = true}, "test");
        check(rEtc.transcoded && rEtc.texture().format == Format::rgba8 && rEtc.texture().bytes.size() == 84,
              "UASTC ETC2-only -> RGBA8 quality fallback");

        // BC + ASTC -> ASTC 4x4
        const auto rBoth = resolveTexture(uastcSrgb, {.bc = true, .astc = true}, "test");
        check(rBoth.transcoded && rBoth.texture().format == Format::astc4x4srgb && rBoth.texture().bytes.size() == 48,
              "UASTC BC+ASTC -> ASTC 4x4 sRGB");

        // None -> RGBA8 fallback (4x4*4 + 2x2*4 + 1x1*4 = 84 bytes)
        const auto rNone = resolveTexture(uastcSrgb, {}, "test");
        check(rNone.transcoded && rNone.texture().format == Format::srgb8 && rNone.texture().bytes.size() == 84,
              "UASTC none -> sRGB8 fallback");

        // Forced uncompressed -> RGBA8 fallback
        const auto rForced = resolveTexture(uastcLinear, {.bc = true, .forceUncompressed = true}, "test");
        check(rForced.transcoded && rForced.texture().format == Format::rgba8 && rForced.texture().bytes.size() == 84,
              "UASTC forced -> RGBA8 fallback");
        // Verify solid color unpacked accurately across mip 0
        check(rForced.texture().bytes[0] == 200 && rForced.texture().bytes[1] == 100 &&
                  rForced.texture().bytes[2] == 50 && rForced.texture().bytes[3] == 255,
              "UASTC solid color unpacked accurately");

        // Off-thread prepareSceneTextures (I3): pre-transcoded scene uploads with transcoded == false.
        Scene scene;
        scene.textures.push_back(uastcSrgb);
        scene.textures.push_back(uastcLinear);
        const auto converted = engine::gpu::prepareSceneTextures(scene, {.bc = true});
        check(converted == 2 && scene.textures[0].format == Format::bc7srgb &&
                  scene.textures[1].format == Format::bc7,
              "prepareSceneTextures converts UASTC textures off-thread");
        check(!resolveTexture(scene.textures[0], {.bc = true}, "render thread").transcoded,
              "Pre-prepared texture does zero transcode work on upload thread");
        check(engine::gpu::prepareSceneTextures(scene, {.bc = true}) == 0, "A prepared scene has nothing left to convert");
#ifdef _WIN32 // The other hosts of this test have no graphics device.
        check(engine::gpu::compressionSupport() == CompressionSupport{.bc = true}, "Direct3D 12 reads BC7");
        check(engine::gpu::compressionSupport({.forceUncompressedTextures = true}).forceUncompressed,
              "compressionSupport follows the configuration");
#endif

        // Security fix: measureResolvedMapSet charges resolved padded GPU bytes (not UASTC source bytes).
        // 30 MiB of UASTC (three 4096x2048 UASTC textures = 3 x 8 MiB = 24 MiB source, each 32 MiB RGBA8 = 96 MiB,
        // so four 4096x2048 UASTC textures = 32 MiB source < 96 MiB limit, but 4 x 32 MiB = 128 MiB RGBA8 > 96 MiB!).
        constexpr std::uint32_t bigW = 4096, bigH = 2048;
        const auto bigUastcBytes = static_cast<std::size_t>(textureByteSize(Format::uastcsrgb, bigW, bigH, 1));
        std::vector<Texture> bigMaps(4);
        for (size_t i = 0; i < bigMaps.size(); ++i)
            bigMaps[i] = {"big_" + std::to_string(i), bigW, bigH, 1, Format::uastcsrgb,
                          std::vector<std::uint8_t>(bigUastcBytes, 0)};
        const std::array<engine::gpu::MaterialMap, 4> overrides{{
            {0, engine::gpu::Channel::albedo, &bigMaps[0]},
            {1, engine::gpu::Channel::albedo, &bigMaps[1]},
            {2, engine::gpu::Channel::albedo, &bigMaps[2]},
            {3, engine::gpu::Channel::albedo, &bigMaps[3]},
        }};
        const MapSet bigPlan(4, overrides);
        // On a BC device, 4 x 8 MiB = 32 MiB fits easily under the 96 MiB MapSet::limit.
        const auto bcResolved = measureResolvedMapSet(bigPlan, {.bc = true}, "WebGPU setMaterialMaps");
        check(bcResolved == 4ull * 8ull * 1024ull * 1024ull, "Resolved BC7 MapSet charges 32 MiB");
        // On an uncompressed fallback device, 4 x 32 MiB = 128 MiB exceeds the 96 MiB MapSet::limit!
        rejectsContaining([&] { (void)measureResolvedMapSet(bigPlan, {}, "WebGPU setMaterialMaps"); },
                          "WebGPU setMaterialMaps", "4 image(s)", "Uncompressed UASTC MapSet over 96 MiB is rejected with image count");

        // Measure steady-state single-threaded 1 MP (1024x1024) UASTC transcode throughput on varied multi-mode blocks (m4).
        Texture oneMp{"1mp", 1024, 1024, 1, Format::uastcsrgb, std::vector<std::uint8_t>(1024 * 1024, 0)};
        for (size_t i = 0, b = 0; i < oneMp.bytes.size(); i += 16, ++b) {
            const auto& blk = variedBlocks[b % variedBlocks.size()];
            std::copy(blk.begin(), blk.end(), oneMp.bytes.begin() + i);
        }
        // Ahead of an upload: the same blocks as one after the other, whatever the order and the room.
        std::vector<Texture> many;
        for (std::uint32_t i = 0; i < 40; ++i) {
            const std::uint32_t side = 4u << (i % 7);
            Texture t{"many_" + std::to_string(i), side, side, 1, i % 3 ? Format::uastc : Format::uastcsrgb, std::vector<std::uint8_t>(side * side)};
            for (size_t at = 0, b = i; at < t.bytes.size(); at += 16, ++b)
                std::ranges::copy(variedBlocks[b % variedBlocks.size()], t.bytes.begin() + at);
            if (i % 5 == 4) // Between them some that need nothing.
                t = {"plain_" + std::to_string(i), 4, 4, 1, Format::bc7, std::vector<std::uint8_t>(16, std::uint8_t(i))};
            many.push_back(std::move(t));
        }
        const auto same = [&](size_t i, const engine::gpu::detail::ResolvedTexture& r, CompressionSupport sup) {
            const auto alone = resolveTexture(many[i], sup, "ahead");
            return r.transcoded == alone.transcoded && r.texture().format == alone.texture().format && r.texture().bytes == alone.texture().bytes &&
                   r.texture().name == many[i].name && (r.transcoded || r.borrowed == &many[i]);
        };
        using engine::gpu::detail::TexturesAhead;
        for (const std::size_t waiting : {std::size_t(1), std::size_t(70'000), std::size_t(1) << 28})
            for (int order = 0; order < 3; ++order) {
                TexturesAhead ahead(many, {.bc = true}, "ahead", waiting);
                bool right = true;
                for (size_t k = 0; k < many.size(); ++k) {
                    const size_t i = order == 0 ? k : order == 1 ? many.size() - 1 - k : (k * 17) % many.size();
                    right &= same(i, ahead.take(i), {.bc = true});
                }
                right &= same(3, ahead.take(3), {.bc = true}); // Again, which nobody prepared.
                check(right, "Textures prepared ahead equal those prepared alone");
            }
        {
            TexturesAhead unused(many, {.bc = true}, "ahead"); // An upload that failed takes none of them.
            TexturesAhead none({}, {.bc = true}, "ahead");
        }
        // A bad one is reported when its turn comes, as without threads, and spoils no other.
        const auto good = many[21];
        many[21].bytes.pop_back();
        {
            TexturesAhead ahead(many, {.bc = true}, "ahead");
            bool right = true;
            for (size_t i = 0; i < many.size(); ++i)
                if (i == 21)
                    rejectsContaining([&] { (void)ahead.take(i); }, "many_21", "ahead", "A bad texture is reported by name");
                else
                    right &= same(i, ahead.take(i), {.bc = true});
            check(right, "A bad texture leaves the others as they are");
        }
        many[21] = good;
        {
            const std::vector<Texture> large(24, oneMp);
            for (const bool threads : {false, true}) {
                const auto t0 = std::chrono::steady_clock::now();
                std::optional<TexturesAhead> ahead;
                if (threads)
                    ahead.emplace(large, CompressionSupport{.bc = true}, "bench");
                for (size_t i = 0; i < large.size(); ++i)
                    (void)(ahead ? ahead->take(i) : resolveTexture(large[i], {.bc = true}, "bench"));
                std::cout << "24 MP multi-mode UASTC -> bc7 " << (threads ? "ahead: " : "alone: ")
                          << std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() << " ms\n";
            }
        }
        const auto bench = [&](const char* label, CompressionSupport sup) {
            const auto t0 = std::chrono::steady_clock::now();
            const auto r = resolveTexture(oneMp, sup, "bench");
            const auto ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
            check(r.transcoded, "1 MP transcode ran");
            std::cout << "1 MP multi-mode UASTC -> " << label << ": " << ms << " ms\n";
        };
        bench("bc7", {.bc = true});
        bench("astc4x4", {.astc = true});
        bench("rgba8", {});
    } else {
        rejectsContaining([&] { (void)resolveTexture(uastcSrgb, {.bc = true}, "D3D12 scene upload"); }, "uastcsrgb",
                          "ENGINE_BASIS_TRANSCODER", "UASTC refused when transcoder disabled");
    }

    if (failures) {
        std::cerr << failures << " transcode test(s) failed\n";
        return 1;
    }
    std::cout << "All transcode tests passed (transcoder=" << (hasBasisTranscoder() ? "ON" : "OFF") << ")\n";
    return 0;
}
