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

// The graphics API interface that effects are written against. Each backend provides one type that satisfies EffectDevice,
// and an effect is a template over that type. Calls resolve at compile time, and a test can record an effect without a GPU.
namespace raysynapse::gpu::rhi {

enum class Format : std::uint8_t {
    none,
    rgba16f,
    rg16f,
    rg16fStored, // rg16f with storage writes. The backend reports its size in bytes.
    rgb9e5,
    r8,   // Storage writes need a device capability. Also applies to r16f.
    r16f,
    rg8, // No storage writes in WebGPU.
    rgba8,
    r32f,    // Linear filtering needs a device capability. Also applies to rg32f.
    rg32f,
    rg32u,   // Packed bits. Also applies to rgba32u.
    rgba32u,
    rgba16u, // Unsigned integer.
    depthStencil, // At least 24 bits of depth. The backend reports its size in bytes.
    depth,        // 32-bit depth without stencil, used for scene depth and shadow maps.
    display,      // The format of a window or of a render target without HDR.
    srgb8,        // Only for images created with their texels, as all formats below.
    bc7,          // First block-compressed format, 4 x 4 texels per block. Needs device support, as all below.
    bc7srgb,
    astc4x4,
    astc4x4srgb,
    etc2,
    etc2srgb,
};
[[nodiscard]] constexpr unsigned blockEdge(Format format) { return format >= Format::bc7 ? 4 : 1; }
// Bytes per texel, or per block for a block-compressed format.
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
// Depth formats. Only scene draws write them.
[[nodiscard]] constexpr bool deep(Format format) { return format == Format::depthStencil || format == Format::depth; }
// Layout of one mip level in CPU memory, with tightly packed rows.
struct Rows {
    std::uint64_t bytes; // Per row.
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
enum class Filter : std::uint8_t { linear, nearest, anisotropic }; // Anisotropic takes up to Quality::anisotropy samples.
enum class Texel : std::uint8_t { filtered, exact, depth, integer }; // How a program samples an image. `exact` is unfilterable, and `depth` is for comparison.
enum class Shape : std::uint8_t { flat, layers, volume, cube }; // A cube is sampled by direction, over all of its mip levels.

// A binding: its number on Vulkan and WebGPU, and its register on Direct3D 12 (b, t, u or s, by its access).
struct Slot {
    unsigned number;
    BindingAccess access;
    unsigned place = 0;           // Direct3D 12 register.
    Format format = Format::none; // Of a storage image.
    Texel texel = Texel::filtered; // Of a sampled image.
    bool multisampled = false;     // Of a sampled image.
    Shape shape = Shape::flat;     // Of a sampled or storage image.
    unsigned space = 0;            // Direct3D 12 register space.
    bool compare = false;          // Comparison sampler: passes where the reference depth is greater or equal. Clamps.
    bool block = false;            // A uniform buffer bound through the table: a block, or the scene constants.
    bool repeats = false;          // Sampler with repeat addressing, in place of the edge mode of the program.
    bool across = false;           // With `repeats`: repeats along U only, as an equirectangular map needs.
    std::optional<Filter> filter{}; // Of a sampler. Replaces the filter of the program.
    bool operator==(const Slot&) const = default;

