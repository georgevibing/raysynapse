// SPDX-License-Identifier: MIT
// What a world on the front page gives the shared player. The player in main.cpp owns the window or
// canvas, the clock, the device, free flight, captures and the choice of the quality tier. A world
// owns its scene, its light and its own route. Add one in its own folder:
//
//   examples/worlds/CMakeLists.txt     world(ID FOLDER)
//   examples/worlds/FOLDER/world.cmake its shaders and content files
//   examples/worlds/FOLDER/scene.hpp   namespace ID { std::unique_ptr<worlds::World> make(const worlds::Content&); }
//
// Everything that moves is a function of the time t in seconds. t = 18 looks like t = 0.
#pragma once
#include <raysynapse/device/pipeline.hpp>
#include <raysynapse/render/camera-shots.hpp>

#include <cstddef>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace worlds {

constexpr double loop = 18; // Seconds.

enum class Tier : unsigned { low, medium, high };

// Where to look from. speed is the pace of free flight in metres a second.
struct Pose {
  glm::vec3 eye{0, 1.7f, 0}, target{0, 1.7f, -1};
  float fov = 50; // Vertical, in degrees.
  float speed = 4;
  // The camera of a film, with its own lens. It sets all of the above except the speed.
  std::optional<raysynapse::camera::State> film;
  std::uint64_t shot = 0; // Shot number of a film. A change marks a cut.
};
// The camera of a film t seconds after its start, on something that moves in the world.
inline Pose filmed(raysynapse::camera::Film &film, double t, const glm::mat4 &place) {
  film.play(float(t));
  Pose pose;
  pose.film = raysynapse::camera::within(place, film.state());
  pose.shot = film.shot();
  pose.eye = pose.film->eye, pose.target = pose.eye + pose.film->forward();
  return pose;
}

struct View {
  double time = 0;       // Seconds in the loop, from 0 up to 18.
  float seconds = 0;     // Since the last frame. Zero while the picture stands still.
  unsigned width = 0, height = 0;
  bool cut = false;      // The last frame shows another place or time. Reset the temporal history.
  bool still = false;    // The time stands still and frames may gather detail.
  bool film = false;     // A film plays, not the route or a free flight.
  Tier tier = Tier::high;
  raysynapse::render::Perspective camera;
  raysynapse::render::LensBlur blur; // For Finish::blur. Only a film has one.
};

// The files that world.cmake lists, read by name.
class Content {
  std::filesystem::path folder;

public:
  explicit Content(std::filesystem::path f) : folder(std::move(f)) {}
  [[nodiscard]] std::filesystem::path path(std::string_view name) const { return folder / name; }
  [[nodiscard]] bool has(std::string_view name) const { return std::filesystem::exists(path(name)); }
  [[nodiscard]] std::vector<std::byte> read(std::string_view name) const {
    std::ifstream in(path(name), std::ios::binary | std::ios::ate);
    if (!in)
      throw std::runtime_error("Missing content file " + std::string(name) + ". Build the player again");
    std::vector<std::byte> bytes(std::size_t(in.tellg()));
    in.seekg(0);
    in.read(reinterpret_cast<char *>(bytes.data()), std::streamsize(bytes.size()));
    return bytes;
  }
};

class World {
public:
  virtual ~World() = default;
  // The device is made from this scene and this quality. Both must outlive it. The quality names
  // everything that any tier needs. select() then turns off what the tier leaves out.
  [[nodiscard]] virtual raysynapse::render::Scene &scene() = 0;
  [[nodiscard]] virtual raysynapse::gpu::Quality quality(Tier tier) = 0;
  // Called once for every new device and again when the tier changes. Return false when this
  // device cannot draw the tier. The player then makes a new one with quality(tier).
  virtual bool select(raysynapse::gpu::Pipeline &pipeline, Tier tier) = 0;
  // Advance everything to view.time, then draw one frame.
  virtual void draw(raysynapse::gpu::Pipeline &pipeline, const View &view) = 0;
  // The guided route, and other cameras for the film. An unknown name throws.
  [[nodiscard]] virtual Pose camera(double t, float aspect) const = 0;
  [[nodiscard]] virtual Pose shot(double t, float aspect, std::string_view variant) const {
    if (!variant.empty())
      throw std::invalid_argument("This world has no camera named " + std::string(variant));
    return camera(t, aspect);
  }
  // More members for the JSON state that tools read, such as ,"lamps":12
  [[nodiscard]] virtual std::string state() const { return {}; }
  // Work that prepares files for the build, started with --author. Not in the browser.
  virtual void author(const std::filesystem::path &output) {
    throw std::invalid_argument("This world has nothing to prepare for " + output.string());
  }
};

using Make = std::unique_ptr<World> (*)(const Content &);
} // namespace worlds
