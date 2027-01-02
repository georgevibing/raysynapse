// SPDX-License-Identifier: MIT
#include "../render/scene.hpp"
#include "../render/map-charges.hpp"
#include "../render/stream.hpp"
#include "device.hpp"
#include "hud.hpp"
#include "map-budget.hpp"

#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using namespace raysynapse::render;
using namespace raysynapse::gpu;

int failures = 0;

void check(bool condition, const char* what) {
    if (!condition) {
        std::cerr << "FAIL: " << what << '\n';
        ++failures;
    }
}

template <class Error, class Fn>
void rejectsContaining(Fn&& fn, std::string_view expectedA, std::string_view expectedB, const char* what) {
    try {
        fn();
    } catch (const Error& e) {
        const std::string msg = e.what();
        if (msg.find(expectedA) != std::string::npos && msg.find(expectedB) != std::string::npos)
            return;
        std::cerr << "FAIL: " << what << " threw \"" << msg << "\" without \"" << expectedA << "\" and \"" << expectedB
                  << "\"\n";
        ++failures;
        return;
    } catch (const std::exception& e) {
        std::cerr << "FAIL: " << what << " threw wrong exception type: " << e.what() << '\n';
        ++failures;
        return;
    }
    std::cerr << "FAIL: " << what << " did not throw\n";
    ++failures;
}

void testSelection() {
    // 1. BC only
    const CompressionSupport bcOnly{.bc = true};
    check(selectTextureFormat(Format::uastc, bcOnly) == Format::bc7, "BC only linear -> bc7");
    check(selectTextureFormat(Format::uastcsrgb, bcOnly) == Format::bc7srgb, "BC only sRGB -> bc7srgb");
    check(compressionSummary(bcOnly) == "bc7", "BC only summary");

    // 2. ASTC only
    const CompressionSupport astcOnly{.astc = true};
    check(selectTextureFormat(Format::uastc, astcOnly) == Format::astc4x4, "ASTC only linear -> astc4x4");
    check(selectTextureFormat(Format::uastcsrgb, astcOnly) == Format::astc4x4srgb, "ASTC only sRGB -> astc4x4srgb");
    check(compressionSummary(astcOnly) == "astc4x4", "ASTC only summary");

    // 3. ETC2 only -> falls back to uncompressed RGBA8 because 4 bpp ETC2 RGBA8 misses the quality bar on mipmaps
    const CompressionSupport etc2Only{.etc2 = true};
    check(selectTextureFormat(Format::uastc, etc2Only) == Format::rgba8, "ETC2 only linear -> rgba8 fallback");
    check(selectTextureFormat(Format::uastcsrgb, etc2Only) == Format::srgb8, "ETC2 only sRGB -> srgb8 fallback");
    check(compressionSummary(etc2Only).find("ETC2") != std::string::npos &&
              compressionFallbackReason(etc2Only).find("ETC2") != std::string::npos,
          "ETC2 only summary and reason explain fallback");
    // Native pre-authored ETC2 still uploads natively on ETC2 devices.
    check(supportsNativeFormat(Format::etc2, etc2Only) && supportsNativeFormat(Format::etc2srgb, etc2Only),
          "Native ETC2 supported on ETC2 device");

    // 4. BC and ASTC (UASTC prefers lossless ASTC 4x4 subset)
    const CompressionSupport bcAndAstc{.bc = true, .astc = true};
    check(selectTextureFormat(Format::uastc, bcAndAstc) == Format::astc4x4, "BC+ASTC linear -> astc4x4");
    check(selectTextureFormat(Format::uastcsrgb, bcAndAstc) == Format::astc4x4srgb, "BC+ASTC sRGB -> astc4x4srgb");
    check(compressionSummary(bcAndAstc) == "astc4x4", "BC+ASTC summary");

    // 5. None -> uncompressed fallback, with the reason
    const CompressionSupport none{};
    check(selectTextureFormat(Format::uastc, none) == Format::rgba8, "None linear -> rgba8");
    check(selectTextureFormat(Format::uastcsrgb, none) == Format::srgb8, "None sRGB -> srgb8");
    check(compressionSummary(none).find("no hardware compression") != std::string::npos,
          "None summary explains uncompressed fallback");

    // 6. Forced uncompressed overrides BC/ASTC/ETC2, with the reason
    const CompressionSupport forced{.bc = true, .astc = true, .etc2 = true, .forceUncompressed = true};
    check(selectTextureFormat(Format::uastc, forced) == Format::rgba8, "Forced linear -> rgba8");
    check(selectTextureFormat(Format::uastcsrgb, forced) == Format::srgb8, "Forced sRGB -> srgb8");
    check(compressionSummary(forced).find("forced uncompressed") != std::string::npos,
          "Forced summary explains override");

    // Native formats pass through unchanged
    check(selectTextureFormat(Format::bc7, astcOnly) == Format::bc7, "Native bc7 unchanged");
    check(selectTextureFormat(Format::rgba8, bcOnly) == Format::rgba8, "Native rgba8 unchanged");
    check(supportsNativeFormat(Format::bc7, bcOnly) && !supportsNativeFormat(Format::astc4x4, bcOnly),
          "Native support check BC");
    check(supportsNativeFormat(Format::astc4x4, astcOnly) && !supportsNativeFormat(Format::bc7, astcOnly),
          "Native support check ASTC");
    check(supportsNativeFormat(Format::etc2, etc2Only) && !supportsNativeFormat(Format::uastc, bcAndAstc),
          "Universal format requires transcoding");

    // Formatting of the uploaded format mask.
    check(formatListFromMask(0) == "none", "Empty format mask -> none");
    check(formatListFromMask((1u << static_cast<unsigned>(Format::rgba8)) |
                             (1u << static_cast<unsigned>(Format::srgb8))) == "rgba8, srgb8",
          "Uncompressed format mask lists rgba8, srgb8");
    check(formatListFromMask((1u << static_cast<unsigned>(Format::bc7)) |
                             (1u << static_cast<unsigned>(Format::bc7srgb))) == "bc7, bc7srgb",
          "BC7 format mask lists bc7, bc7srgb");
    // Uncompressed scene on BC-capable device still reports uploadedFormats() = rgba8/srgb8, not bc7.
    TextureStats uncompressedOnBc{};
    uncompressedOnBc.support = bcOnly;
    uncompressedOnBc.preferredFormat = selectCompressionFormat(bcOnly, false);
    uncompressedOnBc.uploadedMask = (1u << static_cast<unsigned>(Format::srgb8));
    check(uncompressedOnBc.uploadedFormats() == "srgb8" && uncompressedOnBc.compressedCount == 0 &&
              uncompressedOnBc.preferredFormat == Format::bc7,
          "TextureStats distinguishes uploaded formats from device capability");
}

