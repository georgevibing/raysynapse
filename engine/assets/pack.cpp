#include "pack.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <limits>
#include <string_view>

namespace engine::assets {
using namespace engine::render;
namespace {
static_assert(std::endian::native == std::endian::little);
static_assert(sizeof(glm::mat4) == 64 && sizeof(glm::vec3) == 12 && sizeof(Draw) == 40);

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
} // namespace

Scene loadScene(const std::filesystem::path& path, ReadOptions options) {
    Reader file(path);
    return readScene(file, options);
}

Scene loadScene(std::span<const std::byte> bytes, ReadOptions options) {
    Reader file(bytes);
    return readScene(file, options);
}

// The optional LOBES001 section after the textures (engine/assets/lobes.mjs). One record per
// material with lobes: its index and 17 floats. attenuationDistance 0 means infinite.
// LOBES002 adds six int32 map indices per record, -1 for none.
static void readLobes(Reader& file, std::vector<render::Material>& materials, uint32_t textures) {
    // Anything else after the textures is still refused as trailing data.
    require(file.left() >= 12, "Trailing data in asset pack");
    const auto magic = file.scalar<std::array<char, 8>>();
    const std::string_view name(magic.data(), magic.size());
    require(name == "LOBES001" || name == "LOBES002", "Trailing data in asset pack");
    const bool maps = name == "LOBES002";
    const auto records = file.count(static_cast<uint32_t>(materials.size()));
    file.requireBytes(uint64_t(records) * (4 + 17 * 4 + (maps ? 6 * 4 : 0)));
    std::vector<bool> seen(materials.size());
    for (uint32_t r = 0; r < records; ++r) {
        const auto index = file.count(static_cast<uint32_t>(materials.size()) - 1, 0);
        require(!seen[index], "Repeated material lobes");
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
        if (maps) {
            for (int* map : {&l.transmissionMap, &l.sheenColourMap, &l.sheenRoughnessMap, &l.anisotropyMap,
                             &l.specularMap, &l.specularColourMap}) {
                *map = file.scalar<int32_t>();
                require(*map >= -1 && *map < int64_t(textures), "Invalid material lobe map");
            }
        }
        try {
            render::lobes::validate(l, materials[index].name);
        } catch (const std::invalid_argument& e) {
            throw std::runtime_error(e.what());
        }
        materials[index].lobes = l;
    }
}

Scene readScene(Reader& file, ReadOptions options) {
    const auto header = file.scalar<std::array<char, 8>>();
    require(std::string_view(header.data(), header.size()) == options.magic, "Unsupported scene pack");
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
    file.requireBytes(nodes * (name + 4 + 64) + drawCount * 40ULL + materials * (name + 11 * 4 + 5 * 4) +
                      textures * (name + 16 + 4) + vertices * 64ULL + indices * 4ULL);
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
    if (file.left())
        readLobes(file, scene.materials, textures);
    file.finish();
    if (options.validateSurface)
        validateSurface(scene);
    return scene;
}
} // namespace engine::assets
