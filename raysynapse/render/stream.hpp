// SPDX-License-Identifier: MIT
#pragma once

// A bounded, render-thread mesh stream. Reserve the suffix once, between
// building static content and constructing any renderer, device or game::World.
// See docs/streaming.md for byte accounting and retirement.
#include "map-charges.hpp"
#include "mesh.hpp"
#include "renderer.hpp"
#include <atomic>
#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <cstring>
#include <type_traits>
#include <numeric>
#include <optional>
#include <span>
#include <stdexcept>
#include <utility>
#include <vector>

namespace raysynapse::render {
class MeshStream {
  public:
    // A fixed-topology, animated suffix of the input scene, immediately
    // before the pages reserved by this stream. Both offsets are absolute.
    // Set conservative local draw bounds for the entire animation before
    // construction. Keep indices and bounds fixed for the stream lifetime.
    struct Prefix {
        std::uint32_t firstDraw = UINT32_MAX;
        std::uint32_t firstVertex = UINT32_MAX;
    };
    struct Limits {
        unsigned capacity;            // Live and pending handles together.
        unsigned triangles;           // Maximum per mesh.
        std::size_t textureBytes = 0; // Packed mip payload across all active maps.
        bool doubleSided = false;     // Both devices bake sidedness at construction.
        unsigned maxTextureDimension2D = 8192; // Raise only for a device with larger textures.
        bool bc7 = false;                      // Requires BC compression on the created device.
        bool astc = false;                     // Requires ASTC 4x4 compression on the created device.
        bool etc2 = false;                     // Requires ETC2 compression on the created device.
        bool uastc = false;                    // Requires RAYSYNAPSE_BASIS_TRANSCODER on the created device.
    };
    class Handle {
        friend class MeshStream;
        std::uint64_t token = 0;
        unsigned index = 0;

      public:
        Handle() = default;
        friend bool operator==(const Handle&, const Handle&) = default;
    };
    class Ticket {
        friend class MeshStream;
        Handle handle;
        std::uint64_t token = 0;

      public:
        Ticket() = default;
    };
    struct Maps {
        std::optional<Texture> albedo{}, normal{}, orm{};
    };
    struct Stats {
        std::size_t bytes{}, vertexBytes{}, textureBytes{}; // Includes any full-tail promotion.
        unsigned published{}, pending{}; // Pending slots plus a removed map set awaiting retirement.
        std::size_t required{};          // Minimum budget to make progress after a blocked flush.
    };

  private:
    // The logical handle survives a page swap. Only one partial mesh can be in
    // flight. Its invisible destination is either a new slot or the spare page.
    struct Slot {
        std::uint64_t token{}, request{};
        unsigned page{}, uploaded{};
        bool ready{}, dirty{};
        glm::mat4 world{1};
        glm::vec3 low{}, high{};
        std::vector<Vertex> next;
        std::optional<Material> material;
        float normalScale{1};
        Maps maps;
        std::optional<Maps> replacement;
        std::size_t residentBytes{}, nextBytes{};
    };
    struct Edit {
        unsigned index, page, count;
        bool publish;
    };
    // Match the exact-copy range limit in gpu::detail::SkinUpload. One edit
    // writes at most one range. A device submits once between flushes.
    static constexpr unsigned maxEdits = 8;
    static_assert(maxEdits <= Scene::Deformation::HISTORY);
    static constexpr std::size_t triangleBytes = 3 * sizeof(Vertex);
    static constexpr auto none = UINT32_MAX;
    Scene& scene;
    Limits limits;
    unsigned firstNode, firstDraw, firstMaterial, firstVertex, firstIndex, stride;
    int flat = -1;
    unsigned spare, cursor{}, pendingSlots{};
    std::uint64_t lastRevision{};
    std::vector<Slot> slots;
    std::vector<unsigned> available;
    std::vector<std::uint64_t> stamps, dirtyBits, mappedBits;
    unsigned mappedSlots{};
    std::vector<std::vector<Vertex>> stagingPool;
    std::size_t resident{}, reserved{};
    bool restoreMaps{};
    // Tokens are process-wide so old handles cannot alias newly constructed
    // streams, including another stream constructed at the same address.
    static std::uint64_t issue() noexcept {
        static std::atomic<std::uint64_t> next{0};
        return next.fetch_add(1, std::memory_order_relaxed) + 1;
    }