void testSizesAndCharges() {
    for (const auto fmt : {Format::bc7, Format::bc7srgb, Format::astc4x4, Format::astc4x4srgb, Format::etc2,
                           Format::etc2srgb, Format::uastc, Format::uastcsrgb}) {
        check(isKnownFormat(fmt) && isBlockFormat(fmt), "Block format metadata");
        check(textureByteSize(fmt, 4, 4, 3) == 16 + 16 + 16, "4x4 full mip chain = 3 blocks");
        check(textureByteSize(fmt, 20, 12, 1) == 5 * 3 * 16, "NPOT 4-aligned 20x12");
        Texture t{"tex", 8, 8, 4, fmt, std::vector<std::uint8_t>(static_cast<std::size_t>(textureByteSize(fmt, 8, 8, 4)))};
        check(map_detail::charge(t) == 65536, "Minimum 64 KiB resource charge");
    }
    const auto bogus = static_cast<Format>(99);
    check(!isKnownFormat(bogus) && formatName(bogus) == "unknown(99)", "Unknown format named");
    Texture bad{"bad", 4, 4, 1, bogus, std::vector<std::uint8_t>(16)};
    rejectsContaining<std::invalid_argument>([&] { (void)map_detail::charge(bad); }, "unknown(99)", "format",
                                             "charge rejects unknown format by name");
}

// A device that reports free memory limits a set of maps by it. Without a report, mapBudget covers every set in use.
void testMapRoom() {
    using raysynapse::gpu::detail::MapBudget;
    using raysynapse::gpu::detail::MapCharge;
    constexpr std::uint64_t MiB = 1 << 20;
    const auto charge = [](std::uint64_t textures) {
        auto next = MapCharge::table(4, 64);
        next.image(textures * MiB, textures * MiB);
        return next;
    };
    const auto make = [](std::shared_ptr<int> spare) { return spare ? std::move(spare) : std::make_shared<int>(1); };
    MapBudget<int, 2> reported;
    reported.replace(charge(200), 400 * MiB, make);
    const auto* kept = reported.active();
    check(kept && reported.usage().textures == 200 * MiB, "A large card takes a set above 96 MiB");
    rejectsContaining<std::length_error>([&] { reported.replace(charge(400), 400 * MiB, make); }, "needs 401 MiB", "300 MiB are available",
                                         "A refusal names the need and the free amount");
    check(reported.active() == kept && !reported.failed(), "A refusal keeps the accepted maps");
    rejectsContaining<std::invalid_argument>([&] { (void)charge(0); }, "cannot create", "size and format", "An image without memory is refused");
    bool spared = false;
    const auto watched = [&](std::shared_ptr<int> spare) {
        spared = spare != nullptr;
        return make(std::move(spare));
    };
    const auto retire = [&] { // The first frame holds the new set afterwards, and the one before it is the spare.
        reported.submitted(0);
        reported.replace(charge(50), 400 * MiB, make);
        reported.submitted(0);
    };
    retire();
    reported.replace(charge(200), 100 * MiB, watched);
    check(spared, "A spare of the same size is used again when little is free");
    retire();
    reported.replace(charge(250), 100 * MiB, watched);
    check(!spared, "A spare of another size is released before a set that needs its memory");

    MapBudget<int, 2> unknown;
    unknown.replace(charge(200), {}, make);
    unknown.submitted(0); // A frame in flight holds the first set.
    rejectsContaining<std::length_error>([&] { unknown.replace(charge(200), {}, make); }, "needs 401 MiB", "111 MiB are available",
                                         "Without a report the sets in flight count");
    unknown.replace(charge(50), {}, make);
    unknown.submitted(0);
    unknown.replace(charge(200), {}, make);
    check(unknown.active() != nullptr, "A retired set returns its memory");
}

