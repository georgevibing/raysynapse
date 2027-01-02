// SPDX-License-Identifier: MIT
#include "passes/view-images.hpp"
#include "transport.hpp"
#include "passes/reflection-trace.hpp"
#include <algorithm>
#include <stdexcept>

namespace raysynapse::gpu::passes::view {
namespace {
constexpr rhi::ImageDesc drawn(rhi::Extent size, rhi::Format format, const char* label, unsigned samples = 1) {
    return {.size = size, .format = format, .label = label, .drawn = true, .samples = samples};
}
rhi::Extent mirrorOf(rhi::Extent size) {
    const auto own = detail::mirrorExtent(size.width, size.height);
    return {own.x, own.y};
}
std::uint64_t sum(const Sizes& sizes, const auto& list) {
    std::uint64_t bytes = 0;
    for (const auto& item : list)
        bytes += sizes.of(item);
    return bytes;
}
// Size of the mirrored view's images. Zero without a mirrored camera, or when they exceed the fixed budget of a device that
// does not report free memory.
std::uint64_t mirrorBytes(rhi::Extent size, const Room& room, const Sizes& sizes) {
    if (!room.reflections || !room.mirrors || !size.width || !size.height ||
        (!room.card && detail::mirrorBytes(size.width, size.height, room.samples, room.blends) > detail::mirrorBudget))
        return 0;
    const auto own = mirrorOf(size);
    return sum(sizes, mirrored(own, room.samples)) + sum(sizes, reflection::mirrorImages(own, room.samples, room.blends));
}
// Additional memory for drawing the front surfaces into the images below the mirrored view, or zero to
// keep separate images.
std::uint64_t joinBytes(rhi::Extent size, const Room& room, std::uint64_t left) {
    const auto own = mirrorOf(size);
    const rhi::Extent both{size.width, size.height + frontRow(own)};
    if (both.height > room.joined)
        return 0;
    const Sizes texels;
    const auto more = sum(texels, mirrored(both, room.samples)) - sum(texels, mirrored(own, room.samples));
    const auto whole = detail::mirrorBytes(size.width, size.height, room.samples, room.blends) + more;
    return more <= left && (room.card || whole <= detail::mirrorBudget) ? more : 0;
}
// Views that share their memory. `histories` and `mirrors` can be the same number. `larger` is the limit of all histories
// together, which the small ones may exceed.
void serve(std::span<const RenderTarget> views, std::span<Share> shares, const Room& room, const Sizes& sizes,
           std::uint64_t& histories, std::uint64_t& mirrors, std::uint64_t larger) {
    std::vector<RenderTarget> ask(views.begin(), views.end());
    for (std::size_t i = 0; i < ask.size(); ++i)
        if (shares[i].bare)
            ask[i] = {};
    std::vector<std::uint64_t> each(views.size());
    if (room.finer)
        each = temporal::shareTargets(ask, histories, TemporalHistory::output, room.limit, room.unit);
    const auto size = [&](std::size_t i) { return rhi::Extent{views[i].width, views[i].height}; };
    for (std::size_t i = 0; i < shares.size(); ++i)
        if (const auto bytes = shares[i].mirrored ? 0 : mirrorBytes(size(i), room, sizes); temporal::take(mirrors, bytes))
            shares[i].mirror = bytes;
    if (room.finer)
        temporal::enlarge(ask, each, histories, room.history, room.limit, room.unit, larger);
    for (std::size_t i = 0; i < shares.size(); ++i) {
        shares[i].history = each[i];
        if (shares[i].mirror)
            mirrors -= shares[i].joined = joinBytes(size(i), room, mirrors);
    }
}
std::uint64_t required(std::span<const Share> shares) {
    std::uint64_t bytes = 0;
    for (const auto& share : shares)
        bytes += share.pictures;
    return bytes;
}
// `windows`: how many views at the start are windows, which have budgets of their own where the driver reports nothing.
void divideAll(std::span<const RenderTarget> views, std::span<Share> shares, const Room& room, const Sizes& sizes, std::size_t windows) {
    if (auto card = room.card) {
        card->promised += required(shares);
        auto spare = card->spare(), finer = card->finer();
        if (room.again)
            spare = spare / 5 * 4, finer = finer / 5 * 4;
        return serve(views, shares, room, sizes, spare, spare, finer);
    }
    auto history = temporal::windowBudget;
    std::uint64_t mirror = UINT64_MAX; // mirrorBytes applies the budget of each view.
    serve(views.first(windows), shares.first(windows), room, sizes, history, mirror, UINT64_MAX);
    const auto targets = shares.subspan(windows);
    auto left = temporal::targetBudget - std::min(required(targets), temporal::targetBudget);
    serve(views.subspan(windows), targets, room, sizes, left, left, UINT64_MAX);
}
} // namespace

std::array<rhi::ImageDesc, Picture::count> pictures(rhi::Extent size, unsigned samples) {
    std::array<rhi::ImageDesc, Picture::count> list{};
    list[Picture::light] = drawn(size, rhi::Format::rgba16f, "Camera light", samples);
    list[Picture::motion] = drawn(size, rhi::Format::rgba16f, "Camera motion", samples);
    list[Picture::history] = list[Picture::history + 1] = drawn(size, rhi::Format::rgba16f, "Picture history");
    list[Picture::shown] = drawn(size, rhi::Format::display, "HDR display target");
    list[Picture::depth] = drawn(size, rhi::Format::depth, "Camera depth", samples);
    return list;
}
std::array<rhi::ImageDesc, Reflected::count> mirrored(rhi::Extent size, unsigned samples) {
    std::array<rhi::ImageDesc, Reflected::count> list{};
    list[Reflected::light] = drawn(size, rhi::Format::rgba16f, "Mirror light", samples);
    list[Reflected::motion] = drawn(size, rhi::Format::rgba16f, "Mirror motion", samples);
    list[Reflected::depth] = drawn(size, rhi::Format::depth, "Mirror depth", samples);
    return list;
}

std::uint64_t Sizes::of(const rhi::ImageDesc& image) const {
    std::uint64_t texels = 0;
    for (unsigned level = 0; level < image.levels; ++level)
        texels += std::uint64_t(std::max(1u, image.size.width >> level)) * std::max(1u, image.size.height >> level);
    return texels * image.depth * image.samples * rhi::texelBytes(image.format);
}
std::uint64_t Sizes::of(const rhi::BufferDesc& buffer) const {
    return buffer.bytes;
}

std::vector<Share> charge(std::span<const RenderTarget> views, const Room& room, const Sizes& sizes, std::uint64_t held) {
    std::vector<Share> shares(views.size());
    std::uint64_t all = 0;
    for (std::size_t i = 0; i < views.size(); ++i) {
        const auto add = [&](const auto& list) {
            for (const auto& item : list) {
                const auto bytes = sizes.of(item);
                all = bytes > UINT64_MAX - all ? UINT64_MAX : all + bytes; // The driver reports UINT64_MAX for an impossible image.
                shares[i].pictures += bytes;
            }
        };
        const rhi::Extent size{views[i].width, views[i].height};
        add(pictures(size, room.samples));
        if (room.reflections)
            add(reflection::images(size)), add(reflection::buffers(size));
    }
    detail::requireTargets(all, room.card ? std::optional(room.card->free()) : std::nullopt, held);
    return shares;
}

void divide(std::span<const RenderTarget> views, std::span<Share> shares, const Room& room, const Sizes& sizes) {
    divideAll(views, shares, room, sizes, 0);
}
Share divide(rhi::Extent window, const Share& own, std::span<const RenderTarget> targets, std::span<Share> shares,
             const Room& room, const Sizes& sizes) {
    std::vector<RenderTarget> views{RenderTarget{window.width, window.height}};
    views.insert(views.end(), targets.begin(), targets.end());
    std::vector<Share> all{own};
    all.insert(all.end(), shares.begin(), shares.end());
    divideAll(views, all, room, sizes, 1);
    std::ranges::copy(all.begin() + 1, all.end(), shares.begin());
    return all.front();
}
Share windowShare(rhi::Extent window, const Room& room, const Sizes& sizes, const Share& own) {
    return divide(window, own, {}, {}, room, sizes);
}

static std::uint64_t compact(rhi::Extent size) { return 8ull * size.width * size.height; }
std::uint64_t HistoryWait::fits(std::uint64_t planned, rhi::Extent size) const {
    if (!larger || planned <= compact(size))
        return planned;
    return planned < larger ? 0 : compact(size);
}
std::uint64_t HistoryWait::next(std::uint64_t planned, rhi::Extent size) {
    if (!planned) {
        failed = true;
        wait.refuse();
        return 0;
    }
    if (wait.next())
        return 0;
    return larger && planned >= larger ? compact(size) : planned;
}
std::uint64_t HistoryWait::refuse(std::uint64_t bytes, rhi::Extent size) {
    larger = bytes > compact(size) ? bytes : 0;
    if (larger)
        return compact(size);
    failed = true;
    wait.refuse();
    return 0;
}

} // namespace raysynapse::gpu::passes::view
