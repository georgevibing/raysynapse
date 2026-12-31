// SPDX-License-Identifier: MIT
#pragma once

#include "compute.hpp"
#include <algorithm>
#include <concepts>
#include <cstddef>
#include <vector>

// What an effect needs from a graphics API, so that the effect itself is written once. Each adapter has one type of
// this shape, and an effect is a template over it. The calls resolve at build time, so they add no cost to a frame,
// and a test can record an effect without a graphics card.
namespace engine::gpu::rhi {

enum class Format : std::uint8_t { none, rgba16f, rgb9e5 };
[[nodiscard]] constexpr unsigned texelBytes(Format format) {
    return format == Format::rgba16f ? 8 : format == Format::rgb9e5 ? 4 : 0;
}
enum class Edge : std::uint8_t { clamp, mirror };
enum class Filter : std::uint8_t { linear, nearest };
enum class Texel : std::uint8_t { filtered, exact, depth }; // A sampler must not blend exact values. It compares a depth.
enum class Shape : std::uint8_t { flat, layers };

// The number of a binding on Vulkan and in a browser, and its register on Direct3D: b, t, u or s by its access.
struct Slot {
    unsigned number;
    BindingAccess access;
    unsigned place = 0;           // The register.
    Format format = Format::none; // Of an image that the program writes.
    Texel texel = Texel::filtered; // Of an image that it samples.
    bool multisampled = false;     // Likewise.
    Shape shape = Shape::flat;     // Likewise.
    unsigned space = 0;            // Of the register of a resource.
    bool compare = false;          // Of a sampler: blends whether the program's depth is at least that of each texel, and clamps.
    bool block = false;            // Of constants that the table binds like a buffer: a block, or those of the scene.
    bool operator==(const Slot&) const = default;

