// SPDX-License-Identifier: MIT
#pragma once
// Pictures the caller paints while the game runs and its surface shaders read:
// Quality::hostPictures and Pipeline::paint. See docs/painted-pictures.md.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

namespace engine::gpu {
// One or four channels a texel. A byte of 0 to 255 reads as 0 to 1, without a colour curve.
enum class Picture { r8, rgba8 };
struct HostPicture {
    unsigned width = 0, height = 0; // Texels, 1 to 8192 each. One level, without smaller versions.
    Picture format = Picture::rgba8;
};
// Texels from the first one of a picture, which lies at texture coordinate (0, 0).
struct PictureRect {
    unsigned x = 0, y = 0, width = 0, height = 0;
};
inline constexpr unsigned maxHostPictures = 2; // hostPicture0 and hostPicture1 in a surface shader.

namespace detail {
inline constexpr unsigned maxPictureSide = 8192;
[[nodiscard]] constexpr unsigned texelBytes(Picture format) { return format == Picture::r8 ? 1 : 4; }

inline void checkPictures(std::span<const HostPicture> pictures) {
    if (pictures.size() > maxHostPictures)
        throw std::invalid_argument("Quality::hostPictures takes at most 2 pictures, not " + std::to_string(pictures.size()));
    for (std::size_t i = 0; i < pictures.size(); ++i) {
        const auto& p = pictures[i];
        if (!p.width || !p.height || p.width > maxPictureSide || p.height > maxPictureSide)
            throw std::invalid_argument("Quality::hostPictures " + std::to_string(i) + " is " + std::to_string(p.width) + " by " +
                                        std::to_string(p.height) + " texels. Use 1 to 8192 each");
        if (p.format != Picture::r8 && p.format != Picture::rgba8)
            throw std::invalid_argument("Quality::hostPictures " + std::to_string(i) + " has an unknown format. Use Picture::r8 or Picture::rgba8");
    }
}

// The texels from the start of one row to the next. Throws before anything changes.
inline unsigned checkPaint(std::span<const HostPicture> pictures, unsigned picture, const PictureRect& r, std::size_t bytes,
                           unsigned stride) {
    if (picture >= pictures.size())
        throw std::invalid_argument("Pipeline::paint picture " + std::to_string(picture) + " is not in Quality::hostPictures, which holds " +
                                    std::to_string(pictures.size()));
    const auto& p = pictures[picture];
    if (!r.width || !r.height || r.x >= p.width || r.y >= p.height || r.width > p.width - r.x || r.height > p.height - r.y)
        throw std::invalid_argument("Pipeline::paint rectangle (x " + std::to_string(r.x) + ", y " + std::to_string(r.y) + ", " +
                                    std::to_string(r.width) + " by " + std::to_string(r.height) + ") is empty or lies outside picture " +
                                    std::to_string(picture) + " of " + std::to_string(p.width) + " by " + std::to_string(p.height));
    if (stride && stride < r.width)
        throw std::invalid_argument("Pipeline::paint stride of " + std::to_string(stride) + " texels is shorter than a row of " +
                                    std::to_string(r.width));
    const std::size_t row = stride ? stride : r.width;
    const std::size_t needed = (row * (r.height - 1) + r.width) * texelBytes(p.format);
    if (stride ? bytes < needed : bytes != needed)
        throw std::invalid_argument("Pipeline::paint got " + std::to_string(bytes) + " bytes for a rectangle that takes " +
                                    std::to_string(needed));
    return unsigned(row);
}

// The parts of a picture that changed since the last frame. A rectangle inside another is dropped. Past MOST of
// them the two that waste the least together become one, so the work of a frame has a limit however often a
// game paints.
class PaintedParts {
  public:
    static constexpr std::size_t MOST = 16;

    void add(const PictureRect& r) {
        for (const auto& have : list)
            if (area(around(have, r)) == area(have))
                return;
        std::erase_if(list, [&](const PictureRect& have) { return area(around(have, r)) == area(r); });
        list.push_back(r);
        if (list.size() <= MOST)
            return;
        std::size_t a = 0, b = 1;
        std::int64_t least = INT64_MAX;
        for (std::size_t i = 0; i < list.size(); ++i)
            for (std::size_t j = i + 1; j < list.size(); ++j)
                if (const auto waste = area(around(list[i], list[j])) - area(list[i]) - area(list[j]); waste < least)
                    least = waste, a = i, b = j;
        const auto both = around(list[a], list[b]);
        list.erase(list.begin() + std::ptrdiff_t(b));
        list.erase(list.begin() + std::ptrdiff_t(a));
        add(both);
    }
    void clear() { list.clear(); }
    [[nodiscard]] std::span<const PictureRect> parts() const { return list; }

  private:
    static std::int64_t area(const PictureRect& r) { return std::int64_t(r.width) * r.height; }
    static PictureRect around(const PictureRect& a, const PictureRect& b) {
        const auto x = std::min(a.x, b.x), y = std::min(a.y, b.y);
        return {x, y, std::max(a.x + a.width, b.x + b.width) - x, std::max(a.y + a.height, b.y + b.height) - y};
    }
    std::vector<PictureRect> list;
};
} // namespace detail
} // namespace engine::gpu
