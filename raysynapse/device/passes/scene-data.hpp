// SPDX-License-Identifier: MIT
#pragma once

#include "baked-light.hpp"
#include "stream.hpp"
#include <array>
#include <cstring>

// The vertex and index buffers of a scene. An edit has three steps. Update validates it and computes everything before any
// allocation. The backend then allocates what can fail: larger buffers, images and material tables. Only then does it
// change what frames read: copy the earlier rows, write the new ones and publish. A failed edit leaves the previous scene
// intact.
namespace raysynapse::gpu::passes::scene_data {

// `lamps` is separate from `light` only if the scene was split, see baked-light.hpp.
enum class Stream : std::uint8_t { vertices, indices, light, lamps };
inline constexpr std::array streams{Stream::vertices, Stream::indices, Stream::light, Stream::lamps};

template<class T>
struct Each { // One value per stream.
    std::array<T, streams.size()> all{};
    [[nodiscard]] constexpr T& operator[](Stream s) { return all[std::size_t(s)]; }
    [[nodiscard]] constexpr const T& operator[](Stream s) const { return all[std::size_t(s)]; }
};

inline constexpr Each<const char*> names{{"Scene vertices", "Scene indices", "Baked light", "Baked lamp shares"}};

[[nodiscard]] constexpr std::size_t stride(Stream stream, bool split) {
    switch (stream) {
    case Stream::vertices: return sizeof(render::Vertex);
    case Stream::indices: return sizeof(std::uint32_t);
    case Stream::light: return baked::stride(split);
    case Stream::lamps: return sizeof(baked::Lamps);
    }
    return 0;
}

// Sends rows of a stream to `to(data, bytes, offset)`, which must copy before it returns. The offset is relative to the
// first row.
template<class To>
void write(const render::Scene& scene, Stream stream, bool split, std::size_t first, std::size_t count, To&& to) {
    const auto whole = [&](const auto& rows) { to(rows.data() + first, count * sizeof(rows[0]), std::size_t(0)); };
    switch (stream) {
    case Stream::vertices: return whole(scene.vertices);
    case Stream::indices: return whole(scene.indices);
    case Stream::light: return baked::write(scene, first, count, split, to);
    case Stream::lamps: return baked::write<baked::Lamps>(scene, first, count, to);
    }
}

// A receiver that writes the rows to CPU-visible memory.
[[nodiscard]] inline auto into(std::byte* memory) {
    return [memory](const void* rows, std::size_t bytes, std::size_t offset) { std::memcpy(memory + offset, rows, bytes); };
}

// GPU buffers before an edit.
struct Held {
    struct Bytes {
        std::uint64_t used = 0, room = 0;
    };
    Each<Bytes> bytes;
    std::size_t draws = 0, materials = 0, textures = 0;
    bool light = false; // Quality::bakedLight
    bool split = false; // The lamps have a separate buffer.
};

// Additional upload memory of a backend. `open`: size of a repeated block of open lamp values, at most this many bytes.
struct Beside {
    std::uint64_t open = 0, numbers = 0;
};

// Borrows the scene until the edit is published. Not movable.
class Update {
  public:
    Update(const render::Scene& scene, const render::SceneEdit& change, const Held& held, Beside beside = {});
    Update(const Update&) = delete;
    Update& operator=(const Update&) = delete;

    const stream::Edit patch;
    const bool split;
    const bool opens;           // The lamps get one row per vertex with this edit. All of them start open.
    const bool varying;         // They have one row per vertex after this edit.
    Each<std::uint64_t> bytes;  // Sizes after the edit.
    const stream::Uploads staged;

    [[nodiscard]] bool grows(Stream s) const { return plans[s].replace; }
    [[nodiscard]] const stream::Copies& copies(Stream s) const {
        const std::array all{&staged.vertices, &staged.indices, &staged.baked, &staged.lamps};
        return *all[std::size_t(s)];
    }
    // Bytes to copy into the larger buffer. Validates the allocated buffers.
    [[nodiscard]] std::uint64_t carried(Stream s, stream::Allocation live, stream::Allocation next) const {
        return plans[s].prefix(live, next);
    }
    // Calls `put(region, rows)` for each changed range. `rows(to)` sends its rows, see write() above.
    template<class Put>
    void write(Stream s, Put&& put) const {
        copies(s).each([&](stream::Edit::Range r, rhi::CopyRegion region) {
            put(region, [&](auto&& to) { scene_data::write(scene, s, split, r.first, r.count, to); });
        });
    }

  private:
    const render::Scene& scene;
    Each<stream::Growth> plans;
};

} // namespace raysynapse::gpu::passes::scene_data
