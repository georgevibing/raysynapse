// SPDX-License-Identifier: MIT
// Everything in Heliopause that the wind and the machine move about: dust, blown and falling sand, cables,
// sparks and arcs. All of it is still geometry whose shader works out where each piece is at time t.
#pragma once
#include "flight.hpp"
#include "land.hpp"

#include <raysynapse/stage/stage.hpp>

#include <random>

namespace heliopause {

// Materials that scene.hpp leaves out while nothing of them is to be seen: sand that the ring pulls in, and the wave.
inline constexpr std::string_view streamName = "Streams", waveName = "Streaks of the wave";

class Dust {
  stage::Model clouds, pulled, cables, sand, sparks;
  stage::Object arcs;

  struct Builder {
    render::Scene scene;
    void card(vec3 place, vec3 normal, vec4 color, vec2 from = {0, 0}, vec2 to = {1, 1}) {
      const auto first = std::uint32_t(scene.vertices.size());
      for (const vec2 corner : {vec2(from.x, from.y), vec2(to.x, from.y), vec2(to.x, to.y), vec2(from.x, to.y)})
        scene.vertices.push_back({place, normal, corner, vec4(1, 0, 0, 1), color});
      for (const auto k : {0u, 1u, 2u, 0u, 2u, 3u})
        scene.indices.push_back(first + k);
    }
    render::Scene finish(render::Material material, std::vector<render::Texture> pictures) {
      vec3 low(1e9f), high(-1e9f);
      for (const auto &v : scene.vertices)
        low = glm::min(low, v.position), high = glm::max(high, v.position);
      material.blend = true, material.doubleSided = true, material.unlit = true;
      scene.nodes.push_back({material.name});
      scene.materials.push_back(std::move(material));
      scene.textures = std::move(pictures);
      scene.draws.push_back({0, 0, 0, std::uint32_t(scene.indices.size()), low, high});
      return std::move(scene);
    }
  };

