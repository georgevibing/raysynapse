#pragma once

#include <engine/render/camera.hpp>
#include <engine/render/photometry.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <optional>
#include <span>
#include <stdexcept>
#include <utility>

// Cameras for a game: what a camera is, how it moves and how it follows. GLM only, no allocation.
// Lengths are in metres, times in seconds, angles in radians and focal lengths in millimetres.
// A yaw of 0 looks along -Z and a positive one turns right. A positive pitch looks up.
namespace engine::camera {
using render::Perspective;

// `settle` means the same everywhere: the seconds until 99% of a sudden gap is closed. Zero is rigid.
// The result is the same at every frame rate, also with uneven frames, because the motion is solved
// for the length of the frame while the goal moves in a straight line. A goal at a steady speed is
// followed 0.3 * settle seconds behind.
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

// The glass of a camera. The angle of view follows from the focal length and the height of the sensor,
// so the two never disagree. The default sees 0.75 radians, 43 degrees, from the bottom to the top.
struct Lens {
    float focal = 30.4857f; // Focal length in millimetres. Longer is closer.
    float sensor = 24;     // Height of the sensor in millimetres. 24 is a full-frame photo camera.
    // The narrowest picture that must fit, as width / height. In a narrower window the view opens up
    // until its full width shows. 16.f / 9 always shows a whole wide shot. 0 keeps the height only.
    float frame = 0;
    // The f-number. 2 blurs what is out of focus a lot and 16 hardly. 0 keeps everything sharp.
    float stop = 0;
    // How long a picture is exposed, as the angle of a film shutter at 24 pictures a second. 180 is the
    // look of cinema, 1/48 s, at any frame rate. 0 draws no motion blur.
    float shutter = 0;

    // Aperture and shutter never change the brightness by themselves. To let them, set
    // lighting.exposure = lens.photo(400).exposure().
    [[nodiscard]] render::photometry::Camera photo(double iso = 100, double compensation = 0) const {
        return {.aperture = stop, .seconds = shutter / (360. * 24), .iso = iso, .compensation = compensation};
    }
    [[nodiscard]] float fov() const { return 2 * std::atan(sensor / (2 * focal)); }
    // The same lens with this vertical angle in radians.
    [[nodiscard]] Lens fov(float radians) const {
        auto lens = *this;
        lens.focal = sensor / (2 * std::tan(radians * .5f));
        return lens;
    }
};

// One camera for one frame. A rig, a list of keys or your own code can make it.
struct State {
    glm::vec3 eye{0, 2, 6};
    float yaw = 0, pitch = 0;
    float roll = 0; // Leans the camera to the right.
    Lens lens{};
    float orthoHeight = 0; // A positive height in metres draws without perspective.
    // The point the camera turns around. A blend between two cameras around one point curves around it.
    std::optional<glm::vec3> pivot{};
    // What must stay in sight when it is not in the middle, like the player in a fight. Without it the pivot must.
    std::optional<glm::vec3> sight{};
    // The point in the world that is sharp when the lens has a stop. Without it the one in sight is.
    std::optional<glm::vec3> focus{};
    float handheld = 0; // 1 moves the picture like a camera on a shoulder. 0 is a tripod.
    bool walls = false; // Keep `sight` in sight. Director::walls says what is in the way.
    std::uint64_t jumps = 0; // Raise it when this camera jumps to another place. The picture then cuts.

