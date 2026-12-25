#include "pack.hpp"
#include "../render/mips.hpp"
#include "../render/thin.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdio>
#include <limits>
#include <string_view>

namespace engine::assets {
using namespace engine::render;
namespace {
static_assert(std::endian::native == std::endian::little);
static_assert(sizeof(glm::mat4) == 64 && sizeof(glm::vec3) == 12 && sizeof(Draw) == 40);

constexpr std::string_view kRebuildHint =
    "Rebuild from source with: node engine/assets/compile.mjs <source.glb> <out.pack> (or ./dev build --clean)";

std::string hex32(uint32_t value) {
    char buf[16];
    std::snprintf(buf, sizeof(buf), "0x%08x", value);
    return buf;
}

std::string fileLabel(std::string_view sourceName) {
    return sourceName.empty() ? std::string("scene pack") : std::string(sourceName);
}

bool parseSceneMagicVersion(std::string_view magic, uint32_t& outVersion) {
    if (magic.size() != 8 || magic.substr(0, 5) != "SCENE")
        return false;
    uint32_t v = 0;
    for (size_t i = 5; i < 8; ++i) {
        const char c = magic[i];
        if (c < '0' || c > '9')
            return false;
        v = v * 10u + static_cast<uint32_t>(c - '0');
    }
    outVersion = v;
    return true;
}

std::string_view rebuildFor(const ReadOptions& options) {
    return options.rebuildHint.empty() ? kRebuildHint : options.rebuildHint;
}

[[noreturn]] void throwVersionMismatch(std::string_view sourceName, uint32_t fileVersion,
                                       std::string_view rebuild = kRebuildHint) {
    const std::string src = fileLabel(sourceName);
    const std::string rel = fileVersion > kMaxSceneVersion ? "is newer than this reader" : "is not supported by this reader";
    throw std::runtime_error(src + ": scene pack format v" + std::to_string(fileVersion) + " " + rel +
                             " (reader supports v" + std::to_string(kMinSceneVersion) + "..v" +
                             std::to_string(kMaxSceneVersion) + "). " + std::string(rebuild));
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

bool bounded(glm::vec3 v, float limit) {
    return glm::all(glm::lessThan(glm::abs(v), glm::vec3(limit)));
}

bool affine(const glm::mat4& m, float limit) {
    for (int i = 0; i < 4; ++i)
        if (!bounded(glm::vec3(m[i]), limit) || m[i].w != (i == 3 ? 1.f : 0.f))
            return false;
    const auto determinant = glm::determinant(m);
    return std::isfinite(determinant) && std::abs(determinant) > 1e-12f;
}

bool unitRange(float x) {
    return x >= 0 && x <= 1;
}

void validateSurface(const Scene& scene) {
    for (const auto& v : scene.vertices) {
        require(std::isfinite(v.uv.x) && std::isfinite(v.uv.y), "Invalid surface UV");
        const auto tangent = glm::vec3(v.tangent);
        require(std::abs(glm::dot(v.normal, v.normal) - 1) < .001f &&
                    std::abs(glm::dot(tangent, tangent) - 1) < .001f &&
                    std::abs(glm::dot(v.normal, tangent)) < .001f && std::abs(v.tangent.w) == 1,
                "Invalid tangent frame");
        require(unitRange(v.color.r) && unitRange(v.color.g) && unitRange(v.color.b) && unitRange(v.color.a),
                "Invalid surface vertex colour");
    }
    for (const auto& draw : scene.draws) {
        require(glm::determinant(scene.nodes[draw.node].world) > 0, "Bake mirrored surface transforms");
        for (auto i = draw.firstIndex; i < draw.firstIndex + draw.indexCount; ++i) {
            const auto p = scene.vertices[scene.indices[i]].position;
            require(glm::all(glm::greaterThanEqual(p, draw.minimum)) &&
                        glm::all(glm::lessThanEqual(p, draw.maximum)),
                    "Vertex outside surface bounds");
        }
    }
    for (const auto& m : scene.materials) {
        require(unitRange(m.base.r) && unitRange(m.base.g) && unitRange(m.base.b) && unitRange(m.base.a) &&
                    unitRange(m.roughness) && unitRange(m.metallic) && m.normalScale >= 0 &&
                    m.normalScale <= 8 && m.cutoff >= 0 &&
                    glm::all(glm::greaterThanEqual(m.emissive, glm::vec3(0))) &&
                    glm::all(glm::lessThanEqual(m.emissive, glm::vec3(65504))),
                "Invalid surface factors");
        auto transfer = [&](int slot, bool colour) {
            if (slot < 0)
                return true;
            const auto format = scene.textures[static_cast<size_t>(slot)].format;
            return isSrgbFormat(format) == colour;
        };
        require(transfer(m.albedo, true) && transfer(m.normal, false) && transfer(m.orm, false),
                "Incorrect surface map colour space");
    }
}

Texture readTexture(Reader& file) {
    Texture t;
    t.name = file.name();
    t.width = file.count(16384);
    t.height = file.count(16384);
    t.format = file.scalar<Format>();
    if (!isKnownFormat(t.format))
        throw std::runtime_error("Unsupported texture format " + formatName(t.format) + " in " + t.name);
    const auto full = std::bit_width(std::max(t.width, t.height));
    t.levels = file.count(full);
    const bool block = isBlockFormat(t.format);
    if (block && (t.width % 4 != 0 || t.height % 4 != 0))
        throw std::runtime_error("Misaligned " + formatName(t.format) + " image: " + t.name);
    const uint64_t bytes = textureByteSize(t.format, t.width, t.height, t.levels);
    require(bytes <= 512ULL * 1024 * 1024, "Texture too large for scene pack");
    file.array(t.bytes, static_cast<size_t>(bytes));
    return t;
}

// The LOBE chunk, version 1 (engine/assets/lobes.mjs lobeSection): a record count, then per
// material with lobes its index, 17 floats (attenuationDistance 0 means infinite) and six int32
// texture indices, -1 for none. Reads exactly byteLength bytes.
// Simpler versions of the draws. engine/assets/levels.mjs writes them.
void readLevels(Reader& file, uint32_t byteLength, render::Scene& scene) {
    static_assert(sizeof(render::DrawLevel) == 16);
    require(byteLength >= 8, "the chunk is shorter than its counts");
    const auto levels = file.scalar<uint32_t>();
    require(levels >= 1 && uint64_t(levels) * 16 <= byteLength - 8, "invalid level count");
    file.array(scene.levels, levels);
    const auto indices = file.scalar<uint32_t>();
    require(uint64_t(byteLength) == 8 + uint64_t(levels) * 16 + uint64_t(indices) * 4,
            "the chunk length does not match its counts");
    file.array(scene.levelIndices, indices);
    render::checkLevels(scene);
}

// Clusters of the draws. engine/assets/cluster-pack.mjs writes them.
// Version 2 keeps the pages with this bit in the file beside the pack. Version 3 is one of the two for meshes that
// follow joints.
constexpr uint32_t AWAY = 0x80000000u;
void readClusters(Reader& file, uint32_t byteLength, uint32_t version, const std::shared_ptr<render::clusters::Source>& source,
                  uint32_t body, render::Scene& scene) {
    auto& set = scene.clusters;
    uint64_t left = byteLength;
    const auto count = [&](uint64_t each, const char* what) {
        require(left >= 4, "the chunk is shorter than its counts");
        const auto n = file.scalar<uint32_t>();
        left -= 4;
        require(n >= 1 && uint64_t(n) * each <= left, what);
        left -= uint64_t(n) * each;
        return n;
    };
    const bool skinned = version == 3;
    if (skinned) {
        require(body, "clusters that follow joints in a model without any");
        require(left >= 4, "the chunk is shorter than its counts");
        version = file.scalar<uint32_t>();
        left -= 4;
        require(version == 1 || version == 2, "invalid layout of the clusters");
    }
    const auto draws = count(4, "invalid draw count");
    require(draws == scene.draws.size(), "the draw count does not match the scene");
    file.array(set.draws, draws);
    std::vector<render::clusters::Mesh> heads;
    std::vector<render::clusters::Record> records;
    std::vector<uint32_t> sizes, joints;
    file.array(heads, count(sizeof(render::clusters::Mesh), "invalid mesh count"));
    file.array(records, count(sizeof(render::clusters::Record), "invalid record count"));
    if (skinned)
        file.array(joints, count(4, "invalid joint count"));
    file.array(sizes, count(4, "invalid page count"));
    uint64_t place = 0, link = 0; // In the other file, and in `above`.
    // For every page: its checksum, how many others hold the coarser versions of what is in it, and those.
    std::vector<uint32_t> sums, counts, above;
    if (version == 2) {
        if (!source)
            throw std::runtime_error("the detail of this model is in the .pages file beside it. Open that with openPages() and pass it to "
                                     "Stage::load, readLevel or ReadOptions::pages");
        require(left >= 8 + uint64_t(sizes.size()) * 8, "the chunk is shorter than its counts");
        left -= 8 + uint64_t(sizes.size()) * 8;
        place = file.scalar<uint64_t>();
        require(place >= PAGES_HEADER / 4 && place <= UINT64_MAX / 8, "invalid start of the pages");
        file.array(sums, sizes.size());
        file.array(counts, sizes.size());
        uint64_t total = 0;
        for (const auto n : counts)
            total += n;
        require(total * 4 <= left, "invalid coarser pages");
        left -= total * 4;
        file.array(above, size_t(total));
    }
    uint64_t words = 0;
    for (const auto size : sizes)
        words += version == 2 && size & AWAY ? 0 : size;
    require(words * 4 == left, "the chunk length does not match its counts");
    size_t joint = 0; // Where the next mesh that follows joints has its own.
    // The meshes follow each other in every list.
    for (size_t i = 0, record = 0, page = 0; i < heads.size(); ++i) {
        const auto last = i + 1 == heads.size();
        const size_t nextRecord = last ? records.size() : heads[i + 1].record, nextPage = last ? sizes.size() : heads[i + 1].page;
        require(heads[i].record == record && heads[i].page == page && nextRecord > record && nextRecord <= records.size() &&
                    nextPage > page && nextPage <= sizes.size(),
                "a mesh outside the lists");
        auto mesh = std::make_shared<render::clusters::Data>();
        mesh->head = heads[i];
        mesh->head.record = mesh->head.page = mesh->head.joints = 0;
        if (skinned && heads[i].joints != render::clusters::NONE) {
            size_t end = joints.size();
            for (size_t k = i + 1; k < heads.size() && end == joints.size(); ++k)
                if (heads[k].joints != render::clusters::NONE)
                    end = heads[k].joints;
            require(heads[i].joints == joint && end > joint && end <= joints.size(), "the joints of a mesh outside the list");
            mesh->body = body;
            mesh->joints.assign(joints.begin() + std::ptrdiff_t(joint), joints.begin() + std::ptrdiff_t(end));
            joint = end;
        }
        mesh->records.assign(records.begin() + std::ptrdiff_t(record), records.begin() + std::ptrdiff_t(nextRecord));
        uint64_t total = 0;
        for (; page < nextPage; ++page) {
            const bool away = version == 2 && sizes[page] & AWAY;
            const uint32_t size = away ? sizes[page] & ~AWAY : sizes[page];
            require(size >= 1 && size <= render::clusters::PAGE_WORDS, "invalid page size");
            mesh->pages.push_back(uint32_t(total += away ? 0 : size));
            if (version != 2)
                continue;
            mesh->away.push_back({away ? place : 0, size, sums[page], 0});
            place += away ? size : 0;
            mesh->above.pages.insert(mesh->above.pages.end(), above.begin() + std::ptrdiff_t(link), above.begin() + std::ptrdiff_t(link + counts[page]));
            mesh->above.first.push_back(uint32_t(mesh->above.pages.size()));
            link += counts[page];
        }
        if (version == 2) {
            mesh->source = source;
            for (const auto& r : mesh->records)
                if (r.group() && r.to < mesh->away.size())
                    mesh->away[r.to].clusters = std::max(mesh->away[r.to].clusters, uint32_t(std::min<uint64_t>(uint64_t(r.at) + (r.count & ~render::clusters::GROUP), UINT32_MAX)));
        }
        file.array(mesh->words, size_t(total));
        render::clusters::check(*mesh);
        set.meshes.push_back(std::move(mesh));
        record = nextRecord;
    }
    require(joint == joints.size(), "joints without a mesh");
    render::clusters::check(set, scene.draws.size());
}

void readLobes(Reader& file, uint32_t byteLength, std::vector<render::Material>& materials, uint32_t textures) {
    constexpr uint32_t record = 4 + 17 * 4 + 6 * 4;
    require(byteLength >= 4, "the chunk is shorter than its record count");
    const auto records = file.scalar<uint32_t>();
    require(records >= 1 && records <= materials.size(), "invalid record count");
    require(uint64_t(byteLength) == 4 + uint64_t(records) * record, "the chunk length does not match its records");
    std::vector<bool> seen(materials.size());
    for (uint32_t r = 0; r < records; ++r) {
        const auto index = file.scalar<uint32_t>();
        require(index < materials.size(), "material index past the material count");
        require(!seen[index], "repeated material");
        seen[index] = true;
        render::MaterialLobes l;
        l.transmission = file.scalar<float>();
        l.ior = file.scalar<float>();
        l.thickness = file.scalar<float>();
        l.attenuationColour = file.scalar<glm::vec3>();
        l.attenuationDistance = file.scalar<float>();
        if (l.attenuationDistance == 0)
            l.attenuationDistance = std::numeric_limits<float>::infinity();
        l.sheenColour = file.scalar<glm::vec3>();
        l.sheenRoughness = file.scalar<float>();
        l.specular = file.scalar<float>();
        l.specularColour = file.scalar<glm::vec3>();
        l.anisotropy = file.scalar<float>();
        l.anisotropyRotation = file.scalar<float>();
        for (int* map : {&l.transmissionMap, &l.sheenColourMap, &l.sheenRoughnessMap, &l.anisotropyMap,
                         &l.specularMap, &l.specularColourMap}) {
            *map = file.scalar<int32_t>();
            require(*map >= -1 && *map < int64_t(textures), "lobe map index past the texture count");
        }
        // The COAT chunk may have come first.
        const auto& kept = materials[index].lobes;
        l.coatRoughness = kept.coatRoughness;
        l.coatNormalScale = kept.coatNormalScale;
        l.coatMap = kept.coatMap;
        l.coatRoughnessMap = kept.coatRoughnessMap;
        l.coatNormalMap = kept.coatNormalMap;
        try {
            render::lobes::validate(l, materials[index].name);
        } catch (const std::invalid_argument& e) {
            throw std::runtime_error(e.what());
        }
        materials[index].lobes = l;
    }
}

// The COAT chunk, version 1 (engine/assets/lobes.mjs coatSection): a record count, then per
// record the material index, the strength, roughness and normal scale of its clear coat and three
// texture indices.
void readCoats(Reader& file, uint32_t byteLength, std::vector<render::Material>& materials, uint32_t textures) {
    constexpr uint32_t record = 4 + 3 * 4 + 3 * 4;
    require(byteLength >= 4, "the chunk is shorter than its record count");
    const auto records = file.scalar<uint32_t>();
    require(records >= 1 && records <= materials.size(), "invalid record count");
    require(uint64_t(byteLength) == 4 + uint64_t(records) * record, "the chunk length does not match its records");
    std::vector<bool> seen(materials.size());
    for (uint32_t r = 0; r < records; ++r) {
        const auto index = file.scalar<uint32_t>();
        require(index < materials.size(), "material index past the material count");
        require(!seen[index], "repeated material");
        seen[index] = true;
        auto& material = materials[index];
        const auto strength = file.scalar<float>();
        require(strength > 0 && strength <= 1, "invalid Material::coat");
        auto l = material.lobes;
        l.coatRoughness = file.scalar<float>();
        require(l.coatRoughness >= 0, "invalid MaterialLobes::coatRoughness");
        l.coatNormalScale = file.scalar<float>();
        for (int* map : {&l.coatMap, &l.coatRoughnessMap, &l.coatNormalMap}) {
            *map = file.scalar<int32_t>();
            require(*map >= -1 && *map < int64_t(textures), "coat map index past the texture count");
        }
        try {
            render::lobes::validate(l, material.name);
        } catch (const std::invalid_argument& e) {
            throw std::runtime_error(e.what());
        }
        material.coat = strength;
        material.lobes = l;
    }
}

// Reads the chunks it knows (LOBE, COAT, LODS and MIPS, version 1, and CLUS, version 1 to 3), skips and counts any other optional chunk, and
// refuses a required one by name. A LOBE chunk of another version is optional data this reader
// cannot draw: it is skipped and counted, and the materials keep their base surface.
uint32_t readExtensions(Reader& file, std::string_view sourceName, uint32_t version, std::string_view rebuild,
                        render::Scene& scene, uint32_t textures, const ReadOptions& options) {
    bool lobes = false, coats = false, levels = false, clusters = false, mips = false;
    const uint32_t extCount = file.count(64, 0);
    file.requireBytes(static_cast<uint64_t>(extCount) * 16ULL);
    uint32_t skippedOptional = 0;
    for (uint32_t i = 0; i < extCount; ++i) {
        const auto tag = file.scalar<std::array<char, 4>>();
        for (char c : tag)
            require(c >= 0x21 && c <= 0x7e, "Invalid extension tag in scene pack");
        const uint32_t chunkVersion = file.scalar<uint32_t>();
        const uint32_t flags = file.scalar<uint32_t>();
        const uint32_t byteLength = file.scalar<uint32_t>();
        const std::string tagStr(tag.data(), tag.size());
        if (chunkVersion == 0) {
            throw std::runtime_error(fileLabel(sourceName) + ": scene pack v" + std::to_string(version) +
                                     " extension '" + tagStr + "' has invalid chunk version 0. " +
                                     std::string(rebuild));
        }
        const uint32_t unknownFlags = flags & ~ExtensionFlag::knownMask;
        if (unknownFlags != 0) {
            throw std::runtime_error(fileLabel(sourceName) + ": scene pack v" + std::to_string(version) +
                                     " extension '" + tagStr + "' has unsupported extension flags " +
                                     hex32(unknownFlags) + " (reader supports v" +
                                     std::to_string(kMinSceneVersion) + "..v" + std::to_string(kMaxSceneVersion) +
                                     ", flag mask " + hex32(ExtensionFlag::knownMask) + "). " + std::string(rebuild));
        }
        require(byteLength <= (tagStr == "CLUS" ? 0x7fffffffu : 64u * 1024u * 1024u), "Oversized extension payload in scene pack");
        if (byteLength > file.bytesRemaining())
            throw std::runtime_error(fileLabel(sourceName) + ": scene pack v" + std::to_string(version) +
                                     " extension '" + tagStr + "' v" + std::to_string(chunkVersion) +
                                     " is longer than the file (Truncated asset pack). " + std::string(rebuild));
        if ((tagStr == "LOBE" || tagStr == "COAT" || tagStr == "LODS" || tagStr == "CLUS" || tagStr == "MIPS") && (chunkVersion == 1 || (chunkVersion <= 3 && tagStr == "CLUS"))) {
            const std::string where = fileLabel(sourceName) + ": scene pack v" + std::to_string(version) +
                                      " extension '" + tagStr + "' v" + std::to_string(chunkVersion) + ": ";
            auto& read = tagStr == "LOBE" ? lobes : tagStr == "COAT" ? coats : tagStr == "LODS" ? levels : tagStr == "MIPS" ? mips : clusters;
            if (read)
                throw std::runtime_error(where + "repeated chunk. " + std::string(rebuild));
            read = true;
            try {
                if (tagStr == "LOBE")
                    readLobes(file, byteLength, scene.materials, textures);
                else if (tagStr == "COAT")
                    readCoats(file, byteLength, scene.materials, textures);
                else if (tagStr == "LODS")
                    readLevels(file, byteLength, scene);
                else if (tagStr == "MIPS") {
                    std::vector<std::byte> chunk;
                    file.array(chunk, byteLength);
                    render::readMips(chunk, scene.textures, options.pages);
                } else
                    readClusters(file, byteLength, chunkVersion, options.pages, options.joints, scene);
            } catch (const Cancelled&) {
                throw;
            } catch (const std::runtime_error& error) {
                throw std::runtime_error(where + error.what() + ". " + std::string(rebuild));
            }
            continue;
        }
        if ((flags & ExtensionFlag::required) != 0) {
            throw std::runtime_error(fileLabel(sourceName) + ": scene pack v" + std::to_string(version) +
                                     " requires unsupported extension '" + tagStr + "' v" +
                                     std::to_string(chunkVersion) + " (reader supports v" +
                                     std::to_string(kMinSceneVersion) + "..v" + std::to_string(kMaxSceneVersion) +
                                     "). " + std::string(rebuild));
        }
        file.skip(byteLength);
        ++skippedOptional;
    }
    return skippedOptional;
}
} // namespace

Scene loadScene(const std::filesystem::path& path, ReadOptions options) {
    const std::string pathLabel = path.string();
    if (options.sourceName.empty())
        options.sourceName = pathLabel;
    Reader file(path);
    return readScene(file, options);
}

Scene loadScene(std::span<const std::byte> bytes, ReadOptions options) {
    Reader file(bytes);
    return readScene(file, options);
}

static Scene readSceneImpl(Reader& file, ReadOptions options) {
    const std::string_view rebuild = rebuildFor(options);
    const auto header = file.scalar<std::array<char, 8>>();
    const std::string_view magic(header.data(), header.size());
    PackInfo info;
    info.magic.assign(magic);

    uint32_t version = 0;
    if (options.magic.empty()) {
        uint32_t parsed = 0;
        if (!parseSceneMagicVersion(magic, parsed))
            throw std::runtime_error("Unsupported scene pack");
        if (parsed < kMinSceneVersion || parsed > kMaxSceneVersion)
            throwVersionMismatch(options.sourceName, parsed, rebuild);
        version = parsed;
    } else {
        if (magic != options.magic) {
            uint32_t parsed = 0;
            uint32_t wanted = 0;
            if (parseSceneMagicVersion(options.magic, wanted) && parseSceneMagicVersion(magic, parsed) &&
                parsed > kMaxSceneVersion)
                throwVersionMismatch(options.sourceName, parsed, rebuild);
            throw std::runtime_error("Unsupported scene pack");
        }
        if (options.formatVersion != 0) {
            if (options.formatVersion < kMinSceneVersion || options.formatVersion > kMaxSceneVersion)
                throwVersionMismatch(options.sourceName, options.formatVersion, rebuild);
            version = options.formatVersion;
        } else {
            uint32_t parsed = 0;
            if (parseSceneMagicVersion(magic, parsed)) {
                if (parsed < kMinSceneVersion || parsed > kMaxSceneVersion)
                    throwVersionMismatch(options.sourceName, parsed, rebuild);
                version = parsed;
            } else {
                version = kMaxSceneVersion;
            }
        }
    }

    info.version = version;
    if (version >= 2) {
        const uint32_t headerVersion = file.scalar<uint32_t>();
        if (headerVersion != version)
            throwVersionMismatch(options.sourceName, headerVersion, rebuild);
        info.requiredFeatures = file.scalar<uint32_t>();
        const uint32_t unknownFeatures = info.requiredFeatures & ~SceneFeature::knownMask;
        if (unknownFeatures != 0) {
            throw std::runtime_error(fileLabel(options.sourceName) + ": scene pack v" + std::to_string(version) +
                                     " requires unsupported feature bits " + hex32(unknownFeatures) +
                                     " (reader supports v" + std::to_string(kMinSceneVersion) + "..v" +
                                     std::to_string(kMaxSceneVersion) + ", feature mask " +
                                     hex32(SceneFeature::knownMask) + "). " + std::string(rebuild));
        }
        info.headerFlags = file.scalar<uint32_t>();
        if (info.headerFlags != 0) {
            throw std::runtime_error(fileLabel(options.sourceName) + ": scene pack v" + std::to_string(version) +
                                     " has unsupported headerFlags " + hex32(info.headerFlags) +
                                     " (reader supports v" + std::to_string(kMinSceneVersion) + "..v" +
                                     std::to_string(kMaxSceneVersion) + ", headerFlags 0x00000000). " +
                                     std::string(rebuild));
        }
        info.toolRevision = file.string(128, 0);
        require(info.toolRevision.find('\0') == std::string::npos, "Invalid tool revision in scene pack");
    }

    const auto limit = options.coordinateLimit;
    require(std::isfinite(limit) && limit > 0, "Invalid coordinate limit");
    Scene scene;
    const auto nodes = file.count(65536);
    const auto drawCount = file.count(65536);
    const auto materials = file.count(16384);
    const auto textures = file.count(4096, options.minimumTextures);
    const auto vertices = file.count(16'000'000);
    require(options.expectedVertices == 0 || options.expectedVertices == vertices, "Unexpected vertex count");
    const auto indices = file.count(96'000'000);

    // Require space for all fixed fields, one-byte names and at least one
    // RGBA8 texel per image before any count can drive a vector allocation.
    constexpr uint64_t name = 4 + 1;
    file.requireBytes(static_cast<uint64_t>(nodes) * (name + 4 + 64) +
                      static_cast<uint64_t>(drawCount) * 40ULL +
                      static_cast<uint64_t>(materials) * (name + 11 * 4 + 5 * 4) +
                      static_cast<uint64_t>(textures) * (name + 16 + 4) +
                      static_cast<uint64_t>(vertices) * 64ULL + static_cast<uint64_t>(indices) * 4ULL +
                      (version >= 2 ? 4ULL : 0ULL));
    scene.nodes.resize(nodes);
    scene.materials.resize(materials);

    for (size_t i = 0; i < scene.nodes.size(); ++i) {
        auto& node = scene.nodes[i];
        node.name = file.name();
        node.parent = file.scalar<int32_t>();
        require(node.parent >= -1 && node.parent < static_cast<int>(i), "Invalid node hierarchy");
        node.local = file.scalar<glm::mat4>();
        require(affine(node.local, limit), "Invalid local transform");
    }
    scene.updateWorld();
    for (const auto& node : scene.nodes)
        require(affine(node.world, limit), "Invalid world transform");
    uint64_t drawn = 0;
    file.array(scene.draws, drawCount);
    for (const auto& draw : scene.draws) {
        require(draw.node < scene.nodes.size() && draw.material < scene.materials.size(),
                "Invalid draw binding");
        require(draw.indexCount % 3 == 0 && draw.indexCount > 0 && draw.firstIndex < indices &&
                    draw.indexCount <= indices - draw.firstIndex,
                "Invalid triangle range");
        require(bounded(draw.minimum, limit) && bounded(draw.maximum, limit) &&
                    glm::all(glm::lessThanEqual(draw.minimum, draw.maximum)),
                "Invalid mesh bounds");
        drawn += draw.indexCount;
        require(drawn <= 96'000'000, "Excessive scene draw count");
    }
    for (auto& m : scene.materials) {
        m.name = file.name();
        m.base = file.scalar<glm::vec4>();
        m.emissive = file.scalar<glm::vec3>();
        m.roughness = file.scalar<float>();
        m.metallic = file.scalar<float>();
        m.normalScale = file.scalar<float>();
        m.cutoff = file.scalar<float>();
        require(std::isfinite(m.base.a) && bounded(glm::vec3(m.base), std::numeric_limits<float>::max()) &&
                    bounded(m.emissive, std::numeric_limits<float>::max()) && std::isfinite(m.roughness) &&
                    std::isfinite(m.metallic) && std::isfinite(m.normalScale) && std::isfinite(m.cutoff),
                "Invalid material factors");
        for (auto* slot : {&m.albedo, &m.normal, &m.orm}) {
            *slot = file.scalar<int32_t>();
            require(*slot >= -1 && *slot < static_cast<int>(textures), "Invalid material map");
        }
        m.blend = file.count(1, 0) != 0;
        m.doubleSided = file.count(1, 0) != 0;
    }

    file.array(scene.vertices, vertices, options.reserve.vertices);
    for (const auto& vertex : scene.vertices)
        require(bounded(vertex.position, limit), "Invalid vertex position");
    file.array(scene.indices, indices, options.reserve.indices);
    for (const auto i : scene.indices)
        require(i < vertices, "Vertex index outside scene mesh");
    scene.textures.reserve(textures);
    for (uint32_t i = 0; i < textures; ++i)
        scene.textures.push_back(readTexture(file));
    if (version >= 2)
        info.skippedOptionalExtensions =
            readExtensions(file, options.sourceName, version, rebuild, scene, textures, options);
    file.finish();
    if (options.validateSurface)
        validateSurface(scene);
#ifdef ENGINE_ASSETS_NO_THIN_FEATURES
    require(!options.deriveThinFeatures, "This build cannot derive thin features. Set ENGINE_ASSETS_THIN_FEATURES=ON");
#else
    if (options.deriveThinFeatures)
        deriveThinFeatures(scene);
#endif
    if (options.info)
        *options.info = std::move(info);
    return scene;
}

Scene readScene(Reader& file, ReadOptions options) {
    try {
        return readSceneImpl(file, options);
    } catch (const Cancelled&) {
        throw;
    } catch (const std::runtime_error& error) {
        if (options.sourceName.empty())
            throw;
        throw std::runtime_error(prefixSource(options.sourceName, error.what()));
    }
}
} // namespace engine::assets
