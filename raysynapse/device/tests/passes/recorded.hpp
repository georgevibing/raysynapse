// SPDX-License-Identifier: MIT
#pragma once

#include "../../rhi/effects.hpp"
#include "../../rhi/pending.hpp"
#include <array>
#include <bit>
#include <climits>
#include <cstring>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

// Records what an effect asks of a graphics card, and refuses what a real one would only show as a wrong picture: a read
// of something that is not written or not ordered, a table or an image that goes away while submitted work can use it, and
// a resource that does not return to its rest.
namespace raysynapse::gpu::test {

struct Recorded {
    static constexpr unsigned flights = 3;
    // A level of an image, or a whole buffer.
    struct Part {
        rhi::State state = rhi::State::read;
        bool written = false; // Holds content.
        std::string dirty{};  // The program that wrote it since the last order.
        bool kept = false;    // Holds content even if the list of this frame is abandoned.
        std::uint64_t filled = 0, lasts = 0; // Bytes from the start that hold content, and with an abandoned list. For pieces.
        // Whether the first bytes hold content.
        [[nodiscard]] bool holds(std::uint64_t end) const { return written || end <= filled; }
    };
    struct Item {
        std::vector<Part> parts{1};
        bool drawn = false;   // Draws may write it.
        bool zeroed = false;  // `zero` may fill it.
        bool copied = false;  // A copy may use it.
        bool stored = false;  // Programs may store into it.
        float alpha = 0;      // What draws find there first.
        unsigned depth = 1;   // Layers or slices.
        rhi::Format format = rhi::Format::none;
        unsigned samples = 1;
        rhi::Shape shape = rhi::Shape::flat;
        rhi::Extent size;
        bool alive = true; // Its owner has it.
        bool held = true;  // It takes memory: its owner has it, or a source that something keeps, as on Direct3D 12.
        long used = never;
        std::uint64_t bytes = 0;
        std::vector<std::byte> constants; // Of a block, or of a buffer that is bound like one.
        bool buffer = false;              // Not of a block.
        bool block = false;               // One, or a buffer that is bound like one.
        bool indirect = false;            // One that can hold the counts of a dispatch.
        bool numbers = false;             // One that draws can read numbers from.
        bool indices = false;             // One that can hold the triangles of a draw.
        bool corners = false;             // One that the first stage of a draw can read, also when the graphics card wrote it.
        bool patched = false;             // The constants of a block, some of them from the graphics card.
        std::vector<rhi::CopyRegion> ranges; // That went there since it is in `filled`, or since a frame copies into one that returns.
        bool fed = false;                 // One that the processor writes.
        long wrote = never;               // The last frame in which it did.
        enum { no, free, recorded, sent } back = no; // Of one that returns.
        long until = LONG_MAX;            // The last frame that can use it, once it was given up.
        long opened = never;              // The last frame that ordered this buffer.
        long cleared = never;             // The last frame that cleared it, until something uses it. A clear does not open it.
        [[nodiscard]] bool fresh(long frame) const { return used != frame || cleared == frame; }
        [[nodiscard]] std::span<Part> of(unsigned level) {
            return level == rhi::everyLevel ? std::span(parts) : std::span(parts).subspan(level, 1);
        }
        [[nodiscard]] bool rests() const { return std::ranges::all_of(parts, [](const Part& part) { return part.state == rhi::State::read; }); }
        [[nodiscard]] bool written() const { return std::ranges::all_of(parts, &Part::written); }
        void write(bool full) {
            for (auto& part : parts)
                part.written = full;
        }
        // Pieces go into a buffer. The rest of it can stay empty, but nothing between them.
        [[nodiscard]] bool fill(std::span<const rhi::Piece<Recorded>> pieces) {
            std::vector<std::pair<std::uint64_t, std::uint64_t>> spans;
            for (const auto& piece : pieces)
                if (piece.length())
                    spans.emplace_back(piece.at, piece.at + piece.length());
            for (const auto& piece : pieces)
                if (block && !piece.from) {
                    constants.resize(bytes);
                    rhi::turns(std::span(&piece, 1), std::max<std::uint64_t>(piece.pack.row, 4096), [&](auto some, std::uint64_t) {
                        some[0].put(std::span(constants).subspan(some[0].at, some[0].length()));
                    });
                }
            std::ranges::sort(spans);
            auto& part = parts[0];
            auto end = part.written ? bytes : part.filled;
            for (const auto& [from, to] : spans) {
                if (from > end)
                    return false;
                end = std::max(end, to);
            }
            part.filled = end, part.written |= end == bytes;
            return end != 0;
        }
        // The processor did, or a list that was submitted.
        void keep() {
            for (auto& part : parts) {
                part.kept = part.written, part.lasts = part.filled;
                if (part.state == rhi::State::arguments) // For the draws of that frame alone.
                    part = {};
            }
        }
    };
    static constexpr long never = -1000;
    struct World {
        std::map<int, Item> items; // The effect's own. What others own has a negative number and is not here.
        int made = 0;
        long frame = 0, idle = never; // Work up to this frame is over.
        std::string fault;            // Of a destructor, which cannot throw.
        std::map<std::string, rhi::Compiled> later{}; // Programs that compile in the background, by file. A test says what comes of them.
        bool recording = false;          // This frame has a command.
        std::vector<std::string> labels{}; // Of all scopes of all recorders, in their order.
        int reopened = 0; // Buffers that went on from `none` in the frame that had opened them. In one list Direct3D 12 takes that for a wrong state.
        std::uint64_t room = UINT64_MAX; // The largest request that there is memory for.
        std::uint64_t memory = UINT64_MAX; // What everything together can take.
        bool slow = false;               // The answer comes some frames later, as in a browser.
        long late = 1;                   // So many.
        [[nodiscard]] bool owes(long asked) const { return slow && frame < asked + late; }
        bool narrow = false;             // Programs can store into the smaller formats.
        void require(bool ok, const char* message) const {
            if (!ok || !fault.empty())
                throw std::logic_error(ok ? fault : message);
        }
        void use(Item& item) {
            require(item.until >= frame, "A frame uses what was given up before it");
            item.used = frame, recording = true;
        }
        [[nodiscard]] bool busy(long used) const { return used > idle && used + long(flights) > frame; }
        // The length of a piece for this buffer.
        std::uint64_t fits(const Item& take, const rhi::Piece<Recorded>& piece) const {
            const auto size = piece.length();
            require((piece.at | size) % 4 == 0 && size <= take.bytes && piece.at <= take.bytes - size, "A piece reaches past its buffer, or starts between two steps");
            require(piece.from || piece.pack.call ? piece.bytes.empty() && !(piece.from && piece.pack.call) : !piece.size, "A piece has bytes from two places");
            require(!piece.pack.call || (piece.at % piece.pack.row == 0 && size % piece.pack.row == 0), "A piece ends inside of a row");
            return size;
        }
    };
    struct Memory {
        std::shared_ptr<World> world;
        int id;
        Memory(std::shared_ptr<World> of, int number) : world(std::move(of)), id(number) {}
        Memory(const Memory&) = delete;
        Memory& operator=(const Memory&) = delete;
        ~Memory() { world->items.at(id).held = false; }
    };
    // An image or a buffer.
    struct Own {
        int id = 0;
        rhi::Extent size;
        std::shared_ptr<World> world;
        std::shared_ptr<const Memory> memory;
        Own() = default;
        Own(int number, rhi::Extent extent, std::shared_ptr<World> of)
            : id(number), size(extent), world(std::move(of)), memory(std::make_shared<Memory>(world, number)) {}
        Own(Own&& other) noexcept { swap(other); }
        Own& operator=(Own&& other) noexcept {
            Own(std::move(other)).swap(*this);
            return *this;
        }
        ~Own() {
            if (!world)
                return;
            auto& item = world->items.at(id);
            item.alive = false;
            if (world->busy(item.used))
                world->fault = "A resource went away while submitted work could use it";
        }

