// SPDX-License-Identifier: MIT
#include "passes/view-images.hpp"
#include "transport.hpp"
#include "passes/reflection-trace.hpp"
#include <algorithm>
#include <stdexcept>

namespace engine::gpu::passes::view {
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
// Zero without a mirrored camera, or when it would be too large for one view.
std::uint64_t mirrorBytes(rhi::Extent size, const Room& room, const Sizes& sizes) {
    if (!room.reflections || !room.mirrors || !detail::canMirror(size.width, size.height, room.samples, room.blends))
        return 0;
    const auto own = mirrorOf(size);
    return sum(sizes, mirrored(own, room.samples)) + sum(sizes, reflection::mirrorImages(own, room.samples, room.blends));
}
// What it takes to draw the front surfaces below the mirrored view, or zero to keep images of their own.
std::uint64_t joinBytes(rhi::Extent size, const Room& room, std::uint64_t left) {
    const auto own = mirrorOf(size);
    const rhi::Extent both{size.width, size.height + frontRow(own)};
    if (both.height > room.joined)
        return 0;
    const Sizes texels;
    const auto more = sum(texels, mirrored(both, room.samples)) - sum(texels, mirrored(own, room.samples));
    const auto whole = detail::mirrorBytes(size.width, size.height, room.samples, room.blends) + more;
    return more <= left && whole <= detail::mirrorLimit ? more : 0;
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

std::vector<Share> charge(std::span<const RenderTarget> views, const Room& room, const Sizes& sizes) {
    std::vector<Share> shares(views.size());
    auto left = temporal::targetBudget;
    for (std::size_t i = 0; i < views.size(); ++i) {
        const auto add = [&](const auto& list) {
            for (const auto& item : list) {
                const auto bytes = sizes.of(item);
                if (bytes > left)
                    throw std::length_error("HDR render targets exceed 768 MiB. Reduce their size, count or samples");
                left -= bytes;
                shares[i].pictures += bytes;
            }
        };
        const rhi::Extent size{views[i].width, views[i].height};
        add(pictures(size, room.samples));
        if (room.reflections)
            add(reflection::images(size)), add(reflection::buffers(size));
    }
    return shares;
}

void divide(std::span<const RenderTarget> views, std::span<Share> shares, const Room& room, const Sizes& sizes) {
    auto left = temporal::targetBudget;
    for (const auto& share : shares)
        left -= std::min(share.pictures, left);
    left = std::min(left, room.free.value_or(left));
    if (room.finer) {
        std::vector<RenderTarget> ask(views.begin(), views.end());
        for (std::size_t i = 0; i < ask.size(); ++i)
            if (shares[i].bare)
                ask[i] = {};
        const auto each = temporal::shareTargets(ask, left, room.history, room.limit, room.unit);
        for (std::size_t i = 0; i < each.size(); ++i)
            shares[i].history = each[i];
    }
    const auto size = [&](std::size_t i) { return rhi::Extent{views[i].width, views[i].height}; };
    for (std::size_t i = 0; i < shares.size(); ++i)
        if (const auto bytes = mirrorBytes(size(i), room, sizes); temporal::take(left, bytes))
            shares[i].mirror = bytes;
    for (std::size_t i = 0; i < shares.size(); ++i)
        if (shares[i].mirror)
            left -= shares[i].joined = joinBytes(size(i), room, left);
}

std::uint64_t windowHistory(rhi::Extent size, const Room& room) {
    if (!room.finer)
        return 0;
    const auto left = std::min(temporal::windowBudget, room.free.value_or(temporal::windowBudget));
    return detail::temporalBytes(room.history, size.width, size.height, room.limit, left - left % (2 * room.unit));
}
static std::uint64_t compact(rhi::Extent size) { return 8ull * size.width * size.height; }
std::uint64_t HistoryWait::fits(std::uint64_t planned, rhi::Extent size) const {
    if (!larger || planned <= compact(size))
        return planned;
    return planned < larger ? 0 : compact(size);
}
std::uint64_t HistoryWait::next(std::uint64_t planned, rhi::Extent size) {
    if (!planned || wait.next())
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
Share windowMirror(rhi::Extent size, const Room& room, const Sizes& sizes) {
    Share share{};
    if (const auto bytes = mirrorBytes(size, room, sizes); bytes <= room.free.value_or(bytes))
        share.mirror = bytes;
    if (share.mirror)
        share.joined = joinBytes(size, room, UINT64_MAX);
    return share;
}

} // namespace engine::gpu::passes::view
