#include "import.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <iterator>
#include <limits>
#include <stdexcept>

namespace raysynapse::animation {
namespace {
namespace ExtensionFlag = assets::ExtensionFlag;
using assets::PackInfo;
using assets::Reader;
using assets::require;
using render::Format;
using render::Scene;
static_assert(sizeof(Influence) == 64 && sizeof(Delta) == 40);

constexpr std::string_view kRebuildHint =
    "Rebuild from source with: node raysynapse/animation/compile.mjs <source.glb> <out.rig> (or ./dev build --clean)";

std::string hex32(uint32_t value) {
    char buf[16];
    std::snprintf(buf, sizeof(buf), "0x%08x", value);
    return buf;
}

std::string fileLabel(std::string_view sourceName) {
    return sourceName.empty() ? std::string("rig pack") : std::string(sourceName);
}

bool parseRigMagicVersion(std::string_view magic, uint32_t& outVersion) {
    if (magic.size() != 8 || magic.substr(0, 4) != "SKIN")
        return false;
    uint32_t v = 0;
    for (size_t i = 4; i < 8; ++i) {
        const char c = magic[i];
        if (c < '0' || c > '9')
            return false;
        v = v * 10u + static_cast<uint32_t>(c - '0');
    }
    outVersion = v;
    return true;
}

[[noreturn]] void throwVersionMismatch(std::string_view sourceName, uint32_t fileVersion) {
    const std::string src = fileLabel(sourceName);
    const std::string rel = fileVersion > kMaxRigVersion ? "is newer than this reader" : "is not supported by this reader";
    throw std::runtime_error(src + ": rig pack format v" + std::to_string(fileVersion) + " " + rel +
                             " (reader supports v" + std::to_string(kMinRigVersion) + "..v" +
                             std::to_string(kMaxRigVersion) + "). " + std::string(kRebuildHint));
}

bool allFinite(const glm::mat4& m) {
    for (int c = 0; c < 4; ++c)
        for (int r = 0; r < 4; ++r)
            if (!std::isfinite(m[c][r]))
                return false;
    return true;
}

std::string prefixSource(std::string_view sourceName, const char* message) {
    const std::string text(message ? message : "");
    if (sourceName.empty())
        return text;
    const std::string prefix = std::string(sourceName) + ": ";
    if (text.size() >= prefix.size() && text.compare(0, prefix.size(), prefix) == 0)
        return text;
    return prefix + text;
}

// The optional chunk with animation::FaceNotes and SwingSetup, as livingChunk() in pack.mjs writes it.
constexpr std::string_view kLivingTag = "LIFE";
void readLiving(Reader& file, Rig& rig) {
    rig.face.expressions.resize(file.count(4096, 0));
    for (auto& one : rig.face.expressions) {
        one.name = file.name();
        one.shapes.resize(file.count(4096, 0));
        for (auto& part : one.shapes) {
            part.shape = file.name();
            part.weight = file.scalar<float>();
        }
        one.blink = file.scalar<float>();
        one.gaze = file.scalar<float>();
        one.speech = file.scalar<float>();
    }
    rig.face.joints.resize(file.count(4096, 0));
    for (auto& [name, bone] : rig.face.joints) {
        name = file.name();
        bone = file.scalar<uint32_t>();
    }
    rig.face.ranged = file.count(1, 0) != 0;
    if (rig.face.ranged)
        for (auto& range : rig.face.gaze) {
            range.most = file.scalar<float>();
            range.turn = file.scalar<float>();
        }
    rig.swing.bodies.resize(file.count(65536, 0));
    for (auto& body : rig.swing.bodies) {
        body.bone = file.scalar<uint32_t>();
        body.a = file.scalar<glm::vec3>();
        body.b = file.scalar<glm::vec3>();
        body.radius = file.scalar<float>();
    }
    rig.swing.chains.resize(file.count(16384, 0));
    for (auto& chain : rig.swing.chains) {
        chain.name = file.string(4096, 0);
        chain.joints.resize(file.count(16384));
        for (auto& joint : chain.joints) {
            joint.bone = file.scalar<uint32_t>();
            joint.stiffness = file.scalar<float>();
            joint.drag = file.scalar<float>();
            joint.gravity = file.scalar<float>();
            joint.radius = file.scalar<float>();
            joint.limit = file.scalar<float>();
            joint.down = file.scalar<glm::vec3>();
        }
        chain.bodies.resize(file.count(65536, 0));
        for (auto& body : chain.bodies)
            body = file.scalar<uint32_t>();
        chain.tip = file.scalar<glm::vec3>();
        const auto flags = file.count(3, 0);
        chain.shaped = flags & 1;
        chain.anchored = flags & 2;
    }
}

uint32_t readRigExtensions(Reader& file, std::string_view sourceName, uint32_t version, Rig& rig) {
    const uint32_t extCount = file.count(64, 0);
    file.requireBytes(static_cast<uint64_t>(extCount) * 16ULL);
    uint32_t skippedOptional = 0;
    for (uint32_t i = 0; i < extCount; ++i) {
        const auto tag = file.scalar<std::array<char, 4>>();
        for (char c : tag)
            require(c >= 0x21 && c <= 0x7e, "Invalid extension tag in rig pack");
        const uint32_t chunkVersion = file.scalar<uint32_t>();
        const uint32_t flags = file.scalar<uint32_t>();
        const uint32_t byteLength = file.scalar<uint32_t>();
        const std::string tagStr(tag.data(), tag.size());
        if (chunkVersion == 0) {
            throw std::runtime_error(fileLabel(sourceName) + ": rig pack v" + std::to_string(version) +
                                     " extension '" + tagStr + "' has invalid chunk version 0. " +
                                     std::string(kRebuildHint));
        }
        const uint32_t unknownFlags = flags & ~ExtensionFlag::knownMask;
        if (unknownFlags != 0) {
            throw std::runtime_error(fileLabel(sourceName) + ": rig pack v" + std::to_string(version) +
                                     " extension '" + tagStr + "' has unsupported extension flags " +
                                     hex32(unknownFlags) + " (reader supports v" +
                                     std::to_string(kMinRigVersion) + "..v" + std::to_string(kMaxRigVersion) +
                                     ", flag mask " + hex32(ExtensionFlag::knownMask) + "). " +
                                     std::string(kRebuildHint));
        }
        require(byteLength <= 64u * 1024u * 1024u, "Oversized extension payload in rig pack");
        file.requireBytes(byteLength);
        if ((flags & ExtensionFlag::required) != 0) {
            throw std::runtime_error(fileLabel(sourceName) + ": rig pack v" + std::to_string(version) +
                                     " requires unsupported extension '" + tagStr + "' v" +
                                     std::to_string(chunkVersion) + " (reader supports v" +
                                     std::to_string(kMinRigVersion) + "..v" + std::to_string(kMaxRigVersion) +
                                     "). " + std::string(kRebuildHint));
        }
        if (tagStr == kLivingTag && chunkVersion == 1) {
            const auto after = file.bytesRemaining() - byteLength;
            readLiving(file, rig);
            require(file.bytesRemaining() == after, "Invalid notes on the face and loose parts in rig pack");
            continue;
        }
        file.skip(byteLength);
        ++skippedOptional;
    }
    return skippedOptional;
}

Rig readRig(Reader& file, const ReadOptions& options, PackInfo& info) {
    const auto header = file.scalar<std::array<char, 8>>();
    const std::string_view magic(header.data(), header.size());
    info.magic.assign(magic);

    uint32_t version = 0;
    if (options.signature.empty()) {
        uint32_t parsed = 0;
        if (!parseRigMagicVersion(magic, parsed))
            throw std::runtime_error(fileLabel(options.sourceName) + ": this is not a rig pack. Import the model again");
        if (parsed < kMinRigVersion || parsed > kMaxRigVersion)
            throwVersionMismatch(options.sourceName, parsed);
        version = parsed;
    } else {
        if (magic != options.signature) {
            uint32_t parsed = 0;
            uint32_t wanted = 0;
            if (parseRigMagicVersion(options.signature, wanted) && parseRigMagicVersion(magic, parsed) &&
                parsed > kMaxRigVersion)
                throwVersionMismatch(options.sourceName, parsed);
            throw std::runtime_error(fileLabel(options.sourceName) + ": this is not a rig pack of the expected format. Import the model again");
        }
        if (options.formatVersion != 0) {
            if (options.formatVersion < kMinRigVersion || options.formatVersion > kMaxRigVersion)
                throwVersionMismatch(options.sourceName, options.formatVersion);
            version = options.formatVersion;
        } else {
            uint32_t parsed = 0;
            if (parseRigMagicVersion(magic, parsed)) {
                if (parsed < kMinRigVersion || parsed > kMaxRigVersion)
                    throwVersionMismatch(options.sourceName, parsed);
                version = parsed;
            } else {
                version = kMaxRigVersion;
            }
        }
    }

    info.version = version;
    if (version >= 2) {
        const uint32_t headerVersion = file.scalar<uint32_t>();
        if (headerVersion != version)
            throwVersionMismatch(options.sourceName, headerVersion);
        info.requiredFeatures = file.scalar<uint32_t>();
        const uint32_t unknownFeatures = info.requiredFeatures & ~RigFeature::knownMask;
        if (unknownFeatures != 0) {
            throw std::runtime_error(fileLabel(options.sourceName) + ": rig pack v" + std::to_string(version) +
                                     " requires unsupported feature bits " + hex32(unknownFeatures) +
                                     " (reader supports v" + std::to_string(kMinRigVersion) + "..v" +
                                     std::to_string(kMaxRigVersion) + ", feature mask " +
                                     hex32(RigFeature::knownMask) + "). " + std::string(kRebuildHint));
        }
        info.headerFlags = file.scalar<uint32_t>();
        if (info.headerFlags != 0) {
            throw std::runtime_error(fileLabel(options.sourceName) + ": rig pack v" + std::to_string(version) +
                                     " has unsupported headerFlags " + hex32(info.headerFlags) +
                                     " (reader supports v" + std::to_string(kMinRigVersion) + "..v" +
                                     std::to_string(kMaxRigVersion) + ", headerFlags 0x00000000). " +
                                     std::string(kRebuildHint));
        }
        info.toolRevision = file.string(128, 0);
        require(info.toolRevision.find('\0') == std::string::npos, "Invalid tool revision in rig pack");
    }

    const auto boneCount = file.count(16384);
    const auto bindingCount = file.count(65536);
    const auto vertices = file.count(2'000'000);
    const auto morphCount = file.count(8192, 0);
    const auto clipCount = file.count(4096, 0);

    // Require minimum record bytes before allocating any vectors from untrusted counts.
    constexpr uint64_t minName = 4 + 1;
    file.requireBytes(static_cast<uint64_t>(boneCount) * (minName + 4 + 12 + 16 + 12) +
                      static_cast<uint64_t>(bindingCount) * (4 + 64) +
                      static_cast<uint64_t>(vertices) * sizeof(Influence) +
                      static_cast<uint64_t>(morphCount) * (minName + 4 + 4) +
                      static_cast<uint64_t>(clipCount) * (minName + 4 + 4) +
                      (version >= 2 ? 4ULL : 0ULL) + 8ULL);

    Rig rig;
    rig.bones.resize(boneCount);
    rig.bindings.resize(bindingCount);
    rig.morphs.resize(morphCount);
    rig.clips.resize(clipCount);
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
        require(allFinite(m) && std::abs(m[0].w) < 1e-5f && std::abs(m[1].w) < 1e-5f &&
                    std::abs(m[2].w) < 1e-5f && std::abs(m[3].w - 1.f) < 1e-5f &&
                    std::abs(glm::determinant(m)) > 1e-20f,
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
        file.requireBytes(static_cast<uint64_t>(tracks) * (16ULL + 4ULL + 16ULL));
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
    if (version >= 2)
        info.skippedOptionalExtensions = readRigExtensions(file, options.sourceName, version, rig);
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

static MeshRange appendFromImpl(Scene& scene, Reader& file, Rig& rig, ReadOptions options) {
    MeshRange actor;
    RigPackInfo packInfo;
    rig = readRig(file, options, packInfo.rig);
    auto mesh = assets::readScene(
        file, {.magic = options.meshSignature,
               .sourceName = options.sourceName,
               .rebuildHint = kRebuildHint,
               .formatVersion = options.formatVersion,
               .coordinateLimit = options.coordinateLimit,
               .expectedVertices = static_cast<uint32_t>(rig.influences.size()),
               .info = &packInfo.mesh,
               .pages = options.pages,
               .joints = static_cast<uint32_t>(rig.bindings.size()),
               .deferTextureBytes = options.deferTextureBytes});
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
    if (options.info)
        *options.info = std::move(packInfo);
    if (options.detail)
        *options.detail = {std::move(mesh.levels), std::move(mesh.levelIndices), std::move(mesh.clusters)};
    return actor;
}

static MeshRange appendFrom(Scene& scene, Reader& file, Rig& rig, ReadOptions options) {
    try {
        return appendFromImpl(scene, file, rig, options);
    } catch (const assets::Cancelled&) {
        throw;
    } catch (const std::runtime_error& error) {
        if (options.sourceName.empty())
            throw;
        throw std::runtime_error(prefixSource(options.sourceName, error.what()));
    }
}

MeshRange detail::append(Scene& scene, const std::filesystem::path& path, Rig& rig, ReadOptions options) {
    const std::string pathLabel = path.string();
    if (options.sourceName.empty())
        options.sourceName = pathLabel;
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
} // namespace raysynapse::animation