    Prefix prefix;
    struct Bounds {
        glm::vec3 low{-1e12f}, high{1e12f};
    };
    // A shared vertex must stay inside every draw that uses it. Intersect
    // those boxes once so that publishing a pose costs O(vertices), even
    // when the same geometry is instanced by many draws.
    std::vector<Bounds> bounds;
    void validatePose(std::span<const Vertex> vertices) const {
        using namespace mesh_detail;
        check(!bounds.empty() && vertices.size() == bounds.size(), "Expected the complete animated prefix");
        for (std::size_t i = 0; i < vertices.size(); ++i) {
            const auto& v = vertices[i];
            attributes(v);
            frame(v);
            check(glm::all(glm::greaterThanEqual(v.position, bounds[i].low)) &&
                      glm::all(glm::lessThanEqual(v.position, bounds[i].high)),
                  "Animated vertex outside its fixed draw bounds");
        }
    }

    void preparePrefix() {
        using namespace mesh_detail;
        if (prefix.firstDraw == none && prefix.firstVertex == none) {
            prefix = {firstDraw, firstVertex};
            return;
        }
        check(prefix.firstDraw < firstDraw && prefix.firstVertex < firstVertex,
              "Expected a nonempty prefix of animated draws and vertices");
        bounds.resize(firstVertex - prefix.firstVertex);
        for (unsigned i = 0; i < firstDraw; ++i) {
            const auto& draw = scene.draws[i];
            const bool animated = i >= prefix.firstDraw;
            check(draw.firstIndex <= firstIndex && draw.indexCount <= firstIndex - draw.firstIndex,
                  "Draw exceeds the input index buffer");
            if (animated)
                check(bounded(draw.minimum) && bounded(draw.maximum) &&
                          glm::all(glm::lessThanEqual(draw.minimum, draw.maximum)),
                      "Invalid bounds on animated draw");
            for (auto index : std::span(scene.indices).subspan(draw.firstIndex, draw.indexCount)) {
                check(index < firstVertex && (index >= prefix.firstVertex) == animated,
                      "Keep static and animated draw vertices separate");
                if (animated) {
                    auto& box = bounds[index - prefix.firstVertex];
                    box.low = glm::max(box.low, draw.minimum);
                    box.high = glm::min(box.high, draw.maximum);
                }
            }
        }
        validatePose(std::span(scene.vertices).subspan(prefix.firstVertex));
    }