      private:
        void swap(Own& other) noexcept {
            std::swap(id, other.id), std::swap(size, other.size), world.swap(other.world), memory.swap(other.memory);
        }
    };
    struct Image : Own {
        using Own::Own;
    };
    struct Buffer : Own {
        using Own::Own;
    };
    struct Request {
        Buffer buffer; // Empty after a refusal.
        std::shared_ptr<World> world;
        long asked = 0;
        [[nodiscard]] rhi::Fit state() const {
            return world->owes(asked) ? rhi::Fit::later : buffer.id ? rhi::Fit::yes : rhi::Fit::no;
        }
    };
    struct Set {
        std::vector<Image> images;
        std::vector<Buffer> buffers;
        std::shared_ptr<World> world;
        long asked = never;
        const char* refused = nullptr;
        rhi::Fit state() const { return world->owes(asked) ? rhi::Fit::later : refused ? rhi::Fit::no : rhi::Fit::yes; }
        const char* missing() const { return refused; }
    };
    // One buffer for each frame in flight.
    struct Block {
        std::array<Buffer, flights> parts;
        int current = 0;      // The one that was written last.
        bool patched = false; // That one waits for the graphics card.
        long last = never;    // The frame that patched it.
    };
    struct Kernel {
        std::string file;
        std::vector<rhi::Slot> slots;
        unsigned constantBytes = 0;
        rhi::Format target = rhi::Format::none; // Of a program that draws.
        rhi::Format second = rhi::Format::none; // Likewise, when it has two.
        bool over = false;                      // Likewise.
        unsigned samples = 1;                   // Likewise.
        bool clears = false;                    // Likewise.
        bool keeps = false;                     // Likewise.
        bool through = false;                   // Likewise.
        bool corners = false;                   // Likewise.
        bool strip = false;                     // Likewise.
        bool later = false, needed = false;
        std::optional<unsigned> from{};         // Likewise.
        std::optional<rhi::CoverDesc> cover{}; // Of one that draws in a scene. Its slots and the samples of that are above.
    };
    // An array of these starts empty and is filled then. Given only its first elements, GCC 15.2 leaves the others without
    // their defaults, and freeing such a memory ends the program.
    struct Source {
        int id = 0;
        rhi::Shape shape = rhi::Shape::flat;
        rhi::Texel texel = rhi::Texel::filtered; // Integer for a stencil and exact for the depth beside it.
        unsigned samples = 1;
        unsigned level = rhi::everyLevel;
        std::uint64_t at = 0, bytes = ~0ull; // Of a buffer or a block.
        std::shared_ptr<const Memory> memory{}; // Null for one that an adapter lends.
        rhi::Format stored = rhi::Format::none; // Of an image that an adapter lends to programs that store into it.
        bool operator==(const Source&) const = default;
    };
    struct Lent {
        Source source;
        bool written = false;
    };
    struct Tables {
        struct Table {
            std::vector<rhi::Slot> slots;
            std::vector<int> bound;
            std::vector<Source> sources; // The same, with what a program sees of each.
            std::vector<std::byte> constants;
            long used = never;
        };
        mutable std::vector<Table> tables;
        unsigned width = 0, constantBytes = 0;
    };

    struct Target {
        int id = 0;
        rhi::Format format = rhi::Format::none;
        unsigned level = 0;
        int second = 0; // Another that an adapter lends, or a second own one.
        rhi::Format beside = rhi::Format::none;
        unsigned samples = 1; // Of one that an adapter lends.
    };
    struct Marks {
        std::vector<unsigned>* numbers; // Null where there is no stencil.
        void number(unsigned stencil) const {
            if (!numbers)
                throw std::logic_error("A depth without a stencil holds no numbers");
            numbers->push_back(stencil);
        }
    };
    struct SceneLayout {
        unsigned samples = 1;
        bool reversed = false;
    };
    struct Backdrop {
        rhi::BackdropDesc desc;
        unsigned samples = 0;
        int beside = 0;
    };
    // The open pass of a scene with this many samples.
    struct Scene {
        struct Draw {
            std::string program;
            bool over, reversed;
            int beside;
            // Of one with a table: what that binds, the constants of its blocks, and its corners.
            std::vector<int> reads{};
            std::vector<std::vector<std::byte>> blocks{};
            rhi::Vertices vertices{};
        };
        Recorded& gpu;
        unsigned samples = 1;
        std::vector<Draw> draws{};
        int depth = 0;       // What the pass tests, as a source of the owner.
        bool writes = false; // It writes that as well, so no draw can read it.
        void draw(const Backdrop& backdrop, bool reversed) {
            auto& card = *gpu.world;
            card.require(backdrop.samples == samples, "A backdrop was made for another scene");
            if (backdrop.beside) {
                auto& item = card.items.at(backdrop.beside);
                card.require(item.alive && item.written() && item.rests(), "A backdrop reads a picture that is not there");
                card.use(item);
            }
            draws.push_back({backdrop.desc.pixel, backdrop.desc.over, reversed, backdrop.beside});
        }
        void draw(const Kernel& kernel, const Tables& tables, unsigned index, rhi::Vertices vertices, bool reversed) {
            auto& card = *gpu.world;
            auto& table = tables.tables.at(index);
            card.require(kernel.cover && kernel.samples == samples, "A program draws in a scene that it was not made for");
            card.require(vertices.each && vertices.each % 3 == 0 && vertices.many, "A draw of nothing, or of a part of a triangle");
            card.require(gpu.state(kernel) == rhi::Compiled::ready, "A program runs before it is ready");
            card.require(table.slots == kernel.slots, "A draw used a table of another program");
            Draw next{kernel.file, kernel.over, reversed, 0, table.bound, {}, vertices};
            auto source = table.sources.begin();
            for (const auto& slot : kernel.slots) {
                if (!slot.resource())
                    continue;
                const auto& from = *source++;
                if (from.id < 0) { // Its owner orders it.
                    card.require(!writes || from.id != depth, "A draw reads the depth that its pass writes");
                    continue;
                }
                auto& item = card.items.at(from.id);
                card.require(item.alive, "A draw reads what is gone");
                for (const auto& part : item.of(from.level))
                    card.require(part.written && part.state == rhi::State::read && part.dirty.empty(), "A draw reads what nothing wrote or ordered before the pass");
                if (slot.block)
                    next.blocks.emplace_back(item.constants.begin() + std::ptrdiff_t(from.at),
                                             item.constants.begin() + std::ptrdiff_t(from.at + std::min<std::uint64_t>(from.bytes, item.constants.size() - from.at)));
                card.use(item);
            }
            table.used = card.frame;
            draws.push_back(std::move(next));
        }
    };

    struct Recorder {
        struct Work {
            std::string kernel;
            std::vector<int> reads, writes;
            std::vector<std::byte> constants; // Of the table, or of a block if that has none.
            rhi::Groups groups;
            rhi::Area area{};                // Of a draw.
            rhi::Vertices vertices{};        // Likewise.
            bool cleared = false;            // Likewise, with zeros around what it leaves.
            float alpha = 0;                 // Of those.
            unsigned from = rhi::everyLevel, level = 0; // Of the first image that it reads, and of its target.
            std::vector<unsigned> numbers{}; // Of marks.
            int counts = 0;                  // The buffer that says how many groups there are.
            struct Loaded {
                std::uint64_t at, size;
                std::vector<std::byte> bytes; // Of the processor. Otherwise `from` has them.
                int from;
                std::uint64_t start = 0; // Likewise, from here on.
                bool early = false;      // In a browser the queue brings them before the list, and also when that is given up.
            };
            std::vector<Loaded> pieces{}; // In their order.
            std::vector<rhi::CopyRegion> regions{}; // Of a copy of ranges.
            std::vector<rhi::Area> areas{};         // Of strokes, in their order.
            template<class Block>
            [[nodiscard]] Block block() const {
                Block copy;
                if (constants.size() != sizeof(copy))
                    throw std::logic_error("The constants have another size");
                std::memcpy(&copy, constants.data(), sizeof(copy));
                return copy;
            }
        };
        explicit Recorder(Recorded& gpu) : world(*gpu.world) {}
        std::vector<Work> work;
        std::vector<std::string> labels;
        std::vector<std::string> parts; // Of all scopes.
        bool inside = false; // Of a scope.
        bool disjoint = false; // The dispatches of one program write apart, or with atomics.
        bool apart = false;    // Those of all programs do.

