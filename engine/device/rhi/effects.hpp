// SPDX-License-Identifier: MIT
#pragma once

#include "asked.hpp"
#include "compute.hpp"
#include <algorithm>
#include <array>
#include <concepts>
#include <cstddef>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

// What an effect needs from a graphics API, so that the effect itself is written once. Each adapter has one type of
// this shape, and an effect is a template over it. The calls resolve at build time, so they add no cost to a frame,
// and a test can record an effect without a graphics card.
namespace engine::gpu::rhi {

enum class Format : std::uint8_t {
    none,
    rgba16f,
    rg16f,
    rg16fStored, // The same for programs that store into it. An adapter says how many bytes it takes.
    rgb9e5,
    r8,   // Programs store into it only where the adapter found that they can. The same holds for the next one.
    r16f,
    rg8, // No program stores into it in a browser.
    rgba8,
    r32f,    // A sampler cannot blend it everywhere, nor the next one.
    rg32f,
    rg32u,   // Packed bits, as the next one.
    rgba32u,
    rgba16u, // Whole numbers.
    depthStencil, // At least 24 bits of depth. An adapter says how many bytes it takes.
    depth,        // 32 bits of it and no stencil, as those of the scene and its shadows.
    display,      // Of a window or a render target without HDR.
    srgb8,        // Of maps, as those below: only a picture that is made with its texels has one of them.
    bc7,          // From here on in blocks of 4 x 4 texels, and only where the graphics card reads them.
    bc7srgb,
    astc4x4,
    astc4x4srgb,
    etc2,
    etc2srgb,
};
[[nodiscard]] constexpr unsigned blockEdge(Format format) { return format >= Format::bc7 ? 4 : 1; }
// Of one block, where it has blocks.
[[nodiscard]] constexpr unsigned texelBytes(Format format) {
    switch (format) {
    case Format::none: return 0;
    case Format::bc7:
    case Format::bc7srgb:
    case Format::astc4x4:
    case Format::astc4x4srgb:
    case Format::etc2:
    case Format::etc2srgb:
    case Format::rgba32u: return 16;
    case Format::rg32f:
    case Format::rg32u:
    case Format::rgba16u:
    case Format::rgba16f: return 8;
    case Format::r16f:
    case Format::rg8: return 2;
    case Format::r8: return 1;
    case Format::rg16f:
    case Format::rg16fStored:
    case Format::rgb9e5:
    case Format::rgba8:
    case Format::r32f:
    case Format::depthStencil:
    case Format::depth:
    case Format::srgb8:
    case Format::display: return 4;
    }
    return 0;
}
// Only draws of the scene write one of these.
[[nodiscard]] constexpr bool deep(Format format) { return format == Format::depthStencil || format == Format::depth; }
// Of a level in memory of the processor, whose rows follow each other without a gap.
struct Rows {
    std::uint64_t bytes; // Of one.
    unsigned count;
    [[nodiscard]] constexpr std::uint64_t all() const { return bytes * count; }
};
[[nodiscard]] constexpr Rows rows(Format format, Extent size, unsigned level = 0) {
    const auto edge = blockEdge(format);
    const auto blocks = [&](unsigned texels) { return (std::max(1u, texels >> level) + edge - 1) / edge; };
    return {std::uint64_t(blocks(size.width)) * texelBytes(format), blocks(size.height)};
}
enum class Plane : std::uint8_t { depth, stencil };
enum class Edge : std::uint8_t { clamp, mirror };
enum class Filter : std::uint8_t { linear, nearest, anisotropic }; // The last one takes up to eight samples along a slope.
enum class Texel : std::uint8_t { filtered, exact, depth, integer }; // A sampler must not blend exact values. It compares a depth.
enum class Shape : std::uint8_t { flat, layers, volume, cube }; // The last one is read by direction, over all of its levels.

// The number of a binding on Vulkan and in a browser, and its register on Direct3D: b, t, u or s by its access.
struct Slot {
    unsigned number;
    BindingAccess access;
    unsigned place = 0;           // The register.
    Format format = Format::none; // Of an image that the program writes.
    Texel texel = Texel::filtered; // Of an image that it samples.
    bool multisampled = false;     // Likewise.
    Shape shape = Shape::flat;     // Of an image, sampled or written.
    unsigned space = 0;            // Of the register of a resource.
    bool compare = false;          // Of a sampler: blends whether the program's depth is at least that of each texel, and clamps.
    bool block = false;            // Of constants that the table binds like a buffer: a block, or those of the scene.
    bool repeats = false;          // Of a sampler: goes on from the opposite side, whatever edge the program names.
    bool across = false;           // With it: only to the left and right, as a map of all directions does.
    std::optional<Filter> filter{}; // Of a sampler: in place of that of the program.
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
// How many places a table takes in a heap of image descriptors. Buffers and constants are bound by their address.
[[nodiscard]] constexpr unsigned places(std::span<const Slot> slots) {
    unsigned found = 0;
    for (const auto& slot : slots)
        found += slot.access == BindingAccess::sample || slot.access == BindingAccess::store;
    return found;
}
// Of the heap for the tables of all shared effects on Direct3D 12, which cannot grow while frames read it. 32 bytes each.
// Every effect at once in every view takes four fifths of it at most, see tables-tests.cpp.
inline constexpr unsigned heapPlaces = 3 << 16;
// Where a program is that a browser compiles in the background. The largest of several is that of all of them.
enum class Compiled : std::uint8_t { ready, coming, refused };
struct KernelDesc {
    const char *file, *entry, *label;
    std::span<const Slot> slots;
    unsigned constantBytes = 0; // Of the uniform slot that is no block. A multiple of four.
    Edge edge = Edge::clamp;    // Of its samplers, as is the filter.
    Filter filter = Filter::linear;
    bool later = false; // A browser compiles it in the background, and nothing runs it before it is ready.
    bool apart = false; // With `later`: Direct3D 12 does so too, on one thread for all of them. For what a frame can do without.
    // With `later`: a browser starts it after the programs of the first picture and never compiles more than two of these at
    // once, so what a game turns on beside its picture does not hold that back.
    bool behind = false;
};
inline constexpr unsigned everyLevel = ~0u;
struct ImageDesc {
    Extent size;
    Format format;
    const char* label;
    unsigned levels = 1; // Each half as large. Layers all have them, and a volume loses slices as well.
    bool drawn = false; // Draws write it, not programs that store. A depth image always is.
    bool either = false; // Instead of that: draws write it at one time and programs that store at another.
    unsigned samples = 1; // Of a depth image, or of a colour that the scene draws.
    Shape shape = Shape::flat; // Only programs that store write the other shapes, and a picture can have layers. One level of a cube is six.
    unsigned depth = 1;        // Their layers or slices. Six of a cube.
    bool zeroed = false;       // Holds zeros after `zero`. Otherwise nobody knows what is in it.
    bool copied = false;       // Gives texels to a copy, or takes them.
    bool stored = true;        // Programs may store into it. Otherwise copies alone fill it.
    float alpha = 0;           // Of one that draws write: what stands there where an open target or a draw fills it with zeros.
};
// A box of texels that goes over a part of an image.
struct Copy {
    struct Place {
        unsigned x = 0, y = 0, z = 0; // The last one counts layers or slices.
    };
    Extent size;
    unsigned depth = 1; // Layers or slices.
    Place to{}, from{}; // The second one is of an image.
    unsigned level = 0; // Where it goes. An image gives its finest level.
    unsigned texel = 0; // Bytes of one, from a buffer.

