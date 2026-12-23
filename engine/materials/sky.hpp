// SPDX-License-Identifier: MIT
#pragma once

#include "../render/input-file.hpp"
#include "environment.hpp"

#include <glm/gtc/packing.hpp>
#include <charconv>
#include <filesystem>
#include <fstream> // For games that rely on it. Nothing here uses it.
#include <iterator>

// One panorama as the sky behind the scene. The same picture bakes the light and the reflections
// with bakeEnvironment. See docs/sky.md. Longitude and latitude follow environment.hpp: +Y is up,
// the middle of the picture is +X and three quarters across is +Z.
namespace engine::materials {

// Scene-linear RGB, row by row from the top.
struct Panorama {
    uint32_t width = 0, height = 0;
    std::vector<glm::vec3> pixels;
};

// What Quality::sky takes: shared-exponent texels, four bytes each, with every smaller level.
struct SkyPicture {
    static constexpr uint32_t maxWidth = 8192, maxHeight = 4096;
    uint32_t width = 0, height = 0, levels = 0;
    std::vector<uint32_t> rgb9e5; // Tightly packed levels, largest first.
};

inline void validateSkyPicture(const SkyPicture& sky) {
    if (sky.width < 4 || sky.height < 2 || sky.width > SkyPicture::maxWidth || sky.height > SkyPicture::maxHeight)
        throw std::invalid_argument("A sky picture has 4 to 8192 columns and 2 to 4096 rows");
    size_t texels = 0;
    uint32_t levels = 0;
    for (uint32_t w = sky.width, h = sky.height;; w = std::max(1u, w / 2), h = std::max(1u, h / 2)) {
        texels += size_t(w) * h;
        ++levels;
        if (w == 1 && h == 1)
            break;
    }
    if (sky.levels != levels || sky.rgb9e5.size() != texels)
        throw std::invalid_argument("A sky picture needs all its levels. Make it with makeSkyPicture");
}

// Give the picture and the baked light the same panorama and the same turn.
inline SkyPicture makeSkyPicture(uint32_t width, uint32_t height, std::span<const glm::vec3> radiance) {
    if (width < 4 || height < 2 || width > SkyPicture::maxWidth || height > SkyPicture::maxHeight)
        throw std::invalid_argument("A sky picture has 4 to 8192 columns and 2 to 4096 rows. Make this one smaller");
    if (radiance.size() != size_t(width) * height)
        throw std::invalid_argument("A sky picture needs one colour for each of its pixels");
    for (const auto& c : radiance)
        for (int i = 0; i < 3; ++i)
            if (!(c[i] >= 0 && std::isfinite(c[i])))
                throw std::invalid_argument("A sky picture holds finite colours of zero or more");
    SkyPicture out{width, height, 0, {}};
    out.rgb9e5.reserve(size_t(width) * height * 4 / 3 + 16);
    ibl::Level level{width, height, {radiance.begin(), radiance.end()}};
    for (;;) {
        for (const auto& c : level.texels)
            out.rgb9e5.push_back(glm::packF3x9_E1x5(glm::min(c, glm::vec3(65408))));
        ++out.levels;
        if (level.w == 1 && level.h == 1)
            break;
        level = level.reduce();
    }
    return out;
}
inline SkyPicture makeSkyPicture(const Panorama& p) { return makeSkyPicture(p.width, p.height, p.pixels); }

// Turn the picture about the vertical axis, in whole columns. A quarter turn (pi / 2) moves what
// stood at +X to +Z. Do this before makeSkyPicture and bakeEnvironment, so both agree.
inline void turnPanorama(Panorama& p, float radians) {
    if (!p.width || p.pixels.size() != size_t(p.width) * p.height || !std::isfinite(radians))
        throw std::invalid_argument("turnPanorama needs a whole panorama and a finite angle");
    const double turns = double(radians) / (2 * std::numbers::pi);
    const auto shift = uint32_t(std::llround((turns - std::floor(turns)) * p.width)) % p.width;
    for (uint32_t y = 0; y < p.height; ++y) {
        const auto row = p.pixels.begin() + std::ptrdiff_t(size_t(y) * p.width);
        std::rotate(row, row + (p.width - shift), row + p.width);
    }
}

// Read a Radiance .hdr panorama, the format most sky libraries offer. Rows run from the top and
// columns from the left (-Y H +X W), which is how tools write them.
inline Panorama readRadianceHdr(std::span<const std::byte> bytes, std::string_view name = "sky.hdr") {
    const auto fail = [&](const std::string& why) -> void {
        throw std::runtime_error(std::string(name) + ": " + why + ". Export it again as a Radiance .hdr panorama");
    };
    size_t at = 0;
    const auto line = [&] {
        std::string out;
        while (at < bytes.size() && bytes[at] != std::byte('\n') && out.size() < 512)
            out.push_back(char(bytes[at++]));
        if (at >= bytes.size() || bytes[at] != std::byte('\n'))
            fail("the header is damaged");
        ++at;
        if (!out.empty() && out.back() == '\r')
            out.pop_back();
        return out;
    };
    if (!line().starts_with("#?"))
        fail("this is not a Radiance file");
    float exposure = 1;
    for (std::string text = line(); !text.empty(); text = line()) {
        if (text.starts_with("FORMAT=") && text != "FORMAT=32-bit_rle_rgbe")
            fail("the colours are stored as " + text.substr(7) + ", not as RGB");
        if (text.starts_with("EXPOSURE=")) { // Files hold radiance times each exposure in turn.
            float value = 0;
            const auto* first = text.data() + 9;
            const auto* last = text.data() + text.size();
            while (first != last && *first == ' ')
                ++first;
            if (std::from_chars(first, last, value).ec != std::errc{} || !(value > 0))
                fail("the exposure is not a number above zero");
            exposure *= value;
        }
    }
    const auto size = line();
    Panorama out;
    {
        const auto number = [&](size_t from, uint32_t& value) {
            const auto end = std::from_chars(size.data() + from, size.data() + size.size(), value);
            return end.ec == std::errc{} ? size_t(end.ptr - size.data()) : std::string::npos;
        };
        const auto middle = size.starts_with("-Y ") ? number(3, out.height) : std::string::npos;
        if (middle == std::string::npos || size.compare(middle, 4, " +X ") != 0 || number(middle + 4, out.width) != size.size())
            fail("the size line reads \"" + size + "\" in place of \"-Y height +X width\"");
    }
    if (out.width < 4 || out.height < 2 || out.width > 16384 || out.height > 8192)
        fail("the picture is " + std::to_string(out.width) + " by " + std::to_string(out.height) + " pixels");
    const auto need = [&](size_t n) {
        if (n > bytes.size() - at)
            fail("the file ends early");
    };
    const auto byte = [&] { return std::to_integer<uint8_t>(bytes[at++]); };
    if (out.width < 8 || out.width > 32767)
        need(size_t(out.width) * out.height * 4);
    else
        need(size_t(out.height) * 4);
    out.pixels.resize(size_t(out.width) * out.height);
    std::vector<uint8_t> row(size_t(out.width) * 4);
    for (uint32_t y = 0; y < out.height; ++y) {
        need(4);
        const bool runs = out.width >= 8 && out.width < 32768 && bytes[at] == std::byte(2) && bytes[at + 1] == std::byte(2) &&
                          (std::to_integer<unsigned>(bytes[at + 2]) << 8 | std::to_integer<unsigned>(bytes[at + 3])) == out.width;
        if (runs) {
            at += 4;
            for (uint32_t channel = 0; channel < 4; ++channel)
                for (uint32_t x = 0; x < out.width;) {
                    need(2);
                    uint32_t count = byte();
                    const bool same = count > 128;
                    count -= same ? 128 : 0;
                    if (!count || count > out.width - x)
                        fail("row " + std::to_string(y) + " is damaged");
                    if (same) {
                        const auto value = byte();
                        for (uint32_t i = 0; i < count; ++i)
                            row[size_t(x++) * 4 + channel] = value;
                    } else {
                        need(count);
                        for (uint32_t i = 0; i < count; ++i)
                            row[size_t(x++) * 4 + channel] = byte();
                    }
                }
        } else {
            need(row.size());
            for (auto& value : row)
                value = byte();
        }
        for (uint32_t x = 0; x < out.width; ++x) {
            const auto* p = row.data() + size_t(x) * 4;
            if (p[3])
                out.pixels[size_t(y) * out.width + x] =
                    glm::vec3(p[0], p[1], p[2]) * (std::ldexp(1.f, int(p[3]) - 136) / exposure);
        }
    }
    for (const auto& c : out.pixels)
        for (int i = 0; i < 3; ++i)
            if (!std::isfinite(c[i]))
                fail("a colour is too bright to read");
    return out;
}
// The same from a file.
inline Panorama loadRadianceHdr(const std::filesystem::path& path) {
    const auto name = path.filename().string();
    render::detail::InputFile file(path);
    std::vector<std::byte> bytes(static_cast<std::size_t>(file.size()));
    if (!file || !file.read(bytes.data(), bytes.size()))
        throw std::runtime_error(name + ": the file cannot be opened");
    return readRadianceHdr(bytes, name);
}

} // namespace engine::materials