        void copy(const Source& from, const Buffer& to, std::uint64_t bytes) {
            auto& give = world.items.at(from.id);
            auto& take = world.items.at(to.id);
            settled(give, 0);
            world.require(from.id != to.id && take.alive && take.buffer && !take.fed, "A copy goes into another buffer that the graphics card writes");
            world.require(bytes && bytes % 4 == 0 && from.at % 4 == 0 && bytes <= std::min(from.bytes, give.bytes - from.at) && bytes <= take.bytes,
                          "A copy reaches past its buffer, or starts between two steps");
            if (take.back != Item::no)
                world.require(std::exchange(take.back, Item::recorded) == Item::free, "A copy goes into a buffer that is on its way");
            else
                world.require(std::exchange(take.opened, world.frame) != world.frame && take.used != world.frame && take.rests(), "A copy into a buffer that the frame has used");
            take.parts[0].written = true;
            world.use(give), world.use(take);
            if (!give.constants.empty())
                take.constants.assign(give.constants.begin() + std::ptrdiff_t(from.at), give.constants.begin() + std::ptrdiff_t(from.at + bytes));
            work.push_back({.kernel = "copy", .reads = {from.id}, .writes = {to.id}});
        }
        void load(Recorded& gpu, const Buffer& to, std::span<const rhi::Piece<Recorded>> pieces) {
            auto& take = world.items.at(to.id);
            world.require(!inside, "Pieces inside a scope");
            world.require(take.alive && take.buffer && !take.fed && take.back == Item::no, "Pieces go into another buffer that the graphics card writes");
            world.require(take.fresh(world.frame) && std::exchange(take.opened, world.frame) != world.frame && take.rests(), "Pieces go into a buffer that the frame has used");
            if (gpu.unstaged && !--gpu.unstaged)
                throw std::runtime_error("Allocation failed");
            Work next{.kernel = "load", .writes = {to.id}};
            for (const auto& piece : pieces) {
                const auto size = world.fits(take, piece);
                if (piece.from) {
                    world.require(piece.from->id != to.id && piece.from->at % 4 == 0 && size <= piece.from->bytes, "A piece reads what its source does not have");
                    if (piece.from->id > 0) {
                        auto& give = world.items.at(piece.from->id);
                        settled(give, 0, piece.from->at + size);
                        world.require(piece.from->at + size <= give.bytes, "A piece reads what its source does not have");
                        world.use(give);
                    }
                    next.reads.push_back(piece.from->id);
                }
                next.pieces.push_back(loaded(piece));
            }
            rhi::queued(pieces, [&](const rhi::Piece<Recorded>& piece, bool late) { next.pieces[std::size_t(&piece - pieces.data())].early = !late; });
            world.require(take.fill(pieces), "Pieces leave a part of a buffer that nobody wrote");
            world.use(take), take.cleared = never;
            work.push_back(std::move(next));
        }
        void load(Recorded&, const Image& to, std::span<const rhi::Stroke> strokes) {
            auto& take = world.items.at(to.id);
            world.require(!inside, "Strokes inside a scope");
            world.require(take.alive && take.copied && take.shape == rhi::Shape::flat && take.written(), "Strokes go over a flat picture that was made to change");
            world.require(take.fresh(world.frame) && take.rests(), "Strokes go over a picture that the frame has used");
            if (strokes.empty())
                return;
            Work next{.kernel = "strokes", .writes = {to.id}};
            for (const auto& [where, texels, texel, pitch] : strokes) {
                const rhi::Stroke stroke{where, texels, texel, pitch};
                world.require(where.width && where.height && where.left < take.size.width && where.top < take.size.height &&
                                  where.width <= take.size.width - where.left && where.height <= take.size.height - where.top, "A stroke reaches past its picture");
                world.require(texel == rhi::texelBytes(take.format) && rhi::blockEdge(take.format) == 1 && stroke.step() >= stroke.row() &&
                                  texels.size() >= stroke.step() * (where.height - 1) + stroke.row(), "A stroke has other texels, or too few");
                next.areas.push_back(where);
            }
            // As an adapter whose memory the processor fills first.
            std::vector<std::byte> room(std::size_t(rhi::gathered(strokes)));
            rhi::gather(strokes, room, [&](const rhi::Stroke& stroke, std::uint64_t at, bool) {
                for (unsigned y = 0; y < stroke.where.height; ++y) {
                    const auto row = std::span(room).subspan(std::size_t(at + y * rhi::Copy::row(stroke.where.width, stroke.texel)), std::size_t(stroke.row()));
                    next.constants.insert(next.constants.end(), row.begin(), row.end());
                }
            });
            world.use(take), take.cleared = never;
            work.push_back(std::move(next));
        }
        void copy(const Source& from, const Lent& to, std::span<const rhi::CopyRegion> regions) {
            auto& give = world.items.at(from.id);
            std::uint64_t end = 0;
            for (const auto& region : regions)
                end = std::max(end, from.at + region.source + region.bytes);
            settled(give, 0, end);
            const auto loan = loans.find(to.source.id);
            world.require(loan != loans.end() && loan->second.written && loan->second.state == rhi::State::write && dirty[to.source.id].empty(),
                          "A copy goes into what the effect did not borrow, or before the writes there are over");
            for (const auto& region : regions) {
                world.require(region.fits(std::min(from.bytes, give.bytes - from.at), to.source.bytes), "A range reaches past its buffer, or starts between two steps");
                for (const auto& other : regions)
                    world.require(&other == &region || region.destination + region.bytes <= other.destination || other.destination + other.bytes <= region.destination,
                                  "Two ranges meet in a lent buffer");
            }
            dirty[to.source.id] = "copy";
            world.use(give);
            work.push_back({.kernel = "copy", .reads = {from.id}, .writes = {to.source.id}, .regions{regions.begin(), regions.end()}});
        }
        void copy(const Source& from, const Buffer& to, std::span<const rhi::CopyRegion> regions) {
            auto& give = world.items.at(from.id);
            auto& take = world.items.at(to.id);
            std::uint64_t end = 0;
            for (const auto& region : regions)
                end = std::max(end, from.at + region.source + region.bytes);
            settled(give, 0, end);
            world.require(from.id != to.id && take.alive, "A copy goes into another buffer that the graphics card writes");
            if (take.back == Item::no)
                world.require(take.parts[0].state == rhi::State::filled, "Ranges go into a buffer that does not wait for them");
            else if (std::exchange(take.back, Item::recorded) == Item::free)
                take.ranges.clear();
            else
                world.require(take.back == Item::recorded && take.used == world.frame && !take.ranges.empty(), "A copy goes into a buffer that is on its way");
            for (const auto& region : regions) {
                world.require(region.fits(std::min(from.bytes, give.bytes - from.at), take.bytes), "A range reaches past its buffer, or starts between two steps");
                for (const auto& other : take.ranges)
                    world.require(region.destination + region.bytes <= other.destination || other.destination + other.bytes <= region.destination,
                                  "Two ranges meet in a buffer");
                take.ranges.push_back(region);
                if (give.constants.empty())
                    continue;
                take.constants.resize(std::max<std::size_t>(take.constants.size(), std::size_t(region.destination + region.bytes)));
                std::ranges::copy(std::span(give.constants).subspan(std::size_t(from.at + region.source), std::size_t(region.bytes)),
                                  take.constants.begin() + std::ptrdiff_t(region.destination));
            }
            take.parts[0].written = true;
            world.use(give), world.use(take);
            work.push_back({.kernel = "copy", .reads = {from.id}, .writes = {to.id}, .regions{regions.begin(), regions.end()}});
        }
        // What a function writes, in the parts that one with little memory asks for.
        [[nodiscard]] static Work::Loaded loaded(const rhi::Piece<Recorded>& piece) {
            typename Work::Loaded made{piece.at, piece.length(), {piece.bytes.begin(), piece.bytes.end()}, piece.from ? piece.from->id : 0,
                                              piece.from ? piece.from->at : 0};
            if (piece.pack.call)
                rhi::turns(std::span(&piece, 1), std::max<std::uint64_t>(piece.pack.row, 4096), [&](auto part, std::uint64_t bytes) {
                    made.bytes.resize(made.bytes.size() + bytes);
                    part[0].put(std::span(made.bytes).last(bytes));
                });
            return made;
        }
        void begin(const char* name) {
            world.require(!inside, "A scope opened inside another");
            labels.emplace_back(name), world.labels.emplace_back(name), inside = world.recording = true;
        }
        void part(const char* name) {
            world.require(inside && !drawing(), "A part outside of a scope");
            parts.emplace_back(name);
        }
        void patch(Block& block, std::uint64_t at, const Lent& from, std::uint64_t offset, std::uint64_t bytes) {
            auto& item = world.items.at(block.current);
            world.require(!inside, "A copy inside a scope");
            world.require(std::exchange(block.patched, false), "The graphics card writes constants that nothing kept for it");
            world.require(std::exchange(block.last, world.frame) != world.frame, "The graphics card writes a block twice in one frame");
            world.require(from.source.id < 0 && bytes && (at | offset | bytes) % 4 == 0 && at + bytes <= item.constants.size(),
                          "The graphics card writes outside of a block");
            item.write(true), item.patched = world.recording = true;
            work.push_back({.kernel = "patch", .reads = {from.source.id}, .writes = {block.current}});
        }
        void zero(const Own& own) {
            auto& item = world.items.at(own.id);
            world.require(!inside, "A clear inside a scope");
            world.require(item.alive && item.zeroed && item.rests(), "A clear of what was not made for it");
            world.use(item), item.write(true), item.cleared = world.frame;
            work.push_back({.kernel = "zero", .writes = {own.id}});
        }
        void copy(const Image& from, const Image& to, const rhi::Copy& box) {
            auto &in = world.items.at(from.id), &out = world.items.at(to.id);
            world.require(from.id != to.id && in.copied && in.format == out.format, "A copy between images that do not fit");
            covers(in, box.from, box, 0);
            settled(in, 0);
            into(out, box);
            world.use(in);
            work.push_back({.kernel = "copy", .reads = {from.id}, .writes = {to.id}});
        }
        void copy(const Source& from, const Image& to, const rhi::Copy& box) {
            auto &in = world.items.at(from.id), &out = world.items.at(to.id);
            const auto bytes = rhi::Copy::row(box.size.width, box.texel) * box.size.height * box.depth;
            world.require(from.at % 512 == 0 && box.texel && box.texel == rhi::texelBytes(out.format), "Rows of another kind, or between two steps");
            world.require(from.at + bytes <= (in.constants.empty() ? in.bytes : in.constants.size()) && bytes <= from.bytes, "A copy reads past its buffer");
            world.require(out.shape != rhi::Shape::layers, "Rows go into a flat image or a volume");
            settled(in, 0);
            into(out, box);
            world.use(in), in.cleared = never;
            work.push_back({.kernel = "fill", .reads = {from.id}, .writes = {to.id}});
        }
        void end() {
            world.require(inside && !drawing(), "A scope ended twice, or around draws that did not end");
            inside = false;
        }
        void order(std::span<const rhi::Change<Recorded>> changes) {
            for (std::size_t i = 0; i < changes.size(); ++i) {
                const auto& change = changes[i];
                for (std::size_t j = 0; j < i; ++j) {
                    const auto& earlier = changes[j];
                    const bool opened = j + 1 == i && change.buffer && earlier.from == rhi::State::read && earlier.to == rhi::State::read;
                    world.require(earlier.image != change.image || earlier.buffer != change.buffer || earlier.lent != change.lent || opened ||
                                      (change.image && change.level != earlier.level && change.level != rhi::everyLevel && earlier.level != rhi::everyLevel),
                                  "One call changes a resource twice");
                }
                world.require(bool(change.image) + bool(change.buffer) + bool(change.lent) == 1, "A change names one resource");
                if (change.lent) {
                    const auto loan = loans.find(change.lent->source.id);
                    world.require(loan != loans.end() && change.lent->written && loan->second.state == change.from &&
                                      (change.to == rhi::State::read || change.to == rhi::State::write), "A change of a lent resource starts from another state");
                    loan->second.state = change.to;
                    dirty[change.lent->source.id].clear();
                    continue;
                }
                auto& item = world.items.at(change.image ? change.image->id : change.buffer->id);
                world.require(change.level == rhi::everyLevel || (change.image && change.level < item.parts.size()), "A change of a level that is not there");
                world.require(item.alive && change.to != rhi::State::none, "A change leads nowhere");
                world.require(!item.fed && item.back == Item::no, "Nothing orders what the processor writes or reads");
                world.require((change.to != rhi::State::arguments && change.to != rhi::State::both) || item.indirect || (item.indices && change.to == rhi::State::arguments),
                              "Only a buffer that was made for it holds counts");
                world.require(change.to != rhi::State::filled || item.buffer, "Only a buffer takes ranges");
                const bool opens = change.from == rhi::State::read && change.to == rhi::State::read;
                if (item.buffer && opens)
                    world.require(item.opened != world.frame && item.fresh(world.frame), "A frame opens a buffer once, before it uses it");
                else if (item.buffer)
                    world.require(item.opened == world.frame || (change.from == rhi::State::none && item.fresh(world.frame)),
                                  "A frame writes on in a buffer that it did not open");
                world.reopened += item.buffer && item.opened == world.frame && change.from == rhi::State::none;
                item.opened = world.frame, item.ranges.clear();
                for (auto& part : item.of(change.level)) {
                    world.require((change.from == rhi::State::none ? rhi::State::read : change.from) == part.state, "A change starts from another state");
                    const bool stays = change.from != rhi::State::none;
                    part = {change.to, stays && part.written, {}, part.kept, stays ? part.filled : 0, part.lasts};
                }
            }
        }
        void borrow(std::span<const Lent* const> list) {
            for (const auto* lent : list) {
                world.require(lent->source.id < 0 && loans.emplace(lent->source.id, Loan{lent->written}).second, "A resource was lent twice");
                dirty[lent->source.id].clear();
            }
        }
        void again(const Lent& lent) {
            world.require(loans.contains(lent.source.id) && lent.written, "Nothing to order");
            dirty[lent.source.id].clear();
        }
        void give(std::span<const Lent* const> list) {
            for (const auto* lent : list) {
                const auto loan = loans.find(lent->source.id);
                world.require(loan != loans.end(), "A resource was returned twice");
                world.require(!lent->written || loan->second.state == rhi::State::write, "A resource was returned in another state");
                loans.erase(loan);
            }
        }
        void dispatch(const Kernel& kernel, const Tables& tables, unsigned index, rhi::Groups groups) {
            world.require(groups.x && groups.y && groups.z, "A dispatch without groups");
            world.require(kernel.target == rhi::Format::none, "A program that draws was dispatched");
            step(kernel, tables, index).groups = groups;
        }
        void dispatch(const Kernel& kernel, const Tables& tables, unsigned index, const Source& counts, std::uint64_t offset) {
            auto& item = world.items.at(counts.id);
            world.require(kernel.target == rhi::Format::none, "A program that draws was dispatched");
            const auto state = item.parts[0].state;
            world.require(state == rhi::State::both || !std::ranges::contains(tables.tables.at(index).bound, counts.id), "A dispatch binds the buffer that counts its groups");
            world.require(item.alive && item.indirect && (item.fed || state == rhi::State::arguments || state == rhi::State::both), "A dispatch counts its groups in a buffer without that state");
            world.require(item.parts[0].written && offset % 4 == 0 && offset + 12 <= std::min(counts.bytes, item.bytes - counts.at), "A dispatch reads counts that are not there");
            world.use(item);
            step(kernel, tables, index).counts = counts.id;
        }
        void draw(const Kernel& kernel, const Tables& tables, unsigned index, const Target& target, const rhi::Area& area) {
            world.require(!drawing(), "A draw with a target of its own while another is open");
            world.require(target.id < 0 || !(kernel.over || kernel.keeps), "A draw blends over content that it replaces");
            draws(kernel, tables, index, target, area).cleared = kernel.clears;
            replace(target, {area.left + area.width, area.top + area.height});
        }
        // Several draws into one target, or into two. An own one starts with zeros, so they may blend.
        void open(const Target& target, rhi::Extent size) {
            world.require(inside && !drawing() && target.id, "Draws need a scope, and one target at a time");
            world.require(size.width && size.height, "An empty target");
            replace(target, size);
            canvas = target, reach = size;
            work.push_back({.kernel = "open", .writes = {target.id}, .area = {0, 0, size.width, size.height}, .cleared = target.id > 0,
                            .alpha = target.id > 0 ? world.items.at(target.id).alpha : 0});
            if (target.second > 0)
                work.back().writes.push_back(target.second);
        }
        void draw(const Kernel& kernel, const Tables& tables, unsigned index, rhi::Vertices vertices, const rhi::Area& part) {
            world.require(canvas.has_value() && !marking, "A draw without an open target");
            world.require(!kernel.clears, "Zeros would replace what the draws before it left");
            world.require(!kernel.through || (canvas->second > 0 && world.items.at(canvas->id).alpha == 1), "Nothing is behind the first light, so its target starts clear");
            world.require(vertices.each >= 3 && (kernel.strip || vertices.each % 3 == 0) && vertices.many, "A draw of nothing, or of a part of a triangle");
            world.require(part.left < reach.width && part.width <= reach.width - part.left && part.top < reach.height &&
                              part.height <= reach.height - part.top, "A draw reaches past its target");
            auto& next = draws(kernel, tables, index, *canvas, part);
            next.vertices = vertices;
            const auto word = [&](unsigned at) { return std::ranges::all_of(std::span(next.constants).subspan(at * 4, 4), [](std::byte part) { return part == std::byte{}; }); };
            world.require(kernel.from ? word(*kernel.from) : !vertices.first, "A program counts from the first small thing twice, or not at all");
        }
        void close(const Target& target) {
            world.require(canvas && !marking && canvas->id == target.id && canvas->level == target.level && canvas->second == target.second, "Draws ended twice, or in another target");
            canvas.reset();
        }
        // A pass of the scene, which its adapter records.
        void scene(const Image& image, rhi::Extent size) {
            world.require(!inside, "The scene draws inside a scope");
            replace(image.id, size, world.items.at(image.id).samples, 0);
        }
        Marks mark(const Image& image, rhi::Extent size) {
            auto& item = world.items.at(image.id);
            world.require(inside && !drawing() && rhi::deep(item.format), "Marks need a scope and a depth image");
            replace(image.id, size, item.samples, 0);
            marking = image.id;
            work.push_back({.kernel = "mark", .writes = {image.id}, .area = {0, 0, size.width, size.height}});
            return {item.format == rhi::Format::depthStencil ? &work.back().numbers : nullptr};
        }
        void marked(const Image& image) { world.require(std::exchange(marking, 0) == image.id, "Marks ended twice"); }
        // After the effect: everything rests again, but for the counts of draws that the scene records later.
        void done() const {
            world.require(!inside && loans.empty(), "An effect left a scope or a loan open");
            for (const auto& [id, item] : world.items)
                world.require(!item.alive || item.rests() || item.parts[0].state == rhi::State::arguments, "An effect left a resource in another state");
        }

