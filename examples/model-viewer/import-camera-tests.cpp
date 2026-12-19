#include "import-camera.hpp"
#include <iostream>
#include <limits>
#include <stdexcept>

namespace {

void require(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}

void checkFraming() {
    // Looking straight down with screen up along +X and screen right along +Z.
    // This pose cannot be reconstructed from conventional orbit yaw and pitch.
    const model_viewer::ImportCamera source{{0, 3, 0}, {0, -1, 0}, {1, 0, 0},
                                             std::numbers::pi_v<float> / 2, 2, .5f, 4};
    const model_viewer::ModelBounds bounds{};
    const auto camera = source.view(bounds, 2).value();
    const auto point = camera.project({1, 1, 2}).value();
    require(point.inside && glm::distance(point.uv, glm::vec2(.75f, .25f)) < .00001f, "Vertical camera roll");
    require(!camera.project({0, 2.75f, 0})->inside && camera.project({0, 2.5f, 0})->inside &&
                camera.project({0, -1, 0})->inside && !camera.project({0, -2, 0})->inside,
            "Authored near and far clipping");
    const auto narrow = source.view(bounds, .5f).value();
    const auto wide = source.view(bounds, 3).value();
    require(glm::distance(narrow.halfExtent(), glm::vec2(2, 4)) < .00001f, "Portrait cropped horizontal FOV");
    require(wide.fovY == source.yfov && wide.aspect == 3, "Wide viewport changed vertical FOV");
    require(source.view(bounds, 2)->fovY == source.yfov, "A resize changed the source lens");

    auto adaptive = source;
    adaptive.aspect = adaptive.zfar = 0;
    const auto finite = adaptive.view(bounds, .5f).value();
    require(finite.fovY == source.yfov && finite.aspect == .5f && finite.farClip > 3 + bounds.radius,
            "Omitted aspect and far clip");
}

void checkInvalid() {
    const model_viewer::ImportCamera valid{{0, 0, 3}, {0, 0, -1}, {0, 1, 0}, 1, 1, .1f, 10};
    const auto reject = [&](auto edit) {
        auto bad = valid;
        edit(bad);
        require(!bad.view({}, 1), "Accepted invalid imported camera");
    };
    reject([](auto& c) { c.eye.x = std::numeric_limits<float>::infinity(); });
    reject([](auto& c) { c.forward.z = 0; });
    reject([](auto& c) { c.up = c.forward; });
    reject([](auto& c) { c.up.y = 2; });
    reject([](auto& c) { c.aspect = -1; });
    reject([](auto& c) { c.aspect = std::numeric_limits<float>::quiet_NaN(); });
    reject([](auto& c) { c.yfov = std::numbers::pi_v<float>; });
    reject([](auto& c) { c.yfov = 0; });
    reject([](auto& c) { c.znear = 0; });
    reject([](auto& c) { c.zfar = c.znear; });
    reject([](auto& c) { c.zfar = -1; });
    require(!valid.view({}, 0), "Accepted zero viewport aspect");
    auto wide = valid;
    wide.yfov = std::nextafter(std::numbers::pi_v<float>, 0.f);
    require(wide.view({}, 1) && !wide.view({}, .05f) && wide.view({}, 1),
            "An unrepresentable resize must leave the previous lens usable");
}

void checkFlight(const model_viewer::ImportCamera& source) {
    model_viewer::CameraController controller;
    const model_viewer::ModelBounds bounds{};
    const auto fixed = source.view(bounds, .75f).value();
    const auto sameFrame = [&](const auto& lens) {
        return fixed.view() == lens.view() && fixed.projection() == lens.projection();
    };
    model_viewer::ImportCamera::startFlight(controller);
    const auto start = source.resolve(controller, bounds, .75f, controller.flightYaw(), controller.flightPitch());
    require(sameFrame(start.value()), "Free flight changed the authored frame on entry");
    controller.webFly(1, 0, 0);
    const auto moved = source.resolve(controller, bounds, .75f, 0, 0).value();
    const auto right = glm::normalize(glm::cross(source.forward, source.up));
    require(glm::distance(moved.eye, fixed.eye + bounds.radius * right) < .00001f, "Local flight strafe");
    const auto turned = source.resolve(controller, bounds, .75f, .4f, .1f).value();
    require(turned.valid() && glm::dot(turned.forward, fixed.forward) < .99f, "Local flight turn");
    controller.webFly(0, 0, 0);
    require(sameFrame(source.resolve(controller, bounds, .75f, .4f, .1f).value()), "Flight return drift");
}

} // namespace

int main() try {
    checkFraming();
    checkInvalid();
    checkFlight({{0, 0, 3}, {0, 0, -1}, {-.5f, .8660254f, 0}, glm::radians(15.f), 2, .5f, 4});
    checkFlight({{0, 3, 0}, {0, -1, 0}, {1, 0, 0}, 1, 2, .5f, 4});
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