    // Whether the table binds a resource here. Inline constants and samplers belong to the program.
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
// Descriptors that a table takes in the image descriptor heap. Buffers and constants are bound by address.
[[nodiscard]] constexpr unsigned places(std::span<const Slot> slots) {
    unsigned found = 0;
    for (const auto& slot : slots)
        found += slot.access == BindingAccess::sample || slot.access == BindingAccess::store;
    return found;
}
// Size of the Direct3D 12 descriptor heap shared by all effect tables, at 32 bytes per descriptor. The heap cannot grow
// while submitted frames read it. tables-tests.cpp checks that all effects in all views take at most four fifths of it.
inline constexpr unsigned heapPlaces = 3 << 16;
// State of a program that compiles in the background. The state of several programs is the largest of theirs.
enum class Compiled : std::uint8_t { ready, coming, refused };
struct KernelDesc {
    const char *file, *entry, *label;
    std::span<const Slot> slots;
    unsigned constantBytes = 0; // Size of the inline constants. A multiple of 4.
    Edge edge = Edge::clamp;    // Address mode of its samplers. `filter` applies to them too.
    Filter filter = Filter::linear;
    bool later = false; // Compiled in the background in WebGPU. It must not run before it is ready.
    bool apart = false; // With `later`: also compiled in the background on Direct3D 12, on one shared thread. For optional effects.
    // With `later`: WebGPU compiles it after the programs of the first frame, at most two at once, so that optional effects
    // do not delay the first frame.
    bool behind = false;
};
inline constexpr unsigned everyLevel = ~0u;
struct ImageDesc {
    Extent size;
    Format format;
    const char* label;
    unsigned levels = 1; // Mip levels. Each layer has all of them. A volume also halves its depth.
    bool drawn = false; // A render target instead of a storage image. Implied for a depth image.
    bool either = false; // Instead of `drawn`: both a render target and a storage image, at different times.
    unsigned samples = 1; // Of a depth image or a scene colour target.
    Shape shape = Shape::flat; // Other shapes cannot be render targets. A cube has six layers per level.
    unsigned depth = 1;        // Number of layers or slices. Six for a cube.
    bool zeroed = false;       // Holds zeros after `zero`. Otherwise the initial content is undefined.
    bool copied = false;       // Source or destination of copies.
    bool stored = true;        // Allows storage writes. Otherwise only copies fill it.
    float alpha = 0;           // Clear value of the alpha channel of a render target.
};
// A region copied into an image.
struct Copy {
    struct Place {
        unsigned x = 0, y = 0, z = 0; // `z` is a layer or slice.
    };
    Extent size;
    unsigned depth = 1; // Number of layers or slices.
    Place to{}, from{}; // `from` applies to an image source.
    unsigned level = 0; // Destination level. The source is level 0 of an image.
    unsigned texel = 0; // Bytes per texel, for a buffer source.

