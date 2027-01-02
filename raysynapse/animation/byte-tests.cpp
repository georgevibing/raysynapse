// appendActor from caller bytes. Pass one valid rig pack, and optionally the same rig with a
// sheen material whose lobe maps use its two textures.
#include "import.hpp"

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using namespace raysynapse::animation;
using raysynapse::render::Scene;

void check(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}

std::vector<std::byte> readFile(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary | std::ios::ate);
    check(input.good(), "Cannot open the rig fixture");
    const auto size = static_cast<size_t>(input.tellg());
    std::vector<std::byte> bytes(size);
    input.seekg(0);
    input.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(size));
    check(input.good() && size > 0, "Cannot read the rig fixture");
    return bytes;
}

void writeFile(const std::filesystem::path& path, std::span<const std::byte> bytes) {
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    output.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    check(output.good(), "Cannot write a test rig");
}

template <class Append> std::string failure(Append&& append) {
    try {
        (void)append();
    } catch (const std::runtime_error& error) {
        return error.what();
    }
    return {};
}

template <class T> bool sameBytes(const std::vector<T>& a, const std::vector<T>& b) {
    return a.size() == b.size() && (a.empty() || std::memcmp(a.data(), b.data(), a.size() * sizeof(T)) == 0);
}

// A host scene with one static triangle before the actors.
Scene host() {
    Scene scene;
    scene.nodes.push_back({"fixed"});
    scene.vertices.resize(3);
    scene.vertices[0].position = {42, 0, 0};
    scene.materials.emplace_back();
    scene.indices = {0, 1, 2};
    scene.draws.push_back({0, 0, 0, 3, {0, 0, 0}, {42, 0, 0}});
    return scene;
}

bool sameScene(const Scene& a, const Scene& b) {
    if (a.nodes.size() != b.nodes.size() || a.draws.size() != b.draws.size() ||
        a.materials.size() != b.materials.size() || a.textures.size() != b.textures.size() ||
        a.deform.firstDraw != b.deform.firstDraw || a.deform.firstVertex != b.deform.firstVertex ||
        a.deform.revision != b.deform.revision)
        return false;
    for (size_t i = 0; i < a.nodes.size(); ++i)
        if (a.nodes[i].name != b.nodes[i].name || a.nodes[i].parent != b.nodes[i].parent ||
            a.nodes[i].local != b.nodes[i].local)
            return false;
    for (size_t i = 0; i < a.draws.size(); ++i) {
        const auto &x = a.draws[i], &y = b.draws[i];
        if (x.node != y.node || x.material != y.material || x.firstIndex != y.firstIndex ||
            x.indexCount != y.indexCount || x.minimum != y.minimum || x.maximum != y.maximum)
            return false;
    }
    for (size_t i = 0; i < a.materials.size(); ++i) {
        const auto &x = a.materials[i], &y = b.materials[i];
        if (x.name != y.name || x.base != y.base || x.albedo != y.albedo || x.normal != y.normal ||
            x.orm != y.orm || x.roughness != y.roughness || x.metallic != y.metallic)
            return false;
    }
    for (size_t i = 0; i < a.textures.size(); ++i)
        if (a.textures[i].name != b.textures[i].name || a.textures[i].format != b.textures[i].format ||
            a.textures[i].bytes != b.textures[i].bytes)
            return false;
    return sameBytes(a.vertices, b.vertices) && a.indices == b.indices;
}

bool sameRig(const Rig& a, const Rig& b) {
    if (a.bones.size() != b.bones.size() || a.bindings.size() != b.bindings.size() ||
        a.morphs.size() != b.morphs.size() || a.clips.size() != b.clips.size())
        return false;
    for (size_t i = 0; i < a.bones.size(); ++i) {
        const auto &x = a.bones[i], &y = b.bones[i];
        if (x.name != y.name || x.parent != y.parent || x.rest.translation != y.rest.translation ||
            x.rest.rotation != y.rest.rotation || x.rest.scale != y.rest.scale)
            return false;
    }
    for (size_t i = 0; i < a.bindings.size(); ++i)
        if (a.bindings[i].bone != b.bindings[i].bone ||
            a.bindings[i].inverseBind != b.bindings[i].inverseBind)
            return false;
    for (size_t i = 0; i < a.morphs.size(); ++i)
        if (a.morphs[i].name != b.morphs[i].name || a.morphs[i].rest != b.morphs[i].rest ||
            !sameBytes(a.morphs[i].deltas, b.morphs[i].deltas))
            return false;
    for (size_t i = 0; i < a.clips.size(); ++i) {
        const auto &x = a.clips[i], &y = b.clips[i];
        if (x.name != y.name || x.duration != y.duration || x.tracks.size() != y.tracks.size())
            return false;
        for (size_t t = 0; t < x.tracks.size(); ++t) {
            const auto &p = x.tracks[t], &q = y.tracks[t];
            if (p.channel != q.channel || p.target != q.target || p.interpolation != q.interpolation ||
                p.times != q.times || !sameBytes(p.values, q.values))
                return false;
        }
    }
    return sameBytes(a.vertices, b.vertices) && sameBytes(a.influences, b.influences);
}

