// SPDX-License-Identifier: MIT
#pragma once
#include "../render/scene.hpp"
#include <stdexcept>

namespace raysynapse::gpu::detail {
// glTF uses RGB of the colour image and linear alpha of the scalar image, with
// the same UVs and sampler. Keep every authored mip. Missing maps mean white.
// One image for both is what the shader reads already, compressed or not. Two
// of other sizes or formats take the independent-map shader, without resampling.
inline bool packable(const render::Texture *colour,
                     const render::Texture *scalar) {
  const auto bytes = [](const render::Texture *t) {
    return !t || t->format == render::Format::rgba8 ||
           t->format == render::Format::srgb8;
  };
  return colour == scalar ||
         (bytes(colour) && bytes(scalar) &&
          (!colour || !scalar ||
           (colour->width == scalar->width && colour->height == scalar->height &&
            colour->levels == scalar->levels &&
            colour->byteCount() == scalar->byteCount())));
}

inline render::Texture packLobePair(const render::Texture *colour,
                                    const render::Texture *scalar) {
  if ((!colour && !scalar) || !packable(colour, scalar))
    throw std::invalid_argument(
        "Quality::lobes needs independent textures for this map pair");
  auto result = colour ? *colour : *scalar;
  result.materialize();
  render::Texture second{};
  if (!colour || scalar == colour) {
    scalar = &result;
  } else if (scalar && scalar->source) {
    second = *scalar;
    second.materialize();
    scalar = &second;
  }
  if (result.bytes.empty() || result.bytes.size() % 4)
    throw std::invalid_argument("Quality::lobes needs complete RGBA texels");
  for (size_t i = 0; i < result.bytes.size(); i += 4) {
    if (!colour)
      result.bytes[i] = result.bytes[i + 1] = result.bytes[i + 2] = 255;
    result.bytes[i + 3] = scalar ? scalar->bytes[i + 3] : 255;
  }
  return result;
}

// Clear coat strength in red and roughness in green. One image, or an image for one of the two,
// binds as it is: the material says which channels to read. Two images share one when neither
// has to be resampled or decoded.
inline bool coatPackable(const render::Texture *strength,
                         const render::Texture *roughness) {
  return !strength || !roughness || strength == roughness ||
         (strength->format == render::Format::rgba8 &&
          roughness->format == render::Format::rgba8 &&
          packable(strength, roughness));
}
inline render::Texture packCoatPair(const render::Texture &strength,
                                    const render::Texture &roughness) {
  if (!coatPackable(&strength, &roughness))
    throw std::invalid_argument(
        "Quality::lobes cannot put these two clear coat maps in one texture");
  auto result = strength;
  result.materialize();
  if (&strength == &roughness)
    return result;
  render::Texture second{};
  if (roughness.source) {
    second = roughness;
    second.materialize();
  }
  const auto &green = roughness.source ? second.bytes : roughness.bytes;
  if (result.bytes.empty() || result.bytes.size() % 4)
    throw std::invalid_argument("Quality::lobes needs complete RGBA texels");
  for (size_t i = 0; i < result.bytes.size(); i += 4)
    result.bytes[i + 1] = green[i + 1];
  return result;
}
} // namespace raysynapse::gpu::detail