      private:
        // What a copy uses rests, holds something and is not written by the work before it.
        void settled(Item& item, unsigned level, std::uint64_t end = ~0ull) const {
            auto& part = item.parts.at(level);
            world.require(!drawing() && item.alive && part.state == rhi::State::read && part.dirty.empty(), "A copy of what does not rest");
            world.require(part.holds(end), "A copy uses what nothing wrote");
        }
        void covers(const Item& item, const rhi::Copy::Place& at, const rhi::Copy& box, unsigned level) const {
            world.require(level < item.parts.size() && box.size.width && box.size.height && box.depth, "An empty copy, or a level that is not there");
            const auto half = [&](unsigned size) { return std::max(1u, size >> level); };
            const auto depth = item.shape == rhi::Shape::volume ? half(item.depth) : item.depth;
            const auto fits = [](unsigned first, unsigned count, unsigned room) { return first <= room && count <= room - first; };
            world.require(fits(at.x, box.size.width, half(item.size.width)) && fits(at.y, box.size.height, half(item.size.height)) &&
                              fits(at.z, box.depth, depth), "A copy reaches past its image");
        }
        void into(Item& item, const rhi::Copy& box) {
            world.require(item.copied, "A copy between images that do not fit");
            covers(item, box.to, box, box.level);
            settled(item, box.level);
            world.use(item);
        }
        [[nodiscard]] bool drawing() const { return marking || canvas; }
        Work& draws(const Kernel& kernel, const Tables& tables, unsigned index, const Target& target, const rhi::Area& area) {
            world.require((kernel.target != rhi::Format::none || kernel.second != rhi::Format::none) && kernel.target == target.format &&
                              kernel.second == target.beside, "A program draws into another format");
            world.require(kernel.samples == target.samples, "A program draws into another number of samples");
            world.require(area.width && area.height, "An empty draw");
            const auto opened = std::exchange(canvas, std::nullopt);
            auto& next = step(kernel, tables, index);
            canvas = opened;
            const auto& table = tables.tables[index];
            for (std::size_t i = 0; i < table.bound.size(); ++i) {
                const auto id = table.bound[i];
                world.require(id != target.id || (table.sources[i].level != rhi::everyLevel && table.sources[i].level != target.level),
                              "A draw reads its own target");
                if (const auto own = world.items.find(id); kernel.corners && own != world.items.end()) {
                    const auto& item = own->second;
                    world.require(item.corners || !(item.patched || (item.buffer && !item.fed)), "Corners come from a buffer that was not made for them");
                }
            }
            next.area = area, next.level = target.level;
            next.writes.push_back(target.id);
            if (target.second) {
                world.require(!std::ranges::contains(next.reads, target.second), "A draw needs its second target for itself");
                next.writes.push_back(target.second);
            }
            return next;
        }
        void replace(const Target& target, rhi::Extent size) {
            if (target.second < 0) {
                const auto loan = loans.find(target.second);
                world.require(loan != loans.end() && loan->second.written, "A draw needs its second target for itself");
            }
            if (target.id <= 0) // Lent, or none.
                return;
            world.require(world.items.at(target.id).samples == 1, "Only the scene draws several samples of an effect's own image");
            replace(target.id, size, 1, target.level);
            if (target.second > 0)
                replace(target.second, size, 1, 0);
        }
        void replace(int id, rhi::Extent size, unsigned samples, unsigned level) {
            auto& item = world.items.at(id);
            world.require(item.alive && item.drawn && item.samples == samples, "A draw needs a living image that was made for draws");
            world.require(item.rests(), "A draw starts from another state");
            world.require(size.width <= std::max(1u, item.size.width >> level) && size.height <= std::max(1u, item.size.height >> level),
                          "A draw reaches past its target");
            item.parts.at(level).written = true, world.use(item);
        }
        Work& step(const Kernel& kernel, const Tables& tables, unsigned index) {
            auto& table = tables.tables.at(index);
            world.require(inside && !drawing(), "A program outside a scope, or inside draws");
            world.require(!kernel.cover, "A program of the scene outside of its pass");
            world.require(!kernel.later || kernel.needed || world.later.at(kernel.file) == rhi::Compiled::ready, "A program runs before it is ready");
            world.require(table.slots == kernel.slots, "A dispatch used a table of another kernel");
            world.require(table.constants.size() == kernel.constantBytes, "A dispatch without its constants");
            Work next{.kernel = kernel.file, .constants = table.constants};
            const auto first = std::ranges::find_if(kernel.slots, [](const rhi::Slot& slot) { return slot.resource() && !slot.block; });
            if (first != kernel.slots.end())
                next.from = table.sources[rhi::resources({kernel.slots.begin(), first})].level;
            auto id = table.bound.begin();
            auto source = table.sources.begin();
            for (const auto& slot : kernel.slots) {
                if (!slot.resource())
                    continue;
                using enum rhi::BindingAccess;
                const bool reads = slot.block || slot.access == sample || slot.access == storageRead || slot.access == storageReadWrite;
                const bool writes = !slot.block && slot.access != sample && slot.access != storageRead;
                if (reads)
                    next.reads.push_back(*id);
                if (writes)
                    next.writes.push_back(*id);
                if (slot.block && *id > 0 && !kernel.constantBytes) {
                    const auto held = std::span(world.items.at(*id).constants);
                    world.require(!source->at || source->at < held.size(), "A program reads constants that nobody wrote");
                    const auto seen = held.subspan(source->at).first(std::min<std::uint64_t>(source->bytes, held.size() - source->at));
                    next.constants.assign(seen.begin(), seen.end());
                }
                use(*id++, *source++, reads, writes, kernel.file);
            }
            table.used = world.frame;
            work.push_back(std::move(next));
            return work.back();
        }
        void ordered(std::string& writer, bool writes, const std::string& program) const {
            world.require(writer.empty() || apart || (disjoint && writer == program), "A dispatch does not wait for the writes before it");
            if (writes)
                writer = program;
        }
        void use(int id, const Source& source, bool reads, bool writes, const std::string& program) {
            const auto level = source.level;
            if (id < 0) { // Another part of the renderer orders what it only lends for reading.
                const auto loan = loans.find(id);
                world.require(!writes || (loan != loans.end() && loan->second.written), "An effect wrote what it did not borrow");
                world.require(loan == loans.end() || !loan->second.written ||
                                  loan->second.state == (writes ? rhi::State::write : rhi::State::read),
                              "A lent resource is in the wrong state");
                ordered(dirty[id], writes, program);
                return;
            }
            auto& item = world.items.at(id);
            world.require(item.alive, "A dispatch uses a resource that is gone");
            world.require(!writes || !item.drawn || item.stored, "A program stores into an image that was made for draws");
            world.require(!writes || level != rhi::everyLevel || item.parts.size() == 1, "A program stores into several levels at once");
            for (auto& part : item.of(level)) {
                world.require(part.state == (writes ? rhi::State::write : rhi::State::read) || (!writes && part.state == rhi::State::both), "A resource is in the wrong state");
                world.require(!reads || part.written || (source.bytes != ~0ull && part.holds(source.at + source.bytes)), "A dispatch reads what nothing wrote");
                ordered(part.dirty, writes, program);
                part.written |= writes;
            }
            world.use(item), item.cleared = never;
        }
        World& world;
        int marking = 0;              // The image of the open marks.
        std::optional<Target> canvas; // Of several draws, while it is open.
        rhi::Extent reach;            // Likewise.
        struct Loan {
            bool written;
            rhi::State state = rhi::State::write; // Of one that is written.
        };
        std::map<int, Loan> loans;
        std::map<int, std::string> dirty;
    };