    // What a row takes in a buffer. The slices follow each other without a gap.
    [[nodiscard]] static constexpr std::uint64_t row(unsigned width, unsigned texel) { return (std::uint64_t(width) * texel + 255) / 256 * 256; }
};

// A program that draws a triangle over a rectangle of one target. It has no depth.
// `over` takes straight alpha. `layer` takes light that its alpha covers already, and leaves the alpha of the target. `stack`
// is a layer that adds up there as well. `most` keeps the larger number of each channel. `light` replaces the colour alone,
// and leaves the alpha of the target. `add` and `fade` leave it as well, for draws in the scene: light on top of what is there,
// or light and how much of what is there stays. `through` is that for an own target, which starts with an alpha of one and
// keeps what is left of what was behind all of them. It needs a second one, where the draws add up.
enum class Blend : std::uint8_t { none, over, layer, stack, most, light, add, fade, through };
struct ScreenDesc {
    const char *vertex, *pixel; // Files.
    const char *vertexEntry, *pixelEntry, *label;
    std::span<const Slot> slots;
    Format target; // None in a browser, for a program whose first colour nobody needs. The second target then is its only one.
    Blend blend = Blend::none;
    unsigned constantBytes = 0; // As those of a kernel, and the two below.
    Edge edge = Edge::clamp;
    Filter filter = Filter::linear;
    bool later = false, behind = false; // As those of a kernel.
    bool needed = false; // A picture cannot do without it. A draw may come before it is ready, and holds the page until then.
    Format second = Format::none; // Of another target that the same draw writes. Neither of the two blends, but for `through`.
    unsigned samples = 1; // Of a target that an adapter lends.
    // For a program that leaves texels out: zeros fill the whole level of its own target first, beyond the area as well.
    bool clears = false;
    bool keeps = false; // Likewise for such a program without a blend: a lent target keeps its texels there.
    bool corners = false; // The first stage reads the table as well, to find the corners of small things.
    bool strip = false;   // Each corner after the third makes a triangle with the two before it.
    // For draws with `Vertices::first`: the word of its constants that Direct3D 12 sets to it, where the numbers of the small
    // things start at zero in each draw. It is zero elsewhere, and in what `constants` gets.
    std::optional<unsigned> from{};
};
struct Area {
    unsigned left = 0, top = 0, width = 0, height = 0;
    bool operator==(const Area&) const = default;
    [[nodiscard]] constexpr bool touches(const Area& other) const {
        return left < other.left + other.width && other.left < left + width && top < other.top + other.height && other.top < top + height;
    }
};
// Texels of the processor for a part of a picture, from the first one of its first row on.
struct Stroke {
    Area where;
    std::span<const std::byte> texels;
    unsigned texel = 4;      // Bytes of one.
    std::uint64_t pitch = 0; // Bytes from one row to the next. Zero for rows without a gap.
    [[nodiscard]] constexpr std::uint64_t row() const { return std::uint64_t(where.width) * texel; }
    [[nodiscard]] constexpr std::uint64_t step() const { return pitch ? pitch : row(); }
};
// How often the first stage of a program runs: three corners over everything, or a few for each of many small things.
struct Vertices {
    unsigned each = 3, many = 1;
    unsigned first = 0; // The number of the first small thing, in a target that stays open.
};

// A triangle on the far plane, in the pass that the scene has open. It draws where nothing wrote depth and reads what the
// scene has bound there.
struct BackdropDesc {
    const char *vertex, *pixel; // Files.
    const char *vertexEntry, *pixelEntry, *label;
    bool over = false; // Blends over the colour that is there and leaves its motion. Otherwise it replaces both.
};

// A program with a table of its own that draws in the pass that the scene has open. It has the constants of the scene's camera
// beside its table, and the air of the view where there is one. The numbers of its vertices say where they are.
// Its points show by the depth that is there, and never write any: where nothing is, for a program that puts them on the far
// plane, where something is, for the same program, or where nothing is nearer than they are.
enum class Where : std::uint8_t { empty, covered, nearer };
struct CoverDesc {
    const char *vertex, *pixel; // Files.
    const char *vertexEntry, *pixelEntry, *label;
    std::span<const Slot> slots; // Both stages read them. Constants come in blocks.
    Where where = Where::empty;
    Blend blend = Blend::none; // Or `add` or `fade`.
    bool moves = false; // Writes its motion as well, which the first blend always does. Otherwise the motion that is there stays.
    bool later = false, apart = false; // As those of a kernel.
};
// Tables that are made and freed together. The constants belong to a table and stay until they are written again.
struct TableBudget {
    unsigned tables;
    std::span<const Slot> slots; // All that one table can have.
    unsigned constantBytes = 0;  // Likewise.
};

// What an effect does with an image or a buffer of its own. Between two effects all of them rest in `read`, where any
// program can read them. From `none` the next write replaces the whole content. From `write` to `write` a dispatch sees
// what the dispatches before it wrote. A frame that reads what an earlier one left in a buffer and then writes there first
// orders it from `read` to `read`, once: Direct3D 12 forgets the state of a buffer when its list ends. Its next change may
// follow at once. Otherwise one call names each level or buffer once. In `arguments` a
// buffer that was made `indirect` gives a dispatch or a draw its counts, one that was made `indices` gives a draw its
// triangles, and no program can use it. A frame may leave it like that for the draws of the scene. The next one then starts
// from `none`. In `both` it gives a dispatch its counts while the program of that dispatch reads it. In `filled` a buffer
// takes ranges of others, at any time in a frame.
enum class State : std::uint8_t { none, read, write, arguments, both, filled };
template<class Gpu>
struct Change {
    const typename Gpu::Image* image = nullptr;
    const typename Gpu::Buffer* buffer = nullptr;
    State from, to;
    const typename Gpu::Lent* lent = nullptr; // Instead of both: a buffer that the effect writes, between `borrow` and `give`.
    unsigned level = everyLevel;              // Of an image.
};

// Writes bytes where they go, so that a large piece needs no copy of its own: function(at, room), with their place in the
// buffer. A long piece comes in several parts, each of whole rows. It only borrows the function.
struct Pack {
    const void* function = nullptr;
    void (*call)(const void*, std::uint64_t, std::span<std::byte>) = nullptr;
    std::uint64_t row = 4;
    template<class F>
    [[nodiscard]] static Pack rows(std::uint64_t bytes, const F& function) {
        return {&function, [](const void* own, std::uint64_t at, std::span<std::byte> room) { (*static_cast<const F*>(own))(at, room); }, bytes};
    }
};
// What goes to one place of a buffer: bytes of the processor, `size` bytes that a function writes, or as many from the start
// of a source. All in steps of four.
template<class Gpu>
struct Piece {
    std::uint64_t at = 0;
    std::span<const std::byte> bytes{};
    const typename Gpu::Source* from = nullptr; // Instead of them.
    std::uint64_t size = 0;
    Pack pack{}; // Likewise.