    void topology() const {
        const auto pages = limits.capacity + 1;
        mesh_detail::check(
            scene.nodes.size() == firstNode + pages && scene.materials.size() == firstMaterial + pages &&
                scene.draws.size() == firstDraw + pages &&
                scene.vertices.size() == firstVertex + pages * stride &&
                scene.indices.size() == firstIndex + pages * stride && scene.deform.firstDraw == prefix.firstDraw &&
                scene.deform.firstVertex == prefix.firstVertex && scene.deform.revision == lastRevision &&
                scene.deform.recorded == lastRevision &&
                (flat < 0 || static_cast<std::size_t>(flat) < scene.textures.size()),
            "Scene topology changed after MeshStream construction");
    }
    void pageCheck(unsigned page) const {
        const auto& d = scene.draws[firstDraw + page];
        mesh_detail::check(d.node == firstNode + page && d.material == firstMaterial + page &&
                               d.firstIndex == firstIndex + page * stride && d.indexCount == stride &&
                               scene.nodes[firstNode + page].parent == -1,
                           "Streamed pages must retain their original draws");
    }
    Slot& resolve(Handle id) {
        mesh_detail::check(alive(id), "Stale or foreign mesh handle");
        topology();
        auto& s = slots[id.index];
        pageCheck(s.page);
        return s;
    }
    static void setBit(std::vector<std::uint64_t>& bits, unsigned index) noexcept {
        bits[index >> 6] |= std::uint64_t{1} << (index & 63u);
    }
    static void clearBit(std::vector<std::uint64_t>& bits, unsigned index) noexcept {
        bits[index >> 6] &= ~(std::uint64_t{1} << (index & 63u));
    }
    static bool testBit(const std::vector<std::uint64_t>& bits, unsigned index) noexcept {
        return (bits[index >> 6] & (std::uint64_t{1} << (index & 63u))) != 0;
    }
    template <class Fn>
    static bool visitBitsRange(const std::vector<std::uint64_t>& bits, unsigned begin, unsigned end, Fn&& fn) {
        if (begin >= end)
            return true;
        unsigned wordIndex = begin >> 6;
        const unsigned lastWord = (end - 1) >> 6;
        std::uint64_t word = bits[wordIndex] & (~std::uint64_t{0} << (begin & 63u));
        for (;;) {
            if (wordIndex == lastWord && (end & 63u) != 0)
                word &= (std::uint64_t{1} << (end & 63u)) - 1;
            while (word) {
                const unsigned bit = static_cast<unsigned>(std::countr_zero(word));
                if (!fn((wordIndex << 6) | bit))
                    return false;
                word &= word - 1;
            }
            if (wordIndex == lastWord)
                return true;
            word = bits[++wordIndex];
        }
    }
    void mark(unsigned index) noexcept {
        auto& s = slots[index];
        if (!s.dirty) {
            ++pendingSlots;
            s.dirty = true;
            setBit(dirtyBits, index);
        }
    }
    void unmark(unsigned index) noexcept {
        auto& s = slots[index];
        if (s.dirty) {
            --pendingSlots;
            s.dirty = false;
            clearBit(dirtyBits, index);
        }
    }
    void setMapped(unsigned index, bool active) noexcept {
        if (testBit(mappedBits, index) == active)
            return;
        if (active) {
            setBit(mappedBits, index);
            ++mappedSlots;
        } else {
            clearBit(mappedBits, index);
            --mappedSlots;
        }
    }
    void releaseStaging(std::vector<Vertex>& staging) noexcept {
        staging.clear();
        if (!staging.capacity())
            return;
        if (stagingPool.size() < maxEdits) {
            stagingPool.push_back(std::move(staging));
            return;
        }
        std::size_t smallest = 0;
        for (std::size_t i = 1; i < stagingPool.size(); ++i)
            if (stagingPool[i].capacity() < stagingPool[smallest].capacity())
                smallest = i;
        if (staging.capacity() > stagingPool[smallest].capacity())
            stagingPool[smallest] = std::move(staging);
        else
            std::vector<Vertex>{}.swap(staging);
    }

    void validate(const Material& m) const {
        using namespace mesh_detail;
        check(
            m.name.size() <= 255 && m.albedo == -1 && m.normal == -1 && m.orm == -1 && !m.wireframe &&
                m.doubleSided == limits.doubleSided,
            "Stream materials require a short name, fixed sidedness, filled faces and maps bound by maps()");
        check(color(m.base) && unit(m.roughness) && unit(m.metallic) && unit(m.cutoff) &&
                  (m.coat == -1 || unit(m.coat)) && unit(m.reflection) && m.normalScale >= 0 &&
                  m.normalScale <= 8 && glm::all(glm::greaterThanEqual(m.emissive, glm::vec3(0))) &&
                  glm::all(glm::lessThanEqual(m.emissive, glm::vec3(65504))),
              "Invalid streamed material factors");
    }

    static void placement(glm::vec3 low, glm::vec3 high, const glm::mat4& world) {
        const auto bounds = worldBounds(low, high, world);
        mesh_detail::check(mesh_detail::bounded(glm::abs(bounds.center) + bounds.half),
                           "Streamed bounds exceed the world limit");
    }

