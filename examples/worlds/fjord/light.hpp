// SPDX-License-Identifier: MIT
// The light of the surroundings, baked ahead. A bake at the start would take more than a second in the browser.
// around.bin holds the picture of the surroundings from author/surroundings.py. worlds.exe --world meridian --author FOLDER
// turns it into light.bin: the twelve tiles of a materials::Environment. A blurred tile needs few points, so each tile
// has the smallest side that still looks the same. The missing points come back between the stored ones.
#pragma once
#include <raysynapse/materials/environment.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <vector>

namespace meridian::baked {
using namespace raysynapse;
inline constexpr unsigned side = 256, tiles = 12, table = 11;
inline constexpr unsigned dropped = 3; // Dropped mantissa bits of a half float. The error is not visible.

// One tile with its border, three half numbers for each point.
struct Tile {
  unsigned size = 0;
  std::vector<std::uint16_t> points;
};

inline Tile cut(const materials::Environment &from, unsigned tile) {
  const unsigned s = from.width / 4;
  Tile out{s, std::vector<std::uint16_t>(3 * s * s)};
  for (unsigned y = 0; y < s; ++y)
    for (unsigned x = 0; x < s; ++x)
      for (unsigned c = 0; c < 3; ++c)
        out.points[3 * (y * s + x) + c] = std::uint16_t(std::min((from.rgba16f[materials::ibl::channel(s, tile, x, y) + c] + (1u << dropped >> 1)) >> dropped << dropped, 0x7bf8u));
  return out;
}

// Gives the tile its place in the full light and fills in the points between the stored ones.
inline void place(const Tile &tile, unsigned id, materials::Environment &to) {
  const unsigned s = tile.size;
  const auto at = [&](unsigned x, unsigned y) { return tile.points.data() + 3 * (y * s + x); };
  for (unsigned y = 0; y < side; ++y)
    for (unsigned x = 0; x < side; ++x) {
      auto *const out = to.rgba16f.data() + materials::ibl::channel(side, id, x, y);
      out[3] = 0x3c00;
      if (s == side) {
        std::copy_n(at(x, y), 3, out);
        continue;
      }
      if (x == 0 || y == 0 || x == side - 1 || y == side - 1)
        continue; // The border follows below.
      const auto find = [&](unsigned i, unsigned &low) {
        const float p = (float(i) - .5f) / float(side - 2) * float(s - 2) + .5f;
        low = std::min(unsigned(p), s - 2);
        return p - float(low);
      };
      unsigned i, j;
      const float u = find(x, i), v = find(y, j);
      // Half numbers in between are close to a power curve. For soft light that is as good as a straight line.
      for (unsigned c = 0; c < 3; ++c)
        out[c] = std::uint16_t(glm::mix(glm::mix(float(at(i, j)[c]), float(at(i + 1, j)[c]), u), glm::mix(float(at(i, j + 1)[c]), float(at(i + 1, j + 1)[c]), u), v) + .5f);
    }
  if (s != side)
    for (unsigned y = 0; y < side; ++y)
      for (unsigned x = 0; x < side; ++x)
        if (x == 0 || y == 0 || x == side - 1 || y == side - 1)
          std::copy_n(to.rgba16f.data() + materials::ibl::margin(side, id, x, y), 3, to.rgba16f.data() + materials::ibl::channel(side, id, x, y));
}

// Neighbours are alike, and so are the three colours. Only the differences are written: green first, then red and blue
// against green, each against what the points to the left and above suggest. gzip does the rest.
inline int guess(const std::vector<int> &v, unsigned s, unsigned x, unsigned y) {
  const int left = x ? v[y * s + x - 1] : 0, above = y ? v[(y - 1) * s + x] : 0;
  return x && y ? left + above - v[(y - 1) * s + x - 1] : left + above;
}
inline void write(const Tile &tile, std::vector<std::byte> &file) {
  const unsigned s = tile.size;
  std::vector<int> v(s * s);
  std::vector<std::byte> high;
  for (const unsigned c : {1u, 0u, 2u}) {
    for (unsigned i = 0; i < s * s; ++i)
      v[i] = (tile.points[3 * i + c] >> dropped) - (c == 1 ? 0 : tile.points[3 * i + 1] >> dropped);
    for (unsigned y = 0; y < s; ++y)
      for (unsigned x = 0; x < s; ++x) {
        const int step = v[y * s + x] - guess(v, s, x, y), code = step < 0 ? -2 * step - 1 : 2 * step;
        file.push_back(std::byte(code & 255)), high.push_back(std::byte(code >> 8));
      }
  }
  file.insert(file.end(), high.begin(), high.end());
}
inline Tile read(std::span<const std::byte> file, unsigned s) {
  Tile tile{s, std::vector<std::uint16_t>(3 * s * s)};
  std::vector<int> v(s * s);
  const auto *low = file.data(), *high = low + 3 * s * s;
  for (const unsigned c : {1u, 0u, 2u})
    for (unsigned y = 0; y < s; ++y)
      for (unsigned x = 0; x < s; ++x) {
        const int code = std::to_integer<int>(*low++) | std::to_integer<int>(*high++) << 8, step = code & 1 ? -(code + 1) / 2 : code / 2;
        const unsigned i = y * s + x;
        v[i] = guess(v, s, x, y) + step;
        tile.points[3 * i + c] = std::uint16_t((v[i] + (c == 1 ? 0 : tile.points[3 * i + 1] >> dropped)) << dropped);
      }
  return tile;
}

// light.bin: the exponent of the side of each tile, then the tiles.
inline materials::Environment unpack(std::span<const std::byte> file) {
  materials::Environment out{4 * side, 3 * side, std::vector<std::uint16_t>(std::size_t(4) * 12 * side * side)};
  std::size_t from = tiles;
  for (unsigned id = 0; id < tiles; ++id) {
    const unsigned s = file.size() > id ? 1u << (std::to_integer<unsigned>(file[id]) & 15) : 0;
    const std::size_t bytes = std::size_t(6) * s * s;
    if (s < 32 || s > side || file.size() < from + bytes)
      throw std::runtime_error("light.bin is not the light of the fjord. Run worlds --world meridian --author FOLDER again");
    place(read(file.subspan(from, bytes), s), id, out);
    from += bytes;
  }
  materials::validateEnvironment(out);
  return out;
}

// The largest and the mean difference of two tiles, as a share of the light that the tile holds.
inline std::array<float, 2> apart(const materials::Environment &a, const materials::Environment &b, unsigned id) {
  float most = 0, sum = 0, all = 0;
  for (unsigned y = 0; y < side; ++y)
    for (unsigned x = 0; x < side; ++x)
      for (unsigned c = 0; c < 3; ++c) {
        const auto p = materials::ibl::channel(side, id, x, y) + c;
        const float one = glm::unpackHalf2x16(a.rgba16f[p]).x, two = glm::unpackHalf2x16(b.rgba16f[p]).x;
        most = std::max(most, std::abs(one - two)), sum += std::abs(one - two), all += one;
      }
  const float n = float(side * side * 3);
  return {most / (all / n), sum / all};
}

// The picture of the surroundings, 512 x 256 colours with a shared exponent, to light.bin.
inline std::vector<std::byte> pack(std::span<const std::byte> around, float allowed = .02f) {
  constexpr unsigned h = 256, w = 2 * h;
  if (around.size() != 4 * w * h)
    throw std::runtime_error("around.bin is not 512 x 256 colours. Run author/surroundings.py again");
  std::vector<glm::vec3> pixels(w * h);
  for (std::size_t i = 0; i < pixels.size(); ++i) {
    const auto at = [&](std::size_t k) { return float(std::to_integer<unsigned>(around[4 * i + k])); };
    pixels[i] = glm::vec3(at(0), at(1), at(2)) * std::ldexp(1.f, int(at(3)) - 136);
  }
  std::array<materials::Environment, 3> bakes; // Sides 64, 128 and 256 with the same rays.
  for (unsigned i = 0; i < 3; ++i)
    bakes[i] = materials::bakeEnvironment(w, h, pixels, side >> (2 - i), 32);
  materials::Environment trial = bakes[2];
  std::vector<std::byte> file(tiles);
  for (unsigned id = 0; id < tiles; ++id)
    for (unsigned i = id == table ? 2 : 0; i < 3; ++i) {
      const Tile tile = cut(bakes[i], id);
      place(tile, id, trial);
      if (i < 2 && apart(bakes[2], trial, id)[1] > allowed)
        continue;
      file[id] = std::byte(6 + i);
      write(tile, file);
      break;
    }
  return file;
}
} // namespace meridian::baked
