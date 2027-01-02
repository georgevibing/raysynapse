#pragma once

#include <raysynapse/render/camera.hpp>
#include <raysynapse/render/photometry.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <optional>
#include <span>
#include <stdexcept>
#include <utility>

// Camera state, lenses, smoothing and rigs for games. Depends on GLM only and does not allocate. Lengths are
// in metres, times in seconds, angles in radians and focal lengths in millimetres. Yaw 0 looks along -Z,
// positive yaw turns right and positive pitch looks up.
namespace raysynapse::camera {
using render::Perspective;

// Critically damped smoothing. `settle` is the time in seconds until 99% of a step is closed. Zero is rigid.
// The closed-form solution for a linearly moving goal makes the result independent of the frame rate. A goal
// at constant speed is followed with a delay of 0.3 * settle.
template <class T>
struct Smooth {
    T value{}, speed{}, goal{};
    bool started = false;

    void snap(const T& to) {
        value = goal = to;
        speed = T{};
        started = true;
    }
    const T& update(const T& to, float settle, float seconds) {
        if (!started) {
            snap(to);
        } else if (seconds > 0) {
            const T pace = (to - goal) / seconds;
            if (settle > 0) {
                const float rate = 6.63835f / settle; // (1 + x) exp(-x) = 0.01.
                const T lag = pace * (2 / rate), gap = value - goal + lag, push = speed - pace + gap * rate;
                const float left = std::exp(-rate * seconds);
                value = to - lag + (gap + push * seconds) * left;
                speed = pace + (push - (gap + push * seconds) * rate) * left;
            } else {
                value = to;
                speed = pace;
            }
            goal = to;
        }
        return value;
    }
};

// Lens and sensor. The field of view follows from the focal length and the sensor height. The default has a
// vertical field of view of 0.75 radians, 43 degrees.
struct Lens {
    float focal = 30.4857f; // Millimetres. Longer lenses have a narrower view.
    float sensor = 24;     // Sensor height in millimetres. 24 is full frame.
    // Minimum aspect ratio, width / height, that stays fully visible. In a narrower window the vertical field
    // of view increases to keep this width. 0 keeps the vertical field of view.
    float frame = 0;
    // Aperture as an f-number. Smaller values blur out-of-focus areas more. 0 disables depth of field.
    float stop = 0;
    // Exposure time as a shutter angle in degrees at 24 frames per second. 180 is the common cinema setting,
    // 1/48 s, at any display frame rate. 0 disables motion blur.
    float shutter = 0;

    // Aperture and shutter do not affect the brightness by themselves. For photographic exposure set
    // lighting.exposure = lens.photo(400).exposure().
    [[nodiscard]] render::photometry::Camera photo(double iso = 100, double compensation = 0) const {
        return {.aperture = stop, .seconds = shutter / (360. * 24), .iso = iso, .compensation = compensation};
    }
    [[nodiscard]] float fov() const { return 2 * std::atan(sensor / (2 * focal)); }
    // A copy with this vertical field of view in radians.
    [[nodiscard]] Lens fov(float radians) const {
        auto lens = *this;
        lens.focal = sensor / (2 * std::tan(radians * .5f));
        return lens;
    }
};

// Camera parameters of one frame, from a rig, a key sequence or custom code.
struct State {
    glm::vec3 eye{0, 2, 6};
    float yaw = 0, pitch = 0;
    float roll = 0; // Positive tilts to the right.
    Lens lens{};
    float orthoHeight = 0; // Height in metres of an orthographic view. 0 is perspective.
    // Orbit centre. Blends between two cameras with the same centre move on an arc around it.
    std::optional<glm::vec3> pivot{};
    // Point that must remain visible if it differs from the pivot. Defaults to the pivot.
    std::optional<glm::vec3> sight{};
    // Focus point if the lens has an aperture. Defaults to `sight`, then to `pivot`.
    std::optional<glm::vec3> focus{};
    float handheld = 0; // Strength of handheld sway. 0 is a tripod, 1 a shoulder camera.
    bool walls = false; // Avoid obstacles between `sight` and the eye. See Director::walls.
    std::uint64_t jumps = 0; // Increment when the camera moves discontinuously. The view then cuts.