    // Expand shared indices on the CPU. The immutable device index buffer
    // already addresses this page one-to-one. Validate before mutating a job.
    void stage(unsigned index, const Geometry& mesh, const glm::mat4& world) {
        using namespace mesh_detail;
        const auto& v = mesh.vertices;
        const auto& ix = mesh.indices;
        const auto count = ix.empty() ? v.size() : ix.size();
        sizes(v.size(), count);
        check(count <= stride, "Mesh exceeds the stream's triangle capacity");
        glm::vec3 low{}, high{};
        if (ix.empty()) {
            low = high = v[0].position;
            for (const auto& a : v) {
                attributes(a);
                frame(a);
                low = glm::min(low, a.position);
                high = glm::max(high, a.position);
            }
        } else {
            for (const auto& a : v) {
                attributes(a);
                frame(a);
            }
            for (std::size_t i = 0; i < count; ++i) {
                const auto vertexIndex = ix[i];
                check(vertexIndex < v.size(), "Invalid streamed triangle index");
                const auto& pos = v[vertexIndex].position;
                if (i == 0)
                    low = high = pos;
                else {
                    low = glm::min(low, pos);
                    high = glm::max(high, pos);
                }
            }
        }
        placement(low, high, world);
        auto& s = slots[index];
        std::vector<Vertex> staging;
        if (s.next.capacity() >= count) {
            staging = std::move(s.next);
            staging.clear();
        } else {
            if (!stagingPool.empty()) {
                std::size_t pick = stagingPool.size() - 1;
                for (std::size_t i = 0; i < stagingPool.size(); ++i)
                    if (stagingPool[i].capacity() >= count) {
                        pick = i;
                        break;
                    }
                staging = std::move(stagingPool[pick]);
                if (pick + 1 < stagingPool.size())
                    stagingPool[pick] = std::move(stagingPool.back());
                stagingPool.pop_back();
                staging.clear();
            }
            try {
                staging.reserve(count);
            } catch (...) {
                releaseStaging(staging);
                throw;
            }
        }
        if (ix.empty())
            staging.insert(staging.end(), v.begin(), v.end());
        else
            for (const auto vertexIndex : ix)
                staging.push_back(v[vertexIndex]);
        if (s.next.capacity())
            releaseStaging(s.next);
        s.next = std::move(staging);
        s.low = low;
        s.high = high;
        s.uploaded = 0;
        s.request = 0;
        mark(index);
    }

    std::size_t mapBytes(const Maps& maps) const {
        std::size_t result = 0;
        for (const auto* t : {&maps.albedo, &maps.normal, &maps.orm}) {
            if (!*t)
                continue;
            const auto& texture = **t;
            mesh_detail::check(texture.width <= limits.maxTextureDimension2D &&
                                   texture.height <= limits.maxTextureDimension2D,
                               "Stream texture exceeds maxTextureDimension2D");
            if ((texture.format == Format::bc7 || texture.format == Format::bc7srgb) && !limits.bc7)
                throw std::invalid_argument("MeshStream map batch rejected format " + formatName(texture.format) +
                                            ": set Limits::bc7 on a device with BC texture compression");
            if ((texture.format == Format::astc4x4 || texture.format == Format::astc4x4srgb) && !limits.astc)
                throw std::invalid_argument("MeshStream map batch rejected format " + formatName(texture.format) +
                                            ": set Limits::astc on a device with ASTC texture compression");
            if ((texture.format == Format::etc2 || texture.format == Format::etc2srgb) && !limits.etc2)
                throw std::invalid_argument("MeshStream map batch rejected format " + formatName(texture.format) +
                                            ": set Limits::etc2 on a device with ETC2 texture compression");
            if (isUniversalFormat(texture.format) && !limits.uastc)
                throw std::invalid_argument("MeshStream map batch rejected format " + formatName(texture.format) +
                                            ": set Limits::uastc with RAYSYNAPSE_BASIS_TRANSCODER");
            (void)map_detail::charge(texture); // Validates the size, the format and the mip levels.
            const bool srgb = isSrgbFormat(texture.format);
            mesh_detail::check(srgb == (t == &maps.albedo) && texture.name.size() <= 255,
                               "Expected a short texture name, sRGB albedo and linear normal and ORM maps");
            result += texture.bytes.size();
        }
        return result;
    }