    [[nodiscard]] std::uint64_t length() const { return from || pack.call ? size : bytes.size(); }
    // Of one that comes from the processor.
    void put(std::span<std::byte> room) const {
        pack.call ? pack.call(pack.function, at, room) : void(std::ranges::copy(bytes, room.begin()));
    }
    [[nodiscard]] Piece part(std::uint64_t first, std::uint64_t count) const {
        return pack.call ? Piece{.at = at + first, .size = count, .pack = pack}
                         : Piece{.at = at + first, .bytes = bytes.subspan(std::size_t(first), std::size_t(count))};
    }
    [[nodiscard]] bool touches(const Piece& other) const { return at < other.at + other.length() && other.at < at + length(); }
    [[nodiscard]] bool holds(const Piece& other) const { return at <= other.at && other.at + other.length() <= at + length(); }
};
// A value for each piece. A few pieces need no memory for that.
template<class Value>
class PerPiece {
  public:
    explicit PerPiece(std::size_t count) {
        if (count > few.size())
            many.resize(count);
    }
    [[nodiscard]] Value& operator[](std::size_t i) { return many.empty() ? few[i] : many[i]; }

  private:
    std::array<Value, 48> few{};
    std::vector<Value> many;
};
// For an API where the processor fills memory of the frame first: `store` puts a piece into it, and `copy` records a copy from
// there or from the source, with `over` when it has to wait for an earlier one. A piece inside of earlier bytes needs no copy.
template<class Gpu>
void gather(std::span<const Piece<Gpu>> pieces, auto&& store, auto&& copy) {
    PerPiece<std::uint64_t> places(pieces.size());
    std::uint64_t used = 0, end = 0; // No piece is at `end` or behind it yet, so those in ascending order need no search.
    for (std::size_t i = 0; i < pieces.size(); ++i) {
        const auto& piece = pieces[i];
        if (!piece.length())
            continue;
        auto below = piece.at < end ? i : 0; // One more than the last piece under this one.
        while (below && !(pieces[below - 1].length() && piece.touches(pieces[below - 1])))
            --below;
        end = std::max(end, piece.at + piece.length());
        const auto* const under = below ? &pieces[below - 1] : nullptr;
        const bool inside = !piece.from && under && !under->from && under->holds(piece);
        if (!piece.from) {
            places[i] = inside ? places[below - 1] + piece.at - under->at : std::exchange(used, used + piece.length());
            store(places[i], piece);
        }
        if (!inside)
            copy(piece, piece.from ? 0 : places[i], under != nullptr);
    }
}
// For an API whose queue writes before all that a frame records: `each` gets a piece and whether it has to be a recorded copy.
// These come from a source or go over another one of them.
template<class Gpu>
void queued(std::span<const Piece<Gpu>> pieces, auto&& each) {
    PerPiece<std::uint8_t> late(pieces.size());
    std::uint64_t end = 0; // No recorded copy is at `end` or behind it yet.
    for (std::size_t i = 0; i < pieces.size(); ++i) {
        const auto& piece = pieces[i];
        if (!piece.length())
            continue;
        bool after = piece.from != nullptr;
        for (std::size_t j = 0; j < i && piece.at < end && !after; ++j)
            after = late[j] && piece.touches(pieces[j]);
        if (after)
            late[i] = 1, end = std::max(end, piece.at + piece.length());
        each(piece, after);
    }
}
// At most what `store` fills.
template<class Gpu>
[[nodiscard]] std::uint64_t gathered(std::span<const Piece<Gpu>> pieces) {
    std::uint64_t sum = 0;
    for (const auto& piece : pieces)
        sum += piece.from ? 0 : piece.length();
    return sum;
}
// For memory that is smaller than the pieces of the processor: `take` gets as many of them as fit and how many bytes that
// is, one turn after the other. A long piece goes into several turns.
template<class Gpu>
void turns(std::span<const Piece<Gpu>> pieces, std::uint64_t room, auto&& take) {
    std::vector<Piece<Gpu>> turn;
    std::uint64_t used = 0;
    const auto send = [&] {
        if (used)
            take(std::span<const Piece<Gpu>>(turn), used);
        turn.clear(), used = 0;
    };
    for (const auto& piece : pieces) {
        if (piece.from || piece.pack.row > room)
            throw std::invalid_argument("Only pieces of the processor come in turns, and a row has to fit");
        for (std::uint64_t done = 0; done < piece.length();) {
            const auto count = std::min(piece.length() - done, (room - used) / piece.pack.row * piece.pack.row);
            if (count)
                turn.push_back(piece.part(done, count)), used += count, done += count;
            else
                send();
        }
    }
    send();
}
// Strokes for an API where the processor fills memory of the frame first. In it a row starts at a step of 256 bytes, as for a
// copy from a buffer, and a stroke at one of 512. `copy` gets a stroke, its place there, and whether it has to wait because
// it goes over one that came after the last wait.
[[nodiscard]] inline std::uint64_t gathered(std::span<const Stroke> strokes) {
    std::uint64_t sum = 0;
    for (const auto& stroke : strokes)
        sum += (Copy::row(stroke.where.width, stroke.texel) * stroke.where.height + 511) / 512 * 512;
    return sum;
}
void gather(std::span<const Stroke> strokes, std::span<std::byte> room, auto&& copy) {
    std::uint64_t at = 0;
    std::size_t apart = 0; // The first stroke since the last wait.
    for (std::size_t i = 0; i < strokes.size(); ++i) {
        const auto& stroke = strokes[i];
        const auto step = Copy::row(stroke.where.width, stroke.texel);
        for (unsigned row = 0; row < stroke.where.height; ++row)
            std::ranges::copy(stroke.texels.subspan(std::size_t(row * stroke.step()), std::size_t(stroke.row())),
                              room.begin() + std::ptrdiff_t(at + row * step));
        const bool over = std::ranges::any_of(strokes.subspan(apart, i - apart), [&](const Stroke& other) { return stroke.where.touches(other.where); });
        if (over)
            apart = i;
        copy(stroke, at, over);
        at += (step * stroke.where.height + 511) / 512 * 512;
    }
}
inline constexpr std::uint64_t loadedAtOnce = 32u << 20; // Before a frame, while a native API waits.
[[noreturn]] inline void refuseLoad(const char* label, std::uint64_t bytes) {
    throw std::runtime_error(std::string(label) + ": no memory to load " + std::to_string(bytes) + " bytes");
}

// Whether an adapter also has a way to load strokes without a frame. Its queue puts them behind the frames that were sent and
// before the next one, so the processor needs no copy of the picture.
template<class Gpu>
concept LoadsAtOnce = requires(Gpu& gpu, const typename Gpu::Image& image, std::span<const Stroke> strokes) { gpu.load(image, strokes); };

template<class Gpu>
concept EffectDevice =
    std::default_initializable<typename Gpu::Kernel> && std::movable<typename Gpu::Kernel> &&
    std::movable<typename Gpu::Image> && std::movable<typename Gpu::Buffer> &&
    std::default_initializable<typename Gpu::Buffer> && std::movable<typename Gpu::Request> && std::movable<typename Gpu::Set> &&
    std::regular<typename Gpu::Source> && std::default_initializable<typename Gpu::Tables> &&
    std::movable<typename Gpu::Tables> && std::default_initializable<typename Gpu::Block> &&
    std::movable<typename Gpu::Block> &&
    requires(Gpu& gpu, typename Gpu::Recorder& recorder, typename Gpu::Tables& tables,
             const typename Gpu::Kernel& kernel, const typename Gpu::Image& image, const typename Gpu::Buffer& buffer,
             const typename Gpu::Lent& lent, std::span<const typename Gpu::Source> bound,
             std::span<const Change<Gpu>> changes, std::span<const typename Gpu::Lent* const> loans,
             std::span<const std::byte> bytes, std::span<const std::span<const std::byte>> texels, std::span<const Stroke> strokes,
             std::span<std::byte> room, const char* label, const typename Gpu::SceneLayout& layout,
             typename Gpu::Scene& scene, const typename Gpu::Backdrop& backdrop, typename Gpu::Block& block,
             const typename Gpu::Target& target, typename Gpu::Marks& marks, typename Gpu::Request& request, const typename Gpu::Set& set,
             std::span<const Piece<Gpu>> pieces, std::span<const CopyRegion> regions) {
        { gpu.kernel(KernelDesc{}) } -> std::same_as<typename Gpu::Kernel>;
        // Whether it can run, and why it never will. Both take programs that draw as well.
        { gpu.state(kernel) } -> std::same_as<Compiled>;
        { gpu.fault(kernel) } -> std::convertible_to<std::string>;
        { gpu.image(ImageDesc{}) } -> std::same_as<typename Gpu::Image>;
        // An image with one or several flat layers that holds these texels, the finest level of each layer first. The last piece
        // counts for the layers that have none. Only one that is made `copied` can change later.
        { gpu.picture(ImageDesc{}, texels) } -> std::same_as<typename Gpu::Image>;
        // Where the API says at once that there is no memory, this waits for what was retired and tries again before it throws.
        { gpu.buffer(BufferDesc{}) } -> std::same_as<typename Gpu::Buffer>;
        // The same without an error when there is too little memory. Asked and `fits` of asked.hpp use these. `retire` takes
        // what goes away, also images and blocks, and frees it when nothing reads it any more. Before the first command of a
        // frame it is gone for that frame too, so that a request that waits finds its memory free. After it, that frame may
        // have used it and still can. No later one can.
        { gpu.request(BufferDesc{}) } -> std::same_as<typename Gpu::Request>;
        { request.state() } -> std::same_as<Fit>;
        // Images and buffers that are of use only together, in the order of what was asked. There is one answer for all of
        // them, and after a no nothing of them is left on a native API. A browser answers later. What uses them before that
        // comes to nothing when it says no. `missing` is then the label of the first one that found no memory, or nothing when
        // the API does not ask for each of them.
        { gpu.request(std::span<const ImageDesc>{}, std::span<const BufferDesc>{}) } -> std::same_as<typename Gpu::Set>;
        { set.state() } -> std::same_as<Fit>;
        { set.missing() } -> std::same_as<const char*>;
        gpu.retire(std::move(request.buffer));
        gpu.retire(gpu.image(ImageDesc{}));
        gpu.retire(gpu.block(BufferDesc{}));
        // Into this frame's bytes of a buffer that was made `written`, in steps of four. The frame reads what they hold when
        // it is submitted, so its last draw can still change them. Nothing orders them, and they start as anything. Such a
        // buffer belongs to one view, because each view counts its frames in flight for itself.
        gpu.write(request.buffer, std::uint64_t(0), bytes);
        // Pieces of the processor for a buffer before the first frame that uses it, which then rests in `read`. A native API
        // takes `loadedAtOnce` bytes of memory for them at most and waits for the copies. Without that memory it throws, and
        // the message has the label and the size. Some of the pieces may be there then, so let the buffer go.
        gpu.load(request.buffer, pieces, label);
        // For a buffer that was made `returned`: whether a copy may go there, and its bytes once the frame of that copy is
        // over. That is true once, and then the buffer is free again. A frame that is abandoned returns nothing. Nobody waits.
        // A view takes back what it copied itself. Vulkan then has it in the next frame of that view and Direct3D 12 when the
        // same frame in flight comes round again, so that every run is the same. A browser cannot promise when. With `soon`
        // it comes when the graphics card is done, for an effect that says itself which answer a frame uses, or a report.
        // A browser can lose the bytes of a frame that was sent. The buffer is then free, though nobody took them.
        { gpu.free(buffer) } -> std::same_as<bool>;
        { gpu.take(request.buffer, room) } -> std::same_as<bool>;
        { gpu.take(request.buffer, room, true) } -> std::same_as<bool>;
        // What a table binds. Two of them are equal only while they name the same living resource.
        { gpu.source(image) } -> std::same_as<typename Gpu::Source>;
        { gpu.source(buffer) } -> std::same_as<typename Gpu::Source>;
        { gpu.source(image, Plane::stencil) } -> std::same_as<typename Gpu::Source>;
        // One level of an image. A program that stores into an image with several needs it.
        { gpu.source(image, 0u) } -> std::same_as<typename Gpu::Source>;
        { gpu.texelBytes(Format::depthStencil, 4u) } -> std::same_as<unsigned>; // For one of this many samples.
        { gpu.tables(TableBudget{}) } -> std::same_as<typename Gpu::Tables>;
        // Bind one resource for each slot that takes one, in their order. Submitted work must not read the table.
        gpu.fill(tables, 0u, kernel, bound);
        // The same holds for the constants. A browser orders these writes by itself.
        gpu.constants(tables, 0u, bytes);
        // Constants that several steps read, or more than 256 bytes. Each frame in flight has its own, so a block belongs
        // to one view as well. `write` returns what a table of this frame binds. With `patched` the graphics card then writes a
        // part of them.
        { gpu.block(BufferDesc{}) } -> std::same_as<typename Gpu::Block>;
        { gpu.write(block, bytes, true) } -> std::same_as<typename Gpu::Source>;
        // Some of the bytes of such a source, or of a buffer. They start at a multiple of 256, for a copy between buffers at one of four.
        { gpu.part(gpu.source(buffer), 0u, 0u) } -> std::same_as<typename Gpu::Source>;
        // How many frames the graphics card may still read, and which of them this one is.
        { std::integral_constant<unsigned, Gpu::flights>{} };
        { gpu.flight() } -> std::same_as<unsigned>;
        // Wait until submitted work reads nothing that this device made. A browser tracks that by itself.
        gpu.idle();

        // Outside of a scope: bytes of a lent buffer that rests ready for copies go over this part of a block. Name the
        // place in the block, the buffer, the place there and how many bytes, all in steps of four. Once a frame for a block.
        recorder.patch(block, 0u, lent, 0u, 0u);
        // Also outside of a scope: what was made `zeroed` holds zeros, before anything uses it, and rests in `read`. A list
        // that is abandoned takes it back, so repeat it until one was submitted. Only Vulkan has something to do here.
        recorder.zero(image);
        recorder.zero(buffer);
        // Also outside of a scope: pieces of this frame for a buffer that the frame has not used yet. Later ones go over earlier
        // ones, and the buffer keeps the rest. It is open then and rests in `read`. A source rests as for a copy. The
        // memory for the bytes belongs to the device. A browser writes them through its queue, so nothing is copied twice.
        // Many pieces cost least in ascending order.
        recorder.load(gpu, buffer, pieces);
        // Likewise, strokes over the finest level of a flat picture that the frame has not used yet, but for its zeros.
        recorder.load(gpu, image, strokes);
        recorder.begin(label);
        recorder.part(label); // Names what comes next, up to the end, for the report on a lost device. A literal.
        recorder.order(changes);
        // What another part of the renderer owns. It says how the resource rests and what the effect does with it. An image that
        // it lends to programs that store into it loses its content.
        // `again` lets a dispatch see what the dispatches before it wrote there. `give` puts it back. The owner of a
        // resource that rests as the effect uses it orders the effect with the work around it.
        { lent.source } -> std::convertible_to<const typename Gpu::Source&>;
        recorder.borrow(loans);
        recorder.again(lent);
        recorder.give(loans);
        recorder.dispatch(kernel, tables, 0u, Groups{});
        // As many groups as three counts in a buffer say, from this byte on. The table has that buffer only in `both`.
        recorder.dispatch(kernel, tables, 0u, gpu.source(buffer), std::uint64_t(0));
        // Both images rest in `read` before and after, and the second one holds something already. Rows from a buffer or a
        // block start at a multiple of 512 bytes and go into a flat image or a volume. An own buffer is in `read` as well.
        recorder.copy(image, image, Copy{});
        recorder.copy(gpu.source(buffer), image, Copy{});
        // So many bytes, in steps of four, to the start of a buffer that was made `returned`, or of one that this frame has
        // not used yet. That one is open then and rests in `read`.
        recorder.copy(gpu.source(buffer), buffer, std::uint64_t(0));
        // Ranges of a buffer that rests in `read` go into one that an adapter lends for copies, between `borrow` and `give`,
        // into one of the effect that is in `filled`, or into one that was made `returned`. That one may take several such
        // copies in a frame. No two ranges meet there.
        recorder.copy(gpu.source(buffer), lent, regions);
        recorder.copy(gpu.source(buffer), buffer, regions);

        // Programs of the fragment stage. Their tables are filled and bound like those of a kernel.
        { gpu.screen(ScreenDesc{}) } -> std::same_as<typename Gpu::Kernel>;
        // An image of the effect that draws write. The draw replaces its content and leaves it in `read`, after everything
        // that read it before. What an adapter lends for draws keeps its content outside of the area and below a blend.
        { gpu.target(image) } -> std::same_as<typename Gpu::Target>;
        // One level of it, alone or with a second target that an adapter lends. That one is as large as the level at least.
        { gpu.target(image, 0u) } -> std::same_as<typename Gpu::Target>;
        { gpu.target(image, 0u, target) } -> std::same_as<typename Gpu::Target>;
        // Or two of the effect that have the same size and one level. Both rest in `read` afterwards.
        { gpu.target(image, image) } -> std::same_as<typename Gpu::Target>;
        recorder.draw(kernel, tables, 0u, target, Area{});
        // Several draws into a target that stays open, inside of a scope and with nothing else in between. They cover its upper
        // left corner, and each one a part of that. Zeros fill an own target first, all of it. So these draws can blend, and
        // what they leave out is not left from another frame. `close` leaves it in `read`.
        recorder.open(target, Extent{});
        recorder.draw(kernel, tables, 0u, Vertices{}, Area{});
        recorder.close(target);
        // Draws of the scene into the top left corner of a depth image, with a stencil or without one, where both start at zero.
        // An adapter records them into `marks`, which numbers what they leave in the stencil. `marked` ends them and leaves the
        // image in `read`. A source without a plane is the depth of one that has no stencil.
        { recorder.mark(image, Extent{}) } -> std::same_as<typename Gpu::Marks>;
        marks.number(1u);
        recorder.marked(image);
        recorder.end();

        // `layout` is what an adapter knows about the programs of its scene, and `scene` is their open pass. A backdrop
        // can read one picture beside what they read. Null is none.
        { gpu.backdrop(layout, BackdropDesc{}, &image) } -> std::same_as<typename Gpu::Backdrop>;
        scene.draw(backdrop, true); // With a reversed depth.
        // Programs with a table, which is filled and bound like that of a kernel. Such a draw opens no pass and orders nothing:
        // what it reads rests in `read` before the pass opens, and may be the depth of a pass that only tests it. The targets,
        // the viewport and what the scene's own programs read stay bound on Vulkan and in a browser, where the draw brings the
        // second set alone. On Direct3D 12 it brings its root signature and heap, so whoever lends the pass binds all of the
        // scene again after the last one, and before a backdrop. A program that needs no direction of depth is told false.
        { gpu.cover(layout, CoverDesc{}) } -> std::same_as<typename Gpu::Kernel>;
        scene.draw(kernel, tables, 0u, Vertices{}, true);
    };

// Tables whose bindings can change from frame to frame, such as the depth image of a view. Every frame in flight has its
// own, so nothing waits, and a steady view binds nothing again. The steps can have different slots, as long as each has at
// most the resources that `slots` name.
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
        if (index >= filled.size() || sources.size() > width)
            throw std::invalid_argument("An effect binds a table that it did not make");
        const auto known = std::span(bound).subspan(std::size_t(index) * width, sources.size());
        if (!filled[index] || !std::ranges::equal(known, sources)) {
            filled[index] = false;
            gpu.fill(tables, index, kernel, sources);
            std::ranges::copy(sources, known.begin());
            filled[index] = true;
        }
        gpu.constants(tables, index, constants);
        return index;
    }
    // Let go of what a view bound. The table itself stays as it is. Submitted work can go on reading it as long as the owner
    // keeps the resource, as retire() does.
    void release(unsigned view) {
        const auto first = std::size_t(view) * steps * Gpu::flights, count = std::size_t(steps) * Gpu::flights;
        if (first + count > filled.size())
            return;
        std::fill_n(bound.begin() + std::ptrdiff_t(first * width), count * width, typename Gpu::Source{});
        std::fill_n(filled.begin() + std::ptrdiff_t(first), count, false);
    }
    // The same for all views, when something that they share gives way to a larger one. A source keeps its resource on Direct3D
    // 12, and a view that draws no more would never bind another. What went through retire() stays for submitted work.
    void unbind() {
        std::ranges::fill(bound, typename Gpu::Source{});
        std::fill(filled.begin(), filled.end(), false);
    }

    typename Gpu::Tables tables;

  private:
    unsigned steps = 0, width = 0;
    std::vector<typename Gpu::Source> bound;
    std::vector<bool> filled;
};

} // namespace engine::gpu::rhi
