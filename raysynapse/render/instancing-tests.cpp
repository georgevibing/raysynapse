#include "append.hpp"
#include "encode.hpp"
#include "renderer.hpp"
#include <array>
#include <cstdio>
#include <numeric>
#include <stdexcept>

using namespace raysynapse::render;
namespace {
void require(bool ok) {
    if (!ok)
        throw std::runtime_error("Static instance storage or transforms changed");
}

void repeatedAssembly() {
    constexpr unsigned copies = 32, vertices = 4096;
    Scene part;
    part.nodes.resize(2);
    part.nodes[0].local[3].z = 2;
    part.nodes[1].parent = 0;
    part.nodes[1].local[3].y = -3;
    part.materials.resize(1);
    part.textures.resize(1);
    part.materials[0].albedo = 0;
    part.vertices.resize(vertices);
    for (unsigned i = 0; i < vertices; ++i)
        part.vertices[i].position = {float(i % 64), float(i / 64), 0};
    part.indices.resize(vertices * 3);
    for (unsigned i = 0; i < part.indices.size(); ++i)
        part.indices[i] = i % vertices;
    part.draws.push_back({1, 0, 0, vertices * 3, {0, 0, 0}, {63, 63, 0}});
    part.baked.resize(1);
    part.baked[0].sky = .5f;

    Scene shared;
    shared.nodes.resize(copies);
    for (unsigned i = 0; i < copies; ++i)
        shared.nodes[i].local[3].x = float(i);
    Scene full = shared;
    for (int i = 0; i < int(copies); ++i)
        appendStatic(full, Scene(part), i);
    const auto first = appendStatic(shared, Scene(part), 0);
    const auto* base = shared.vertices.data();
    const auto* indices = shared.indices.data();
    std::array<int, copies - 1> parents{};
    std::iota(parents.begin(), parents.end(), 1);
    const auto instances = instanceStatic(shared, first, parents);
    require(instances.size() == parents.size() && base == shared.vertices.data() && indices == shared.indices.data());
    require(shared.draws.size() == copies && shared.nodes.size() == full.nodes.size());
    require(shared.materials.size() == 1 && shared.textures.size() == 1 && shared.baked.size() == 1);
    for (unsigned i = 0; i < copies; ++i) {
        const auto& d = shared.draws[i];
        const auto& ref = full.draws[i];
        require(d.node == ref.node && shared.nodes[d.node].world == full.nodes[ref.node].world &&
                d.material == first.firstMaterial && d.firstIndex == first.firstIndex && d.indexCount == ref.indexCount);
        for (unsigned k = 0; k < d.indexCount; ++k)
            require(shared.vertices[shared.indices[d.firstIndex + k]].position ==
                    full.vertices[full.indices[ref.firstIndex + k]].position);
    }
    const auto bulk = [](const Scene& s) {
        return s.vertices.capacity() * sizeof(Vertex) + s.indices.capacity() * sizeof(std::uint32_t);
    };
    require(shared.vertices.size() * copies == full.vertices.size() && shared.indices.size() * copies == full.indices.size());
    std::printf("32 assemblies, vertex and index capacity in bytes: %zu copied, %zu shared\n", bulk(full), bulk(shared));

    const auto reject = [&](StaticRange r, std::array<int, 2> mount) {
        try {
            (void)instanceStatic(shared, r, mount);
        } catch (const std::invalid_argument&) {
            require(shared.draws.size() == copies && shared.nodes.size() == full.nodes.size());
            return;
        }
        throw std::runtime_error("Invalid instance accepted");
    };
    reject(first, {1, -2});
    auto bad = first;
    --bad.vertexCount;
    reject(bad, {1, 2});
    bad = first;
    bad.textureCount = 0;
    reject(bad, {1, 2});
    shared.nodes[0].local[1].y = 0;
    reject(first, {1, 2});
    shared.nodes[0].local[1].y = 1;
    shared.nodes[instances[0].firstNode].visible = false;
    std::vector<bool> visible;
    shared.updateVisibility(visible);
    require(visible[shared.draws[0].node] && !visible[shared.draws[1].node] && visible[shared.draws[2].node]);

    Scene unlit = part;
    unlit.baked.clear();
    appendStatic(shared, std::move(unlit));
    require(shared.baked.size() == 1);
    appendStatic(shared, Scene(part));
    require(shared.baked.size() == 2 * vertices + 1 && shared.baked[vertices] == BakedLight{} &&
            shared.baked.back() == part.baked.front());
    // Both earlier draws and the plain mesh after the instances need an
    // empty slot once a draw uses clusters. Keep the LOD table sorted.
    part.levels.push_back({0, 0, 3, 1.f});
    part.levelIndices = {0, 1, 2};
    part.clusters.meshes.push_back(std::make_shared<clusters::Data>());
    part.clusters.draws.push_back(0);
    appendStatic(shared, Scene(part));
    const auto detailRange = appendStatic(shared, Scene(part));
    const auto more = instanceStatic(shared, detailRange, std::array{1, 2});
    require(shared.levels.size() == 4 && shared.levelIndices.size() == 6 &&
            shared.levels.back().draw == more.back().firstDraw && shared.levels.back().firstIndex == 3 &&
            shared.levelIndices[3] == detailRange.firstVertex);
    require(shared.clusters.draws.front() == clusters::NONE && shared.clusters.draws.back() == 1 &&
            shared.clusters.meshes.size() == 2 && shared.clusters.meshes[1] == part.clusters.meshes[0]);
    part.clusters = {};
    part.levels.clear();
    part.levelIndices.clear();
    appendStatic(shared, std::move(part));
    require(shared.clusters.draws.back() == clusters::NONE && shared.clusters.draws.size() == shared.draws.size());
    clusters::check(shared.clusters, shared.draws.size());
    checkLevels(shared);
    for (auto offset : {0u, 1u, vertices, vertices * 3, vertices * 16}) {
        const auto expected = detail::bakedRange(shared, offset, vertices * 16 - offset);
        std::size_t next = offset;
        detail::writeBaked(shared, offset, expected.size(), [&](std::size_t at, std::span<const BakedLight> block) {
            require(!block.empty() && at == next && block.size() <= expected.size() - (at - offset));
            require(std::equal(block.begin(), block.end(), expected.begin() + (at - offset)));
            if (at < shared.baked.size())
                require(block.data() == shared.baked.data() + at);
            else
                require(block.data() == detail::neutralBaked.data());
            next += block.size();
        });
        require(next == offset + expected.size());
    }
}
} // namespace
int main() {
    repeatedAssembly();
    Scene s;
    s.materials.resize(2);
    s.materials[1].unlit = true;
    s.indices.resize(9);
    s.nodes.resize(8);
    for (unsigned i = 0; i != 8; ++i)
        s.draws.push_back({i, i >= 6 ? 1u : 0u, i < 4 ? 0u : 3u, i == 5 ? 6u : 3u, {-1, -1, 0}, {1, 1, 0}});
    s.nodes[2].visible = false;
    s.instanceRuns = true;
    Renderer<> r(s);
    const auto& frame =
        r.prepare({.camera = {{0, 0, 3}, {0, 0, -1}, 1.f, 1.f, .1f, 10.f}, .width = 64, .height = 64});
    if (frame.instances[0].detail.w != 0 || frame.instances[6].detail.w != 1)
        return 2;
    auto check = [&](std::span<const unsigned> ids, bool enabled, unsigned expected) {
        size_t cursor = 0;
        unsigned bound = UINT32_MAX, calls = 0;
        encodeInstances(
            s.draws, ids, enabled, [&](unsigned, unsigned material) { bound = material; },
            [&](unsigned id, unsigned first, unsigned count, unsigned copies) {
                ++calls;
                for (unsigned i = 0; i < copies; ++i) {
                    if (cursor >= ids.size() || ids[cursor++] != id + i)
                        throw std::runtime_error("Run changed instance order");
                    const auto& d = s.draws.at(id + i);
                    if (d.material != bound || d.firstIndex != first || d.indexCount != count)
                        throw std::runtime_error("Mixed geometry or materials");
                }
            });
        if (cursor != ids.size() || calls != expected)
            throw std::runtime_error("Unexpected instance count");
    };
    check({}, true, 0);
    check(frame.opaque, true, 5);
    Scene control = s;
    control.instanceRuns = false;
    control.preserveOpaqueOrder = true;
    control.nodes[0].world[3].z = -1.f;
    Renderer<> reference(control);
    const auto& ordered = reference.prepare(
        {.camera = {{0, 0, 3}, {0, 0, -1}, 1.f, 1.f, .1f, 10.f}, .width = 64, .height = 64});
    if (ordered.opaque != frame.opaque)
        return 3;
    check(ordered.opaque, false, 7);
    check(frame.opaque, false, 7);
    check(std::array{7u, 6u, 0u, 1u, 1u}, true, 4);
    try {
        check(std::array{7u, 8u}, true, 1);
    } catch (const std::out_of_range&) {
        return 0;
    }
    return 1;
}