    Kernel kernel(const rhi::KernelDesc& desc) {
        other();
        ++kernels;
        bool depth = false, compare = false;
        for (const auto& slot : desc.slots) {
            depth |= slot.texel == rhi::Texel::depth, compare |= slot.compare;
            world->require(!(slot.compare || slot.repeats || slot.filter) || slot.access == rhi::BindingAccess::sampler, "Only a sampler compares, repeats or filters");
            world->require(!(slot.compare && slot.repeats), "A sampler that compares ends at the edge");
            world->require(!(slot.compare && slot.filter), "A sampler that compares blends as it does everywhere");
            world->require(!slot.across || slot.repeats, "Only a sampler that repeats does so across");
            world->require(slot.shape != rhi::Shape::cube || slot.access == rhi::BindingAccess::sample, "A program stores into one level of a cube");
        }
        world->require(depth == compare, "A depth and the sampler that compares it belong together");
        world->require(desc.later || !(desc.apart || desc.behind), "A program that nobody waits for has to say so");
        if (desc.later)
            world->later.try_emplace(desc.file, rhi::Compiled::coming);
        return {.file = desc.file, .slots{desc.slots.begin(), desc.slots.end()}, .constantBytes = desc.constantBytes, .later = desc.later};
    }
    rhi::Compiled state(const Kernel& kernel) const { return kernel.later ? world->later.at(kernel.file) : rhi::Compiled::ready; }
    std::string fault(const Kernel& kernel) const { return state(kernel) == rhi::Compiled::refused ? "The driver refused " + kernel.file : std::string(); }
    Kernel screen(const rhi::ScreenDesc& desc) {
        const auto shown = desc.target == rhi::Format::none ? desc.second : desc.target;
        world->require(shown != rhi::Format::none && !rhi::deep(desc.target), "A program draws into a colour");
        world->require(desc.blend != rhi::Blend::add && desc.blend != rhi::Blend::fade, "A program blends as only draws in the scene do");
        for (const auto& slot : desc.slots)
            world->require(slot.access != rhi::BindingAccess::store, "A program that draws stores nothing beside its target");
        auto made = kernel({.file = desc.pixel, .entry = desc.pixelEntry, .label = desc.label, .slots = desc.slots,
                            .constantBytes = desc.constantBytes, .later = desc.later, .behind = desc.behind});
        world->require(!(desc.needed && desc.behind), "A picture waits for a program that comes after it");
        made.needed = desc.needed;
        made.target = desc.target, made.second = desc.second, made.over = desc.blend != rhi::Blend::none;
        made.samples = desc.samples, made.clears = desc.clears, made.corners = desc.corners, made.keeps = desc.keeps, made.strip = desc.strip, made.from = desc.from;
        world->require(!desc.from || 4 * *desc.from + 4 <= desc.constantBytes, "The number of the first small thing has no word");
        world->require(desc.samples == 1 || made.over, "Only a target that an adapter lends has several samples");
        world->require(!made.clears || !(made.over || made.keeps), "Zeros would replace the content that a program blends over");
        made.through = desc.blend == rhi::Blend::through;
        world->require(!(made.keeps && made.over), "A blend keeps what is there by itself");
        world->require(made.through ? made.second != rhi::Format::none && desc.samples == 1 : made.second == rhi::Format::none || !(made.over || made.keeps),
                       "A program with two targets replaces both, or adds up in the second one");
        return made;
    }
    Image image(const rhi::ImageDesc& desc) {
        if (refuseImage && !--refuseImage)
            throw std::runtime_error("Allocation failed");
        const bool marks = rhi::deep(desc.format);
        world->require(marks || desc.samples == 1 || (desc.drawn && desc.levels == 1), "Only an image that the scene draws has several samples");
        const bool flat = desc.shape == rhi::Shape::flat;
        world->require(desc.depth && (flat ? desc.depth == 1 : !marks && !desc.drawn && !desc.either), "Only an image that programs store into has layers or slices");
        world->require(desc.shape != rhi::Shape::cube || (desc.depth == 6 && desc.size.width == desc.size.height), "A cube has six equal sides");
        world->require(!(desc.zeroed || desc.copied) || !(marks || desc.drawn), "Only an image that programs store into starts as zeros or is copied");
        world->require(!desc.either || !(marks || desc.drawn || !desc.stored || desc.samples > 1), "Only an image that programs store into can be for draws as well");
        const bool small = desc.format == rhi::Format::r8 || desc.format == rhi::Format::r16f;
        world->require(marks || desc.drawn || (desc.stored ? desc.format != rhi::Format::rg8 && (world->narrow || !small) : desc.copied), "Nothing can write such an image");
        const bool volume = desc.shape == rhi::Shape::volume;
        world->require(desc.levels && desc.levels <= unsigned(std::bit_width(std::max({desc.size.width, desc.size.height, volume ? desc.depth : 1}))) &&
                           (desc.levels == 1 || !marks), "An image cannot have that many levels");
        Image made(make(bytesOf(desc)), desc.size, world);
        auto& item = world->items.at(made.id);
        world->require(!desc.alpha || ((desc.drawn || desc.either) && !marks), "Only draws find something in a new image");
        item.parts.resize(desc.levels), item.alpha = desc.alpha;
        item.format = desc.format, item.samples = desc.samples, item.drawn = desc.drawn || desc.either || marks, item.zeroed = desc.zeroed, item.copied = desc.copied, item.stored = desc.stored && !(desc.drawn || marks), item.depth = desc.depth, item.shape = desc.shape, item.size = desc.size;
        return made;
    }
    static std::uint64_t bytesOf(const rhi::ImageDesc& desc) {
        std::uint64_t texels = 0;
        for (unsigned level = 0; level < desc.levels; ++level)
            texels += std::uint64_t(std::max(1u, desc.size.width >> level)) * std::max(1u, desc.size.height >> level) *
                      (desc.shape == rhi::Shape::volume ? std::max(1u, desc.depth >> level) : desc.depth);
        return texels * texelBytes(desc.format, desc.samples) * desc.samples;
    }
    // As an adapter without the smaller formats.
    static unsigned texelBytes(rhi::Format format, unsigned) {
        return format == rhi::Format::depthStencil || format == rhi::Format::rg16fStored ? 8 : rhi::texelBytes(format);
    }
    Target target(const Image& image, unsigned level = 0) const { return target(image, level, Target()); }
    Target target(const Image& image, unsigned level, const Target& second) const {
        world->require(level < world->items.at(image.id).parts.size() && second.id <= 0,
                       "A target names a level that is not there, or two own images");
        return {image.id, world->items.at(image.id).format, level, second.id, second.format};
    }
    Target target(const Image& image, const Image& other) const {
        const auto &one = world->items.at(image.id), &two = world->items.at(other.id);
        world->require(image.id != other.id && one.size.width == two.size.width && one.size.height == two.size.height && one.parts.size() == 1 &&
                           two.parts.size() == 1 && !two.alpha, "Two own targets have one size and one level, and zeros fill the second one");
        return {image.id, one.format, 0, other.id, two.format};
    }
    Image picture(const rhi::ImageDesc& desc, std::span<const std::span<const std::byte>> texels) {
        if (refuse && !--refuse)
            throw std::runtime_error("Allocation failed");
        world->require((desc.shape == rhi::Shape::flat && desc.depth == 1) || (desc.shape == rhi::Shape::layers && desc.depth > 1),
                       "A picture is flat or has several layers");
        std::uint64_t bytes = 0;
        for (unsigned level = 0; level < desc.levels; ++level)
            bytes += rhi::rows(desc.format, desc.size, level).all();
        world->require(bytes && !texels.empty() && texels.size() <= desc.depth &&
                           std::ranges::all_of(texels, [&](auto layer) { return layer.size() == bytes; }), "An image has fewer bytes than its size and format require");
        Image made(make(bytes * desc.depth), desc.size, world);
        auto& item = world->items.at(made.id);
        item.parts.resize(desc.levels), item.write(true), item.keep();
        item.format = desc.format, item.copied = desc.copied, item.depth = desc.depth, item.shape = desc.shape, item.size = desc.size;
        for (const auto& layer : texels)
            item.constants.insert(item.constants.end(), layer.begin(), layer.end());
        return made;
    }
    Backdrop backdrop(const SceneLayout& scene, const rhi::BackdropDesc& desc, const Image* beside) {
        ++kernels;
        return {desc, scene.samples, beside ? beside->id : 0};
    }
    Kernel cover(const SceneLayout& scene, const rhi::CoverDesc& desc) {
        using enum rhi::Blend;
        for (const auto& slot : desc.slots) {
            world->require(slot.resource() || slot.access == rhi::BindingAccess::sampler, "A draw in the scene takes its constants from a block");
            world->require(slot.block || slot.access == rhi::BindingAccess::sample || slot.access == rhi::BindingAccess::storageRead ||
                               slot.access == rhi::BindingAccess::sampler, "A program that draws stores nothing beside its target");
        }
        world->require(desc.blend == none || desc.blend == add || desc.blend == fade, "A draw in the scene replaces, adds or fades");
        world->require(desc.moves || desc.blend != none, "A draw that replaces what is there says how it moves");
        auto made = kernel({.file = desc.pixel, .entry = desc.pixelEntry, .label = desc.label, .slots = desc.slots, .later = desc.later,
                            .apart = desc.apart});
        made.cover = desc, made.samples = scene.samples, made.over = desc.blend != none;
        return made;
    }
    // Graphics cards do not all clear a new buffer, so it holds nothing yet.
    Buffer buffer(const rhi::BufferDesc& desc) {
        if ((refuse && !--refuse) || (!roomFor(desc.bytes) && !world->slow))
            throw std::runtime_error("Allocation failed");
        Buffer made(make(desc.bytes), {}, world);
        auto& item = world->items.at(made.id);
        item.buffer = true, item.zeroed = desc.zeroed, item.indirect = desc.indirect, item.numbers = desc.numbers, item.indices = desc.indices, item.corners = desc.corners;
        item.block = desc.constants;
        world->require(!desc.constants || !desc.written, "Constants that the processor writes every frame belong into a block");
        world->require(!desc.written || !desc.zeroed, "The processor writes the zeros of its own buffers");
        world->require(!desc.returned || !(desc.written || desc.zeroed || desc.indirect || desc.numbers || desc.indices || desc.corners || desc.constants), "A buffer that returns is for that alone");
        world->require(!desc.indices || !(desc.indirect || desc.numbers || desc.written), "What holds triangles for a draw holds nothing else");
        if (desc.returned)
            item.back = Item::free;
        if (item.fed = desc.written; desc.written) // What it writes last counts, so `next` looks whether it did.
            item.constants.resize(desc.bytes), item.write(true), item.keep();
        return made;
    }
    Request request(const rhi::BufferDesc& desc) {
        ++requests;
        return {desc.bytes <= world->room && roomFor(desc.bytes) ? buffer(desc) : Buffer(), world, world->frame};
    }
    Set request(std::span<const rhi::ImageDesc> images, std::span<const rhi::BufferDesc> buffers) {
        ++requests;
        Set made{.world = world, .asked = world->frame};
        std::uint64_t all = 0;
        const auto add = [&](std::uint64_t bytes, const char* label) {
            if (all += bytes; !made.refused && (all > world->room || !roomFor(all)))
                made.refused = label;
        };
        for (const auto& desc : images)
            add(bytesOf(desc), desc.label);
        for (const auto& desc : buffers)
            add(desc.bytes, desc.label);
        if (made.refused && !world->slow) // A slow one does not know that yet.
            return made;
        for (const auto& desc : images)
            made.images.push_back(image(desc));
        for (const auto& desc : buffers)
            made.buffers.push_back(buffer(desc));
        return made;
    }
    void write(Buffer& buffer, std::uint64_t at, std::span<const std::byte> bytes) {
        auto& item = world->items.at(buffer.id);
        world->require(item.alive && item.fed, "The processor writes into a buffer that is not made for it");
        world->require(at % 4 == 0 && bytes.size() % 4 == 0 && at + bytes.size() <= item.bytes, "The processor writes past its buffer, or between two steps");
        std::ranges::copy(bytes, item.constants.begin() + std::ptrdiff_t(at));
        item.wrote = world->frame;
    }
    void load(Buffer& to, std::span<const rhi::Piece<Recorded>> pieces, const char* label) {
        auto& item = world->items.at(to.id);
        world->require(item.alive && item.buffer && !item.fed && item.back == Item::no && item.used == never && item.opened == never,
                       "Pieces before a frame go into a new buffer that the graphics card writes");
        rhi::turns(pieces, rhi::loadedAtOnce, [&](auto some, std::uint64_t bytes) {
            if (refuse && !--refuse)
                rhi::refuseLoad(label, bytes);
            for (const auto& piece : some)
                (void)world->fits(item, piece);
            ++turnsWaited;
        });
        for (const auto& piece : pieces)
            loads.push_back({to.id, Recorder::loaded(piece)});
        world->require(item.fill(pieces), "Pieces leave a part of a buffer that nobody wrote");
        item.keep();
    }
    bool free(const Buffer& buffer) const {
        world->require(world->items.at(buffer.id).back != Item::no, "Only a buffer that was made for it returns");
        return world->items.at(buffer.id).back == Item::free;
    }
    // The card is done with a frame when the next one begins. Only `soon` shows that.
    bool take(Buffer& buffer, std::span<std::byte> to, bool soon = false) {
        auto& item = world->items.at(buffer.id);
        world->require(item.back != Item::no && to.size() <= item.bytes, "Only a buffer that was made for it returns");
        if (item.back != Item::sent || (soon ? item.used == world->frame : world->busy(item.used)))
            return false;
        item.back = Item::free;
        std::ranges::copy(std::span(item.constants).first(std::min(to.size(), item.constants.size())), to.begin());
        return true;
    }
    // A browser that could not hand over what a frame sent there.
    void lose(int buffer) { world->require(std::exchange(world->items.at(buffer).back, Item::free) == Item::sent, "Nothing was on its way"); }
    // What the graphics card would have written there, for a test.
    void put(const Buffer& buffer, std::span<const std::byte> bytes) { world->items.at(buffer.id).constants.assign(bytes.begin(), bytes.end()); }
    // What the graphics card finds there in this frame.
    template<class T>
    std::span<const T> held(const Buffer& buffer) const {
        const auto& bytes = world->items.at(buffer.id).constants;
        return {reinterpret_cast<const T*>(bytes.data()), bytes.size() / sizeof(T)};
    }
    void retire(Own&& old) {
        world->require(old.id, "Nothing was given up");
        world->items.at(old.id).until = world->recording ? world->frame : world->frame - 1;
        if (world->recording)
            retired.open();
        retired.retire(std::move(old), std::uint64_t(world->frame - 1));
    }
    void retire(Block&& old) {
        for (auto& part : old.parts)
            retire(std::move(part));
    }
    Block block(const rhi::BufferDesc& desc) {
        other();
        Block made;
        for (auto& part : made.parts)
            part = Buffer(make(desc.bytes), {}, world), world->items.at(part.id).corners = desc.corners, world->items.at(part.id).block = true;
        return made;
    }
    Source write(Block& block, std::span<const std::byte> bytes, bool patched) {
        auto& item = world->items.at(block.current = block.parts[flight()].id);
        world->require(!world->busy(item.used) || (item.written() && !patched && std::ranges::equal(item.constants, bytes)),
                       "Constants changed while submitted work could read them");
        world->require(bytes.size() <= item.bytes, "The constants do not fit their block");
        item.constants.assign(bytes.begin(), bytes.end());
        block.patched = patched;
        item.write(!patched), item.keep();
        return {.id = block.current, .memory = block.parts[flight()].memory};
    }
    Source part(Source whole, std::uint64_t at, std::uint64_t bytes) const {
        world->require(at % 4 == 0 && bytes, "A part of a buffer is empty or starts between two steps");
        // The size of a buffer that an adapter lends is not known here.
        world->require(whole.id < 0 || (whole.id && whole.at + at + bytes <= world->items.at(whole.id).bytes), "A part reaches past its buffer");
        whole.at += at, whole.bytes = bytes;
        return whole;
    }
    // How a program reads what no plane names. A browser blends no 32-bit values.
    static rhi::Texel texel(rhi::Format format) {
        const bool bits = format == rhi::Format::rg32u || format == rhi::Format::rgba32u || format == rhi::Format::rgba16u;
        const bool exact = format == rhi::Format::r32f || format == rhi::Format::rg32f || format == rhi::Format::depth;
        return bits ? rhi::Texel::integer : exact ? rhi::Texel::exact : rhi::Texel::filtered;
    }
    Source source(const Own& own) const {
        const auto& item = world->items.at(own.id);
        return {.id = own.id, .shape = item.shape, .texel = texel(item.format), .samples = item.samples, .memory = own.memory};
    }
    Source source(const Image& image, unsigned level) const {
        const auto& item = world->items.at(image.id);
        world->require(level < item.parts.size(), "A source names a level that is not there");
        const auto shape = item.shape == rhi::Shape::cube ? rhi::Shape::layers : item.shape;
        return {.id = image.id, .shape = shape, .texel = texel(item.format), .level = level, .memory = image.memory};
    }
    Source source(const Image& image, rhi::Plane plane) const {
        const auto& item = world->items.at(image.id);
        world->require(item.format == rhi::Format::depthStencil, "Only a depth and stencil image has planes");
        return {.id = image.id, .texel = plane == rhi::Plane::stencil ? rhi::Texel::integer : rhi::Texel::exact, .samples = item.samples,
                .memory = image.memory};
    }
    Tables tables(const rhi::TableBudget& budget) {
        if (full)
            throw std::length_error("No room for tables");
        other();
        places += std::uint64_t(budget.tables) * rhi::places(budget.slots);
        return {std::vector<Tables::Table>(budget.tables), rhi::resources(budget.slots), budget.constantBytes};
    }
    void fill(Tables& tables, unsigned index, const Kernel& kernel, std::span<const Source> sources) {
        other();
        auto& table = tables.tables.at(index);
        world->require(!world->busy(table.used), "A table was replaced while submitted work could read it");
        world->require(sources.size() == rhi::resources(kernel.slots) && sources.size() <= tables.width &&
                           kernel.constantBytes <= tables.constantBytes, "A table does not match its kernel");
        table.slots = kernel.slots;
        table.bound.clear(), table.sources.clear();
        auto source = sources.begin();
        for (const auto& slot : kernel.slots)
            if (slot.resource()) {
                world->require(slot.shape == source->shape, "A program reads an image of another shape");
                world->require(source->at % 256 == 0, "A table binds a part that starts between two steps");
                world->require(!slot.block || source->id <= 0 || world->items.at(source->id).block, "A program takes constants from a buffer that was not made for them");
                if (slot.access == rhi::BindingAccess::store)
                    world->require(source->id > 0 ? world->items.at(source->id).stored && world->items.at(source->id).format == slot.format
                                                  : source->stored != rhi::Format::none && source->stored == slot.format,
                                   "A program stores texels of another kind");
                else
                    world->require((slot.texel == rhi::Texel::integer) == (source->texel == rhi::Texel::integer) &&
                                       (source->texel != rhi::Texel::exact || slot.texel == rhi::Texel::exact) &&
                                       (source->samples == 1 || slot.multisampled), "A program reads texels of another kind");
                table.sources.push_back(*source), table.sources.back().memory.reset(); // A descriptor keeps nothing.
                table.bound.push_back((source++)->id);
            }
        ++fills;
    }
    void constants(Tables& tables, unsigned index, std::span<const std::byte> bytes) {
        auto& table = tables.tables.at(index);
        world->require(!world->busy(table.used) || std::ranges::equal(table.constants, bytes),
                       "Constants changed while submitted work could read them");
        world->require(bytes.size() <= tables.constantBytes, "The constants do not fit their table");
        table.constants.assign(bytes.begin(), bytes.end());
    }
    [[nodiscard]] unsigned flight() const { return unsigned(world->frame % flights); }
    void idle() {
        ++waits;
        world->idle = world->frame - 1; // This frame is not on its way yet.
    }
    // Submit the frame and start the next one.
    void next() {
        for (auto& [id, item] : world->items) {
            world->require(!item.fed || item.used != world->frame || item.wrote == world->frame, "A frame reads bytes that the processor did not write");
            if (item.back == Item::recorded)
                item.back = Item::sent;
            item.keep();
        }
        retired.submitted(std::uint64_t(world->frame));
        turn();
    }
    void submitted() { next(); } // From passes::submitted, for a test whose frames end inside of shared code.
    // Give up its list, with all that the graphics card would have written.
    void abandon() {
        for (auto& [id, item] : world->items) {
            if (item.back == Item::recorded)
                item.back = Item::free;
            for (auto& part : item.parts)
                part = {.written = part.kept, .kept = part.kept, .filled = part.lasts, .lasts = part.lasts};
        }
        if (world->idle == world->frame - 1) // After a wait nothing is left but this list, which never runs.
            ++world->idle;
        turn();
    }
    [[nodiscard]] std::uint64_t bytes() const {
        std::uint64_t all = 0;
        for (const auto& [id, item] : world->items)
            all += item.held ? item.bytes : 0;
        return all;
    }
    // What takes memory for a table alone. Its owner gave it up.
    [[nodiscard]] long kept() const {
        return long(std::ranges::count_if(world->items, [](const auto& entry) { return entry.second.held && !entry.second.alive; }));
    }
    [[nodiscard]] long alive() const {
        return long(std::ranges::count_if(world->items, [](const auto& entry) { return entry.second.held; }));
    }

