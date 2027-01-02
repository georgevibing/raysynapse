// SPDX-License-Identifier: MIT
#pragma once
#include "plan.hpp"
#include <algorithm>
#include <stdexcept>

namespace raysynapse::gpu::graph::detail {
using rhi::Aspect;
using rhi::ByteRange;
using rhi::ImageRange;

inline void require(bool valid, const char* message) {
    if (!valid)
        throw std::invalid_argument(message);
}
inline bool valid(Aspect a) {
    const auto mask = Index(Aspect::depth) | Index(Aspect::stencil);
    return a == Aspect::color || (Index(a) && !(Index(a) & ~mask));
}

inline void check(const Range& range) {
    if (const auto* b = std::get_if<ByteRange>(&range)) {
        require(b->fits(std::numeric_limits<Bytes>::max()), "Empty or overflowing byte range");
        return;
    }
    const auto& i = std::get<ImageRange>(range);
    require(i.mipCount && i.layerCount && i.firstMip <= none - i.mipCount && i.firstLayer <= none - i.layerCount &&
                valid(i.aspects),
            "Empty or overflowing image range");
}
inline Range whole(const Resource& resource) {
    if (resource.kind == Kind::buffer)
        return ByteRange{0, resource.placement.size};
    const auto& i = resource.shape;
    return ImageRange{0, i.mips, 0, i.layers, i.aspects};
}

// Both inputs have already passed check(). End offsets are exclusive.
inline std::optional<Range> intersect(const Range& left, const Range& right) {
    if (left.index() != right.index())
        return {};
    if (const auto* a = std::get_if<ByteRange>(&left)) {
        const auto b = std::get<ByteRange>(right);
        const auto begin = std::max(a->offset, b.offset);
        const auto end = std::min(a->offset + a->size, b.offset + b.size);
        if (begin < end)
            return ByteRange{begin, end - begin};
        return {};
    }
    const auto a = std::get<ImageRange>(left), b = std::get<ImageRange>(right);
    const auto m = std::max(a.firstMip, b.firstMip), n = std::min(a.firstMip + a.mipCount, b.firstMip + b.mipCount);
    const auto l = std::max(a.firstLayer, b.firstLayer),
               r = std::min(a.firstLayer + a.layerCount, b.firstLayer + b.layerCount);
    const auto common = Index(a.aspects) & Index(b.aspects);
    if (common && m < n && l < r)
        return ImageRange{m, n - m, l, r - l, Aspect(common)};
    return {};
}

// Preserve exactly the part outside a nonempty intersection. Never expand an image
// into an array of individual mips, layers or pixels.
template <class Emit> void remainder(const Range& full, const Range& part, Emit emit) {
    if (const auto* a = std::get_if<ByteRange>(&full)) {
        const auto b = std::get<ByteRange>(part);
        if (a->offset < b.offset)
            emit(ByteRange{a->offset, b.offset - a->offset});
        const Bytes end = b.offset + b.size;
        if (end < a->offset + a->size)
            emit(ByteRange{end, a->offset + a->size - end});
        return;
    }
    const auto a = std::get<ImageRange>(full), b = std::get<ImageRange>(part);
    if (a.aspects != b.aspects)
        emit(ImageRange{a.firstMip, a.mipCount, a.firstLayer, a.layerCount,
                        Aspect(Index(a.aspects) & ~Index(b.aspects))});
    if (a.firstMip < b.firstMip)
        emit(ImageRange{a.firstMip, b.firstMip - a.firstMip, a.firstLayer, a.layerCount, b.aspects});
    const auto m = b.firstMip + b.mipCount, l = b.firstLayer + b.layerCount;
    if (m < a.firstMip + a.mipCount)
        emit(ImageRange{m, a.firstMip + a.mipCount - m, a.firstLayer, a.layerCount, b.aspects});
    if (a.firstLayer < b.firstLayer)
        emit(ImageRange{b.firstMip, b.mipCount, a.firstLayer, b.firstLayer - a.firstLayer, b.aspects});
    if (l < a.firstLayer + a.layerCount)
        emit(ImageRange{b.firstMip, b.mipCount, l, a.firstLayer + a.layerCount - l, b.aspects});
}
} // namespace raysynapse::gpu::graph::detail

namespace raysynapse::gpu::graph::detail {
inline Range compose(const Range& parent, const Range& relative) {
    check(parent);
    check(relative);
    require(parent.index() == relative.index(), "View and resource kinds differ");
    if (const auto* b = std::get_if<ByteRange>(&parent)) {
        const auto r = std::get<ByteRange>(relative);
        require(r.fits(b->size), "Byte view leaves parent range");
        return ByteRange{b->offset + r.offset, r.size};
    }
    const auto p = std::get<ImageRange>(parent), r = std::get<ImageRange>(relative);
    require(r.firstMip + r.mipCount <= p.mipCount && r.firstLayer + r.layerCount <= p.layerCount &&
                (Index(p.aspects) & Index(r.aspects)) == Index(r.aspects),
            "Image view leaves parent range");
    return ImageRange{p.firstMip + r.firstMip, r.mipCount, p.firstLayer + r.firstLayer, r.layerCount, r.aspects};
}
} // namespace raysynapse::gpu::graph::detail