    [[nodiscard]] glm::vec3 forward() const {
        return {std::cos(pitch) * std::sin(yaw), std::sin(pitch), -std::cos(pitch) * std::cos(yaw)};
    }
    // Columns: right, up and back.
    [[nodiscard]] glm::mat3 axes() const {
        const float sy = std::sin(yaw), cy = std::cos(yaw), sp = std::sin(pitch), cp = std::cos(pitch);
        const glm::vec3 side(cy, 0, sy), top(-sp * sy, cp, sp * cy);
        const float s = std::sin(roll), c = std::cos(roll);
        return {side * c - top * s, top * c + side * s, -forward()};
    }
    // Focus distance along the view direction in metres. 0 without a focus point.
    [[nodiscard]] float focusing() const {
        const auto& sharp = focus ? focus : sight ? sight : pivot;
        return sharp ? std::max(glm::dot(*sharp - eye, forward()), 0.f) : 0;
    }
    // Lens blur for an output of `height` pixels, `seconds` after the previous frame.
    [[nodiscard]] render::LensBlur blur(float height, float aspect, float seconds) const {
        // At most 9% of the height, so that the maximum blur scales with the resolution up to 1440 lines.
        render::LensBlur b{.maxBlurPixels = std::clamp(height * .09f, 1.f, render::LensBlur::widest)};
        if (const float far = focusing(); lens.stop > 0 && far > 0 && !(orthoHeight > 0)) {
            const float open = lens.frame > aspect ? lens.frame / aspect : 1;
            const float metres = std::max(far, .002f * lens.focal); // At least twice the focal length.
            const float radius = height * lens.focal * lens.focal /
                                 (2 * lens.stop * lens.sensor * open * (1000 * metres - lens.focal));
            b.focusDistance = metres;
            b.defocus = radius;
            b.limited = radius > b.maxBlurPixels;
        }
        if (lens.shutter > 0 && seconds > 0)
            b.shutter = lens.shutter / (360 * 24 * std::max(seconds, 1e-6f)); // A shorter time step would not stay finite.
        return b;
    }
    // The projection for the renderer.
    [[nodiscard]] Perspective view(float aspect, float nearClip = .05f, float farClip = 1000) const {
        const float open = lens.frame > aspect ? lens.frame / aspect : 1;
        return {eye, forward(), 2 * std::atan(open * lens.sensor / (2 * lens.focal)), aspect,
                nearClip, farClip, axes()[1], orthoHeight * open};
    }
};

// A camera at `eye` that looks at `target`.
[[nodiscard]] inline State look(glm::vec3 eye, glm::vec3 target, Lens lens = {}, float roll = 0) {
    const auto way = target - eye;
    const float length = glm::length(way);
    if (!(length > 0) || !std::isfinite(length))
        throw std::invalid_argument("A camera needs a target away from its eye");
    const bool level = std::abs(way.x) + std::abs(way.z) > 1e-6f * length;
    return {.eye = eye, .yaw = level ? std::atan2(way.x, -way.z) : 0,
            .pitch = std::asin(std::clamp(way.y / length, -1.f, 1.f)), .roll = roll, .lens = lens, .pivot = target};
}

// Converts a Perspective. Its clip distances and aspect ratio are not used, because the director sets them
// for all cameras.
[[nodiscard]] inline State from(const Perspective& own) {
    if (!own.valid())
        throw std::invalid_argument("The camera is not a valid Perspective");
    State s{.eye = own.eye, .pitch = std::asin(std::clamp(own.forward.y, -1.f, 1.f)), .orthoHeight = own.orthoHeight};
    // For vertical views the up vector determines the yaw.
    const float level = std::hypot(own.forward.x, own.forward.z);
    const auto way = level > 1e-4f ? own.forward : own.forward.y > 0 ? -own.up : own.up;
    s.yaw = std::atan2(way.x, -way.z);
    if (level > 1e-4f) {
        const auto axes = s.axes();
        s.roll = std::atan2(glm::dot(own.up, axes[0]), glm::dot(own.up, axes[1]));
    }
    if (!own.orthographic())
        s.lens = s.lens.fov(own.fovY);
    return s;
}

// The target of a follow camera. Use the position that is drawn in this frame.
struct Subject {
    glm::vec3 position{0};
    std::uint64_t teleports = 0;
    // Radius in metres around the position that must be visible while other objects are framed. Take it from the bounds
    // of the drawn model, for example half the distance between the two corners of stage::Stage::bounds.
    float radius = 1;