    void hide(unsigned page) noexcept {
        auto& n = scene.nodes[firstNode + page];
        n.visible = false;
        n.world = n.local = glm::mat4(1);
        auto& d = scene.draws[firstDraw + page];
        d.minimum = d.maximum = glm::vec3(0);
    }
    void commit(const Edit& edit) noexcept {
        auto& s = slots[edit.index];
        if (edit.count) {
            const unsigned start = firstVertex + stride * edit.page + s.uploaded;
            const auto actual = static_cast<unsigned>(s.next.size());
            const unsigned copyCount = s.uploaded < actual ? (std::min)(edit.count, actual - s.uploaded) : 0u;
            if (copyCount)
                std::copy_n(s.next.data() + s.uploaded, copyCount, scene.vertices.data() + start);
            // Padding duplicates a vertex in the new bounds. No triangle from a
            // previously longer mesh is left behind when the slot is recycled.
            if (copyCount < edit.count)
                std::fill_n(scene.vertices.data() + start + copyCount, edit.count - copyCount, s.next.front());
            s.uploaded += edit.count;
            lastRevision = ++scene.deform.revision;
            (void)scene.deform.record(start, edit.count);
        }
        if (!edit.publish)
            return;
        auto& m = scene.materials[firstMaterial + edit.page];
        if (s.page != edit.page) {
            hide(s.page);
            if (!s.material)
                m = std::move(scene.materials[firstMaterial + s.page]);
            spare = s.page;
            s.page = edit.page;
        }
        if (s.material) {
            m = std::move(*s.material);
            s.normalScale = m.normalScale;
            s.material.reset();
        }
        if (s.replacement) {
            reserved -= (std::max)(s.residentBytes, s.nextBytes) - s.nextBytes;
            resident = resident - s.residentBytes + s.nextBytes;
            s.residentBytes = s.nextBytes;
            s.maps = std::move(*s.replacement);
            s.replacement.reset();
            setMapped(edit.index, s.residentBytes != 0);
        }
        m.normal = flat;
        m.normalScale = s.maps.normal ? s.normalScale : 0.f;
        if (!s.next.empty()) {
            auto& d = scene.draws[firstDraw + s.page];
            d.minimum = s.low;
            d.maximum = s.high;
            releaseStaging(s.next);
            s.uploaded = 0;
        }
        auto& n = scene.nodes[firstNode + s.page];
        n.visible = true;
        n.local = n.world = s.world;
        stamps[s.page] = issue();
        s.ready = true;
        unmark(edit.index);
    }

    // The existing device contract takes the complete map set in one call.
    // Resolve each final physical page before editing any visible CPU state.
    template <class Device, class Map>
    void submit(Device& device, void (Device::*set)(std::span<const Map>), std::span<const Edit> edits) {
        std::array<const Edit*, maxEdits> published{};
        unsigned publishedCount = 0;
        for (const auto& e : edits) {
            if (!e.publish || !testBit(mappedBits, e.index))
                continue;
            unsigned pos = publishedCount++;
            while (pos && published[pos - 1]->index > e.index) {
                published[pos] = published[pos - 1];
                --pos;
            }
            published[pos] = &e;
        }
        const auto fill = [&](auto&& push) {
            unsigned ep = 0;
            (void)visitBitsRange(mappedBits, 0, limits.capacity, [&](unsigned i) {
                const auto& s = slots[i];
                unsigned page = s.page;
                const Maps* maps = &s.maps;
                if (ep < publishedCount && published[ep]->index == i) {
                    page = published[ep]->page;
                    if (s.replacement)
                        maps = &*s.replacement;
                    ++ep;
                }
                const auto append = [&](const std::optional<Texture>& t, unsigned channel) {
                    if (t)
                        push(Map{firstMaterial + page, static_cast<decltype(Map::channel)>(channel), &*t});
                };
                append(maps->albedo, 0);
                append(maps->normal, 1);
                append(maps->orm, 2);
                return true;
            });
        };
        constexpr std::size_t inlineBindings = 64;
        const std::size_t maxBindings = (std::min)(std::size_t(mappedSlots) * 3, std::size_t(1536));
        if constexpr (std::is_default_constructible_v<Map> && std::is_copy_assignable_v<Map>) {
            if (maxBindings <= inlineBindings) {
                std::array<Map, inlineBindings> bindings{};
                std::size_t count = 0;
                fill([&](Map map) { bindings[count++] = map; });
                (device.*set)(std::span<const Map>(bindings.data(), count));
                return;
            }
        }
        std::vector<Map> bindings;
        bindings.reserve(maxBindings);
        fill([&](Map map) { bindings.push_back(map); });
        (device.*set)(std::span<const Map>(bindings));
    }