    [[nodiscard]] glm::vec3 forward() const {
        return {std::cos(pitch) * std::sin(yaw), std::sin(pitch), -std::cos(pitch) * std::cos(yaw)};
    }
    // The columns point right, up and back.
    [[nodiscard]] glm::mat3 axes() const {
        const float sy = std::sin(yaw), cy = std::cos(yaw), sp = std::sin(pitch), cp = std::cos(pitch);
        const glm::vec3 side(cy, 0, sy), top(-sp * sy, cp, sp * cy);
        const float s = std::sin(roll), c = std::cos(roll);
        return {side * c - top * s, top * c + side * s, -forward()};
    }
    // How far in front of the camera it is sharp, in metres. 0 when there is nothing to focus on.
    [[nodiscard]] float focusing() const {
        const auto& sharp = focus ? focus : sight ? sight : pivot;
        return sharp ? std::max(glm::dot(*sharp - eye, forward()), 0.f) : 0;
    }
    // The blur of the lens in a picture of this size, `seconds` after the one before.
    [[nodiscard]] render::LensBlur blur(float height, float aspect, float seconds) const {
        // At most 9% of the height, so that a wide blur looks alike at every resolution up to 1440 lines.
        render::LensBlur b{.maxBlurPixels = std::clamp(height * .09f, 1.f, render::LensBlur::widest)};
        if (const float far = focusing(); lens.stop > 0 && far > 0 && !(orthoHeight > 0)) {
            const float open = lens.frame > aspect ? lens.frame / aspect : 1;
            const float metres = std::max(far, .002f * lens.focal); // Never closer than twice the focal length.
            const float radius = height * lens.focal * lens.focal /
                                 (2 * lens.stop * lens.sensor * open * (1000 * metres - lens.focal));
            b.focusDistance = metres;
            b.defocus = std::min(radius, render::LensBlur::widest);
            b.limited = radius > b.maxBlurPixels;
        }
        if (lens.shutter > 0 && seconds > 0)
            b.shutter = std::min(lens.shutter / (360 * 24 * seconds), render::LensBlur::longest);
        return b;
    }
    // What the renderer draws.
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

// Your own camera. Its clip distances and window shape stay behind: the director sets them for all cameras.
[[nodiscard]] inline State from(const Perspective& own) {
    if (!own.valid())
        throw std::invalid_argument("The camera is not a valid Perspective");
    State s{.eye = own.eye, .pitch = std::asin(std::clamp(own.forward.y, -1.f, 1.f)), .orthoHeight = own.orthoHeight};
    // Straight up or down the top of the picture shows the way.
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

// What a camera follows. Give it the position that this frame draws.
struct Subject {
    glm::vec3 position{0};
    std::uint64_t teleports = 0;

    void move(glm::vec3 to) { position = to; }
    // The subject is somewhere else at once. Every camera that follows it jumps along and the picture cuts.
    void teleport(glm::vec3 to) {
        position = to;
        ++teleports;
    }
};

// Something that belongs in the picture beside the subject: an enemy, a friend, a goal.
struct Body {
    glm::vec3 position{0};
    float radius = 1; // Metres around the position that must show.
};

// Follows a subject and turns around it. A distance of 0 is a first-person view and a shoulder
// to the side looks past the subject.
struct Orbit {
    float distance = 4.6f;
    glm::vec3 shoulder{0};             // Moves the eye right, up and back, in the axes of the picture.
    float settle = .42f;               // How the camera trails the subject. Looking around never waits.
    float slack = 1.5f;                // It never trails further than this, however fast the subject.
    // Limits of the pitch. Looking up puts the eye below the subject. At .14 it stays above the ground
    // under a person of 1.7 m. For a first-person view use -1.5 and 1.5.
    float lowest = -1.3f, highest = .14f;
    float yaw = 0, pitch = -.35f;
    Lens lens{};
    bool walls = true; // Comes closer when something is in the way. See Director::walls.
    float roam = 0;    // The subject can move this far, in metres, before the camera follows.
    float recentre = 0; // Seconds without look input until it turns behind a moving subject. 0 never does.
    float gather = 1.2f;  // How softly it makes room for the others in the picture, as `settle`.
    float farthest = 20;  // It moves no further back than this for them. The subject stays in the picture.

    // Kept from frame to frame. Leave them alone.
    Smooth<glm::vec3> place, aside; // `aside` goes from the subject to the middle of the picture.
    Smooth<float> back;             // Metres further back than `distance`.
    glm::vec3 goal{0}, was{0};
    float idle = 0;
    std::uint64_t seen = 0, jumps = 0;

    // Once a frame, after the subject has moved. `turn` is the look input of this frame, in radians.
    // `others` belong in the picture too. Pass whoever counts in this frame: the camera eases in and out.
    [[nodiscard]] State update(const Subject& subject, glm::vec2 turn, float seconds, std::span<const Body> others = {}) {
        yaw = std::remainder(yaw + turn.x, 2 * std::numbers::pi_v<float>);
        pitch = std::clamp(pitch + turn.y, lowest, highest);
        const auto [middle, more] = around(subject.position, others);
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
    // Catches up with the subject at once.
    void snap() { place.started = false; }

  private:
    // The middle of a ball around everybody, from the subject, and how much further back shows all of it.
    [[nodiscard]] std::pair<glm::vec3, float> around(glm::vec3 subject, std::span<const Body> others) const {
        if (others.empty())
            return {glm::vec3(0), 0.f};
        constexpr float self = 1; // Metres around the subject that show.
        glm::vec3 low(-self), high(self);
        for (const auto& o : others) {
            const auto at = o.position - subject;
            low = glm::min(low, at - o.radius), high = glm::max(high, at + o.radius);
        }
        auto middle = (low + high) * .5f;
        float radius = glm::length(middle) + self;
        for (const auto& o : others)
            radius = std::max(radius, glm::distance(o.position - subject, middle) + o.radius);
        // A picture is at least `frame` times as wide as high. Without a frame it counts as square.
        const float half = std::tan(lens.fov() * .5f) * std::min(lens.frame > 0 ? lens.frame : 1, 1.f);
        const float share = half / std::sqrt(1 + half * half), side = glm::length(glm::vec2(shoulder));
        // What does not fit drops out at the far side, never the subject.
        const float most = std::max(std::max(farthest, distance) * share - side, self);
        if (radius > most) {
            const float far = glm::length(middle);
            middle *= far > most - self ? (most - self) / far : 1;
            radius = most;
        }
        return {middle, std::max((radius + side) / share - distance - shoulder.z, 0.f)};
    }
    // Turns behind a subject that walks, unless the player looks around. The further it walks to the side,
    // the faster. One that walks towards the camera does not turn it.
    void behind(glm::vec3 step, glm::vec2 turn, float seconds) {
        idle = turn == glm::vec2(0) ? idle + seconds : 0;
        const float pace = seconds > 0 ? std::hypot(step.x, step.z) / seconds : 0;
        if (!(recentre > 0) || !(idle > recentre) || !(pace > 0))
            return;
        // It sets off softly within half a second, and slower for a slow walk.
        const auto turned = [](float t) { return t < 0 ? 0 : t < .5f ? t * t : t - .25f; };
        const float time = (turned(idle - recentre) - turned(idle - recentre - seconds)) * std::min(pace / 3, 1.f);
        const float off = std::remainder(yaw - std::atan2(step.x, -step.z), 2 * std::numbers::pi_v<float>);
        // The exact way for the length of the frame, so that it is the same at every frame rate.
        const float left = 2 * std::atan(std::tan(std::clamp(off * .5f, -1.57f, 1.57f)) * std::exp(-1.5f * time));
        yaw = std::remainder(yaw + left - off, 2 * std::numbers::pi_v<float>);
    }
};

// Flies freely. Start it from the view on screen with begin(cameras.shown()).
struct Fly {
    glm::vec3 eye{0, 2, 6};
    float yaw = 0, pitch = 0;
    float speed = 5; // Metres per second.
    Lens lens{};

    void begin(const State& at) { eye = at.eye, yaw = at.yaw, pitch = std::clamp(at.pitch, -1.5f, 1.5f), lens = at.lens; }
    // `move` goes right, up and forward, each from -1 to 1.
    [[nodiscard]] State update(glm::vec3 move, glm::vec2 turn, float seconds) {
        yaw = std::remainder(yaw + turn.x, 2 * std::numbers::pi_v<float>);
        pitch = std::clamp(pitch + turn.y, -1.5f, 1.5f);
        State s{.eye = eye, .yaw = yaw, .pitch = pitch, .lens = lens};
        eye += (s.axes()[0] * move.x + glm::vec3(0, move.y, 0) + s.forward() * move.z) * (speed * seconds);
        s.eye = eye;
        return s;
    }
};
} // namespace engine::camera