    void move(glm::vec3 to) { position = to; }
    // Moves the subject discontinuously. Following cameras jump with it and the view cuts.
    void teleport(glm::vec3 to) {
        position = to;
        ++teleports;
    }
};

// An additional object to keep in view, for example an opponent.
struct Body {
    glm::vec3 position{0};
    float radius = 1; // Radius in metres of the part that must be visible.
};

// Orbit camera that follows a subject. A distance of 0 gives a first-person view, a lateral shoulder offset
// an over-the-shoulder view.
struct Orbit {
    float distance = 4.6f;
    glm::vec3 shoulder{0};             // Eye offset right, up and back, in view axes.
    float settle = .42f;               // Settling time for following the subject. Look input is not smoothed.
    float slack = 1.5f;                // Maximum lag behind the subject in metres, added to `roam`.
    // Pitch limits. Positive pitch moves the eye below the subject. .14 keeps it above the ground for a
    // subject of 1.7 m. Use -1.5 and 1.5 for a first-person view.
    float lowest = -1.3f, highest = .14f;
    float yaw = 0, pitch = -.35f;
    Lens lens{};
    bool walls = true; // Avoid obstacles. See Director::walls.
    float roam = 0;    // Radius in metres in which the subject can move before the camera follows.
    float recentre = 0; // Seconds without look input before turning behind a moving subject. 0 disables it.
    float gather = 1.2f;  // Settling time for framing `others`.
    float farthest = 20;  // Maximum distance for framing `others`. The subject always stays in view.

    // Internal state between frames.
    Smooth<glm::vec3> place, aside; // `aside`: offset from the subject to the centre of the framing.
    Smooth<float> back;             // Additional distance for framing, metres.
    glm::vec3 goal{0}, was{0};
    float idle = 0;
    std::uint64_t seen = 0, jumps = 0;

    // Call once per frame, after the subject has moved. `turn` is the look input of this frame in radians.
    // `others` are also kept in view and may change at any time, because the framing is smoothed.
    [[nodiscard]] State update(const Subject& subject, glm::vec2 turn, float seconds, std::span<const Body> others = {}) {
        yaw = std::remainder(yaw + turn.x, 2 * std::numbers::pi_v<float>);
        pitch = std::clamp(pitch + turn.y, lowest, highest);
        const auto [middle, more] = around(subject, others);
        if (!place.started || seen != subject.teleports) {
            jumps += place.started;
            seen = subject.teleports;
            place.snap(goal = subject.position);
            aside.snap(middle);
            back.snap(more);
            idle = 0;
        } else {
            behind(subject.position - was, turn, seconds);
            const auto off = goal - subject.position;
            const float gone = glm::length(off);
            goal = gone > roam ? subject.position + off * (std::max(roam, 0.f) / gone) : goal;
            place.update(goal, settle, seconds);
            const auto trail = place.value - subject.position;
            if (const float far = glm::length(trail), most = slack + std::max(roam, 0.f); far > most)
                place.value = subject.position + trail * (most / far);
            aside.update(middle, gather, seconds);
            back.update(more, gather, seconds);
        }
        was = subject.position;
        const auto pivot = place.value + aside.value;
        State s{.yaw = yaw, .pitch = pitch, .lens = lens, .pivot = pivot, .sight = place.value,
                .walls = walls, .jumps = jumps};
        s.eye = pivot + s.axes() * (shoulder + glm::vec3(0, 0, distance + back.value));
        return s;
    }
    // Moves to the subject on the next update, without smoothing.
    void snap() { place.started = false; }