    template <class Send> Stats plan(std::size_t budget, Send&& send) {
        topology();
        Stats stats;
        std::array<Edit, maxEdits> edits{};
        unsigned count = 0, page = spare, next = cursor;
        const auto tail = std::size_t(slots.size() + 1) * stride * sizeof(Vertex);
        // SkinUpload promotes >= 3/4 to one copy. Keep below that boundary
        // unless the entire suffix fits the current budget.
        const auto threshold = tail - tail / 4;
        const auto charge = [&](std::size_t bytes) { return bytes >= threshold ? tail : bytes; };
        std::size_t bytes = 0, active = resident;
        bool rebind = restoreMaps;
        if (rebind && active > budget) {
            stats.pending = pending();
            stats.required = active;
            return stats;
        }
        if (pendingSlots) {
            const auto visit = [&](unsigned i) {
                auto& s = slots[i];
                const unsigned dest = !s.next.empty() && s.ready ? page : s.page;
                pageCheck(s.page);
                pageCheck(dest);
                const auto remaining = budget - (rebind ? active : 0);
                const auto limit = remaining >= tail ? tail : (std::min)(remaining, threshold - 1);
                const auto needed = s.next.empty() ? std::size_t{0} : std::size_t(stride - s.uploaded);
                const auto written = (std::min)(needed, (limit - bytes) / triangleBytes * 3);
                bool publish = written == needed;
                const auto payload = bytes + written * sizeof(Vertex);
                const bool change = rebind || s.replacement.has_value() || (dest != s.page && s.residentBytes);
                const auto after = s.replacement ? active - s.residentBytes + s.nextBytes : active;
                if (publish && change && after > budget - charge(payload)) {
                    // All geometry may be on the hidden page already. Retry the
                    // indivisible map transaction by itself on the next frame.
                    publish = false;
                    stats.required = after;
                } else if (publish) {
                    active = after;
                    rebind = change;
                } else {
                    stats.required = triangleBytes;
                }
                if (publish || written) {
                    edits[count++] = {i, dest, static_cast<unsigned>(written), publish};
                    bytes = payload;
                }
                if (!publish) {
                    next = i;
                    return false;
                }
                if (dest != s.page)
                    page = s.page;
                next = (i + 1) % limits.capacity;
                return count < maxEdits && count < pendingSlots;
            };
            if (visitBitsRange(dirtyBits, cursor, limits.capacity, visit))
                (void)visitBitsRange(dirtyBits, 0, cursor, visit);
        }
        mesh_detail::check(scene.deform.revision <= UINT64_MAX - count, "Deformation revision exhausted");
        // The only fallible publication is done first. A rejection leaves the
        // original pages, handles, progress and dirty ranges unchanged.
        if (rebind) {
            send(std::span<const Edit>(edits.data(), count));
            restoreMaps = false;
            stats.textureBytes = active;
        }
        for (unsigned j = 0; j < count; ++j) {
            commit(edits[j]);
            stats.published += edits[j].publish ? 1u : 0u;
        }
        cursor = next;
        stats.vertexBytes = charge(bytes);
        stats.bytes = stats.vertexBytes + stats.textureBytes;
        stats.pending = pending();
        return stats;
    }

  public:
    explicit MeshStream(Scene& source, Limits requested) : MeshStream(source, requested, {}) {}
    MeshStream(Scene& source, Limits requested, Prefix animated)
        : scene(source), limits(requested), firstNode(static_cast<unsigned>(source.nodes.size())),
          firstDraw(static_cast<unsigned>(source.draws.size())),
          firstMaterial(static_cast<unsigned>(source.materials.size())),
          firstVertex(static_cast<unsigned>(source.vertices.size())),
          firstIndex(static_cast<unsigned>(source.indices.size())), stride(0), spare(requested.capacity) {
        using namespace mesh_detail;
        check(source.deform.firstVertex == none && source.deform.firstDraw == none &&
                  !source.deform.revision && !source.deform.recorded,
              "MeshStream requires an unused deformation tail");
        check(limits.capacity && limits.capacity < 16384 && limits.triangles &&
                  limits.maxTextureDimension2D &&
                  limits.maxTextureDimension2D <= 16384,
              "Invalid mesh stream limits");
        const auto pages = limits.capacity + 1;
        const std::uint64_t total = std::uint64_t(pages) * limits.triangles * 3;
        check(total <= vertexLimit && source.vertices.size() <= vertexLimit - total &&
                  source.indices.size() <= indexLimit - total && source.materials.size() <= 16384 - pages &&
                  source.nodes.size() <= drawLimit - pages && source.draws.size() <= drawLimit - pages &&
                  (!limits.textureBytes || source.textures.size() < 4096),
              "Stream exceeds scene limits");
        prefix = animated;
        preparePrefix();
        stride = limits.triangles * 3;
        const auto vertices = static_cast<std::size_t>(total);
        // Reserve all fallible storage first. Index, draw and material IDs
        // will remain constant from here until scene destruction.
        slots.resize(limits.capacity);
        const auto words = (limits.capacity + 63u) / 64u;
        dirtyBits.resize(words);
        mappedBits.resize(words);
        stagingPool.reserve(maxEdits);
        stamps.resize(pages);
        available.reserve(limits.capacity);
        for (unsigned i = 0; i < limits.capacity; ++i) {
            slots[i].page = i;
            available.push_back(limits.capacity - i - 1);
        }
        source.vertices.reserve(firstVertex + vertices);
        source.indices.reserve(firstIndex + vertices);
        source.materials.reserve(firstMaterial + pages);
        source.nodes.reserve(firstNode + pages);
        source.draws.reserve(firstDraw + pages);
        if (limits.textureBytes) {
            flat = static_cast<int>(source.textures.size());
            source.textures.push_back({"flat", 1, 1, 1, Format::rgba8, {128, 128, 255, 255}});
        }
        const Vertex empty{glm::vec3(0), {0, 1, 0}, glm::vec2(0), {1, 0, 0, 1}, glm::vec4(1)};
        source.vertices.resize(firstVertex + vertices, empty);
        source.indices.resize(firstIndex + vertices);
        std::iota(source.indices.begin() + firstIndex, source.indices.end(), firstVertex);
        for (unsigned j = 0; j < pages; ++j) {
            auto& m = source.materials.emplace_back();
            m.doubleSided = limits.doubleSided;
            m.normal = flat;
            m.normalScale = 0;
            source.nodes.emplace_back().visible = false;
            source.draws.push_back(
                {firstNode + j, firstMaterial + j, firstIndex + j * stride, stride, {}, {}});
        }
        source.deform.firstVertex = prefix.firstVertex;
        source.deform.firstDraw = prefix.firstDraw;
    }
    MeshStream(const MeshStream&) = delete;
    MeshStream& operator=(const MeshStream&) = delete;