    // Row pitch in a buffer, in bytes. Slices are tightly packed.
    [[nodiscard]] static constexpr std::uint64_t row(unsigned width, unsigned texel) { return (std::uint64_t(width) * texel + 255) / 256 * 256; }
};

// A program that draws a full-screen triangle into a rectangle of one target, without depth. Blend modes:
// - `over`: straight alpha.
// - `layer`: premultiplied alpha. Keeps the alpha of the target.
// - `stack`: premultiplied alpha. Accumulates alpha in the target.
// - `most`: maximum of each channel.
// - `light`: replaces the colour. Keeps the alpha of the target.
// - `add`, `fade`: for draws in the scene pass. Additive, or additive with a transmittance that scales the target.
// - `through`: `fade` into a separate target, whose alpha starts at one and accumulates transmittance. Needs a second,
//   additive target.
enum class Blend : std::uint8_t { none, over, layer, stack, most, light, add, fade, through };
struct ScreenDesc {
    const char *vertex, *pixel; // File names.
    const char *vertexEntry, *pixelEntry, *label;
    std::span<const Slot> slots;
    Format target; // `none` in WebGPU when the first output is not needed. The second target is then the only one.
    Blend blend = Blend::none;
    unsigned constantBytes = 0; // As in KernelDesc, like `edge` and `filter`.
    Edge edge = Edge::clamp;
    Filter filter = Filter::linear;
    bool later = false, behind = false; // As in KernelDesc.
    bool needed = false; // Required for a frame. A draw before it is ready blocks until it is compiled.
    Format second = Format::none; // Format of a second render target. Blending is off for both, except with `through`.
    unsigned samples = 1; // Sample count of a borrowed target.
    // For a program that discards texels: clears the whole level of its own target first, also outside of the area.
    bool clears = false;
    bool keeps = false; // For such a program without blending: a borrowed target keeps its discarded texels.
    bool corners = false; // The vertex stage reads the table too, for geometry generated from it.
    bool strip = false;   // Triangle strip topology.
    // For draws with `Vertices::first`: the index of the 32-bit constant that Direct3D 12 sets to it, because its instance
    // index starts at zero in each draw. The constant is zero on the other backends and in the data given to `constants`.
    std::optional<unsigned> from{};
};
struct Area {
    unsigned left = 0, top = 0, width = 0, height = 0;
    bool operator==(const Area&) const = default;
    [[nodiscard]] constexpr bool touches(const Area& other) const {
        return left < other.left + other.width && other.left < left + width && top < other.top + other.height && other.top < top + height;
    }
};
// CPU texels for a rectangle of an image, from the first texel of its first row.
struct Stroke {
    Area where;
    std::span<const std::byte> texels;
    unsigned texel = 4;      // Bytes per texel.
    std::uint64_t pitch = 0; // Row pitch in bytes. Zero for tightly packed rows.
    [[nodiscard]] constexpr std::uint64_t row() const { return std::uint64_t(where.width) * texel; }
    [[nodiscard]] constexpr std::uint64_t step() const { return pitch ? pitch : row(); }
};
// Vertex count and instance count of a draw. The default is one full-screen triangle.
struct Vertices {
    unsigned each = 3, many = 1;
    unsigned first = 0; // First instance, for draws into an open target.
};

// A full-screen triangle on the far plane, drawn in the open scene pass where no depth was written. It reads the resources
// that the scene has bound.
struct BackdropDesc {
    const char *vertex, *pixel; // File names.
    const char *vertexEntry, *pixelEntry, *label;
    bool over = false; // Blends over the colour and keeps the motion vectors. Otherwise it replaces both.
};

// A program with its own table that draws in the open scene pass. It also has the scene camera constants and, where the
// view has one, the fog volume. It generates its vertices from their index. It is depth tested and never writes depth.
// `empty` and `covered` are for geometry on the far plane, and pass where no depth or some depth was written. `nearer`
// passes where nothing is closer.
enum class Where : std::uint8_t { empty, covered, nearer };
struct CoverDesc {
    const char *vertex, *pixel; // File names.
    const char *vertexEntry, *pixelEntry, *label;
    std::span<const Slot> slots; // Visible to both stages. Constants come in blocks.
    Where where = Where::empty;
    Blend blend = Blend::none; // `none`, `add` or `fade`.
    bool moves = false; // Writes motion vectors. Always so with `none`. Otherwise those in the target are kept.
    bool later = false, apart = false; // As in KernelDesc.
};
// Tables that are created and freed together. Constants belong to a table and persist until they are written again.
struct TableBudget {
    unsigned tables;
    std::span<const Slot> slots; // The largest set of slots of any table.
    unsigned constantBytes = 0;  // The largest size of any table.
};

// How an effect uses one of its own images or buffers. All of them are in `read` between effects.
// - `none`: the content is undefined. The next write replaces all of it.
// - `write` to `write`: a barrier between dispatches that write the same resource.
// - `read` to `read`: needed once in a frame that first writes a buffer after reading what an earlier frame left there,
//   because buffer state decays at the end of a Direct3D 12 command list. Its next change may follow in the same call.
//   Otherwise a call names each level or buffer once.
// - `arguments`: indirect arguments of a buffer made `indirect`, or indices of one made `indices`. Programs cannot read it.
//   A frame may leave it in this state for the scene draws. The next frame then starts from `none`.
// - `both`: indirect arguments of a dispatch whose program also reads the buffer.
// - `filled`: destination of buffer copies, at any time in a frame.
enum class State : std::uint8_t { none, read, write, arguments, both, filled };
template<class Gpu>
struct Change {
    const typename Gpu::Image* image = nullptr;
    const typename Gpu::Buffer* buffer = nullptr;
    State from, to;
    const typename Gpu::Lent* lent = nullptr; // Instead of both: a borrowed buffer that the effect writes, between `borrow` and `give`.
    unsigned level = everyLevel;              // Mip level of an image.
};

// Writes upload data in place, without an intermediate copy. Calls function(offset, destination), with the offset in the
// buffer. A long piece may take several calls, each with whole rows. Borrows the function.
struct Pack {
    const void* function = nullptr;
    void (*call)(const void*, std::uint64_t, std::span<std::byte>) = nullptr;
    std::uint64_t row = 4;
    template<class F>
    [[nodiscard]] static Pack rows(std::uint64_t bytes, const F& function) {
        return {&function, [](const void* own, std::uint64_t at, std::span<std::byte> room) { (*static_cast<const F*>(own))(at, room); }, bytes};
    }
};
// A write to one range of a buffer: CPU bytes, `size` bytes written by a function, or the first `size` bytes of a source.
// Offsets and sizes are multiples of 4.
template<class Gpu>
struct Piece {
    std::uint64_t at = 0;
    std::span<const std::byte> bytes{};
    const typename Gpu::Source* from = nullptr; // Instead of `bytes`.
    std::uint64_t size = 0;
    Pack pack{}; // Instead of `bytes`.

