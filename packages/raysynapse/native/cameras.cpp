#include "cameras.hpp"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <optional>
#include <span>
#include <stdexcept>

namespace package {
using namespace raysynapse;
using emscripten::val;

namespace {
template <class T> Address address(const T& value) { return reinterpret_cast<Address>(&value); }

// src/options.ts reads and writes an optional point with its mark behind the three numbers.
void checkOptional() {
    std::optional<glm::vec3> point;
    const auto mark = [&] { return reinterpret_cast<const unsigned char*>(&point)[12]; };
    static_assert(sizeof(point) == 16);
    const auto empty = mark();
    point.emplace(1.f);
    if (empty != 0 || mark() != 1)
        throw std::logic_error("std::optional has another layout. Change the kind point in src/options.ts");
}
} // namespace

Cameras::Cameras(stage::Stage& scene, gpu::Effects& look) : stage(scene), effects(look) { checkOptional(); }
Cameras::~Cameras() = default;

Address Cameras::cameraRoot(const std::string& name) {
    if (name == "comfort")
        return address(director.comfort);
    if (name == "cameraState")
        return address(proposed);
    if (name == "offer")
        return address(how);
    if (name == "cameraRoom") {
        using D = camera::Director;
        static_assert(offsetof(D, hold) == offsetof(D, margin) + 4 && offsetof(D, back) == offsetof(D, margin) + 8);
        return address(director.margin);
    }
    return 0;
}
unsigned Cameras::makeOrbit() { return orbits.emplace_back(), unsigned(orbits.size() - 1); }
Address Cameras::orbitAt(unsigned orbit) { return address(orbits.at(orbit)); }
Address Cameras::bodiesAt(unsigned count) {
    if (bodies.size() < count)
        bodies.resize(count);
    return reinterpret_cast<Address>(bodies.data());
}
Address Cameras::updateOrbit(unsigned orbit, double teleports, unsigned others, float x, float y, float z, float radius, float right, float up, float seconds) {
    proposed = orbits.at(orbit).update({{x, y, z}, std::uint64_t(teleports), radius}, {right, up}, seconds, std::span(bodies).first(others));
    return address(proposed);
}
unsigned Cameras::makeFilm(unsigned shots) {
    reels.push_back({std::vector<std::vector<camera::Key>>(shots), std::vector<camera::Shot>(shots), {}});
    return unsigned(reels.size() - 1);
}
Address Cameras::filmShot(unsigned film, unsigned shot, unsigned keys) {
    auto& r = reels.at(film);
    r.keys.at(shot).assign(keys, {});
    r.shots[shot].keys = r.keys[shot];
    return address(r.shots[shot]);
}
Address Cameras::filmKeys(unsigned film, unsigned shot) { return reinterpret_cast<Address>(reels.at(film).keys.at(shot).data()); }
float Cameras::finishFilm(unsigned film) {
    auto& r = reels.at(film);
    r.film = camera::Film(r.shots);
    return r.film.length();
}
float Cameras::filmTime(unsigned film) const { return reels.at(film).film.time(); }
unsigned Cameras::filmShown(unsigned film) const { return unsigned(reels.at(film).film.shot()); }
bool Cameras::filmPlays(unsigned film) const { return reels.at(film).film.playing(); }
void Cameras::playFilm(unsigned film, float seconds) { reels.at(film).film.play(seconds); }
void Cameras::stopFilm(unsigned film) { reels.at(film).film.stop(); }
void Cameras::updateFilm(unsigned film, float seconds) { reels.at(film).film.update(seconds); }
bool Cameras::filmPassed(unsigned film, float seconds) const { return reels.at(film).film.passed(seconds); }
Address Cameras::filmState(unsigned film) { return address(proposed = reels.at(film).film.state()); }
unsigned Cameras::makeRail(Address points, unsigned count) {
    rails.emplace_back(std::span(reinterpret_cast<const glm::vec3*>(points), count));
    return unsigned(rails.size() - 1);
}
float Cameras::railLength(unsigned rail) const { return rails.at(rail).length(); }
Address Cameras::railAt(unsigned rail, float metres) { return address(spot = rails.at(rail).at(metres)); }
float Cameras::railNearest(unsigned rail, float x, float y, float z) const { return rails.at(rail).nearest({x, y, z}); }
Address Cameras::lookAt(float x, float y, float z, float tx, float ty, float tz, float roll) {
    return address(proposed = camera::look({x, y, z}, {tx, ty, tz}, {}, roll));
}
Address Cameras::withinPlace(float x, float y, float z, float qx, float qy, float qz, float qw) {
    const auto place = glm::translate(glm::mat4(1), {x, y, z}) * glm::mat4_cast(glm::normalize(glm::quat(qw, qx, qy, qz)));
    return address(proposed = camera::within(place, proposed));
}
unsigned Cameras::nameCamera(const std::string& name) { return cameraNames.push_back(name), unsigned(cameraNames.size() - 1); }
void Cameras::offerCamera(unsigned camera) {
    how.name = cameraNames.at(camera).c_str();
    director.offer(camera, proposed, how);
}
void Cameras::ignoreWalls(Address objects, unsigned count) {
    const auto* ids = reinterpret_cast<const double*>(objects);
    ignored.assign(ids, ids + count);
}
void Cameras::setWalls(bool scene, val ask) {
    if (scene)
        director.walls = [this](const render::Ray& ray) {
            const auto solid = [this](stage::Object object) { // A handle crosses as one double, as in bridge.cpp.
                return std::ranges::find(ignored, double(object.slot) + double(object.version) * 4294967296.) == ignored.end();
            };
            const auto hit = stage.pick(ray, solid);
            return hit ? hit->distance : ray.distance;
        };
    else if (!ask.isNull())
        director.walls = [ask](const render::Ray& ray) {
            const auto &from = ray.origin, &way = ray.direction;
            return ask(from.x, from.y, from.z, way.x, way.y, way.z, ray.distance).as<float>();
        };
    else
        director.walls = nullptr;
}
Address Cameras::stepCameras(float seconds, unsigned width, unsigned height, float nearClip, float farClip) {
    director.nearClip = nearClip;
    director.farClip = farClip;
    director.step(seconds);
    const auto frame = director.frame(width, height);
    if (!frame.number)
        return 0;
    const auto& lens = frame.camera;
    const float room = director.room();
    shown = {double(frame.number), lens.eye, lens.forward, lens.up, lens.fovY, lens.orthoHeight, room > 0 ? room : 10, 0};
    // While no lens blurs, focus and motion blur belong to the page.
    auto& finish = effects.finish;
    const bool blurs = frame.blur.defocus > 0 || frame.blur.shutter > 0;
    if (blurs && !blurred)
        sharp = {finish.focusDistance, finish.defocus, finish.shutter, finish.maxBlurPixels};
    if (blurs || blurred)
        finish.blur(blurs ? frame.blur : sharp);
    shown.touched = blurs != blurred;
    blurred = blurs;
    return address(shown);
}
void Cameras::shakeCamera(float strength) { director.shake(strength); }
void Cameras::cutCameras() { director.cut(); }
Address Cameras::shownCamera() const { return address(director.shown()); }
bool Cameras::cameraLives(unsigned camera) const { return director.live(camera); }
float Cameras::cameraProgress() const { return director.progress(); }
unsigned Cameras::cameraChange() const { return unsigned(director.changed()); }
float Cameras::cameraPulled() const { return director.pulled(); }
float Cameras::cameraDistance() const { return director.room(); }
std::string Cameras::whyCamera() const { return director.why(); }
} // namespace package