    struct Early { // What went into a buffer before its first frame.
        int buffer;
        typename Recorder::Work::Loaded piece;
    };
    std::vector<Early> loads;
    int turnsWaited = 0; // For them.
    std::shared_ptr<World> world = std::make_shared<World>();
    rhi::Pending<Own> retired;
    int fills = 0, waits = 0, kernels = 0, requests = 0;
    int refuse = 0; // The first, second or a later buffer from now on finds no memory.
    int refuseImage = 0; // Likewise of the images.
    int refuseOther = 0; // Likewise of the programs, the blocks, the tables and what fills one.
    int unstaged = 0; // Likewise what a list loads into one. An adapter needs memory for that too.
    bool full = false; // There is no room for tables.
    std::uint64_t places = 0; // Of image descriptors in all tables that were made.

  private:
    void turn() {
        world->require(true, "");
        retired.begin(std::uint64_t(world->frame));
        ++world->frame, world->recording = false;
        collect();
    }
    void other() {
        if (refuseOther && !--refuseOther)
            throw std::runtime_error("Allocation failed");
    }
    // As the native ones: what is retired still takes memory, so a refusal waits for it.
    [[nodiscard]] bool roomFor(std::uint64_t more) {
        const auto fits = [&] { return more <= world->memory && bytes() <= world->memory - more; };
        if (!fits() && retired.size())
            idle(), collect();
        return fits();
    }
    void collect() {
        retired.free([&](std::uint64_t frame) { return !world->busy(long(frame)); });
    }
    int make(std::uint64_t bytes) {
        world->items[++world->made] = {.bytes = bytes};
        return world->made;
    }
};
static_assert(rhi::EffectDevice<Recorded>);

// What loads leave in the buffers of the graphics card, followed from the lists of a test. With `queue` as in a browser: the
// bytes of the processor that wait for no copy arrive before the list of their frame, and stay when that is given up. Elsewhere
// they are a part of the list. Programs write nothing here by themselves, so a test says what one leaves.
class Contents {
  public:
    using Bytes = std::vector<std::byte>;
    explicit Contents(bool early) : queue(early) {}
    // After a list was recorded. Then next() or abandon(), as on the device.
    void follow(const Recorded::Recorder& recorder) { std::ranges::for_each(recorder.work, [&](const auto& each) { follow(each); }); }
    void follow(const Recorded::Recorder::Work& each) {
        if (each.kernel == "zero" && !queue) // A browser clears what it makes, and never again.
            std::ranges::fill(seen[open(each.writes[0])], std::byte());
        if (each.kernel != "load")
            return;
        for (const auto& piece : each.pieces) {
            put(seen, open(each.writes[0]), piece);
            if (queue && piece.early)
                put(there, each.writes[0], piece);
        }
    }
    // By a program of the open list.
    void leave(int buffer, std::uint64_t at, std::span<const std::byte> bytes) { put(seen, open(buffer), {at, bytes.size(), {bytes.begin(), bytes.end()}, 0}); }
    void next() {
        for (const auto id : std::exchange(changed, {}))
            there[id] = seen[id];
    }
    void abandon() {
        for (const auto id : std::exchange(changed, {}))
            seen[id] = there[id];
    }
    // What went into a buffer without a list.
    void put(int buffer, const Recorded::Recorder::Work::Loaded& piece) { put(there, buffer, piece), put(seen, buffer, piece); }
    // As the programs of the open list see it.
    [[nodiscard]] const Bytes& of(int buffer) const { return seen.at(buffer); }
    [[nodiscard]] Bytes of(int buffer, std::uint64_t at, std::uint64_t size) const {
        const auto& all = of(buffer);
        Bytes part;
        part.resize(std::size_t(size));
        if (all.size() > at)
            std::ranges::copy(std::span(all).subspan(std::size_t(at)).first(std::min<std::size_t>(all.size() - std::size_t(at), part.size())), part.begin());
        return part;
    }

