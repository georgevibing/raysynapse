#include "import.hpp"

#include <array>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>

namespace {
using namespace raysynapse::animation;
namespace ExtensionFlag = raysynapse::assets::ExtensionFlag;
using raysynapse::render::Scene;

void check(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}

std::vector<std::byte> readAll(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    check(in.good(), "Cannot open rig fixture");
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

size_t findSubsequence(const std::vector<std::byte>& haystack, std::string_view needle) {
    for (size_t i = 0; i + needle.size() <= haystack.size(); ++i) {
        if (std::memcmp(haystack.data() + i, needle.data(), needle.size()) == 0)
            return i;
    }
    return std::string::npos;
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

std::vector<std::byte> withRigExtension(const std::vector<std::byte>& v2Rig, size_t sceneOffset,
                                        std::string_view tag, uint32_t chunkVersion, uint32_t flags,
                                        std::span<const std::byte> payload) {
    check(sceneOffset >= 4 && sceneOffset < v2Rig.size() && tag.size() == 4, "Invalid rig split");
    // Replace the 4-byte rig extensionCount immediately preceding SCENE002.
    std::vector<std::byte> out(v2Rig.begin(), v2Rig.begin() + static_cast<std::ptrdiff_t>(sceneOffset - 4));
    appendU32(out, 1u);
    for (char c : tag)
        out.push_back(static_cast<std::byte>(static_cast<unsigned char>(c)));
    appendU32(out, chunkVersion);
    appendU32(out, flags);
    appendU32(out, static_cast<uint32_t>(payload.size()));
    out.insert(out.end(), payload.begin(), payload.end());
    out.insert(out.end(), v2Rig.begin() + static_cast<std::ptrdiff_t>(sceneOffset), v2Rig.end());
    return out;
}

void testMetadataAndErrors(const std::filesystem::path& path, const std::vector<std::byte>& bytes) {
    Scene baselineScene;
    RigPackInfo info;
    const auto baseline = appendActor(baselineScene, path, {.info = &info});
    check(info.rig.magic == "SKIN0002" && info.rig.version == 2 && info.rig.requiredFeatures == 0 &&
              info.rig.toolRevision == raysynapse::assets::kToolRevision &&
              info.rig.skippedOptionalExtensions == 0,
          "Unexpected SKIN0002 header metadata");
    check(info.mesh.magic == "SCENE002" && info.mesh.version == 2 && info.mesh.requiredFeatures == 0 &&
              info.mesh.toolRevision == raysynapse::assets::kToolRevision &&
              info.mesh.skippedOptionalExtensions == 0,
          "Unexpected embedded SCENE002 header metadata");

    const size_t sceneOffset = findSubsequence(bytes, "SCENE002");
    check(sceneOffset != std::string::npos, "Missing embedded SCENE002");

    // 1. Newer rig version (SKIN0003) and inner header version (3).
    {
        Scene s;
        auto newer = bytes;
        std::memcpy(newer.data(), "SKIN0003", 8);
        const auto err =
            expectFailure([&] { (void)appendActor(s, newer, {.sourceName = "hero.rig"}); }, "SKIN0003");
        checkContains(err, "hero.rig", "SKIN0003");
        checkContains(err, "v3", "SKIN0003");
        checkContains(err, "v1..v2", "SKIN0003");
        checkContains(err, "compile.mjs", "SKIN0003");
        check(s.nodes.empty() && s.vertices.empty(), "Rejected SKIN0003 mutated scene");

        auto innerNewer = bytes;
        writeU32(innerNewer, 8, 3u);
        const auto err2 =
            expectFailure([&] { (void)appendActor(s, innerNewer, {.sourceName = "boss.rig"}); }, "inner v3");
        checkContains(err2, "boss.rig", "inner v3");
        checkContains(err2, "v3", "inner v3");
        checkContains(err2, "v1..v2", "inner v3");
    }

    // 2. Unknown rig requiredFeatures bit.
    {
        Scene s;
        auto feat = bytes;
        writeU32(feat, 12, 1u << 0);
        const auto err =
            expectFailure([&] { (void)appendActor(s, feat, {.sourceName = "cloth.rig"}); }, "rig feature");
        checkContains(err, "cloth.rig", "rig feature");
        checkContains(err, "v2", "rig feature");
        checkContains(err, "0x00000001", "rig feature");
        checkContains(err, "v1..v2", "rig feature");
        checkContains(err, "compile.mjs", "rig feature");
    }

    // 3. Embedded newer scene version (SCENE003) inside SKIN0002 must carry the rig rebuild hint (M3).
    {
        Scene s;
        auto newerMesh = bytes;
        std::memcpy(newerMesh.data() + sceneOffset, "SCENE003", 8);
        const auto err = expectFailure([&] { (void)appendActor(s, newerMesh, {.sourceName = "hero.rig"}); },
                                       "embedded SCENE003");
        checkContains(err, "hero.rig", "embedded SCENE003");
        checkContains(err, "v3", "embedded SCENE003");
        checkContains(err, "v1..v2", "embedded SCENE003");
        checkContains(err, "raysynapse/animation/compile.mjs", "embedded SCENE003");
    }

    // 3b. Nonzero rig headerFlags and damaged rig source naming (M1, M2).
    {
        Scene s;
        auto badFlags = bytes;
        writeU32(badFlags, 16, 0x00000010u);
        const auto err =
            expectFailure([&] { (void)appendActor(s, badFlags, {.sourceName = "badhdr.rig"}); }, "rig headerFlags");
        checkContains(err, "badhdr.rig", "rig headerFlags");
        checkContains(err, "headerFlags", "rig headerFlags");
        checkContains(err, "0x00000010", "rig headerFlags");

        const auto truncErr = expectFailure(
            [&] { (void)appendActor(s, std::span(bytes).first(12), {.sourceName = "short.rig"}); },
            "damaged rig sourceName");
        checkContains(truncErr, "short.rig", "damaged rig sourceName");
        checkContains(truncErr, "Truncated asset pack", "damaged rig sourceName");
    }

    // 4. Optional vs required rig extension chunks (additive compatibility + M1 unknown flags).
    {
        const std::array<uint32_t, 2> extra{42u, 99u};
        const auto payload = std::as_bytes(std::span(extra));
        const auto optRig = withRigExtension(bytes, sceneOffset, "RIGX", 1u, ExtensionFlag::none, payload);
        Scene s;
        RigPackInfo optInfo;
        const auto actor = appendActor(s, optRig, {.info = &optInfo});
        check(optInfo.rig.skippedOptionalExtensions == 1 && actor.rig.bones.size() == baseline.rig.bones.size() &&
                  actor.rig.clips.size() == baseline.rig.clips.size(),
              "Optional rig extension broke v2 reader");

        const auto reqRig = withRigExtension(bytes, sceneOffset, "RIGX", 1u, ExtensionFlag::required, payload);
        Scene s2;
        const auto err =
            expectFailure([&] { (void)appendActor(s2, reqRig, {.sourceName = "cape.rig"}); }, "required RIGX");
        checkContains(err, "cape.rig", "required RIGX");
        checkContains(err, "RIGX", "required RIGX");
        checkContains(err, "v2", "required RIGX");
        checkContains(err, "v1..v2", "required RIGX");
        checkContains(err, "compile.mjs", "required RIGX");
        check(s2.nodes.empty(), "Rejected required RIGX mutated scene");

        const auto unknownFlagRig = withRigExtension(bytes, sceneOffset, "RIGX", 1u, 1u << 2, payload);
        Scene s3;
        const auto errFlag = expectFailure(
            [&] { (void)appendActor(s3, unknownFlagRig, {.sourceName = "flag.rig"}); }, "unknown rig chunk flags");
        checkContains(errFlag, "flag.rig", "unknown rig chunk flags");
        checkContains(errFlag, "RIGX", "unknown rig chunk flags");
        checkContains(errFlag, "extension flags", "unknown rig chunk flags");
        checkContains(errFlag, "0x00000004", "unknown rig chunk flags");
        check(s3.nodes.empty(), "Rejected unknown flag RIGX mutated scene");
    }
}

void fuzzRigPack(const std::vector<std::byte>& valid) {
    auto tryAppend = [](std::span<const std::byte> data) {
        Scene scene;
        try {
            auto actor = appendActor(scene, data);
            Player player;
            if (player.bind(actor.rig))
                (void)actor.skin(scene, player);
        } catch (const std::runtime_error&) {
            // Rejected rigs must never partially mutate the caller's scene.
            check(scene.nodes.empty() && scene.draws.empty() && scene.vertices.empty() &&
                      scene.materials.empty() && scene.textures.empty(),
                  "Failed rig append mutated scene");
        }
    };

    // Exhaustive prefix truncations: every length 0..size-1 must reject cleanly.
    for (size_t len = 0; len < valid.size(); ++len) {
        Scene scene;
        (void)expectFailure([&] { (void)appendActor(scene, std::span(valid).first(len)); }, "rig truncation");
        check(scene.nodes.empty(), "Truncated rig mutated scene");
    }

    // Single-bit flips: all 8 bits at every byte offset across the entire rig (M6).
    std::vector<std::byte> mutated = valid;
    for (size_t i = 0; i < valid.size(); ++i) {
        for (int b = 0; b < 8; ++b) {
            mutated[i] = valid[i] ^ static_cast<std::byte>(1u << b);
            tryAppend(mutated);
            mutated[i] = valid[i];
        }
    }

    // Deterministic PRNG mutations (2000 trials).
    uint64_t rng = 0x534b494e30303032ULL;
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
            const size_t pos = static_cast<size_t>(next() % (mutated.size() - 3));
            constexpr std::array<uint32_t, 5> extremes{0u, 1u, 0x7fffffffu, 0xffffffffu, 0x7fc00000u};
            writeU32(mutated, pos, extremes[static_cast<size_t>(next() % extremes.size())]);
        } else if (mode == 2) {
            mutated.resize(static_cast<size_t>(next() % mutated.size()));
        } else if (mode == 3) {
            const size_t extra = 1 + static_cast<size_t>(next() % 32);
            for (size_t e = 0; e < extra; ++e)
                mutated.push_back(static_cast<std::byte>(next() & 0xffu));
        } else {
            const size_t pos = static_cast<size_t>(next() % std::min<size_t>(mutated.size(), 64));
            mutated[pos] = static_cast<std::byte>(next() & 0xffu);
        }
        tryAppend(mutated);
    }
}
} // namespace

int main(int argc, char** argv) try {
    check(argc == 2, "Usage: raysynapse-rig-stability-tests <ribbon.rig>");
    const std::filesystem::path path(argv[1]);
    const auto bytes = readAll(path);
    testMetadataAndErrors(path, bytes);
    fuzzRigPack(bytes);
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
