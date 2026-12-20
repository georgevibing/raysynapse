// SPDX-License-Identifier: MIT
#pragma once
#include "../render/scene.hpp"
#include <stdexcept>

namespace engine::gpu::detail {
// glTF uses RGB of the colour image and linear alpha of the scalar image, with
// the same UVs and sampler. Keep every authored mip. Missing maps mean white.
// Other sizes and formats take the independent-map shader, without resampling.
inline bool packable(const render::Texture *colour,
                     const render::Texture *scalar) {
  const auto bytes = [](const render::Texture *t) {
    return !t || t->format == render::Format::rgba8 ||
           t->format == render::Format::srgb8;
  };
  return bytes(colour) && bytes(scalar) &&
         (!colour || !scalar ||
          (colour->width == scalar->width && colour->height == scalar->height &&
           colour->levels == scalar->levels &&
           colour->bytes.size() == scalar->bytes.size()));
}

inline render::Texture packLobePair(const render::Texture *colour,
                                    const render::Texture *scalar) {
  if ((!colour && !scalar) || !packable(colour, scalar))
    throw std::invalid_argument(
        "Quality::lobes needs independent textures for this map pair");
  auto result = colour ? *colour : *scalar;
  if (result.bytes.empty() || result.bytes.size() % 4)
    throw std::invalid_argument("Quality::lobes needs complete RGBA texels");
  for (size_t i = 0; i < result.bytes.size(); i += 4) {
    if (!colour)
      result.bytes[i] = result.bytes[i + 1] = result.bytes[i + 2] = 255;
    result.bytes[i + 3] = scalar ? scalar->bytes[i + 3] : 255;
  }
  return result;
}
} // namespace engine::gpu::detail