  // Points on the brink of the dunes: the ground has climbed with the wind and falls away steeply.
  static std::vector<vec3> brinks(const Land &land) {
    std::vector<vec3> out;
    for (float x = -70; x <= 78; x += 1.5f)
      for (float z = -40; z <= 72; z += .5f) {
        const float h = land.height(x, z), back = land.height(x, z - 1.5f), ahead = land.height(x, z + .5f), far = land.height(x, z + 1.5f);
        if (h > back && ahead > h - .16f && h - far > .45f)
          out.push_back({x, h, z}), z += 3;
      }
    return out;
  }

public:
  Dust(stage::Stage &stage, const Maps &maps, const Land &land, int dustShader, int cableShader) {
    std::mt19937 random(7);
    const auto any = [&](float a, float b) { return a + (b - a) * float(random() & 0xffffu) / 65535.f; };
    // Kinds as in dust.slang. Every random value gets a name first: compilers differ in the order in which
    // they work out the arguments of a call, and the dust must stand in the same places everywhere.
    const auto kind = [](int k) { return float(k) / 8; };
    Builder air;
    const auto on = [&](float x, float z, float up) { return vec3(x, land.height(x, z) + up, z); };
    for (int i = 0; i < 46; ++i) { // Veils between the camera and the mesas.
      const float a = any(-pi, pi), r = 10 + 60 * std::sqrt(any(0, 1));
      const vec3 place = on(r * std::sin(a), 8 + r * std::cos(a) * .9f, -.35f);
      const vec4 tone{kind(0), any(0, 1), any(.10f, .24f), float(i % 3 + 1) / 8};
      const vec3 size{any(12, 24), any(1.8f, 4.2f), any(5, 10)};
      air.card(place, size, tone);
    }
    for (int i = 0; i < 18; ++i) { // More at the feet of the gate.
      const float x = (i % 2 ? 1.f : -1.f) * any(5, 25);
      const vec4 tone{kind(0), any(0, 1), any(.18f, .34f), float(i % 3 + 1) / 8};
      const vec3 size{any(9, 16), any(2, 4.5f), any(2, 5)};
      air.card(on(x, any(7, 14), -.4f), size, tone);
    }
    for (const auto &p : brinks(land)) // Plumes off the crests.
      if (any(0, 1) < .8f) {
        const vec4 tone{kind(3), any(0, 1), any(.16f, .42f), 1.f / 8};
        const vec3 size{any(4, 9), any(.6f, 1.5f), any(.6f, 2.0f)};
        air.card(p - vec3(0, .28f, 0), size, tone);
      }
    for (int i = 0; i < 240; ++i) { // Clouds of the dust wave.
      const float a = pi / 2 + any(-2.5f, 2.5f), r = 9 + 64 * std::pow(any(0, 1), 1.15f);
      const vec4 tone{kind(1), any(0, 1), any(.65f, .95f), r / 100};
      const vec3 size{any(8, 14), any(2.4f, 4.4f), any(4, 9)}, place = on(r * std::cos(a), r * std::sin(a), -.35f);
      air.card(place, size, tone);
      for (auto v = air.scene.vertices.end() - 4; v != air.scene.vertices.end(); ++v)
        v->tangent = lightAt(land, place + vec3(0, .35f, 0));
    }
    sheets(air.scene, land, any);
    Builder pull; // A separate builder, because it is empty by day.
    streams(pull.scene, land, any);
    const auto split = std::uint32_t(pull.scene.indices.size());
    burst(pull.scene, land, any);
    air.card({0, gate.y, -3}, {28, 28, 0}, {kind(5), 0, .34f, 1.f / 8}); // Sun rays in the opening.
    // Sand runs over the edges of the foundations and off the rim.
    for (const vec4 &f : {vec4(-14.6f, 2.7f, 8.1f, 1.6f), vec4(-11.2f, 2.6f, 8.15f, .9f), vec4(-17.8f, 4.2f, 5.4f, 1.3f), vec4(-8.3f, 1.55f, 5.8f, 1.0f),
                          vec4(12.0f, 2.7f, 8.1f, 1.2f), vec4(15.2f, 2.7f, 8.1f, 1.7f), vec4(19.6f, 4.2f, 5.4f, 1.6f), vec4(9.0f, 1.55f, 5.8f, 1.1f),
                          vec4(16.2f, 22.0f, 3.4f, .5f), vec4(10.6f, 26.3f, 3.5f, .45f), vec4(-12.4f, 24.0f, 3.4f, .4f)})
      air.card({f.x, f.y, f.z}, {f.w, std::min(f.y + .4f, 9.f), 0}, {kind(2), any(0, 1), .55f, 1.f / 8});
    auto [threads, pictures] = maps.take("Dust");
    render::Material haze{.name = "Dust", .shader = dustShader, .displacement = 26};
    haze.orm = threads.orm;
    clouds = stage.load(air.finish(haze, pictures), "dust");
    haze.name = streamName;
    auto moving = pull.finish(haze, std::move(pictures));
    haze = moving.materials[0], haze.name = waveName;
    auto wave = moving.draws[0];
    wave.material = 1, wave.firstIndex = split, wave.indexCount -= split;
    moving.draws[0].indexCount = split;
    moving.materials.push_back(std::move(haze)), moving.draws.push_back(wave);
    pulled = stage.load(std::move(moving), "streams");
    (void)stage.spawn(pulled);
    (void)stage.spawn(clouds);

    // Cables under the walkways and the crown, some with a hook.
    render::Scene hung;
    const auto hang = [&](vec3 from, float length, bool hook) {
      const float seed = any(0, 1), wide = hook ? .028f : .018f, swings = std::round(18.f / (2.6f * std::sqrt(length)));
      const auto first = std::uint32_t(hung.vertices.size());
      constexpr std::uint32_t sides = 6, rows = 15;
      for (std::uint32_t r = 0; r < rows; ++r) {
        // The last four rings make the hook: a small block below the end.
        const bool block = r + 4 >= rows;
        const float share = block ? 1.002f + std::array{0.f, .02f, .26f, .28f}[r + 4 - rows] / length : float(r) / float(rows - 5);
        const float thick = !block ? wide : r + 4 == rows || r + 1 == rows ? .001f : hook ? .09f : wide * 1.2f;
        for (std::uint32_t k = 0; k <= sides; ++k) {
          const float a = 2 * pi * float(k) / sides;
          hung.vertices.push_back({from, {std::cos(a), 0, std::sin(a)}, {share, float(k) / sides}, vec4(1, 0, 0, 1), {seed, length / 8, thick / .2f, swings / 16}});
        }
      }
      for (std::uint32_t r = 0; r + 1 < rows; ++r)
        for (std::uint32_t k = 0; k < sides; ++k)
          for (const auto j : {0u, 1u, sides + 1, 1u, sides + 2, sides + 1})
            hung.indices.push_back(first + r * (sides + 1) + k + j);
    };
    for (const vec4 &c : {vec4(-7.6f, 3.9f, 1.4f, 1.7f), vec4(-6.2f, 3.9f, 1.7f, 1.1f), vec4(-5.2f, 3.9f, 1.4f, 2.3f), vec4(-8.4f, -2.0f, 1.8f, 1.2f), vec4(-7.2f, -2.0f, 1.6f, 1.9f),
                          vec4(6.4f, .2f, 1.7f, 2.0f), vec4(7.4f, .2f, 1.4f, 1.3f), vec4(8.8f, .2f, 1.7f, .9f), vec4(3.5f, 8.2f, 1.7f, 2.6f), vec4(4.6f, 8.2f, 1.5f, 1.6f),
                          vec4(5.6f, 8.2f, 1.9f, 1.0f), vec4(-2.4f, 9.6f, 1.1f, 1.5f), vec4(-.6f, 9.9f, 1.3f, 2.2f), vec4(1.3f, 9.8f, 1.0f, 1.2f)})
      hang(gate + vec3(c), c.w, c.w > 1.55f);
    vec3 low(1e9f), high(-1e9f);
    for (const auto &v : hung.vertices)
      low = glm::min(low, v.position), high = glm::max(high, v.position);
    hung.nodes.push_back({"Cables"});
    hung.materials.push_back({.name = "Cables", .shader = cableShader, .displacement = 4});
    hung.draws.push_back({0, 0, 0, std::uint32_t(hung.indices.size()), low, high});
    cables = stage.load(std::move(hung), "cables");
    (void)stage.spawn(cables);
    sand = stage.load(grains(land, cableShader, any), "grains");
    (void)stage.spawn(sand);

    // Sparks and arcs belong to the drive and turn with it. They live in the space of the ring.
    Builder fire;
    const auto rim = [](float r, float degrees, float z) { return vec3(r * std::cos(glm::radians(degrees)), r * std::sin(glm::radians(degrees)), z); };
    for (const float at : {8.f, 53.f, 98.f, 143.f, 173.f, 218.f, 308.f}) {
      const vec3 from = rim(13.0f, at + 1, 2.0f), out = glm::normalize(-rim(1, at, 0) + vec3(0, 0, .9f));
      const float place = any(0, 1);
      for (int i = 0; i < 46; ++i)
        fire.card(from, out, {kind(6), any(0, 1), place, float(9 + i % 8) / 64});
    }
    for (const int i : {1, 3, 6, 9, 11, 14, 18, 22}) {
      const vec3 a = rim(14.85f, 15.f * float(i) + 3.5f, 2.35f), b = rim(14.85f, 15.f * float(i) + 13.5f, 2.35f);
      const float seed = any(0, 1);
      constexpr int cuts = 22;
      const auto first = std::uint32_t(fire.scene.vertices.size());
      for (int k = 0; k <= cuts; ++k)
        for (const float side : {0.f, 1.f})
          fire.scene.vertices.push_back({glm::mix(a, b, float(k) / cuts), b - a, {float(k) / cuts, side}, vec4(1, 0, 0, 1), {kind(7), seed, 0, 0}});
      for (std::uint32_t k = 0; k < cuts; ++k)
        for (const auto j : {0u, 1u, 3u, 0u, 3u, 2u})
          fire.scene.indices.push_back(first + 2 * k + j);
    }
    sparks = stage.load(fire.finish({.name = "Sparks", .shader = dustShader, .displacement = 8}, {}), "sparks");
    arcs = stage.spawn(sparks);
  }

  void update(stage::Stage &stage, const worlds::View &view, const Beat &b, float drive) {
    const mat4 turned = glm::translate(mat4(1), gate) * glm::rotate(mat4(1), drive, vec3(0, 0, 1));
    (void)stage.move(arcs, turned);
    for (const auto model : {clouds, pulled, sand})
      for (auto &m : stage.materials(model))
        m.parameters = vec4(view.camera.eye, b.t);
    for (auto &m : stage.materials(sparks))
      m.parameters = vec4(vec3(glm::inverse(turned) * vec4(view.camera.eye, 1)), b.t);
  }
};
} // namespace heliopause