    // Single writer for both sources. A complete pose is independent of
    // flush() and its page budget. Do not edit the scene storage directly.
    void publishVertices(std::span<const Vertex> vertices) {
        topology();
        validatePose(vertices);
        mesh_detail::check(lastRevision < UINT64_MAX, "Deformation revision exhausted");
        static_assert(std::is_trivially_copyable_v<Vertex>);
        std::memmove(scene.vertices.data() + prefix.firstVertex, vertices.data(), vertices.size_bytes());
        lastRevision = ++scene.deform.revision;
        (void)scene.deform.record(prefix.firstVertex, static_cast<unsigned>(vertices.size()));
    }

    [[nodiscard]] unsigned capacity() const noexcept { return limits.capacity; }
    [[nodiscard]] unsigned live() const noexcept {
        return limits.capacity - static_cast<unsigned>(available.size());
    }
    [[nodiscard]] unsigned pending() const noexcept { return pendingSlots + (restoreMaps ? 1u : 0u); }
    [[nodiscard]] bool alive(Handle id) const noexcept {
        return id.token && id.index < slots.size() && slots[id.index].token == id.token;
    }
    // A replacement can be pending while the previous mesh remains drawable.
    [[nodiscard]] bool ready(Handle id) const noexcept { return alive(id) && slots[id.index].ready; }
    [[nodiscard]] unsigned draw(Handle id) const {
        mesh_detail::check(ready(id), "No published draw for this mesh handle");
        return firstDraw + slots[id.index].page;
    }

    [[nodiscard]] Handle add(const Geometry& mesh, const Material& look = {},
                             const glm::mat4& world = glm::mat4(1)) {
        topology();
        if (available.empty())
            throw std::length_error("Mesh stream full. Remove a mesh before adding another");
        validate(look);
        mesh_detail::transform(world);
        Material copy = look;
        Handle id;
        id.index = available.back();
        auto& s = slots[id.index];
        pageCheck(s.page);
        stage(id.index, mesh, world);
        s.material = std::move(copy);
        s.world = world;
        s.token = id.token = issue();
        available.pop_back();
        return id;
    }

    void replace(Handle id, const Geometry& mesh) {
        auto& s = resolve(id);
        stage(id.index, mesh, s.world);
    }