  private:
    using Map = std::map<int, Bytes>;
    static void put(Map& map, int buffer, const Recorded::Recorder::Work::Loaded& piece) {
        auto bytes = piece.bytes;
        if (const auto from = map.find(piece.from); piece.from && from != map.end() && from->second.size() > piece.start) {
            const auto rest = std::span(from->second).subspan(std::size_t(piece.start));
            bytes.assign(rest.begin(), rest.begin() + std::ptrdiff_t(std::min<std::uint64_t>(rest.size(), piece.size)));
        }
        bytes.resize(std::size_t(piece.size), std::byte(piece.from < 0 ? -piece.from : 0)); // Of what an adapter lends, its number.
        auto& to = map[buffer];
        to.resize(std::max<std::size_t>(to.size(), std::size_t(piece.at + piece.size)));
        std::ranges::copy(bytes, to.begin() + std::ptrdiff_t(piece.at));
    }
    int open(int buffer) {
        if (!std::ranges::contains(changed, buffer))
            changed.push_back(buffer);
        return buffer;
    }
    bool queue;
    Map there, seen;          // Without the list that is open, and with it.
    std::vector<int> changed; // By that.
};

// An adapter gives up something that it lent for a few frames, and the effect draws no more. Whether the memory comes back once
// the effect was asked to let go. `draw` gets the source, whose number it can change to that of a loan.
[[nodiscard]] inline bool comesBack(Recorded& gpu, auto draw, auto letGo) {
    auto old = gpu.buffer({.bytes = 1 << 20, .label = "What an adapter lends"});
    const auto id = old.id;
    for (unsigned i = 0; i < Recorded::flights; ++i)
        gpu.next(), draw(gpu.source(old));
    gpu.next(), gpu.retire(std::move(old)), letGo();
    for (unsigned i = 0; i <= Recorded::flights; ++i)
        gpu.next();
    return !gpu.world->items.at(id).held;
}

} // namespace raysynapse::gpu::test