  private:
    // Centre of a bounding sphere of all objects relative to the subject, and the extra distance that shows
    // it.
    [[nodiscard]] std::pair<glm::vec3, float> around(const Subject& subject, std::span<const Body> others) const {
        if (others.empty())
            return {glm::vec3(0), 0.f};
        const float self = subject.radius;
        glm::vec3 low(-self), high(self);
        for (const auto& o : others) {
            const auto at = o.position - subject.position;
            low = glm::min(low, at - o.radius), high = glm::max(high, at + o.radius);
        }
        auto middle = (low + high) * .5f;
        float radius = glm::length(middle) + self;
        for (const auto& o : others)
            radius = std::max(radius, glm::distance(o.position - subject.position, middle) + o.radius);
        // The aspect ratio is at least `frame`. Without a frame assume at least a square.
        const float half = std::tan(lens.fov() * .5f) * std::min(lens.frame > 0 ? lens.frame : 1, 1.f);
        const float share = half / std::sqrt(1 + half * half), side = glm::length(glm::vec2(shoulder));
        // If the limit is exceeded, distant objects leave the view, not the subject.
        const float most = std::max(std::max(farthest, distance) * share - side, self);
        if (radius > most) {
            const float far = glm::length(middle);
            middle *= far > most - self ? (most - self) / far : 1;
            radius = most;
        }
        return {middle, std::max((radius + side) / share - distance - shoulder.z, 0.f)};
    }
    // Turns behind a moving subject in the absence of look input. The rate increases with lateral movement
    // and is zero for a subject that moves toward the camera.
    void behind(glm::vec3 step, glm::vec2 turn, float seconds) {
        idle = turn == glm::vec2(0) ? idle + seconds : 0;
        const float pace = seconds > 0 ? std::hypot(step.x, step.z) / seconds : 0;
        if (!(recentre > 0) || !(idle > recentre) || !(pace > 0))
            return;
        // Accelerates over half a second. The rate is proportional to the speed up to 3 m/s.
        const auto turned = [](float t) { return t < 0 ? 0 : t < .5f ? t * t : t - .25f; };
        const float time = (turned(idle - recentre) - turned(idle - recentre - seconds)) * std::min(pace / 3, 1.f);
        const float off = std::remainder(yaw - std::atan2(step.x, -step.z), 2 * std::numbers::pi_v<float>);
        // Closed-form solution, independent of the frame rate.
        const float left = 2 * std::atan(std::tan(std::clamp(off * .5f, -1.57f, 1.57f)) * std::exp(-1.5f * time));
        yaw = std::remainder(yaw + left - off, 2 * std::numbers::pi_v<float>);
    }
};

// Free-flight camera. begin(cameras.shown()) starts from the displayed view.
struct Fly {
    glm::vec3 eye{0, 2, 6};
    float yaw = 0, pitch = 0;
    float speed = 5; // Metres per second.
    Lens lens{};

    void begin(const State& at) { eye = at.eye, yaw = at.yaw, pitch = std::clamp(at.pitch, -1.5f, 1.5f), lens = at.lens; }
    // `move`: right, up and forward, each from -1 to 1.
    [[nodiscard]] State update(glm::vec3 move, glm::vec2 turn, float seconds) {
        yaw = std::remainder(yaw + turn.x, 2 * std::numbers::pi_v<float>);
        pitch = std::clamp(pitch + turn.y, -1.5f, 1.5f);
        State s{.eye = eye, .yaw = yaw, .pitch = pitch, .lens = lens};
        eye += (s.axes()[0] * move.x + glm::vec3(0, move.y, 0) + s.forward() * move.z) * (speed * seconds);
        s.eye = eye;
        return s;
    }
};
} // namespace raysynapse::camera