bool sameRange(const MeshRange& a, const MeshRange& b) {
    return a.node == b.node && a.firstVertex == b.firstVertex && a.firstDraw == b.firstDraw &&
           a.drawCount == b.drawCount;
}

void exercise(const std::filesystem::path& path) {
    const auto bytes = readFile(path);
    const std::span<const std::byte> all(bytes);

    // Two appends from a file and from bytes produce identical scenes and rigs.
    auto fromFile = host(), fromBytes = host();
    const auto a = appendActor(fromFile, path);
    const auto b = appendActor(fromFile, path);
    const auto c = appendActor(fromBytes, all);
    const auto d = appendActor(fromBytes, bytes);
    check(sameRange(a, c) && sameRange(b, d), "Byte actor ranges differ from file ranges");
    check(sameRig(a.rig, c.rig) && sameRig(b.rig, d.rig), "Byte rig differs from file rig");
    check(sameScene(fromFile, fromBytes), "Byte append changed the scene differently");

    // A byte actor animates like a file actor.
    Player player;
    check(player.bind(c.rig) && (c.rig.clips.empty() || player.play(0)) && c.skin(fromBytes, player) &&
              fromBytes.deform.revision == 1,
          "Byte actor cannot skin");

    // Options apply identically when both supply the same sourceName.
    const std::string pathName = path.string();
    for (const auto& bad : {ReadOptions{.signature = "BAD00001"}, ReadOptions{.meshSignature = "BAD00001"},
                            ReadOptions{.coordinateLimit = 1e-6f}}) {
        auto x = host(), y = host();
        auto memBad = bad;
        memBad.sourceName = pathName;
        const auto file = failure([&] { return appendActor(x, path, bad); });
        const auto memory = failure([&] { return appendActor(y, all, memBad); });
        check(!file.empty() && file == memory && file.find(pathName) != std::string::npos &&
                  sameScene(x, host()) && sameScene(y, host()),
              "Byte and file actors disagree on rejected options");
    }

    // Truncated and trailing bytes are rejected without touching the running scene.
    const auto snapshot = fromBytes;
    check(failure([&] { return appendActor(fromBytes, all.first(0)); }) == "Truncated asset pack",
          "Accepted empty rig bytes");
    const auto step = std::max<size_t>(1, bytes.size() / 257);
    for (size_t n = 0; n < bytes.size(); n += step)
        check(!failure([&] { return appendActor(fromBytes, all.first(n)); }).empty(),
              "Accepted a truncated rig");
    const auto shortened = all.first(bytes.size() - 1);
    const auto truncated = failure([&] { return appendActor(fromBytes, shortened); });
    check(!truncated.empty(), "Accepted a rig missing its final byte");
    auto longer = bytes;
    longer.push_back(std::byte{0});
    check(failure([&] { return appendActor(fromBytes, longer); }) == "Trailing data in asset pack",
          "Accepted trailing rig bytes");
    check(sameScene(fromBytes, snapshot), "A failed byte append changed the scene");

    // The file overload reports the same errors prefixed with the file path.
    const auto scratch = std::filesystem::path(path).concat(".bytes-check");
    const std::string scratchName = scratch.string();
    Scene other = host();
    writeFile(scratch, shortened);
    check(failure([&] { return appendActor(other, scratch); }) == scratchName + ": " + truncated,
          "File and byte truncation errors differ");
    writeFile(scratch, longer);
    check(failure([&] { return appendActor(other, scratch); }) == scratchName + ": Trailing data in asset pack",
          "File and byte trailing errors differ");
    std::filesystem::remove(scratch);
    check(sameScene(other, host()), "A failed file append changed the scene");

    // The caller may release and overwrite its buffer immediately after the append.
    Scene owned = host();
    std::optional<Actor> kept;
    {
        auto copy = bytes;
        kept.emplace(appendActor(owned, copy));
        std::fill(copy.begin(), copy.end(), std::byte{0xff});
    }
    check(sameRange(*kept, a) && sameRig(kept->rig, a.rig) &&
              std::memcmp(owned.vertices.data() + a.firstVertex, fromFile.vertices.data() + a.firstVertex,
                          a.rig.vertices.size() * sizeof(raysynapse::render::Vertex)) == 0,
          "Byte actor depends on its released buffer");
}
} // namespace

// An actor appended after scene textures moves its MaterialLobes maps with its own textures.
void lobeMaps(const std::filesystem::path& path) {
    auto scene = host();
    scene.textures.push_back({"floor", 1, 1, 1, raysynapse::render::Format::srgb8, {255, 255, 255, 255}});
    scene.textures.push_back({"floor normal", 1, 1, 1, raysynapse::render::Format::rgba8, {128, 128, 255, 255}});
    (void)appendActor(scene, path);
    const auto& m = scene.materials.back();
    check(scene.textures.size() == 4 && m.albedo == 2, "The lobed actor's textures follow the scene's");
    check(m.lobes.sheenColourMap == 2 && m.lobes.anisotropyMap == 3 && m.lobes.transmissionMap == -1,
          "The actor's lobe maps move with its textures");
}

int main(int argc, char** argv) try {
    check(argc == 2 || argc == 3, "Expected one rig pack path and an optional lobed rig pack");
    exercise(argv[1]);
    if (argc == 3)
        lobeMaps(argv[2]);
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