    // Issue on the render thread before dispatching an independent decode.
    // Reordered, duplicate and cancelled completions never enter the queue.
    [[nodiscard]] Ticket request(Handle id) {
        Ticket ticket;
        ticket.handle = id;
        ticket.token = resolve(id).request = issue();
        return ticket;
    }
    [[nodiscard]] bool complete(Ticket ticket, const Geometry& mesh) {
        if (!alive(ticket.handle) || slots[ticket.handle.index].request != ticket.token)
            return false;
        replace(ticket.handle, mesh);
        return true;
    }
    void material(Handle id, const Material& look) {
        auto& s = resolve(id);
        validate(look);
        s.material = Material(look);
        mark(id.index);
    }

    // Replace all three channels. An omitted channel reverts to its initial
    // white or flat binding. Copying here releases caller-owned input at once.
    void maps(Handle id, const Maps& replacement) {
        auto& s = resolve(id);
        const auto bytes = mapBytes(replacement);
        const auto other = reserved - (std::max)(s.residentBytes, s.nextBytes);
        if (bytes > limits.textureBytes - other)
            throw std::length_error("The stream maps need " + std::to_string(bytes) + " bytes and " + std::to_string(limits.textureBytes - other) +
                                    " of Limits::textureBytes (" + std::to_string(limits.textureBytes) + ") are left. Remove a map set or raise the limit");
        if (!bytes && !s.residentBytes) {
            reserved = other;
            s.replacement.reset();
            s.nextBytes = 0;
            setMapped(id.index, false);
            if (s.next.empty() && !s.material)
                unmark(id.index);
            return;
        }
        s.replacement = Maps(replacement);
        reserved = other + (std::max)(s.residentBytes, bytes);
        s.nextBytes = bytes;
        setMapped(id.index, true);
        mark(id.index);
    }

    // Recover from a device rejecting a format or dimension. Drop every
    // resident and queued override, retaining geometry and material edits.
    template <class Device> void clearMaps(Device& device) {
        topology();
        device.setMaterialMaps({});
        (void)visitBitsRange(mappedBits, 0, limits.capacity, [&](unsigned i) {
            auto& s = slots[i];
            if (s.next.empty() && !s.material)
                unmark(i);
            s.maps = {};
            s.replacement.reset();
            s.residentBytes = s.nextBytes = 0;
            scene.materials[firstMaterial + s.page].normalScale = 0;
            return true;
        });
        std::fill(mappedBits.begin(), mappedBits.end(), std::uint64_t{0});
        mappedSlots = 0;
        reserved = resident = 0;
        restoreMaps = false;
    }

    void move(Handle id, const glm::mat4& world) {
        auto& s = resolve(id);
        mesh_detail::transform(world);
        if (!s.next.empty())
            placement(s.low, s.high, world);
        if (s.ready) {
            const auto& d = scene.draws[firstDraw + s.page];
            placement(d.minimum, d.maximum, world);
        }
        s.world = world;
        if (s.ready) {
            auto& n = scene.nodes[firstNode + s.page];
            n.local = n.world = world;
        }
    }

    void remove(Handle id) {
        auto& s = resolve(id);
        if (s.ready)
            hide(s.page);
        unmark(id.index);
        setMapped(id.index, false);
        restoreMaps = restoreMaps || s.residentBytes != 0;
        resident -= s.residentBytes;
        reserved -= (std::max)(s.residentBytes, s.nextBytes);
        releaseStaging(s.next);
        const auto page = s.page;
        s = Slot{};
        s.page = page;
        available.push_back(id.index);
    }

    Stats flush(std::size_t budget) {
        return plan(budget, [](auto) { throw std::logic_error("Pass a material-map device to flush"); });
    }
    template <class Device> Stats flush(std::size_t budget, Device& device) {
        return plan(budget, [&](auto edits) { submit(device, &Device::setMaterialMaps, edits); });
    }

    // Call after replacing a lost device to reinstall resident textures.
    void rebind() noexcept { restoreMaps = restoreMaps || resident != 0; }

    template <class Base> struct Policy : Base {
        const MeshStream* stream;
        std::uint64_t history(const Scene& source, unsigned id) const {
            mesh_detail::check(&source == &stream->scene && id < source.draws.size(),
                               "Foreign stream policy");
            if (id >= stream->firstDraw)
                return stream->stamps[id - stream->firstDraw];
            if constexpr (requires { Base::history(source, id); })
                return Base::history(source, id);
            else
                return 0;
        }
    };
    template <class Base = ScenePolicy> [[nodiscard]] Policy<Base> policy(Base base = {}) const {
        return {std::move(base), this};
    }
};
} // namespace raysynapse::render
