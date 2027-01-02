#pragma once
// The cameras of the npm package: raysynapse::camera, called from src/cameras.ts. They run once a frame, so cameras.cpp is
// optimised for size and bridge.cpp for speed.
#include <raysynapse/device/pipeline.hpp>
#include <raysynapse/render/camera-director.hpp>
#include <raysynapse/render/camera-shots.hpp>
#include <raysynapse/stage/stage.hpp>

#include <emscripten/val.h>

#include <cstddef>
#include <deque>
#include <string>
#include <vector>

namespace package {
namespace camera = raysynapse::camera;
using Address = std::uintptr_t; // Into the module's heap.

// Result of stepCameras(). src/cameras.ts reads this layout.
struct Shown {
    double shot;
    glm::vec3 eye, forward, up;
    float fov, height, far; // far is the distance to the subject in metres.
    std::uint32_t touched;  // 1 when focus or motion blur started or ended.
};
static_assert(offsetof(Shown, eye) == 8 && offsetof(Shown, far) == 52 && offsetof(Shown, touched) == 56);

class Cameras {
  public:
    Cameras(raysynapse::stage::Stage& scene, raysynapse::gpu::Effects& look);
    ~Cameras();
    unsigned makeOrbit();
    Address orbitAt(unsigned orbit);
    Address bodiesAt(unsigned count);
    Address updateOrbit(unsigned orbit, double teleports, unsigned others, float x, float y, float z, float radius, float right, float up, float seconds);
    unsigned makeFilm(unsigned shots);
    Address filmShot(unsigned film, unsigned shot, unsigned keys);
    Address filmKeys(unsigned film, unsigned shot);
    float finishFilm(unsigned film);
    float filmTime(unsigned film) const;
    unsigned filmShown(unsigned film) const;
    bool filmPlays(unsigned film) const;
    void playFilm(unsigned film, float seconds);
    void stopFilm(unsigned film);
    void updateFilm(unsigned film, float seconds);
    bool filmPassed(unsigned film, float seconds) const;
    Address filmState(unsigned film);
    unsigned makeRail(Address points, unsigned count);
    float railLength(unsigned rail) const;
    Address railAt(unsigned rail, float metres);
    float railNearest(unsigned rail, float x, float y, float z) const;
    Address lookAt(float x, float y, float z, float tx, float ty, float tz, float roll);
    Address withinPlace(float x, float y, float z, float qx, float qy, float qz, float qw);
    unsigned nameCamera(const std::string& name);
    void offerCamera(unsigned camera);
    void ignoreWalls(Address objects, unsigned count);
    void setWalls(bool scene, emscripten::val ask);
    Address stepCameras(float seconds, unsigned width, unsigned height, float nearClip, float farClip);
    void shakeCamera(float strength);
    void cutCameras();
    Address shownCamera() const;
    bool cameraLives(unsigned camera) const;
    float cameraProgress() const;
    unsigned cameraChange() const;
    float cameraPulled() const;
    float cameraDistance() const;
    std::string whyCamera() const;

  protected:
    // Address of a struct by name, or 0 when it is unknown.
    Address cameraRoot(const std::string& name);

  private:
    struct Reel {
        std::vector<std::vector<camera::Key>> keys;
        std::vector<camera::Shot> shots;
        camera::Film film;
    };

    raysynapse::stage::Stage& stage;
    raysynapse::gpu::Effects& effects;
    camera::Director director;
    camera::State proposed; // The camera that is being made or offered.
    camera::Offer how;
    std::deque<camera::Orbit> orbits; // Deques keep the addresses that a page stores.
    std::deque<Reel> reels;
    std::deque<camera::Rail> rails;
    std::deque<std::string> cameraNames;
    std::vector<camera::Body> bodies;
    std::vector<double> ignored;
    glm::vec3 spot{};
    Shown shown{};
    raysynapse::render::LensBlur sharp; // Settings of the page, restored after a lens with blur.
    bool blurred = false;
};
} // namespace package
