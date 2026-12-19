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
                          "WebGPU setMaterialMaps", "map set", "Uncompressed UASTC MapSet over 96 MiB is rejected");

        // Measure single-threaded 1 MP (1024x1024) UASTC transcode throughput (indicative, I3).
        constexpr std::array<std::uint8_t, 16> solidBlock{23, 153, 76, 230, 63, 181, 138, 0, 0, 0, 0, 0, 0, 0, 0, 0};
        Texture oneMp{"1mp", 1024, 1024, 1, Format::uastcsrgb, std::vector<std::uint8_t>(1024 * 1024, 0)};
        for (size_t i = 0; i < oneMp.bytes.size(); i += 16)
            std::copy(solidBlock.begin(), solidBlock.end(), oneMp.bytes.begin() + i);
        const auto bench = [&](const char* label, CompressionSupport sup) {
            const auto t0 = std::chrono::steady_clock::now();
            const auto r = resolveTexture(oneMp, sup, "bench");
            const auto ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
            check(r.transcoded, "1 MP transcode ran");
            std::cout << "1 MP UASTC -> " << label << ": " << ms << " ms\n";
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