    [[nodiscard]] std::uint64_t length() const { return from || pack.call ? size : bytes.size(); }
    // Writes the CPU data of this piece to `room`.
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
// One value per piece, without a heap allocation for a small number of pieces.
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
// For an API with upload memory per frame. `store` writes a piece to that memory. `copy` records a copy from there or from
// the source. Its last argument says whether the copy overlaps an earlier one and needs a barrier. A piece that lies within
// an earlier CPU piece needs no copy.
template<class Gpu>
void gather(std::span<const Piece<Gpu>> pieces, auto&& store, auto&& copy) {
    PerPiece<std::uint64_t> places(pieces.size());
    std::uint64_t used = 0, end = 0; // `end`: one past the last byte of the earlier pieces. Pieces in ascending order need no overlap search.
    for (std::size_t i = 0; i < pieces.size(); ++i) {
        const auto& piece = pieces[i];
        if (!piece.length())
            continue;
        auto below = piece.at < end ? i : 0; // One past the index of the last overlapping piece.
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
// For an API whose queue writes run before the commands of a frame. `each` gets a piece and whether it needs a recorded
// copy, which applies to a piece with a source and to one that overlaps an earlier recorded copy.
template<class Gpu>
void queued(std::span<const Piece<Gpu>> pieces, auto&& each) {
    PerPiece<std::uint8_t> late(pieces.size());
    std::uint64_t end = 0; // One past the last byte of the earlier recorded copies.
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
// Upper bound of the bytes that `store` writes.
template<class Gpu>
[[nodiscard]] std::uint64_t gathered(std::span<const Piece<Gpu>> pieces) {
    std::uint64_t sum = 0;
    for (const auto& piece : pieces)
        sum += piece.from ? 0 : piece.length();
    return sum;
}
// For upload memory that is smaller than the data. `take` gets a batch of pieces that fits and its size in bytes, once per
// batch. A long piece is split over several batches.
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
            throw std::invalid_argument("A staged upload accepts only CPU data, and one row must fit in the upload memory");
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
// Strokes for an API with upload memory per frame. Row pitch is a multiple of 256 bytes and a stroke starts at a multiple
// of 512. `copy` gets a stroke, its offset, and whether it overlaps a stroke since the last barrier and needs one.
[[nodiscard]] inline std::uint64_t gathered(std::span<const Stroke> strokes) {
    std::uint64_t sum = 0;
    for (const auto& stroke : strokes)
        sum += (Copy::row(stroke.where.width, stroke.texel) * stroke.where.height + 511) / 512 * 512;
    return sum;
}
void gather(std::span<const Stroke> strokes, std::span<std::byte> room, auto&& copy) {
    std::uint64_t at = 0;
    std::size_t apart = 0; // Index of the first stroke since the last barrier.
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
inline constexpr std::uint64_t loadedAtOnce = 32u << 20; // Upload memory of a blocking load on Direct3D 12 and Vulkan, in bytes.
[[noreturn]] inline void refuseLoad(const char* label, std::uint64_t bytes) {
    throw std::runtime_error(std::string(label) + ": no memory to load " + std::to_string(bytes) + " bytes");
}

// Whether a backend can write strokes through its queue, without a recorded frame. The writes run after the submitted
// frames and before the next one, so no CPU copy of the image is needed.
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
        // Compilation state and error message. Also for screen and cover programs.
        { gpu.state(kernel) } -> std::same_as<Compiled>;
        { gpu.fault(kernel) } -> std::convertible_to<std::string>;
        { gpu.image(ImageDesc{}) } -> std::same_as<typename Gpu::Image>;
        // An image with one or more 2D layers, created with these texels: for each layer all levels, finest first. Layers
        // without data use the last entry. The content can change later only if the image is made `copied`.
        { gpu.picture(ImageDesc{}, texels) } -> std::same_as<typename Gpu::Image>;
        // On an immediate out-of-memory error this waits for retired resources and tries again before it throws.
        { gpu.buffer(BufferDesc{}) } -> std::same_as<typename Gpu::Buffer>;
        // Like `buffer`, but reports a lack of memory instead of an error. Used by Asked and `fits` in asked.hpp. `retire`
        // takes a resource of any kind and frees it once no submitted work reads it. A resource retired before the first
        // command of a frame is not held by that frame. One retired later stays valid for that frame, but not for the next.
        { gpu.request(BufferDesc{}) } -> std::same_as<typename Gpu::Request>;
        { request.state() } -> std::same_as<Fit>;
        // Images and buffers that are only useful together, in the order of the request. They share one answer. After a
        // refusal the native APIs keep none of them. WebGPU answers later, and commands that used them before a refusal
        // have no effect. `missing` is the label of the first resource that did not fit, or null when the API does not
        // report it.
        { gpu.request(std::span<const ImageDesc>{}, std::span<const BufferDesc>{}) } -> std::same_as<typename Gpu::Set>;
        { set.state() } -> std::same_as<Fit>;
        { set.missing() } -> std::same_as<const char*>;
        gpu.retire(std::move(request.buffer));
        gpu.retire(gpu.image(ImageDesc{}));
        gpu.retire(gpu.block(BufferDesc{}));
        // Writes this frame's copy of a buffer made `written`, at multiples of 4 bytes. Every command of the frame sees
        // the content at submission, so a late write also affects earlier draws. The initial content is undefined. Such
        // a buffer belongs to one view, because frames in flight are counted per view.
        gpu.write(request.buffer, std::uint64_t(0), bytes);
        // Uploads CPU data to a buffer before its first use in a frame, and leaves it in `read`. The native APIs take at
        // most `loadedAtOnce` bytes of upload memory and block until the copies are done. Throws with the label and the
        // size when that memory is not available. The content is then undefined, and the caller has to release the buffer.
        gpu.load(request.buffer, pieces, label);
        // Readback through a buffer made `returned`. `free` says whether a copy may target it. `take` returns true once,
        // with the bytes, after the frame of the copy is complete, and the buffer is then free again. It never blocks. An
        // abandoned frame returns nothing. Only the view that recorded the copy reads it back. The result arrives at a
        // fixed time for repeatable runs: in the next frame of that view on Vulkan, and when the same frame in flight comes
        // round again on Direct3D 12. WebGPU has no fixed time. With `soon` the result arrives as soon as the GPU is done,
        // for reports and for effects that pick the frame of a result themselves. WebGPU can lose the bytes of a submitted
        // frame. The buffer is then free without a result.
        { gpu.free(buffer) } -> std::same_as<bool>;
        { gpu.take(request.buffer, room) } -> std::same_as<bool>;
        { gpu.take(request.buffer, room, true) } -> std::same_as<bool>;
        // A resource as a table binds it. Two sources are equal only if they name the same live resource.
        { gpu.source(image) } -> std::same_as<typename Gpu::Source>;
        { gpu.source(buffer) } -> std::same_as<typename Gpu::Source>;
        { gpu.source(image, Plane::stencil) } -> std::same_as<typename Gpu::Source>;
        // A single mip level. Storage writes to an image with several levels need it.
        { gpu.source(image, 0u) } -> std::same_as<typename Gpu::Source>;
        { gpu.texelBytes(Format::depthStencil, 4u) } -> std::same_as<unsigned>; // Bytes per texel for a sample count.
        { gpu.tables(TableBudget{}) } -> std::same_as<typename Gpu::Tables>;
        // Binds one resource for each slot that takes one, in slot order. Submitted work must not be using the table.
        gpu.fill(tables, 0u, kernel, bound);
        // The same applies to the constants. WebGPU orders these writes itself.
        gpu.constants(tables, 0u, bytes);
        // Constants shared by several steps, or larger than 256 bytes. There is one copy per frame in flight, so a block
        // belongs to one view. `write` returns the source to bind in this frame. With `patched` the GPU then overwrites a
        // part of it.
        { gpu.block(BufferDesc{}) } -> std::same_as<typename Gpu::Block>;
        { gpu.write(block, bytes, true) } -> std::same_as<typename Gpu::Source>;
        // A byte range of a block source or a buffer. The offset is a multiple of 256, or of 4 for a copy between buffers.
        { gpu.part(gpu.source(buffer), 0u, 0u) } -> std::same_as<typename Gpu::Source>;
        // The number of frames in flight, and the index of the current one.
        { std::integral_constant<unsigned, Gpu::flights>{} };
        { gpu.flight() } -> std::same_as<unsigned>;
        // Blocks until submitted work uses no resource of this device. WebGPU tracks that itself.
        gpu.idle();

        // Outside of a scope: copies a range of a lent buffer, ready as a copy source, into a block. Takes the offset in
        // the block, the buffer, the offset there and the size, all multiples of 4. At most once per frame for a block.
        recorder.patch(block, 0u, lent, 0u, 0u);
        // Outside of a scope: clears a resource made `zeroed` before its first use and leaves it in `read`. Abandoning the
        // command list undoes this, so it has to be repeated until a list was submitted. Only Vulkan needs it.
        recorder.zero(image);
        recorder.zero(buffer);
        // Outside of a scope: writes pieces into a buffer that this frame has not used yet, and leaves it open in `read`.
        // Later pieces overwrite earlier ones, and the rest of the buffer is kept. A source has to be ready as a copy
        // source. The device owns the upload memory. WebGPU writes through its queue. Pieces in ascending order cost least.
        recorder.load(gpu, buffer, pieces);
        // The same for strokes on level 0 of a 2D image that this frame has not used yet, except for `zero`.
        recorder.load(gpu, image, strokes);
        recorder.begin(label);
        recorder.part(label); // Labels the following commands until the end, for the device-lost report. A string literal.
        recorder.order(changes);
        // Resources owned by another part of the renderer. A Lent gives the state in which the resource rests and the use
        // that the effect makes of it. An image lent for storage writes loses its content. `again` is a barrier between
        // dispatches that write it. `give` returns it to its rest state. When both states are the same, the owner
        // synchronizes the effect with the work around it.
        { lent.source } -> std::convertible_to<const typename Gpu::Source&>;
        recorder.borrow(loans);
        recorder.again(lent);
        recorder.give(loans);
        recorder.dispatch(kernel, tables, 0u, Groups{});
        // Indirect dispatch, with three counts at this byte offset. The table may bind that buffer only in `both`.
        recorder.dispatch(kernel, tables, 0u, gpu.source(buffer), std::uint64_t(0));
        // Both images are in `read` before and after, and the destination already has content. Rows from a buffer or a
        // block start at a multiple of 512 bytes and go into a 2D image or a volume. A buffer of the effect is in `read` as
        // well.
        recorder.copy(image, image, Copy{});
        recorder.copy(gpu.source(buffer), image, Copy{});
        // Copies this many bytes, a multiple of 4, to the start of a buffer made `returned`, or of one that this frame has
        // not used yet. The latter is left open in `read`.
        recorder.copy(gpu.source(buffer), buffer, std::uint64_t(0));
        // Copies ranges of a buffer in `read` into one that is lent for copies, between `borrow` and `give`, into one of
        // the effect in `filled`, or into one made `returned`, which may take several such copies per frame. Ranges must
        // not overlap.
        recorder.copy(gpu.source(buffer), lent, regions);
        recorder.copy(gpu.source(buffer), buffer, regions);

        // Fragment programs. Their tables are filled and bound like those of a kernel.
        { gpu.screen(ScreenDesc{}) } -> std::same_as<typename Gpu::Kernel>;
        // An image of the effect as a render target. The draw replaces its content, after all earlier reads, and leaves it
        // in `read`. A lent target keeps its content outside of the area and under blending.
        { gpu.target(image) } -> std::same_as<typename Gpu::Target>;
        // One mip level, alone or with a second, lent target that is at least as large.
        { gpu.target(image, 0u) } -> std::same_as<typename Gpu::Target>;
        { gpu.target(image, 0u, target) } -> std::same_as<typename Gpu::Target>;
        // Two images of the effect with the same size and one level each. Both are left in `read`.
        { gpu.target(image, image) } -> std::same_as<typename Gpu::Target>;
        recorder.draw(kernel, tables, 0u, target, Area{});
        // Several draws into one open target, inside of a scope and with no other commands in between. Each covers a part
        // of the extent, which starts at the upper left corner. A target of the effect is cleared to zero first, so the
        // draws can blend and may leave texels out. `close` leaves it in `read`.
        recorder.open(target, Extent{});
        recorder.draw(kernel, tables, 0u, Vertices{}, Area{});
        recorder.close(target);
        // Scene draws into the upper left corner of a depth image, with or without a stencil. Both are cleared to zero. The
        // backend records them into `marks`, which sets their stencil reference. `marked` ends them and leaves the image in
        // `read`. A source without a plane is the depth of an image that has no stencil.
        { recorder.mark(image, Extent{}) } -> std::same_as<typename Gpu::Marks>;
        marks.number(1u);
        recorder.marked(image);
        recorder.end();

        // `layout` describes the programs of the backend's scene, and `scene` is its open pass. A backdrop can read one
        // more image, or null for none.
        { gpu.backdrop(layout, BackdropDesc{}, &image) } -> std::same_as<typename Gpu::Backdrop>;
        scene.draw(backdrop, true); // With reversed depth.
        // Programs with a table, filled and bound like that of a kernel. Such a draw opens no pass and adds no barrier.
        // What it reads is in `read` before the pass opens, and may be the depth of a pass that only tests depth. Targets,
        // viewport and scene resources stay bound on Vulkan and WebGPU, where the draw binds only the second descriptor
        // set. On Direct3D 12 it sets its own root signature and heap, so the owner of the pass rebinds all scene state
        // after the last such draw and before a backdrop. A program that does not depend on the depth direction gets false.
        { gpu.cover(layout, CoverDesc{}) } -> std::same_as<typename Gpu::Kernel>;
        scene.draw(kernel, tables, 0u, Vertices{}, true);
    };

// Tables whose bindings can change per frame, such as the depth image of a view. There is one table per frame in flight, so
// nothing blocks, and unchanged bindings are not written again. Steps may have different slots, each with at most as many
// resources as `slots` has.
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
    // Forgets the bindings of a view. The tables themselves are unchanged, and submitted work can still read them while the
    // owner keeps the resources alive, as retire() does.
    void release(unsigned view) {
        const auto first = std::size_t(view) * steps * Gpu::flights, count = std::size_t(steps) * Gpu::flights;
        if (first + count > filled.size())
            return;
        std::fill_n(bound.begin() + std::ptrdiff_t(first * width), count * width, typename Gpu::Source{});
        std::fill_n(filled.begin() + std::ptrdiff_t(first), count, false);
    }
    // Forgets the bindings of all views, for when a shared resource is replaced. On Direct3D 12 a source keeps its resource
    // alive, and a view that no longer draws would never bind another one. Retired resources stay valid for submitted work.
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

} // namespace raysynapse::gpu::rhi