    // Other constants and the sampler come with the table and the program.
    [[nodiscard]] constexpr bool resource() const {
        return access == BindingAccess::uniform ? block : access != BindingAccess::sampler;
    }
};
[[nodiscard]] constexpr unsigned resources(std::span<const Slot> slots) {
    unsigned found = 0;
    for (const auto& slot : slots)
        found += slot.resource();
    return found;
}
struct KernelDesc {
    const char *file, *entry, *label;
    std::span<const Slot> slots;
    unsigned constantBytes = 0; // Of the uniform slot that is no block. A multiple of four.
    Edge edge = Edge::clamp;    // Of the sampler, as is the filter.
    Filter filter = Filter::linear;
};
struct ImageDesc {
    Extent size;
    Format format;
    const char* label;
    unsigned levels = 1;
};
struct BufferDesc {
    std::uint64_t bytes;
    const char* label;
};

// A triangle on the far plane, in the pass that the scene has open. It draws where nothing wrote depth and reads what the
// scene has bound there.
struct BackdropDesc {
    const char *vertex, *pixel; // Files.
    const char *vertexEntry, *pixelEntry, *label;
    bool over = false; // Blends over the colour that is there and leaves its motion. Otherwise it replaces both.
};

// Tables that are made and freed together. The constants belong to a table and stay until they are written again.
struct TableBudget {
    unsigned tables;
    std::span<const Slot> slots; // All that one table can have.
    unsigned constantBytes = 0;  // Likewise.
};

// What an effect does with an image or a buffer of its own. Between two effects all of them rest in `read`, where any
// program can read them. From `none` the next write replaces the whole content. From `write` to `write` a dispatch sees
// what the dispatches before it wrote.
enum class State : std::uint8_t { none, read, write };
template<class Gpu>
struct Change {
    const typename Gpu::Image* image = nullptr;
    const typename Gpu::Buffer* buffer = nullptr;
    State from, to;
    const typename Gpu::Lent* lent = nullptr; // Instead of both: a buffer that the effect writes, between `borrow` and `give`.
};

template<class Gpu>
concept EffectDevice =
    std::default_initializable<typename Gpu::Kernel> && std::movable<typename Gpu::Kernel> &&
    std::movable<typename Gpu::Image> && std::movable<typename Gpu::Buffer> &&
    std::regular<typename Gpu::Source> && std::default_initializable<typename Gpu::Tables> &&
    std::movable<typename Gpu::Tables> && std::default_initializable<typename Gpu::Block> &&
    std::movable<typename Gpu::Block> &&
    requires(Gpu& gpu, typename Gpu::Recorder& recorder, typename Gpu::Tables& tables,
             const typename Gpu::Kernel& kernel, const typename Gpu::Image& image, const typename Gpu::Buffer& buffer,
             const typename Gpu::Lent& lent, std::span<const typename Gpu::Source> bound,
             std::span<const Change<Gpu>> changes, std::span<const typename Gpu::Lent* const> loans,
             std::span<const std::byte> bytes, const char* label, const typename Gpu::SceneLayout& layout,
             typename Gpu::Scene& scene, const typename Gpu::Backdrop& backdrop, typename Gpu::Block& block) {
        { gpu.kernel(KernelDesc{}) } -> std::same_as<typename Gpu::Kernel>;
        { gpu.image(ImageDesc{}) } -> std::same_as<typename Gpu::Image>;
        // An image that holds these texels for good, its finest level first.
        { gpu.picture(ImageDesc{}, bytes) } -> std::same_as<typename Gpu::Image>;
        { gpu.buffer(BufferDesc{}) } -> std::same_as<typename Gpu::Buffer>;
        // What a table binds. Two of them are equal only while they name the same living resource.
        { gpu.source(image) } -> std::same_as<typename Gpu::Source>;
        { gpu.source(buffer) } -> std::same_as<typename Gpu::Source>;
        { gpu.tables(TableBudget{}) } -> std::same_as<typename Gpu::Tables>;
        // Bind one resource for each slot that takes one, in their order. Submitted work must not read the table.
        gpu.fill(tables, 0u, kernel, bound);
        // The same holds for the constants. A browser orders these writes by itself.
        gpu.constants(tables, 0u, bytes);
        // Constants that several steps read, or more than 256 bytes. Each frame in flight has its own. `write` returns what
        // a table of this frame binds. With `patched` the graphics card then writes a part of them.
        { gpu.block(BufferDesc{}) } -> std::same_as<typename Gpu::Block>;
        { gpu.write(block, bytes, true) } -> std::same_as<typename Gpu::Source>;
        // How many frames the graphics card may still read, and which of them this one is.
        { std::integral_constant<unsigned, Gpu::flights>{} };
        { gpu.flight() } -> std::same_as<unsigned>;
        // Wait until submitted work reads nothing that this device made. A browser tracks that by itself.
        gpu.idle();

        // Outside of a scope: bytes of a lent buffer that rests ready for copies go over this part of a block. Name the
        // place in the block, the buffer, the place there and how many bytes, all in steps of four. Once a frame for a block,
        // and for compute programs alone.
        recorder.patch(block, 0u, lent, 0u, 0u);
        recorder.begin(label);
        recorder.order(changes);
        // What another part of the renderer owns. It says how the resource rests and what the effect does with it.
        // `again` lets a dispatch see what the dispatches before it wrote there. `give` puts it back. The owner of a
        // resource that rests as the effect uses it orders the effect with the work around it.
        { lent.source } -> std::convertible_to<const typename Gpu::Source&>;
        recorder.borrow(loans);
        recorder.again(lent);
        recorder.give(loans);
        recorder.dispatch(kernel, tables, 0u, Groups{});
        recorder.end();

        // `layout` is what an adapter knows about the programs of its scene, and `scene` is their open pass. A backdrop
        // can read one picture beside what they read. Null is none.
        { gpu.backdrop(layout, BackdropDesc{}, &image) } -> std::same_as<typename Gpu::Backdrop>;
        scene.draw(backdrop, true); // With a reversed depth.
    };

// Tables whose bindings can change from frame to frame, such as the depth image of a view. Every frame in flight has its
// own, so nothing waits, and a steady view binds nothing again. Programs with the same slots share a table.
template<EffectDevice Gpu>
class LiveTables {
  public:
    void create(Gpu& gpu, unsigned views, unsigned each, std::span<const Slot> slots, unsigned constantBytes) {
        steps = each;
        width = resources(slots);
        const auto count = views * each * Gpu::flights;
        tables = gpu.tables({count, slots, constantBytes});
        bound.assign(std::size_t(count) * width, {});
        filled.assign(count, false);
    }
    [[nodiscard]] bool ready() const { return !filled.empty(); }

    // Returns the index of the table for this frame.
    unsigned bind(Gpu& gpu, unsigned view, unsigned step, const typename Gpu::Kernel& kernel,
                  std::span<const std::byte> constants, std::span<const typename Gpu::Source> sources) {
        const auto index = (view * steps + step) * Gpu::flights + gpu.flight();
        if (index >= filled.size() || sources.size() != width)
            throw std::invalid_argument("An effect binds a table that it did not make");
        const auto known = std::span(bound).subspan(std::size_t(index) * width, width);
        if (!filled[index] || !std::ranges::equal(known, sources)) {
            filled[index] = false;
            gpu.fill(tables, index, kernel, sources);
            std::ranges::copy(sources, known.begin());
            filled[index] = true;
        }
        gpu.constants(tables, index, constants);
        return index;
    }
    // Let go of what a view bound. Submitted work must not read it.
    void release(unsigned view) {
        const auto first = std::size_t(view) * steps * Gpu::flights, count = std::size_t(steps) * Gpu::flights;
        if (first + count > filled.size())
            return;
        std::fill_n(bound.begin() + std::ptrdiff_t(first * width), count * width, typename Gpu::Source{});
        std::fill_n(filled.begin() + std::ptrdiff_t(first), count, false);
    }

    typename Gpu::Tables tables;

  private:
    unsigned steps = 0, width = 0;
    std::vector<typename Gpu::Source> bound;
    std::vector<bool> filled;
};

} // namespace engine::gpu::rhi
