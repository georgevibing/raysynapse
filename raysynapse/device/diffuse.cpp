// SPDX-License-Identifier: MIT
#include "pipeline.hpp"
#ifdef RAYSYNAPSE_EXPERIMENTAL_PANEL_GI
#include "panel.hpp"
#endif
#include "diffuse-cache.hpp"
#include "diffuse-material.hpp"
#include <algorithm>
#include <utility>
#include <array>
#include <bit>
#include <cmath>
#include <limits>

namespace raysynapse::gpu {
namespace {
using glm::vec3;
using glm::vec4;
using Word = std::uint32_t;
// The prefix, instance tree and face table are uploaded every draw. Mesh trees
// have a separate, persistent address range in the same camera light buffer.
constexpr unsigned header = 36, stride = 48, maxCells = 16384;
constexpr Word solid = 1, missing = 2;

struct Bounds {
    vec3 lo{1.e30f}, hi{-1.e30f};
    unsigned id = 0;
    void include(vec3 v) {
        lo = glm::min(lo, v);
        hi = glm::max(hi, v);
    }
};
void put(std::vector<Word>& words, unsigned at, vec3 v, Word w) {
    for (unsigned i = 0; i < 3; ++i)
        words[at + i] = std::bit_cast<Word>(v[i]);
    words[at + 3] = w;
}

// A node is two float4s. The fourth lanes are the next address after the
// subtree and a leaf payload. No traversal stack, even on WebGPU. A mesh leaf
// has at most four triangles inline. A top-level leaf has one resident slot.
template <class Leaf>
void flatten(std::vector<Word>& words, unsigned base, std::span<Bounds> items, unsigned capacity, const Leaf& leaf) {
    const auto node = unsigned(words.size());
    words.resize(node + 8);
    Bounds box;
    for (const auto& item : items) {
        box.include(item.lo);
        box.include(item.hi);
    }
    unsigned payload = 0;
    if (items.size() <= capacity) {
        payload = leaf(items);
    } else {
        const auto size = box.hi - box.lo;
        unsigned axis = size.x > size.y ? 0u : 1u;
        if (size[axis] < size.z)
            axis = 2;
        const auto half = items.size() / 2;
        std::nth_element(items.begin(), items.begin() + half, items.end(), [axis](const Bounds& a, const Bounds& b) {
            const auto x = a.lo[axis] + a.hi[axis], y = b.lo[axis] + b.hi[axis];
            return x == y ? a.id < b.id : x < y;
        });
        flatten(words, base, items.first(half), capacity, leaf);
        flatten(words, base, items.subspan(half), capacity, leaf);
    }
    put(words, node, box.lo, base + unsigned(words.size()));
    put(words, node + 4, box.hi, payload);
}

// Only collapse a triangle shell to its exact slab intersection if each face
// is covered by two complementary triangles. In particular a frame, open box
// or a wall with an aperture always keeps its triangles.
bool closedBox(std::span<const vec3> corner, const render::Draw& draw) {
    if (corner.size() != 36 || glm::any(glm::lessThanEqual(draw.maximum - draw.minimum, vec3(.0002f))))
        return false;
    unsigned faces[6]{};
    for (unsigned i = 0; i < 36; i += 3) {
        unsigned corners[3]{};
        for (unsigned j = 0; j < 3; ++j) {
            const auto p = corner[i + j];
            for (unsigned k = 0; k < 3; ++k)
                if (p[k] == draw.maximum[k])
                    corners[j] |= 1u << k;
                else if (p[k] != draw.minimum[k])
                    return false;
        }
        const unsigned fixed = 7u ^ ((corners[0] ^ corners[1]) | (corners[0] ^ corners[2]));
        if (!std::has_single_bit(fixed) || corners[0] == corners[1] || corners[0] == corners[2] ||
            corners[1] == corners[2])
            return false;
        const auto opposite = corners[0] ^ corners[1] ^ corners[2];
        auto& mask = faces[2 * std::countr_zero(fixed) + int(bool(corners[0] & fixed))];
        if (!mask)
            mask = 1u << (opposite ^ (7u ^ fixed));
        else if (mask == (1u << opposite))
            mask = 256;
        else
            return false;
    }
    return std::ranges::all_of(faces, [](auto mask) { return mask == 256; });
}

// At most one node per triangle with median splitting and four per leaf.
constexpr unsigned sites = 9;
constexpr std::uint64_t treeWords(std::uint64_t triangles) { return sites + 17 * triangles; }

unsigned meshTree(const render::Scene& scene, const detail::DiffuseSource& source, bool mirrored, render::Draw& draw,
                  bool skin, std::vector<Word>& words, unsigned base, unsigned limit) {
    if (!source.valid)
        return missing;
    const auto cut = detail::diffuseCut(source);
    const auto triangles = unsigned(detail::diffuseTriangles(source, cut));
    // A closed box stores no triangles.
    const bool fits = treeWords(triangles) <= limit - words.size();
    if (!triangles || (!fits && triangles != 12))
        return missing;
    const auto corners = detail::diffuseCorners(scene, source, cut, mirrored);
    if (corners.empty())
        return missing;
    if (!skin && closedBox(corners, draw))
        return solid;
    if (!fits)
        return missing;
    // The animation palette changes the draw's culling box, not the
    // positions in the CPU stream. Derive a stable coordinate frame for
    // this part only, once per resident tree. Keep live bounds for selection.
    if (skin) {
        Bounds bind;
        for (const auto& corner : corners)
            bind.include(corner);
        draw.minimum = bind.lo;
        draw.maximum = bind.hi;
        if (closedBox(corners, draw))
            return solid;
    }
    std::vector<Bounds> items(triangles);
    const auto centre = (draw.minimum + draw.maximum) * .5f;
    const auto vertex = [&](unsigned i) { return corners[i] - centre; };
    for (unsigned i = 0; i < triangles; ++i) {
        auto& box = items[i];
        box.id = i * 3;
        for (unsigned j = 0; j < 3; ++j)
            box.include(vertex(box.id + j));
    }
    // A coarse face can cover a whole sparse mesh. Seed each direction on
    // an actual triangle instead of firing through the centre of empty space.
    // Two area strata serve as light samples for non-rectangular emitters.
    const auto table = unsigned(words.size());
    words.resize(table + sites);
    const auto root = unsigned(words.size()) + base;
    std::array<float, 6> largest{};
    float area = 0;
    for (const auto& item : items) {
        const auto a = vertex(item.id);
        area += glm::length(glm::cross(vertex(item.id + 1) - a, vertex(item.id + 2) - a)) * .5f;
    }
    words[table + 8] = std::bit_cast<Word>(area);
    float sum = 0;
    flatten(words, base, items, 4, [&](std::span<Bounds> leaf) {
        // The standard library may partition ties differently on each API.
        std::ranges::sort(leaf, {}, &Bounds::id);
        for (const auto& box : leaf) {
            const auto a = vertex(box.id);
            const auto u = vertex(box.id + 1) - a, v = vertex(box.id + 2) - a;
            const auto cross = glm::cross(u, v);
            const auto address = base + unsigned(words.size());
            sum += .5f * glm::length(cross);
            for (unsigned j = 0; j < 2; ++j)
                if (!words[table + 6 + j] && sum > area * (.25f + .5f * j))
                    words[table + 6 + j] = address;
            for (unsigned k = 0; k < 3; ++k) {
                const auto dir = k * 2 + unsigned(cross[k] < 0);
                if (std::abs(cross[k]) > largest[dir]) {
                    largest[dir] = std::abs(cross[k]);
                    words[table + dir] = address;
                }
            }
            for (auto value : {a, u, v})
                for (unsigned k = 0; k < 3; ++k)
                    words.push_back(std::bit_cast<Word>(value[k]));
        }
        return unsigned(leaf.size());
    });
    return root;
}

// An ellipsoid uses a continuous cubical parameterization. Require both the
// positions and the face normals to agree before replacing a solid box.
bool rounded(const render::Scene& scene, const render::Draw& draw, vec3 middle, vec3 halfSize) {
    if (draw.indexCount < 96 || glm::any(glm::lessThan(halfSize, vec3(.0001f))))
        return false;
    for (unsigned i = 0; i < 24; ++i) {
        const auto at = draw.firstIndex + i * (draw.indexCount / 24);
        if (at >= scene.indices.size() || scene.indices[at] >= scene.vertices.size())
            return false;
        const auto& v = scene.vertices[scene.indices[at]];
        const auto radius = (v.position - middle) / halfSize;
        if (std::abs(glm::dot(radius, radius) - 1) > .04f || glm::dot(radius, v.normal) < .85f)
            return false;
    }
    return true;
}
} // namespace

// Collect during ordinary draw classification. Hidden slots cost no extra traversal.
void detail::ViewPacket::considerDiffuse(unsigned id, const render::DrawStyle& style, const render::Material& material) {
    const auto bright = [](vec3 c) { return glm::dot(glm::max(c, vec3(0)), vec3(.2126f, .7152f, .0722f)); };
    const float glow = style.bounces ? bright(vec3(instances[id].emissive)) : 0;
    // Probe rays do not hit skinned characters, so a character is considered only while it emits light.
    // Every surface receives probe light, whereas the surface grid lights only the draws it contains.
    const bool posed = id >= firstDynamic;
    if (diffuseProbes && (!style.bounces || (posed && !(glow > 0))))
        return;
    const auto& draw = diffuseDraws[id];
    const auto& world = instances[id].world;
    const auto middle = vec3(world * vec4((draw.minimum + draw.maximum) * .5f, 1));
    const vec3 h = (draw.maximum - draw.minimum) * .5f;
    const auto half = glm::abs(vec3(world[0])) * h.x + glm::abs(vec3(world[1])) * h.y + glm::abs(vec3(world[2])) * h.z;
    if (!std::isfinite(glm::dot(middle, middle) + glm::dot(half, half))) {
        diffuseLimited = true;
        return;
    }
    nearby.push_back({id, style.castsShadow && !style.blend && style.bounces && !posed, style.bounces, middle - half, middle + half, glow,
                      {style.levels, style.levelShift, style.clusters, glow > 0 || bright(material.emissive) > 0}});
}

// Mesh trees are kept across an edit unless their source triangles or vertices changed. The space of
// discarded trees is reclaimed at the next repack.
void Pipeline::editDiffuse(const render::SceneEdit& change) {
    lastDiffuse.clear();
    diffuseRoots.clear();
    const auto& scene = renderer.source();
    const std::pair levels{std::as_const(scene).levelIndices.data(), scene.levelIndices.size()};
    const bool others = std::exchange(diffuseLevels, levels) != levels || !change.vertices.empty() || !change.indices.empty() ||
                        !change.draws.empty() || scene.draws.size() != renderer.output().instances.size();
    // The keys contain addresses. The first edit also resets everything, because no use was recorded before
    // it.
    if (std::exchange(diffuseIndices, scene.indices.data()) != scene.indices.data()) {
        diffuseGeometry.clear();
        diffuseMeshes.clear();
        diffuseUses.clear();
        diffuseUploaded = 0;
        return;
    }
    std::erase_if(diffuseUses, [&](const auto& item) {
        return !diffuseMeshes.contains(item.first) || !detail::diffuseKept(item.second, change, others);
    });
    std::erase_if(diffuseMeshes, [&](const auto& item) { return !diffuseUses.contains(item.first); });
}

void Pipeline::prepareDiffuse(Packet& packet, const Lighting& lighting, const Effects& effects) {
    const render::Zone scope("Prepare diffuse light");
    const auto& scene = renderer.source();
    if (packet.nearby.empty())
        return;
    // Prefer lights near this view when the bounded secondary list is full.
    // These are indices in the existing light buffer, independent of tile order.
    std::array<std::pair<float, unsigned>, 4> nearest;
    nearest.fill({std::numeric_limits<float>::max(), 0});
    for (unsigned i = 0; i < sources.size(); ++i) {
        const auto d = sources[i].position - packet.camera.eye;
        auto item = std::pair{glm::dot(d, d), i};
        for (auto& spot : nearest)
            if (item < spot)
                std::swap(spot, item);
    }
    const auto lights = unsigned(std::min<size_t>(4, sources.size()));
    std::array<vec3, 4> lampPlaces{};
    for (unsigned i = 0; i < lights; ++i)
        lampPlaces[i] = sources[nearest[i].second].position;
    packet.diffuseSet.choose(packet.nearby, std::span(lampPlaces).first(lights), packet.camera.eye, diffuseMost);
    packet.diffuseLimited |= packet.diffuseSet.limited();
    const auto taken = packet.diffuseSet.taken();
    const auto count = unsigned(taken.size());
    const auto chosen = [&](unsigned i) -> const detail::DiffuseCandidate& { return packet.nearby[taken[i]]; };

    // Mesh data survives rigid motion. Share a tree among repeated instances.
    // A region change need only append previously unseen geometry. The device
    // sees the new suffix once. A failed submission cannot advance its cursor.
    const auto skinned = [&](unsigned id) { return skinningSetup && id >= scene.deform.firstDraw; };
    // A simplified mesh occludes the same light. Skinned and morphed draws keep their full triangles.
    auto& meshSources = diffuseSources;
    meshSources.resize(count);
    bool repack = diffuseRoots.size() != count;
    for (unsigned i = 0; i < count; ++i) {
        const auto id = chosen(i).draw;
        const auto& draw = scene.draws[id];
        const auto& world = packet.instances[id].world;
        const float tolerance = id < scene.deform.firstDraw ? detail::diffuseTolerance(draw, world, detail::DIFFUSE_ERROR, chosen(i).detail.glows) : 0.f;
        auto& s = meshSources[i];
        s.mesh = detail::diffuseSource(scene, id, chosen(i).detail, tolerance);
        s.mirrored = glm::determinant(glm::mat3(world)) < 0;
        // The key covers the triangles, their winding and the coordinate frame of the tree. Another draw may
        // supply more conservative bounds for the same triangles.
        s.key = {};
        const auto at = std::uint64_t(s.mesh.clusters ? std::uintptr_t(s.mesh.clusters) : std::uintptr_t(s.mesh.indices.data()));
        s.key[0] = unsigned(at);
        s.key[1] = unsigned(at >> 32);
        s.key[2] = s.mesh.clusters ? std::bit_cast<unsigned>(s.mesh.error) : unsigned(s.mesh.indices.size());
        s.key[3] = s.mesh.clusters ? 2u : unsigned(s.mirrored);
        if (skinned(id)) {
            s.key[4] = UINT32_MAX; // Cannot alias a finite rigid bound.
        } else {
            for (unsigned axis = 0; axis < 3; ++axis) {
                s.key[4 + axis] = std::bit_cast<unsigned>(draw.minimum[axis]);
                s.key[7 + axis] = std::bit_cast<unsigned>(draw.maximum[axis]);
            }
        }
        repack = repack || diffuseRoots[i].draw != id || diffuseRoots[i].key != s.key;
    }
    detail::ProbeChanges changed;
    if (repack && effects.diffuseLight == DiffuseLight::probes && fieldUpdate && !packet.diffuseLimited &&
        fieldPlaces.size() == diffuseRoots.size()) {
        const auto previous = [&](unsigned i) {
            const auto& root = diffuseRoots[i];
            const auto& [id, place] = fieldPlaces[i];
            const bool blocks = root.draw == id && id < scene.deform.firstDraw && root.probeMask != 255 &&
                                (root.probeMask & 1);
            return detail::ProbeChanges::Box{root.draw, blocks, place[0], place[1]};
        };
        const auto current = [&](unsigned i) {
            const auto& draw = chosen(i);
            const bool blocks = draw.blocks && draw.draw < scene.deform.firstDraw;
            return detail::ProbeChanges::Box{draw.draw, blocks, draw.low, draw.high};
        };
        changed.select(packet.camera.eye, diffuseMost, unsigned(fieldPlaces.size()), previous, count, current);
    }
    if (repack) {
        lastDiffuse.clear();
        diffuseRoots.resize(count);
        const auto room = [](const detail::DiffuseSource& s) { return treeWords(detail::diffuseTriangles(s, detail::diffuseCut(s))); };
        // Reclaim nonresident trees when they would crowd out a new region.
        // Keep shared meshes across ordinary camera motion.
        const auto capacity = detail::DiffuseReservation::treeLimit(diffuseMost) / 4;
        bool compact = false;
        for (const auto& s : meshSources) {
            const auto found = diffuseMeshes.find(s.key);
            compact = compact || (found != diffuseMeshes.end() ? found->second.root == missing
                                                               : room(s.mesh) > capacity - diffuseGeometry.size());
        }
        // Keep admission identical to a cold build, including the worst-case
        // space check. An omitted mesh may fit after another leaves the set.
        // Filled in order of priority, so that the least important meshes are omitted.
        const auto fill = [&](auto& meshes, auto& geometry, bool reuse) {
            bool complete = true;
            for (const auto i : packet.diffuseSet.order()) {
                const auto id = chosen(i).draw;
                const auto& s = meshSources[i];
                auto& mesh = meshes[s.key];
                if (!mesh.root) {
                    auto draw = scene.draws[id];
                    const auto old = reuse ? diffuseMeshes.find(s.key) : diffuseMeshes.end();
                    if (old != diffuseMeshes.end() && old->second.root > missing &&
                        room(s.mesh) <= capacity - geometry.size()) {
                        mesh = old->second;
                        mesh.root = detail::copyDiffuseTree(diffuseGeometry, mesh.root, triangleBegin / 4, geometry);
                    } else {
                        mesh.root = meshTree(scene, s.mesh, s.mirrored, draw, skinned(id), geometry, triangleBegin / 4, capacity);
                        mesh.minimum = draw.minimum;
                        mesh.maximum = draw.maximum;
                        mesh.round = rounded(scene, draw, (draw.maximum + draw.minimum) * .5f, (draw.maximum - draw.minimum) * .5f);
                        if (diffuseIndices && !skinned(id)) // A skinned mesh has a different pose at the next edit.
                            diffuseUses.insert_or_assign(s.key, detail::diffuseUse(scene, s.mesh, draw));
                        if (s.mesh.clusters) // Keeps the mesh alive, because its address is part of the key.
                            mesh.clusters = *std::ranges::find(scene.clusters.meshes, s.mesh.clusters, [](const auto& m) { return m.get(); });
                    }
                }
                complete &= mesh.root != missing;
                diffuseRoots[i] = {id, s.key, mesh.root, mesh.minimum, mesh.maximum, mesh.round};
            }
            return complete;
        };
        const bool previous = !diffuseMeshes.empty();
        if (!compact)
            compact = !fill(diffuseMeshes, diffuseGeometry, false) && previous;
        if (compact) {
            decltype(diffuseMeshes) meshes;
            decltype(diffuseGeometry) geometry;
            geometry.reserve(diffuseGeometry.size());
            fill(meshes, geometry, true);
            // Never assume a pending upload was submitted. Only the exact
            // common prefix below the committed cursor can stay on device.
            const auto limit = std::min<size_t>(diffuseUploaded, geometry.size());
            const auto same = std::mismatch(geometry.begin(), geometry.begin() + limit, diffuseGeometry.begin());
            diffuseUploaded = unsigned(same.first - geometry.begin());
            diffuseGeometry.swap(geometry);
            diffuseMeshes.swap(meshes);
        }
    }
    packet.diffuseDestination = triangleBegin + diffuseUploaded * 4;
    packet.diffuseUpload = std::span(diffuseGeometry).subspan(diffuseUploaded);
    packet.reservation.fitTrees(diffuseGeometry.size(), diffuseMost);

    const bool low = effects.diffuseLight == DiffuseLight::low;
    // With many potential blockers, spend the same ray budget on a broader
    // region using smaller charts. Never reject the frame to enforce the cap.
    const bool coarse = count > 64;
    packet.diffuseLimited |= coarse && effects.diffuseLight != DiffuseLight::probes;
    packet.diffuseWide = coarse;
    const unsigned samples = low ? 2 : coarse ? std::max(2u, effects.diffuseSamples / 4) : effects.diffuseSamples;
    auto& words = diffuseWords;
    words.assign(packet.lightWords.begin(), packet.lightWords.end());
    const auto start = unsigned(words.size());
    const auto base = packet.diffuseBegin() / 4;
    words.resize(start + header + count * stride, 0);
    const auto store = [&](unsigned at, vec4 v) { put(words, at, vec3(v), std::bit_cast<Word>(v.w)); };
    words[start] = count;
    words[start + 2] = samples;
    words[start + 7] = lights;
    for (unsigned i = 0; i < words[start + 7]; ++i)
        words[start + 32 + i] = 8 + 16 * nearest[i].second;
    put(words, start + 16, lighting.direction, packet.target);
    store(start + 20, {lighting.radiance, 0});
    store(start + 24, {lighting.pointPosition, 0});
    store(start + 28, {lighting.pointIntensity, 0});
    words[start + 8] = unsigned(effects.diffuseLight);
    std::vector<vec3> sizes(count);
    std::vector<std::uint8_t> round(count);
    std::vector<Bounds> bounds(count);
    std::vector<std::array<vec3, 2>> places(count);
    // A blocker whose triangles did not fit lets light through.
    std::vector<detail::DiffuseCandidate> open;
    for (unsigned id = 0; id < count; ++id)
        if (diffuseRoots[id].root == missing && chosen(id).blocks)
            open.push_back(chosen(id));
    unsigned emitters = 0, blockers = 0;
    std::array<std::pair<float, unsigned>, 4> nearestEmission;
    nearestEmission.fill({std::numeric_limits<float>::max(), 0});
    bool simple = !low && count <= 24 && !packet.diffuseLimited;
    bool contiguous = true;
    for (unsigned id = 0; id < count; ++id) {
        const auto source = chosen(id).draw;
        const auto at = start + header + stride * id;
        const auto& mesh = diffuseRoots[id];
        auto draw = scene.draws[source];
        draw.minimum = mesh.minimum;
        draw.maximum = mesh.maximum;
        const auto& instance = packet.instances[source];
        const auto middle = (draw.maximum + draw.minimum) * .5f;
        const auto halfSize = (draw.maximum - draw.minimum) * .5f;
        const auto center = vec3(instance.world * vec4(middle, 1));
        const auto root = mesh.root;
        words[at + 30] = source;
        words[at + 31] = root;
        words[at + 44] = std::bit_cast<Word>(meshSources[id].mesh.error * float(render::ErrorScale::stretch(instance.world)));
        contiguous &= id == source;
        const auto inverse = glm::transpose(glm::inverse(glm::mat3(instance.world)));
        vec3 extent(0);
        for (unsigned k = 0; k < 3; ++k) {
            const auto v = vec3(instance.world[k]);
            const auto scale = glm::length(v);
            extent += glm::abs(v) * halfSize[k];
            sizes[id][k] = std::max(.0001f, halfSize[k] * scale);
            store(at + 4 + k * 4, {v / std::max(1.e-20f, scale), sizes[id][k]});
            store(at + 32 + k * 4, {inverse[k], halfSize[k]});
        }
        places[id] = {center - extent, center + extent};
        const bool curved = round[id] = mesh.round;
        const auto kind = packet.masks[source] & 1 ? (curved ? 2.f : 1.f) : 3.f;
        // Non-casting draws still need their triangles for mesh emission.
        packet.diffuseLimited |= root == missing;
        if (kind != 3.f) {
            if (root != missing)
                bounds[blockers++] = {center - extent, center + extent, id};
            if (root != solid && !curved && !glm::any(glm::greaterThan(vec3(instance.emissive), vec3(0))))
                simple = false;
        }
        store(at, {center, kind});
        // Probe triangles use the chart slot for winding (bit 0) and sidedness
        // (bit 1). Include sidedness in the field hash for either traversal.
        if (effects.diffuseLight == DiffuseLight::probes)
            words[at + 26] = unsigned(meshSources[id].mirrored) | (scene.materials[draw.material].doubleSided ? 2u : 0u);
        store(at + 16, {detail::diffuseReflectance(scene, scene.materials[draw.material], vec3(instance.base),
                                                  instance.surface.y, instance.detail.w > 0, diffuseTextureMips), 0});
        const bool dark = !chosen(id).bounces || packet.diffuseSet.dark(id) || (!open.empty() && chosen(id).glow > 0 && !detail::DiffuseSet::walled(open, chosen(id)));
        const auto emission = dark ? vec3(0) : vec3(instance.emissive);
        if (glm::any(glm::greaterThan(emission, vec3(0)))) {
            const auto delta = center - packet.camera.eye;
            auto item = std::pair{glm::dot(delta, delta), id};
            for (auto& spot : nearestEmission)
                if (item < spot)
                    std::swap(spot, item);
            if (++emitters > 4)
                packet.diffuseLimited = true;
            unsigned k = 0;
            if (sizes[id].y < sizes[id][k]) k = 1;
            if (sizes[id].z < sizes[id][k]) k = 2;
            // Flat emitters radiate on the authored side. Approximate a
            // volumetric emitter by a two-sided rectangle on its broad face.
            float side = 0;
            if (halfSize[k] == 0 && draw.indexCount && draw.firstIndex < scene.indices.size()) {
                const auto vertex = scene.indices[draw.firstIndex];
                if (vertex < scene.vertices.size())
                    side = scene.vertices[vertex].normal[k] < 0 ? -1.f : 1.f;
            }
            store(at + 20, {glm::clamp(emission, 0.f, 1.e12f), side});
            words[at + 19] = k;
        }
    }
    packet.diffuseLimited |= sources.size() > 4;
    words[start + 3] = std::min(emitters, 4u);
    for (unsigned i = 0; i < words[start + 3]; ++i)
        words[start + 12 + i] = nearestEmission[i].second;
    words[start + 9] = base + unsigned(words.size()) - start;
    if (blockers)
        flatten(words, base - start, std::span(bounds).first(blockers), 1,
                [](std::span<Bounds> leaf) { return leaf[0].id + 1; });
    const auto tiles = base + unsigned(words.size()) - start;
    words[start + 4] = tiles;
    words[start + 10] = unsigned(contiguous) | (simple && emitters == 1 ? 2u : 0u) | (coarse ? 4u : 0u);
    // Cloud shadows change the sunlit area continuously while clouds move. After they stop, the maps are
    // refreshed for 60 more frames. Travel of more than 30 m restarts this, because the area around the
    // camera changes too.
    const auto& heaven = effects.openSky;
    const bool walked = packet.target == UINT32_MAX && glm::distance(cloudsEye, packet.camera.eye) > 30;
    if (walked)
        cloudsEye = packet.camera.eye;
    cloudsMoved = heaven == cloudsSeen && !activeSky.cloudsComing && !walked ? cloudsMoved - (cloudsMoved > 0) : 60;
    cloudsSeen = heaven;
    const bool drifting = cloudsMoved && heaven.enabled() && (heaven.clouds.any() || heaven.highClouds.any() || cloudsShown);
    if (effects.diffuseLight == DiffuseLight::probes) {
        // One probe field serves every view. It follows the window, or the largest target without a window.
        // Another target takes over when the current one has not been drawn for some time.
        const auto pixels = std::uint64_t(packet.temporal.width) * packet.temporal.height;
        const bool window = packet.target == UINT32_MAX;
        auto& next = packet.nextProbeView;
        next = probeView;
        const bool leads = next.select(packet.target, pixels, packet.camera.eye, windowLight != DiffuseLight::off, !fieldUpdate);
        // Cloud shadows became available. This is reported to the view that updates the field, not to a
        // target drawn before it.
        const bool appeared = leads && std::exchange(cloudsLate, activeSky.cloudsComing) && !activeSky.cloudsComing;
        // The window resets the field after a target led it, whose position and lighting can differ.
        const bool first = leads && (!fieldUpdate || (window && batch && probeView.target != UINT32_MAX));
        // Settle the field before the first image. After a camera jump a shorter burst updates every probe
        // once, at most twice a second.
        const bool jumped = leads && !probeView.rest && glm::distance(probeView.eye, next.eye) > 12;
        const unsigned settle = first ? 32 : jumped ? 10 : 0;
        // The settle cooldown limits work. It cannot validate coordinates that
        // wrapped around the probe key. Change generation on the leading view.
        const bool replace = leads && (first || detail::disjointProbeFields(probeView.eye, next.eye, fieldLevels));
        if (replace)
            packet.nextFieldEpoch = fieldEpoch % 3 + 1;
        if (leads)
            next.rest = settle ? 30 : probeView.rest - (probeView.rest > 0);
        words[start + 10] |= 8;
#ifdef RAYSYNAPSE_EXPERIMENTAL_PANEL_GI
        // The split estimate covers the panel and sun only.
        if (emitters == 1 && sources.empty() && lighting.pointIntensity == vec3(0) && !packet.diffuseLimited) {
            const unsigned id = words[start + 12];
            const unsigned source = chosen(id).draw;
            const auto at = start + header + stride * id;
            if (!skinned(source) && words[at + 31] > missing && words[at + 23] &&
                detail::rectangularPanel(scene, meshSources[id].mesh, scene.draws[source],
                                         glm::mat3(packet.instances[source].world), words[at + 19]))
                words[start + packet.bounceFlags] |= packet.bouncePanel;
        }
#endif
        words[start + 23] = tiles;
        words[start + 27] = fieldBegin / 4;
        const auto info = unsigned(words.size());
        constexpr unsigned movers = detail::ProbeChanges::limit;
        words.resize(info + 32 + 8 * movers);
        put(words, info, next.eye, std::bit_cast<Word>(detail::DIFFUSE_SPACING));
        for (unsigned k = 0; k < 4; ++k)
            put(words, info + 4 + 4 * k, distantLight.lobes[k], 0);
        packet.distantWord = heaven.enabled() ? info + 4 : 0;
        // For OcclusionQuality::traced. Animated meshes start at the last word.
        const auto bright = [](vec3 c) { return glm::dot(c, vec3(.2126f, .7152f, .0722f)); };
        put(words, info + 20, lighting.direction, std::bit_cast<Word>(bright(lighting.radiance)));
        put(words, info + 24, {bright(lighting.ambient), effects.environmentScale, effects.indirect}, scene.deform.firstDraw);
        // Location of the light points of this view. See shaders/light-points.slang.
        const auto blocks = detail::pointLayout(packet.temporal.width, packet.temporal.height);
        packet.reservation.fitGrid(words.size() - start);
        words[info + 28] = packet.pointsBegin() / 4;
        words[info + 29] = blocks.across;
        words[info + 30] = blocks.down;
        // When the main lights change abruptly by a quarter or more, for example at a light switch or a cut,
        // every level is updated each frame for some time. The same applies when clouds first appear.
        // Gradual changes such as a sunset keep the normal rate.
        if (leads) {
            // An open sky follows its sun. Its radiance is estimated here.
            const vec3 distant = heaven.enabled() ? vec3(float(detail::skyGlow(heaven, render::detail::skyHeight(heaven.air, next.eye.y)))) : distantLight.lobes[0];
            const vec3 sum = lighting.radiance + lighting.ambient + lighting.pointIntensity + distant;
            const auto sun = lighting.radiance;
            next.light.observe(lighting.direction, sun.x + sun.y + sun.z, sum.x + sum.y + sum.z, first, appeared);
        }
        // Rays that hit moving draws are updated every time, since stale hits cause speckles. Limited to the
        // nearest few movers that are large enough to matter. Skinned characters are not in the field.
        if (leads) {
            // A retry can add to this sweep, but must not rotate away the last
            // submitted bounds twice or use an unsubmitted pose for a matched ray.
            const bool retry = std::exchange(moversPending, true);
            if (!retry && !probeView.light.retainMovers(fieldUpdate)) {
                for (auto& m : fieldMovers) {
                    ++m.age;
                    if (fieldUpdate % 8 == 0)
                        m.low[1] = m.low[0], m.high[1] = m.high[0], m.low[0] = vec3(1.e30f), m.high[0] = vec3(-1.e30f);
                }
            }
#ifdef RAYSYNAPSE_EXPERIMENTAL_PANEL_GI
            detail::PanelTranslation motion(packet.view, window && !retry && !settle && !repack && !packet.hostCut &&
                                             (words[start + packet.bounceFlags] & packet.bouncePanel) &&
                                             fieldPlaces.size() == count);
#endif
            const auto mark = [&](unsigned draw, vec3 lo, vec3 hi) {
                auto m = std::ranges::find(fieldMovers, draw, &Mover::draw);
                if (m == fieldMovers.end())
                    m = fieldMovers.insert(m, {draw, 0, {vec3(1.e30f), vec3(1.e30f)}, {vec3(-1.e30f), vec3(-1.e30f)}});
                m->age = 0;
                m->low[0] = glm::min(m->low[0], lo);
                m->high[0] = glm::max(m->high[0], hi);
            };
            // Never stretch a disappearance across the distance to a respawn.
            if (window && !replace && !jumped && !packet.diffuseLimited) {
                for (unsigned i = 0; i < changed.count; ++i) {
                    const auto& box = changed.boxes[i];
                    const auto m = std::ranges::find(fieldMovers, box.draw, &Mover::draw);
                    if (m != fieldMovers.end() &&
                        !detail::ProbeChanges::local(glm::min(box.lo, glm::min(m->low[0], m->low[1])),
                                                     glm::max(box.hi, glm::max(m->high[0], m->high[1]))))
                        continue;
                    mark(box.draw, box.lo, box.hi);
                }
            }
            auto last = fieldPlaces.begin();
            for (unsigned id = 0; id < count; ++id) {
                const auto draw = chosen(id).draw;
                while (last != fieldPlaces.end() && last->first < draw)
                    ++last;
#ifdef RAYSYNAPSE_EXPERIMENTAL_PANEL_GI
                if (motion.eligible) {
                    if (last == fieldPlaces.end() || last->first != draw)
                        motion.eligible = false;
                    else
                        motion.observe(id, packet.instances[draw], diffuseRoots[id].root == solid,
                                       draw < scene.deform.firstDraw, packet.masks[draw], diffuseRoots[id].probeMask,
                                       last->second, places[id]);
                }
#endif
                diffuseRoots[id].probeMask = window ? packet.masks[draw] : 255;
                if (last == fieldPlaces.end() || last->first != draw || draw >= scene.deform.firstDraw)
                    continue;
                const auto [from, to] = places[id];
                const auto step = glm::max(glm::abs(from - last->second[0]), glm::abs(to - last->second[1]));
                const auto size = to - from;
                if (std::max({step.x, step.y, step.z}) < .002f || std::max({size.x, size.y, size.z}) < .2f)
                    continue;
                mark(draw, glm::min(from, last->second[0]), glm::max(to, last->second[1]));
            }
#ifdef RAYSYNAPSE_EXPERIMENTAL_PANEL_GI
            motion.write(std::span(words).subspan(start));
#endif
            std::erase_if(fieldMovers, [](const Mover& m) { return m.age > 16; });
            const auto far = [&](const Mover& m) {
                const auto from = glm::min(m.low[0], m.low[1]), to = glm::max(m.high[0], m.high[1]);
                return glm::distance(glm::clamp(next.eye, from, to), next.eye);
            };
            std::ranges::sort(fieldMovers, {}, far);
            fieldPlaces.resize(count);
            for (unsigned id = 0; id < count; ++id)
                fieldPlaces[id] = {chosen(id).draw, places[id]};
        }
        for (const auto& m : fieldMovers) {
            const auto from = glm::min(m.low[0], m.low[1]), to = glm::max(m.high[0], m.high[1]);
            const auto k = words[info + 31];
            if (k == movers)
                break;
            if (from.x > to.x)
                continue;
            put(words, info + 32 + 8 * k, from - .02f, 0);
            put(words, info + 36 + 8 * k, to + .02f, 0);
            ++words[info + 31];
        }
        auto schedule = detail::probeSchedule(fieldUpdate, settle, replace, next.light.haste != 0,
                                              probeView.refill, next.light.turn);
        if (leads && schedule.levels == 2) {
            auto& light = next.light;
            if (light.turn == 16) {
                const bool posed = chosen(count - 1).draw >= scene.deform.firstDraw;
                const bool split = fieldMovers.empty() && !posed && !packet.hostCut && !packet.camera.orthographic();
                light.columns = split ? detail::ProbeColumns::begin(next.eye, packet.camera.forward) : detail::ProbeColumns{};
            }
            // Bits 12 and 13 select X or Z. Bits 16..31 hold a start column per level.
            const bool moved = probeView.eye != next.eye || probeView.target != next.target;
            words[start + packet.bounceFlags] |= light.columns.select(light.turn, packet.camera.forward, moved, schedule.level);
        }
        if (leads)
            detail::advanceProbeLight(next.light, schedule, settle || replace);
        // Bits 8–11 count potentially stale directions after this draw.
        // Follower views use the count from the last submitted leader.
        words[start + packet.bounceFlags] |= unsigned(next.light.pendingSun) << 8;
        words[start + 1] = fieldCount * schedule.level;
        packet.diffuseCells = fieldCount * schedule.levels;
        words[start + 5] = packet.diffuseCells; // Only the updated levels need a snapshot.
        // Updates stop once nothing near the camera has changed for long enough to settle every bounce. A
        // static scene then has no update cost.
        if (leads) {
            std::uint64_t hash = 14695981039346656037ull;
            const auto mix = [&hash](Word w) { hash = (hash ^ w) * 1099511628211ull; };
            // A change of traversal wakes a sleeping field. Followers never spend an update.
            mix(unsigned(effects.probeTracing));
            // Crossing a lattice step brings new probes into the field.
            for (const auto k : {lighting.radiance, lighting.ambient, lighting.pointIntensity, lighting.pointPosition,
                                 lighting.direction, vec3(effects.environmentScale), glm::floor(next.eye / detail::DIFFUSE_SPACING + .5f)})
                for (unsigned axis = 0; axis < 3; ++axis)
                    mix(std::bit_cast<Word>(k[axis]));
            if (heaven.enabled()) {
                static_assert(sizeof(heaven.air) % 4 == 0);
                std::array<Word, sizeof(heaven.air) / 4> air;
                std::memcpy(air.data(), &heaven.air, sizeof(heaven.air));
                std::ranges::for_each(air, mix);
                if (drifting)
                    mix(fieldUpdate);
            }
            for (unsigned i = 0; i < words[start + 7]; ++i)
                for (unsigned k = 0; k < 12; ++k)
                    mix(words[words[start + 32 + i] + k]);
            for (unsigned k = start + header; k < start + header + stride * count; ++k)
                mix(words[k]);
            std::uint64_t lamps = 14695981039346656037ull;
            for (unsigned i = 0; i < words[start + 3]; ++i)
                for (unsigned k = 0; k < 16; ++k)
                    lamps = (lamps ^ words[start + header + stride * words[start + 12 + i] + k]) * 1099511628211ull;
            fieldMoved = lamps != fieldLamps ? 12 : fieldMoved - (fieldMoved > 0);
            fieldLamps = lamps;
            const bool posed = chosen(count - 1).draw >= scene.deform.firstDraw;
            fieldStill = posed || packet.hostCut || hash != fieldState ? 0 : fieldStill + 1;
            fieldState = hash;
            next.refill = schedule.refill;
        }
        const bool resting = fieldStill > 400;
        words[start + 31] = replace ? packet.nextFieldEpoch : fieldEpoch;
        packet.diffuseOffset = start;
        // All passes of this draw use the same scene and sun.
        if (schedule.reuseHits(first, effects.probeTracing == ProbeTracing::software, words[info + 31])) {
            words[start + packet.bounceFlags] |= packet.bounceHits;
            words[info + 32] = 0; // The empty mover list holds the pass marker for this draw only.
        }
        packet.diffuseField = schedule.passes;
        packet.lampMoved = fieldMoved > 0;
        packet.diffuseWide = false;
        packet.diffusePass = 0;
        packet.diffuseReuse = !leads || (resting && !settle && !replace && !probeView.refill);
        packet.diffuseLeads = leads;
#ifndef __EMSCRIPTEN__
        // If a blocker uses a simpler mesh, send the same ordered triangle spans to
        // DXR and the hit shader. Preserve the full hierarchy for original draws.
        if (leads && effects.probeTracing == ProbeTracing::preferHardware && !skinningSetup && blockers) {
            auto& masks = packet.probeMasks;
            auto& ranges = packet.probeRanges;
            bool compact = false;
            unsigned total = 0;
            masks.assign(packet.masks.size(), 0);
            for (unsigned id = 0; id < count; ++id) {
                const auto source = chosen(id).draw;
                if (!(packet.masks[source] & 1))
                    continue;
                const auto& draw = scene.draws[source];
                const auto& mesh = meshSources[id].mesh;
                if (source >= scene.deform.firstDraw || !mesh.valid || mesh.clusters || diffuseRoots[id].root == missing ||
                    mesh.indices.size() > detail::PROBE_INDEX_LIMIT - total) {
                    masks.clear();
                    break;
                }
                const auto size = unsigned(mesh.indices.size());
                compact |= mesh.apart || mesh.first != draw.firstIndex || size != draw.indexCount;
                ranges.push_back({source, size, mesh.first, mesh.apart});
                // Probes have no surface charts. The first chart words name the hit triangle stream.
                const auto at = start + header + stride * id;
                words[at + 24] = total;
                words[at + 25] = size / 3;
                total += size;
                words[at + 27] = unsigned(scene.vertices.size());
                masks[source] = 1;
            }
            if (!compact || masks.empty()) {
                ranges.clear();
                if (!masks.empty())
                    for (unsigned id = 0; id < count; ++id)
                        if (const auto source = chosen(id).draw; masks[source])
                            words[start + header + stride * id + 24] = scene.draws[source].firstIndex;
            }
        }
#endif
        packet.lightWords = words;
        return;
    }
    fieldUpdate = 0;
    const auto perCell = 16 + 2 * samples;
    const auto prefix = tiles - base;
    const auto cap = std::min(maxCells, (detail::DiffuseReservation::gridLimit / 4 - prefix) / (perCell + 1));
    unsigned cells = 0;
    for (float density = low ? 2.f : 5.f;; density *= .8f) {
        cells = 0;
        for (unsigned id = 0; id < count; ++id) {
            const auto at = start + header + stride * id;
            const auto edge = [&](unsigned k) {
                const float length = std::max(sizes[id][k % 3], round[id] ? 1.25f : 0.f);
                if (coarse)
                    return 1u;
                if (density < .00001f)
                    return 4u;
                return 4 * unsigned(std::clamp(std::round(length * density * .5f), 1.f, 16.f));
            };
            for (unsigned face = 0; face < 6; ++face) {
                const unsigned w = edge(face / 2 + 1), h = edge(face / 2 + 2);
                words[at + 24 + face] = cells | (w << 16) | (h << 24);
                cells += w * h;
                if (cells > cap)
                    break;
            }
            if (cells > cap)
                break;
        }
        if (cells <= cap)
            break;
        packet.diffuseLimited = true;
    }
    words[start + 1] = cells;
    packet.reservation.fitGrid(prefix + cells * (perCell + 1));
    words[start + 5] = tiles + cells;
    words[start + 6] = words[start + 5] + cells * 16;
    bool same = !packet.hostCut && lastDiffuse.size() >= start + header + count * stride &&
                lastDiffuse[start + 19] == packet.target && lastDiffuse[start] == count && lastDiffuse[start + 2] == samples &&
                lastDiffuse[start + 8] == words[start + 8] && lastDiffuse[start + 6] == words[start + 6];
    for (unsigned id = 0; id < count; ++id) {
        const auto at = start + header + stride * id;
        same = same && words[at + 30] == lastDiffuse[at + 30] && words[at + 31] == lastDiffuse[at + 31];
        for (unsigned face = 0; face < 6; ++face) {
            const auto info = words[at + 24 + face];
            same = same && info == lastDiffuse[at + 24 + face];
            words.insert(words.end(), ((info >> 16) & 255) * (info >> 24), id * 6 + face);
        }
    }
    packet.diffuseOffset = start;
    packet.diffuseCells = cells;
    packet.diffuseLeads = true;
    // On compatible edits replace one fourth of the links each frame. Direct
    // lighting is current on every update. Reset immediately on layout or
    // technique changes and never mix different offscreen views.
    const bool posed = chosen(count - 1).draw >= scene.deform.firstDraw;
    packet.diffuseLimited |= posed; // Secondary hits use the uploaded pose.
    words[start + 11] = diffusePass;
    const bool unchanged = same && !posed && !drifting && words == lastDiffuse;
    const auto remaining = diffusePass >> 3;
    packet.diffuseReuse = unchanged && !remaining;
    packet.diffusePass = 0;
    if (!packet.diffuseReuse && same && packet.target == UINT32_MAX) {
        const auto phase = (diffusePass % 4) + 1;
        packet.diffusePass = phase | ((unchanged ? remaining - 1 : 3) << 3);
    }
    words[start + 11] = packet.diffusePass;
    packet.lightWords = words;
}
} // namespace raysynapse::gpu
