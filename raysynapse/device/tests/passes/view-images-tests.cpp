// SPDX-License-Identifier: MIT
#include "../../passes/view-images.hpp"
#include "../../passes/reflection-trace.hpp"
#include "../../hud.hpp"
#include "../../transport.hpp"
#include "recorded.hpp"
#include <algorithm>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>

namespace {
using namespace raysynapse::gpu;
namespace view = passes::view;
namespace temporal = passes::temporal;
using view::Picture;

void require(bool condition, const std::string& message) {
    if (!condition)
        throw std::runtime_error(message);
}

constexpr std::uint64_t KiB = 1024, MiB = 1024 * KiB;
constexpr std::uint64_t buffer = 128 * MiB; // The largest history of one buffer.
// A card that rounds up as far as cards document it: 64 KiB for an image, 4 MiB for one with several samples.
struct Steps final : view::Sizes {
    static std::uint64_t up(std::uint64_t bytes, std::uint64_t step) { return (bytes + step - 1) / step * step; }
    std::uint64_t of(const rhi::ImageDesc& image) const override { return up(Sizes::of(image), image.samples > 1 ? 4 * MiB : 64 * KiB); }
    std::uint64_t of(const rhi::BufferDesc& asked) const override { return up(asked.bytes, 64 * KiB); }
};
std::uint64_t all(const auto& list, const view::Sizes& sizes = {}) {
    std::uint64_t bytes = 0;
    for (const auto& item : list)
        bytes += sizes.of(item);
    return bytes;
}
std::vector<view::Share> shares(std::span<const RenderTarget> views, const view::Room& room, const view::Sizes& sizes = {}) {
    auto each = view::charge(views, room, sizes);
    view::divide(views, each, room, sizes);
    return each;
}
bool refused(std::span<const RenderTarget> views, const view::Room& room, const view::Sizes& sizes = {}) {
    try {
        (void)view::charge(views, room, sizes);
    } catch (const std::length_error& error) {
        const std::string text = error.what();
        return text.starts_with("The render targets need ") && text.contains(" MiB of GPU memory and ") && text.contains(" MiB are available. ");
    }
    return false;
}
constexpr std::uint64_t huge = std::uint64_t(16) << 40; // Budget of a card on which every history can be the finer one.
// The fullest card that still has this much for optional parts.
constexpr view::Card card(std::uint64_t bytes) { return {.budget = huge, .used = huge - (bytes + 2) / 3 * 4}; }
// The same beside the required images of a group.
view::Card card(std::uint64_t bytes, std::span<const RenderTarget> views, view::Room room) {
    auto memory = card(bytes);
    room.card = view::Card{.budget = huge};
    for (const auto& share : view::charge(views, room))
        memory.leaving += share.pictures;
    return memory;
}

// The images of a view, whatever draws them.
void list() {
    for (const unsigned samples : {1u, 4u}) {
        const auto images = view::pictures({1920, 1080}, samples);
        const auto is = [&](unsigned name, rhi::Format format, unsigned count) {
            const auto& image = images[name];
            return image.format == format && image.samples == count && image.levels == 1 && image.drawn && image.size.width == 1920 && image.size.height == 1080;
        };
        require(is(Picture::light, rhi::Format::rgba16f, samples) && is(Picture::motion, rhi::Format::rgba16f, samples) &&
                    is(Picture::depth, rhi::Format::depth, samples), "The scene draws into other images");
        require(is(Picture::history, rhi::Format::rgba16f, 1) && is(Picture::history + 1, rhi::Format::rgba16f, 1) &&
                    is(Picture::shown, rhi::Format::display, 1), "The resolve writes other images");
    }
    // Guides and reports count views by formula. It has to stay the sum of this list, also for odd and tiny sizes.
    for (const auto size : {rhi::Extent{1, 1}, {5, 3}, {1, 15}, {307, 209}, {1280, 720}, {1919, 1079}, {2560, 1440}})
        for (const unsigned samples : {1u, 4u}) {
            const RenderTarget target{size.width, size.height};
            const auto at = std::to_string(size.width) + " x " + std::to_string(size.height);
            for (const bool reflections : {false, true})
                require(view::charge(std::span(&target, 1), {.samples = samples, .reflections = reflections})[0].pictures ==
                            temporal::targetBytes(target, samples, reflections), "Another sum of the pictures at " + at);
            const auto own = detail::mirrorExtent(size.width, size.height);
            for (const bool blends : {false, true})
                require(all(view::mirrored({own.x, own.y}, samples)) + all(passes::reflection::mirrorImages({own.x, own.y}, samples, blends)) ==
                            detail::mirrorBytes(size.width, size.height, samples, blends), "Another sum of the mirror at " + at);
        }
}

// Bytes of one view: its pictures, what its reflections add and its mirror with a history. First by formula, then on a card
// that rounds up.
void bytes() {
    struct Row {
        unsigned width, height, samples;
        std::uint64_t plain, traced, mirror, plainPages, tracedPages, mirrorPages;
    };
    constexpr std::uint64_t page = 64 * KiB;
    for (const Row& row : {Row{320, 180, 1, 2304000, 771060, 1340224, 40, 16, 22}, Row{320, 180, 4, 5760000, 771060, 3284224, 212, 16, 204},
                           Row{1920, 1080, 1, 82944000, 27772820, 48204624, 1270, 427, 740}, Row{1920, 1080, 4, 207360000, 27772820, 118188624, 3195, 427, 1854}}) {
        const RenderTarget target{row.width, row.height};
        const std::span one(&target, 1);
        const auto is = [&](const view::Sizes& sizes, std::uint64_t plain, std::uint64_t traced, std::uint64_t mirror) {
            const auto alone = shares(one, {.samples = row.samples}, sizes)[0];
            const auto whole = shares(one, {.samples = row.samples, .reflections = true, .mirrors = true, .blends = true}, sizes)[0];
            return alone.pictures == plain && !alone.mirror && whole.pictures == plain + traced && whole.mirror == mirror;
        };
        const auto at = std::to_string(row.width) + " x " + std::to_string(row.height) + " with samples: " + std::to_string(row.samples);
        require(is({}, row.plain, row.traced, row.mirror), "Another number of bytes at " + at);
        require(is(Steps(), row.plainPages * page, row.tracedPages * page, row.mirrorPages * page), "Another number of rounded bytes at " + at);
    }
}

// Who gets what is left beside the pictures.
void order() {
    constexpr RenderTarget hd{1920, 1080}, small{640, 360};
    constexpr std::uint64_t pixels = 1920 * 1080, low = 8 * pixels, high = 40 * pixels;
    view::Room room{.reflections = true, .mirrors = true, .blends = true, .finer = true, .history = TemporalHistory::automatic, .limit = buffer};
    const auto traced = detail::reflectionBytes(1920, 1080), mirror = detail::mirrorBytes(1920, 1080, 1, true);

    // Without a report the fixed budget holds the small histories and the mirrors, and then no finer history.
    const std::vector<RenderTarget> four(4, hd);
    const auto left = temporal::targetBudget - 4 * (40 * pixels + traced);
    auto each = shares(four, room);
    std::uint64_t used = 0;
    for (const auto& share : each) {
        require(share.history == low && share.mirror == mirror, "A finer history came before the mirror of another view");
        used += 2 * share.history + share.mirror;
    }
    require(used <= left && left - used < 2 * (high - low), "The fixed budget was not divided in rounds");
    // The first view gets the first finer history.
    room.card = card(4 * (2 * low + mirror) + 2 * (high - low), four, room);
    each = shares(four, room);
    require(each[0].history == high && each[1].history == low && each[3].history == low && each[3].mirror == mirror, "An earlier view lost to a later one");
    ++room.card->used;
    require(shares(four, room)[0].history == low, "A finer history overran the room");

    // Exactly room for the histories, for one mirror more, and one byte less than that.
    const std::array two{hd, hd};
    room.history = TemporalHistory::output;
    room.card = card(4 * low, two, room);
    each = shares(two, room);
    require(each[0].history == low && each[1].history == low && !each[0].mirror && !each[1].mirror, "A mirror came before a history");
    room.card = card(4 * low + mirror, two, room);
    each = shares(two, room);
    require(each[0].mirror == mirror && !each[1].mirror, "The first mirror does not fit into its exact room");
    ++room.card->used;
    each = shares(two, room);
    require(!each[0].mirror && !each[1].mirror && each[1].history == low, "A mirror overran the room");
    // A mirror that does not fit leaves its room to a smaller one after it.
    const std::array mixed{hd, small};
    room.card = card(2 * low + 16 * 640 * 360 + mirror, mixed, room);
    ++room.card->used;
    each = shares(mixed, room);
    require(!each[0].mirror && each[1].mirror == detail::mirrorBytes(640, 360, 1, true), "A mirror that does not fit took the room of the next");

    // An upscaled view has no use for a finer history, but keeps its mirror.
    room.card.reset();
    each = view::charge(two, room);
    each[0].bare = true;
    view::divide(two, each, room);
    require(!each[0].history && each[1].history == low && each[0].mirror == mirror, "A bare view was given a history");
    // Without the request there is none at all.
    room.finer = false;
    each = shares(two, room);
    require(!each[0].history && !each[1].history && each[0].mirror, "A history that nobody asked for");
    room.reflections = false;
    require(!shares(two, room)[0].mirror, "A mirror without reflections");

    // A device that rounds up needs the rounded room.
    const std::span one(&hd, 1);
    room = {.finer = true, .history = TemporalHistory::output, .limit = buffer, .unit = 64 * KiB};
    room.card = card(2 * low, one, room);
    require(!shares(one, room)[0].history, "The rounding of a buffer was not charged");
    room.card = card(temporal::pairBytes(low, 64 * KiB), one, room);
    require(shares(one, room)[0].history == low, "The exact rounded room does not hold a history");
}

// One plan for the window and its render targets.
void group() {
    constexpr rhi::Extent hd{1920, 1080};
    constexpr std::uint64_t pixels = 1920 * 1080, low = 8 * pixels, high = 40 * pixels;
    const auto mirror = detail::mirrorBytes(1920, 1080, 1, true);
    const std::array two{RenderTarget{1920, 1080}, RenderTarget{1920, 1080}};
    view::Room room{.reflections = true, .mirrors = true, .blends = true, .finer = true, .history = TemporalHistory::automatic, .limit = buffer};
    std::vector<view::Share> each;
    const auto divide = [&] {
        each = view::charge(two, room);
        return view::divide(hd, {}, two, each, room);
    };
    // The window comes first in each round.
    room.card = card(2 * low, two, room);
    auto own = divide();
    require(own.history == low && !each[0].history && !each[1].history, "A render target came before the window");
    room.card = card(6 * low + mirror, two, room);
    own = divide();
    require(own.history == low && own.mirror == mirror && each[1].history == low && !each[0].mirror, "The mirror of the window came before a small history");
    room.card = card(6 * low + 3 * mirror + 2 * (high - low), two, room);
    own = divide();
    require(own.history == high && each[0].history == low && each[1].mirror == mirror, "The window did not get the first finer history");

    // Required images that are not created yet, such as the copy of the scene behind glass, come before optional parts.
    const auto alone = [&] { return view::windowShare(hd, room); };
    room.card = card(2 * low + mirror);
    require(alone().history == low && alone().mirror == mirror, "The exact room does not hold both parts");
    room.card->promised = (mirror + 2) / 3 * 4;
    require(alone().history == low && !alone().mirror, "A mirror took the memory of a required image");
    room.card->leaving = room.card->promised;
    require(alone().mirror == mirror, "A replaced image was not charged against the old one");
    // All optional parts share three quarters, also those that the plan does not create.
    room.card = card(2 * low);
    room.card->optional = 4 * MiB;
    require(!alone().history, "The images of an effect did not count");
    // What the targets release is there for the window in the same plan.
    room.card = card(0);
    room.card->optional = room.card->histories = 4 * low;
    require(!alone().history, "A full card gave a history");
    room.card->drop(4 * low, 4 * low);
    require(alone().history == low, "Released histories did not count as free");

    // Finer histories together keep to a sixteenth of the budget. A small one does not count against it.
    room.card = view::Card{.budget = 16 * 2 * high};
    require(alone().history == high, "The sixteenth does not hold a finer history of its size");
    room.card->histories = room.card->optional = 1;
    require(alone().history == low, "The history of another view did not count");

    // A part that was refused before needs a quarter more.
    room.history = TemporalHistory::output, room.mirrors = false;
    room.card = card(2 * low / 4 * 5), room.again = true;
    require(alone().history == low, "The margin is larger than a quarter");
    ++room.card->used;
    require(!alone().history, "A refused history came back without a margin");
    room.again = false;
    require(alone().history == low, "A first request needs a margin");

    // Without a report the window and its targets have separate budgets.
    room = {.reflections = true, .mirrors = true, .blends = true, .finer = true, .history = TemporalHistory::automatic, .limit = buffer};
    own = divide();
    const auto apart = shares(two, room);
    require(own.history == high && own.mirror == mirror && own.history == alone().history, "The targets took the memory of the window");
    require(each[0].history == apart[0].history && each[1].history == apart[1].history && each[1].mirror == apart[1].mirror, "The window took the memory of its targets");
}

// A window of 3840 x 2160 beside a game. Windows grants a process about nine tenths of the memory of a card.
void examples() {
    constexpr rhi::Extent uhd{3840, 2160}, qhd{2560, 1440};
    const auto plan = [](rhi::Extent size, std::uint64_t budget, std::uint64_t used) {
        const view::Room room{.reflections = true, .mirrors = true, .blends = true, .finer = true, .history = TemporalHistory::automatic,
                              .limit = 1024 * MiB, .unit = 64 * KiB, .card = view::Card{.budget = budget * MiB, .used = used * MiB}};
        const auto pictures = temporal::targetBytes({size.width, size.height}, 1, true);
        const auto share = view::windowShare(size, room, {}, {.pictures = pictures});
        const auto taken = temporal::pairBytes(share.history, 64 * KiB) + share.mirror;
        require(taken <= (budget - used) * MiB - pictures && 4 * taken <= 3 * ((budget - used) * MiB - pictures), "Less than a quarter stays free");
        return share;
    };
    constexpr std::uint64_t small = 8ull * 3840 * 2160;
    const auto mirror = detail::mirrorBytes(3840, 2160, 1, true);
    // 8 GB with 4 GB of textures and meshes: the finer history of 633 MiB is more than a sixteenth of the budget.
    auto share = plan(uhd, 7372, 4096);
    require(share.history == small && share.mirror == mirror, "8 GB: a large window does not draw with the small history and its mirror");
    require(plan(qhd, 7372, 4096).history == 40ull * 2560 * 1440, "8 GB: a window of 2560 x 1440 does not get the finer history");
    // With 2.5 GB more in use, and then with too little left for a history.
    share = plan(uhd, 7372, 6600);
    require(share.history == small && !share.mirror, "8 GB: the history does not come before the mirror");
    share = plan(uhd, 7372, 6800);
    require(!share.history && !share.mirror, "8 GB: a full card gave an optional part");
    // 24 GB with 12 GB of textures and meshes.
    share = plan(uhd, 23040, 12288);
    require(share.history == 5 * small && share.mirror == mirror, "24 GB: a large window does not get the finer history");
}

// The pictures alone can be too much. The driver's own sizes reach the limit first where they are larger.
void limit() {
    require(shares({}, {}).empty(), "An empty group has shares");
    const std::array last{RenderTarget{20132659, 1}}, over{RenderTarget{20132660, 1}};
    require(!refused(last, {}) && refused(over, {}), "The limit is not at its last pixel");
    // Required pictures can use all memory that is free, and a set within the fixed budget is tried on a full card too.
    require(!refused(over, {.card = view::Card{.budget = 1024 * MiB}}) && refused(over, {.card = view::Card{.budget = 768 * MiB}}) &&
                !refused(last, {.card = view::Card{}}), "The free memory of the card was not asked");
    // The message names what the window holds, because its optional parts stay.
    try {
        (void)view::charge(over, {}, {}, 100 * MiB);
        require(false, "The set above the limit was accepted");
    } catch (const std::length_error& error) {
        const std::string text = error.what();
        require(text.contains("100 MiB") && text.contains("Config::reservedMiB"), "The message does not say how to free memory: " + text);
    }
    constexpr RenderTarget hd{1920, 1080};
    const std::vector<RenderTarget> set{hd, hd, hd, {1280, 720}};
    require(!refused(set, {.samples = 4}) && refused(set, {.samples = 4, .reflections = true}) && !refused(set, {.reflections = true}),
            "Reflections did not count");
    const std::vector<RenderTarget> many(58, {320, 180});
    require(!refused(many, {.samples = 4}) && refused(many, {.samples = 4}, Steps()), "The sizes of the driver were not asked");
    struct Never final : view::Sizes {
        std::uint64_t of(const rhi::ImageDesc&) const override { return UINT64_MAX; } // How a driver says that it cannot make one.
        std::uint64_t of(const rhi::BufferDesc&) const override { return UINT64_MAX; }
    };
    require(refused(std::span(&hd, 1), {}, Never()), "An impossible image fits");
}

// One image for the mirrored view and the front surfaces.
void joined() {
    constexpr RenderTarget hd{1920, 1080};
    view::Room room{.reflections = true, .mirrors = true, .joined = 8192};
    const auto growth = (std::uint64_t(1920) * (1080 + 810) - std::uint64_t(1440) * 810) * 20;
    const auto mirror = detail::mirrorBytes(1920, 1080, 1);
    const std::array two{hd, hd};
    const auto alone = [&](rhi::Extent size) { return view::windowShare(size, room); };
    room.card = card(2 * mirror + growth, two, room);
    auto each = shares(two, room);
    require(each[0].joined == growth && !each[1].joined && each[1].mirror == mirror, "A joined image came before the mirror of another view");
    ++room.card->used;
    require(!shares(two, room)[0].joined, "A joined image overran the room");
    room.card.reset(), room.joined = 1889;
    require(!shares(two, room)[0].joined, "A joined image is longer than the device allows");
    room.joined = 1890;
    require(shares(two, room)[0].joined == growth, "The longest side does not hold a joined image");
    room.joined = 0;
    require(!shares(two, room)[0].joined && !alone({1920, 1080}).joined, "An adapter without joined images got one");
    // An odd mirror leaves a row free, so that both keep their groups of two by two.
    room.joined = 8192;
    const auto odd = detail::mirrorExtent(640, 361);
    require(odd.y == 271 && alone({640, 361}).joined == (std::uint64_t(640) * (361 + 272) - std::uint64_t(odd.x) * odd.y) * 20,
            "The front surfaces start on an odd row");
    // Together they keep to the limit of one mirror.
    room.samples = 4;
    require(alone({1920, 1080}).mirror && !alone({1920, 1080}).joined, "A joined image is larger than a mirror may be");
    room.samples = 1, room.card = card(mirror + growth);
    require(alone({1920, 1080}).joined == growth, "The room does not hold a joined image of the window");
    ++room.card->used;
    require(alone({1920, 1080}).mirror == mirror && !alone({1920, 1080}).joined, "A joined image of the window overran the room");
}

void window() {
    constexpr rhi::Extent hd{1920, 1080}, uhd{3840, 2160};
    constexpr std::uint64_t low = 8ull * 1920 * 1080;
    view::Room room{.finer = true, .history = TemporalHistory::automatic, .limit = buffer};
    const auto history = [&](rhi::Extent size) { return view::windowShare(size, room).history; };
    const auto reflected = [&](rhi::Extent size) { return view::windowShare(size, room).mirror; };
    require(history(hd) == 5 * low && history(uhd) == 4 * low, "Another history of the window");
    // A card that reports its memory can hold more, as far as one buffer can be read.
    room.card = view::Card{.budget = huge}, room.limit = 1024 * MiB;
    require(history(uhd) == 5 * 4 * low, "A large window did not get the finer history of a card with room");
    room.limit = buffer, room.card = card(2 * low);
    require(history(hd) == low, "The window does not see the room of the card");
    room.unit = 64 * KiB;
    require(!history(hd), "The history of the window is not rounded");
    room.card.reset(), room.finer = false;
    require(!history(hd), "The window keeps a history that nobody asked for");
    const auto mirror = detail::mirrorBytes(1920, 1080, 1, true);
    room = {.reflections = true, .mirrors = true, .blends = true, .card = card(mirror)};
    require(reflected(hd) == mirror, "The exact room does not hold the mirror of the window");
    ++room.card->used;
    require(!reflected(hd), "The mirror of the window overran the room");
    room.card.reset();
    require(!reflected(uhd), "A mirror above the fixed budget of an unknown card");
    room.card = view::Card{.budget = huge};
    require(reflected(uhd) == detail::mirrorBytes(3840, 2160, 1, true), "A card with room did not get the mirror of a large window");
}

// What the HUD of a window may show while a browser has not said whether it has the images of its render targets.
void lateTargets() {
    const auto throws = [](const detail::Batch& batch, std::uint32_t shown) {
        try {
            batch.require(shown);
        } catch (const std::logic_error&) {
            return true;
        }
        return false;
    };
    detail::Batch batch;
    batch.configure(2);
    require(!batch.holds(1) && throws(batch, 1), "A target that nobody draws is no mistake");
    batch.missed(0, true);
    (void)batch.end();
    require(batch.holds(1) && !batch.holds(3), "The window does not wait for a target of an earlier frame");
    batch.answered(false);
    require(!batch.holds(1) && !throws(batch, 1) && throws(batch, 2), "A refusal stops the window");
    batch.missed(1, false);
    require(!batch.holds(3) && !throws(batch, 3), "The window waits for a target that was refused");
    batch.configure(2);
    batch.add(0);
    batch.answered(true);
    require(!batch.holds(1) && !throws(batch, 1) && throws(batch, 2), "New images make an earlier picture a mistake");
    batch.wait(1);
    require(batch.holds(3), "The window does not wait for the programs of a target");
    batch.wait(0);
    require(batch.holds(1), "The window shows a new image black while the programs of its view are on their way");
    batch.configure(2);
    require(throws(batch, 1), "Another set keeps a picture");
}

// A device that refuses allocations within the budget: the larger pair, the compact one, a retry delay, and both again.
void refusedHistory() {
    constexpr rhi::Extent hd{1920, 1080};
    constexpr std::uint64_t low = 8ull * 1920 * 1080, high = 5 * low;
    constexpr unsigned pause = passes::visibility::MemoryWait::pause;
    view::HistoryWait wait;
    require(wait.next(high, hd) == high && wait.next(low, hd) == low && !wait.refused(), "A view does not ask for what its budget allows");
    // A deferred answer. A view that is refused requests the compact pair immediately.
    require(wait.refuse(high, hd) == low && !wait.refused(), "The compact pair does not follow the larger one");
    require(wait.fits(high, hd) == low && !wait.fits(0, hd), "Another set of images asks for a pair that was refused");
    // Another size is another question. A smaller larger pair may fit, but it must not take the images of the window with it.
    constexpr rhi::Extent small{1280, 720}, uhd{3840, 2160};
    constexpr std::uint64_t pixels = 1280 * 720;
    require(!wait.fits(40 * pixels, small) && wait.next(40 * pixels, small) == 40 * pixels, "A smaller window keeps the compact pair");
    require(wait.fits(8 * pixels, small) == 8 * pixels, "A compact pair does not come with its images");
    require(wait.fits(4 * high, uhd) == 4 * low && wait.next(4 * high, uhd) == 4 * low, "A larger window asks for more than the card refused");
    require(!wait.refuse(low, hd) && wait.refused(), "No rest after both pairs");
    for (unsigned i = 1; i < pause; ++i)
        require(!wait.next(high, hd) && wait.refused(), "View " + std::to_string(i) + " asked too early");
    require(wait.next(high, hd) == high && wait.refused(), "The rest does not end with the larger pair");
    wait.granted();
    require(!wait.refused() && wait.fits(high, hd) == high, "A granted pair still counts as refused");
    // A compact pair that the budget chose has nothing below it. An edit ends the rest.
    require(!wait.refuse(low, hd) && !wait.next(low, hd), "The compact pair was asked for twice");
    wait.retry();
    require(wait.next(high, hd) == high, "An edit does not ask at once");

    // An answer at once.
    std::vector<std::uint64_t> asked;
    std::uint64_t room = 0;
    const auto make = [&](std::uint64_t each) { return asked.push_back(each), each <= room; };
    view::HistoryWait now;
    require(!now.reserve(high, hd, make) && asked == std::vector{high, low} && now.refused(), "A full card was not asked for both pairs");
    for (unsigned i = 1; i < pause; ++i)
        require(!now.reserve(high, hd, make) && asked.size() == 2, "A full card was asked during the rest");
    room = low;
    require(now.reserve(high, hd, make) && asked == std::vector{high, low, high, low} && !now.refused(), "The compact pair did not come after the rest");
    now.retry(), room = high;
    require(now.reserve(high, hd, make) && asked.size() == 5 && asked.back() == high, "The larger pair did not come after an edit");
    // A plan without room is a refusal too. The pair returns when every plan had room for it during the rest.
    require(!now.reserve(0, hd, make) && asked.size() == 5 && now.refused(), "A view without a budget asked");
    for (unsigned i = 0; i < 2 * pause; ++i)
        require(!now.reserve(i % 2 ? high : 0, hd, make) && asked.size() == 5, "Memory that comes and goes brings a history back");
    require(!now.reserve(0, hd, make), "A plan without room gave a history");
    for (unsigned i = 1; i < pause; ++i)
        require(!now.reserve(high, hd, make) && asked.size() == 5, "A history came back before the memory was there for a while");
    require(now.reserve(high, hd, make) && asked.size() == 6 && !now.refused(), "A history did not come back");
}

// A mirror that its view was configured without.
void refusedMirror() {
    constexpr unsigned pause = passes::visibility::MemoryWait::pause;
    view::MirrorWait wait;
    unsigned asked = 0;
    bool room = false;
    const auto make = [&] { return ++asked, room; };
    const auto rest = [&](const char* message) {
        for (unsigned i = 1; i < pause; ++i) {
            const auto before = asked;
            wait.next(true, make);
            require(asked == before, message);
        }
    };
    rest("A mirror was asked for before the memory was there for a while");
    wait.next(false, make);
    require(!asked, "A mirror was asked for without room in the plan");
    rest("A plan without room did not start the rest again");
    wait.next(true, make);
    require(asked == 1, "The mirror was not asked for after the rest");
    rest("A refusal of the device did not start the rest again");
    room = true;
    wait.next(true, make);
    require(asked == 2, "The mirror did not come back");
}

// The old set is still on the card while the new one is made. Both have the same size here, as after a drag of the window
// by one pixel and back.
void leaving() {
    constexpr rhi::Extent hd{1920, 1080};
    constexpr std::uint64_t unit = 64 * KiB, high = 40ull * 1920 * 1080, pair = temporal::pairBytes(high, unit);
    constexpr RenderTarget target{hd.width, hd.height};
    const auto images = temporal::targetBytes(target, 1, true), mirror = detail::mirrorBytes(1920, 1080, 1, true);
    constexpr std::uint64_t others = 5000 * MiB; // Of this and other applications.
    const auto room = [&](const view::Card& card) {
        return view::Room{.reflections = true, .mirrors = true, .blends = true, .finer = true, .history = TemporalHistory::automatic,
                          .limit = buffer, .unit = unit, .card = card};
    };
    // One view fits with all its parts and the part that stays free, but never with a second pair.
    const auto least = (pair + mirror + 2) / 3 * 4 - (pair + mirror);
    for (const auto spare : {least, least + 40 * MiB, pair - 1}) {
        const auto whole = images + pair + mirror;
        view::Card card{.budget = others + whole + spare, .used = others + whole, .optional = pair + mirror, .histories = pair};
        require(view::windowShare(hd, room(card), {}, {.pictures = images}).history < high, "This budget has room for both");
        card.leaving += images;
        card.drop(pair + mirror, pair);
        const auto own = view::windowShare(hd, room(card), {}, {.pictures = images});
        require(own.history == high && own.mirror == mirror, "The window lost a part to the one that it replaces");
        const auto share = shares(std::span(&target, 1), room(card))[0];
        require(share.history == high && share.mirror == mirror, "A render target lost a part to the one that it replaces");
    }
    // Other views keep their reservation. If usage exceeds the budget, only released memory is available.
    require(view::Card{.budget = 100, .used = 60, .leaving = 20, .promised = 50}.free() == 10 && view::Card{.budget = 100, .used = 130, .leaving = 40}.free() == 10 &&
                !view::Card{.budget = 100, .used = 90, .promised = 11}.free(), "Another number of free bytes");
    require(temporal::finer(high, {1920, 1080}) && !temporal::finer(high / 5, {1920, 1080}) && !temporal::finer(0, {1920, 1080}), "Another history counts as the finer one");
}

// A view with real parts on the stand-in. Every image of the new set is refused in turn.
struct Views {
    using Gpu = test::Recorded;
    using Trace = passes::reflection::TracePass<Gpu>;
    struct Set {
        rhi::Extent size;
        std::vector<Gpu::Image> images, mirror;
        Trace::View trace;
    };
    Gpu gpu;
    Trace reflect;
    std::unique_ptr<Set> now;
    rhi::Extent wanted;
    std::string steps;