void testPaths() {
    // HUD sprites accept resolved linear and sRGB block-compressed formats (so dev and packaged
    // builds behave identically on both D3D12 and WebGPU), while rejecting HDR float and unresolved
    // universal formats by name.
    for (const auto [linearFmt, srgbFmt] : std::array<std::pair<Format, Format>, 4>{
             {{Format::rgba8, Format::srgb8},
              {Format::bc7, Format::bc7srgb},
              {Format::astc4x4, Format::astc4x4srgb},
              {Format::etc2, Format::etc2srgb}}}) {
        check(raysynapse::gpu::detail::hudMode(linearFmt) == raysynapse::gpu::detail::hudLinear,
              "HUD marks linear UNORM/block format as hudLinear");
        check(raysynapse::gpu::detail::hudMode(srgbFmt) == raysynapse::gpu::detail::hudSrgb,
              "HUD marks sRGB UNORM/block format as hudSrgb");
        Hud hud;
        hud.sprite(0, {0, 0, 16, 16}).sprite(1, {16, 0, 16, 16});
        raysynapse::gpu::detail::checkHud(hud.quads(), std::array{linearFmt, srgbFmt}, {});
    }
    for (const auto fmt : {Format::rgba16f, Format::uastc, Format::uastcsrgb}) {
        check(raysynapse::gpu::detail::hudMode(fmt) == raysynapse::gpu::detail::hudUnsupported,
              "HUD marks HDR float / unresolved UASTC unsupported");
        Hud hud;
        hud.sprite(0, {0, 0, 16, 16});
        rejectsContaining<std::invalid_argument>(
            [&] { raysynapse::gpu::detail::checkHud(hud.quads(), std::array{fmt}, {}); }, "HUD sprite", formatName(fmt),
            "HUD rejects unsupported format by name");
    }

    // MeshStream accepts each compressed format only when its Limit flag is enabled, and names both format and path.
    Scene scene;
    MeshStream stream(scene, {.capacity = 2, .triangles = 4, .textureBytes = 1 << 20});
    Geometry tri;
    tri.vertices = {{{0, 0, 0}, {0, 0, 1}, {0, 0}, {1, 0, 0, 1}, {1, 1, 1, 1}},
                    {{1, 0, 0}, {0, 0, 1}, {1, 0}, {1, 0, 0, 1}, {1, 1, 1, 1}},
                    {{0, 1, 0}, {0, 0, 1}, {0, 1}, {1, 0, 0, 1}, {1, 1, 1, 1}}};
    const auto handle = stream.add(tri);
    for (const auto fmt : {Format::bc7srgb, Format::astc4x4srgb, Format::etc2srgb, Format::uastcsrgb}) {
        Texture t{"albedo", 4, 4, 1, fmt, std::vector<std::uint8_t>(16)};
        rejectsContaining<std::invalid_argument>([&] { stream.maps(handle, {.albedo = t}); }, "MeshStream",
                                                 formatName(fmt), "MeshStream rejects disabled format by name");
    }
    Scene enabledScene;
    MeshStream enabledStream(
        enabledScene,
        {.capacity = 2, .triangles = 4, .textureBytes = 1 << 20, .bc7 = true, .astc = true, .etc2 = true, .uastc = true});
    const auto h2 = enabledStream.add(tri);
    for (const auto [albedoFmt, linearFmt] : std::array<std::pair<Format, Format>, 4>{
             {{Format::bc7srgb, Format::bc7},
              {Format::astc4x4srgb, Format::astc4x4},
              {Format::etc2srgb, Format::etc2},
              {Format::uastcsrgb, Format::uastc}}}) {
        Texture c{"c", 4, 4, 1, albedoFmt, std::vector<std::uint8_t>(16)};
        Texture n{"n", 4, 4, 1, linearFmt, std::vector<std::uint8_t>(16)};
        enabledStream.maps(h2, {.albedo = c, .normal = n});
    }
}
} // namespace

int main() {
    testSelection();
    testSizesAndCharges();
    testMapRoom();
    testPaths();
    if (failures) {
        std::cerr << failures << " texture format check(s) failed\n";
        return 1;
    }
    std::cout << "All texture format selection and path checks passed\n";
    return 0;
}
