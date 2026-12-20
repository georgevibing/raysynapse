#include "import.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <iterator>
#include <limits>
#include <stdexcept>

namespace engine::animation {
namespace {
using assets::Reader;
using assets::require;
using render::Format;
using render::Scene;
static_assert(sizeof(Influence) == 64 && sizeof(Delta) == 40);

Rig readRig(Reader& file, std::string_view signature) {
    const auto magic = file.scalar<std::array<char, 8>>();
    require(std::string_view(magic.data(), magic.size()) == signature, "Unsupported rig pack");
    Rig rig;
    rig.bones.resize(file.count(16384));
    rig.bindings.resize(file.count(65536));
    const auto vertices = file.count(2'000'000);
    rig.morphs.resize(file.count(8192, 0));
    rig.clips.resize(file.count(4096, 0));
    for (auto& bone : rig.bones) {
        bone.name = file.name();
        bone.parent = file.scalar<int32_t>();
        bone.rest.translation = file.scalar<glm::vec3>();
        const auto xyzw = file.scalar<glm::vec4>();
        bone.rest.rotation = glm::quat(xyzw.w, xyzw.x, xyzw.y, xyzw.z);
        bone.rest.scale = file.scalar<glm::vec3>();
    }
    for (auto& bind : rig.bindings) {
        bind.bone = file.scalar<uint32_t>();
        bind.inverseBind = file.scalar<glm::mat4>();
        const auto& m = bind.inverseBind;
        require(std::abs(m[0].w) < 1e-5f && std::abs(m[1].w) < 1e-5f && std::abs(m[2].w) < 1e-5f &&
                    std::abs(m[3].w - 1.f) < 1e-5f && std::abs(glm::determinant(m)) > 1e-20f,
                "Invalid inverse bind transform");
    }
    file.array(rig.influences, vertices);
    uint32_t remainingDeltas = 8'000'000;
    for (auto& morph : rig.morphs) {
        morph.name = file.name();
        morph.rest = file.scalar<float>();
        const auto count = file.count(std::min(vertices, remainingDeltas), 0);
        remainingDeltas -= count;
        if (count)
            file.array(morph.deltas, count);
    }
    uint32_t remainingTracks = 250'000;
    uint32_t remainingSamples = 8'000'000;
    for (auto& clip : rig.clips) {
        clip.name = file.name();
        clip.duration = file.scalar<float>();
        const auto tracks = file.count(std::min(65536u, remainingTracks));
        remainingTracks -= tracks;
        clip.tracks.resize(tracks);
        for (auto& track : clip.tracks) {
            track.channel = static_cast<Channel>(file.count(3, 0));
            track.target = file.scalar<uint32_t>();
            track.interpolation = static_cast<Interpolation>(file.count(2, 0));
            const auto stride = track.interpolation == Interpolation::cubic ? 3u : 1u;
            const auto keys = file.count(remainingSamples / stride);
            remainingSamples -= keys * stride;
            file.array(track.times, keys);
            file.array(track.values, keys * stride);
        }
    }
    return rig;
}

void checkMesh(const Scene& mesh) {
    require(mesh.nodes.size() == 1 && mesh.nodes[0].local == glm::mat4(1), "Expected one actor root");
    const auto valid = [](auto v) { return glm::all(glm::lessThan(glm::abs(v), decltype(v)(65536.f))); };
    for (const auto& m : mesh.materials) {
        require(valid(m.base) && valid(m.emissive) &&
                    valid(glm::vec4(m.roughness, m.metallic, m.normalScale, m.cutoff)),
                "Invalid actor material");
        for (const int* map : {&m.albedo, &m.normal, &m.orm}) {
            if (*map >= 0) {
                const auto format = mesh.textures[static_cast<size_t>(*map)].format;
                require(render::isSrgbFormat(format) == (map == &m.albedo), "Wrong actor map colour space");
            }
        }
        // Lobe maps: the sheen and specular colours are sRGB, the others linear.
        const auto lobeMaps = m.lobes.maps();
        for (std::size_t i = 0; i < lobeMaps.size(); ++i)
            if (lobeMaps[i] >= 0) {
                require(static_cast<size_t>(lobeMaps[i]) < mesh.textures.size(), "Invalid actor lobe map");
                const bool colour = i == 1 || i == 5;
                require(render::isSrgbFormat(mesh.textures[static_cast<size_t>(lobeMaps[i])].format) == colour,
                        "Wrong actor lobe map colour space");
            }
    }
    for (const auto& v : mesh.vertices) {
        const auto t = glm::vec3(v.tangent);
        require(valid(v.color) && valid(v.uv) && std::abs(glm::length(v.normal) - 1.f) < .001f &&
                    std::abs(glm::length(t) - 1.f) < .001f && std::abs(glm::dot(v.normal, t)) < .001f &&
                    std::abs(v.tangent.w) == 1.f,
                "Invalid actor vertex");
    }
}

// Reserve all destination ranges before appending. No duplicate scene or texture payloads.
template <typename T> uint32_t prepare(std::vector<T>& dst, size_t count) {
    constexpr auto limit = static_cast<size_t>(std::numeric_limits<int32_t>::max());
    require(count <= limit && dst.size() <= limit - count, "Actor would exceed scene limits");
    dst.reserve(dst.size() + count);
    return static_cast<uint32_t>(dst.size());
}

template <typename T> void appendRecords(std::vector<T>& dst, std::vector<T>& src) {
    dst.insert(dst.end(), std::make_move_iterator(src.begin()), std::make_move_iterator(src.end()));
}
} // namespace

static MeshRange appendFrom(Scene& scene, Reader& file, Rig& rig, ReadOptions options) {
    MeshRange actor;
    rig = readRig(file, options.signature);
    auto mesh = assets::readScene(file, {.magic = options.meshSignature,
                                         .coordinateLimit = options.coordinateLimit,
                                         .expectedVertices = static_cast<uint32_t>(rig.influences.size())});
    checkMesh(mesh);
    rig.vertices = std::move(mesh.vertices);
    std::string error;
    if (!rig.validate(error))
        throw std::runtime_error("Invalid animated mesh: " + error);

    actor.drawCount = static_cast<uint32_t>(mesh.draws.size());
    actor.node = prepare(scene.nodes, 1);
    actor.firstVertex = prepare(scene.vertices, rig.vertices.size());
    actor.firstDraw = prepare(scene.draws, mesh.draws.size());
    const auto indexStart = prepare(scene.indices, mesh.indices.size());
    const auto materialStart = prepare(scene.materials, mesh.materials.size());
    const auto textureStart = static_cast<int>(prepare(scene.textures, mesh.textures.size()));
    for (auto& material : mesh.materials) {
        for (auto* slot : {&material.albedo, &material.normal, &material.orm})
            if (*slot >= 0)
                *slot += textureStart;
        for (auto* slot : material.lobes.mapSlots())
            if (*slot >= 0)
                *slot += textureStart;
    }
    for (auto& draw : mesh.draws) {
        draw.node = actor.node;
        draw.firstIndex += indexStart;
        draw.material += materialStart;
    }
    for (auto& index : mesh.indices)
        index += actor.firstVertex;
    appendRecords(scene.nodes, mesh.nodes);
    appendRecords(scene.materials, mesh.materials);
    appendRecords(scene.textures, mesh.textures);
    appendRecords(scene.indices, mesh.indices);
    appendRecords(scene.draws, mesh.draws);
    scene.vertices.insert(scene.vertices.end(), rig.vertices.begin(), rig.vertices.end());
    scene.deform.firstDraw = std::min(scene.deform.firstDraw, actor.firstDraw);
    scene.deform.firstVertex = std::min(scene.deform.firstVertex, actor.firstVertex);
    return actor;
}

MeshRange detail::append(Scene& scene, const std::filesystem::path& path, Rig& rig, ReadOptions options) {
    Reader file(path);
    return appendFrom(scene, file, rig, options);
}

MeshRange detail::append(Scene& scene, std::span<const std::byte> bytes, Rig& rig, ReadOptions options) {
    Reader file(bytes);
    return appendFrom(scene, file, rig, options);
}

bool MeshRange::matches(const Scene& scene, const Rig& rig, const Player& player) const {
    return player.boundTo(rig) && node < scene.nodes.size() && firstDraw >= scene.deform.firstDraw &&
           firstVertex >= scene.deform.firstVertex && firstDraw < scene.draws.size() &&
           firstVertex < scene.vertices.size() && drawCount != 0 &&
           drawCount <= scene.draws.size() - firstDraw && scene.draws[firstDraw].node == node &&
           rig.vertices.size() <= scene.vertices.size() - firstVertex;
}

bool MeshRange::publish(Scene& scene, const Rig& rig, Player& player, bool motion) const {
    if (!matches(scene, rig, player))
        return false;
    auto output = std::span(scene.vertices).subspan(firstVertex, rig.vertices.size());
    if (!player.skin(output, motion))
        return false;
    for (auto& draw : std::span(scene.draws).subspan(firstDraw, drawCount)) {
        draw.minimum = player.minimum();
        draw.maximum = player.maximum();
    }
    ++scene.deform.revision;
    return true;
}
} // namespace engine::animation