    Views() { reflect.create(gpu, {.blends = true}); }
    std::unique_ptr<Set> make() {
        steps += "make ";
        auto next = std::make_unique<Set>();
        next->size = wanted;
        for (const auto& image : view::pictures(wanted, 1))
            next->images.push_back(gpu.image(image));
        next->trace = reflect.view(gpu, wanted);
        const auto own = detail::mirrorExtent(wanted.width, wanted.height);
        for (const auto& image : view::mirrored({own.x, own.y}, 1))
            next->mirror.push_back(gpu.image(image));
        reflect.addMirror(gpu, next->trace, {own.x, own.y});
        return next;
    }
    void to(rhi::Extent size) {
        steps.clear(), wanted = size;
        view::replace([&] { return make(); }, [&] { steps += "settle "; }, [&] { steps += "forget "; },
                      [&](std::unique_ptr<Set> next) { steps += "take", now = std::move(next); });
    }
};
void refusals() {
    Views views;
    views.to({640, 360});
    require(views.steps == "make settle forget take", "Another order: " + views.steps);
    const auto* old = views.now.get();
    const auto alive = views.gpu.alive();
    // Each part of the new set in turn, until the count is longer than the set.
    const auto parts = [&](int& refuse) {
        unsigned count = 0;
        for (int part = 1;; ++part) {
            refuse = part;
            try {
                views.to({800, 600});
            } catch (const std::exception&) {
                ++count;
                require(views.now.get() == old && old->size.width == 640 && old->images.size() == Picture::count && old->mirror.size() == view::Reflected::count,
                        "A refused part changed the set in use");
                require(views.gpu.alive() == alive && views.steps == "make ", "A refused set left something behind or went on: " + views.steps);
                continue;
            }
            refuse = 0;
            return count;
        }
    };
    // The pictures, what the trace makes and the mirrored camera: none of them was left out.
    const auto images = parts(views.gpu.refuseImage);
    require(images == Picture::count + 3 + view::Reflected::count + 4, std::to_string(images) + " images can be refused");
    require(views.now->size.width == 800, "The accepted set is not in use");
    views.to({640, 360});
    old = views.now.get();
    const auto buffers = parts(views.gpu.refuse);
    require(buffers == 2, std::to_string(buffers) + " buffers can be refused");
    require(views.now->size.width == 800, "The accepted set is not in use");
}
} // namespace

int main() {
    try {
        list();
        bytes();
        order();
        group();
        examples();
        limit();
        joined();
        window();
        refusedHistory();
        refusedMirror();
        lateTargets();
        leaving();
        refusals();
        std::cout << "Images of a view passed\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
