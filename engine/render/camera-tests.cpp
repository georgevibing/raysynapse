#include "renderer.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using namespace engine::render;

constexpr float unbounded = std::numeric_limits<float>::infinity();
constexpr float notNumber = std::numeric_limits<float>::quiet_NaN();

void check(bool value, const char* message) {
    if (!value)
        throw std::runtime_error(message);
}

// Bitwise equality, so signed zeros and NaN payloads count as changes.
template <class T> bool same(const T& a, const T& b) {
    return std::memcmp(&a, &b, sizeof(T)) == 0;
}

bool finiteMatrix(const glm::mat4& m) {
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j)
            if (!std::isfinite(m[i][j]))
                return false;
    return true;
}

void rejects(auto operation, const char* message) {
    try {
        operation();
    } catch (const std::invalid_argument&) {
        return;
    }
    throw std::runtime_error(message);
}

// A rolled camera aiming across the X axis, so every axis is off its default.
Perspective rolled(float orthoHeight) {
    return {{-2, 5, 1}, {1, 0, 0}, 1.1f, 1, .2f, 25.f, {0, 0, 1}, orthoHeight};
}

// Top-left UV of a world point through any view projection.
glm::vec2 uvOf(const glm::mat4& viewProjection, glm::vec3 point) {
    const auto clip = viewProjection * glm::vec4(point, 1);
    return {.5f * clip.x / clip.w + .5f, .5f - .5f * clip.y / clip.w};
}

ViewInput input(Perspective camera, Sampling sampling = Sampling::temporal) {
    return {.camera = camera, .width = 640, .height = 360, .time = 1, .sampling = sampling};
}

void checkRoundTrip() {
    for (const float height : {0.f, 7.5f}) {
        auto lens = rolled(height);
        for (const float aspect : {.6f, 2.4f}) {
            lens.aspect = aspect;
            const auto vp = lens.projection() * lens.view();
            for (auto uv : {glm::vec2{0, 0}, glm::vec2{.5f, .5f}, glm::vec2{.8f, .3f}, glm::vec2{1, 1}}) {
                const auto ray = lens.ray(uv.x, uv.y);
                check(ray && std::abs(glm::length(ray->direction) - 1) < 1e-5f, "Unit pick direction");
                if (height > 0)
                    check(glm::distance(ray->direction, lens.forward) < 1e-6f &&
                              std::abs(ray->distance - (lens.farClip - lens.nearClip)) < 1e-5f,
                          "Parallel rays span the clip planes");
                for (const float t : {0.f, .37f, 1.f}) {
                    const auto point = ray->origin + ray->direction * (t * ray->distance);
                    const auto clip = vp * glm::vec4(point, 1);
                    const glm::vec3 expected{2 * uv.x - 1, 1 - 2 * uv.y, t};
                    if (t != .37f || height > 0)
                        check(glm::distance(glm::vec3(clip) / clip.w, expected) < 2e-5f,
                              "Ray endpoints reproject to the cursor and clip depth");
                    const auto placed = lens.project(point);
                    check(placed && glm::distance(placed->uv, uv) < 2e-5f, "Project returns the picked UV");
                    const auto forward = glm::dot(point - lens.eye, lens.forward);
                    check(std::abs(placed->depth - forward) < 1e-4f, "Depth measures along forward");
                    const bool edge = t == 0 || t == 1 || uv.x == 0 || uv.x == 1;
                    check(edge || placed->inside, "Interior points are inside");
                }
            }
        }
    }
    // An off-axis point reports forward depth, not Euclidean distance.
    const auto lens = rolled(0);
    const glm::vec3 point = lens.eye + glm::vec3(4, 1.5f, -.8f);
    const auto placed = lens.project(point);
    check(placed && std::abs(placed->depth - 4) < 1e-5f && placed->inside &&
              glm::distance(placed->uv, uvOf(lens.projection() * lens.view(), point)) < 1e-6f,
          "Off-axis depth and matrix agreement");
}

void checkPerspectiveLimits() {
    const Perspective lens{{0, 0, 0}, {0, 0, -1}, 1.f, 16.f / 9, .5f, 40};
    check(!lens.project({0, 0, 3}), "Behind the eye has no screen position");
    check(!lens.project({1, 0, 0}), "The eye plane has no screen position");
    const auto close = lens.project({0, 0, -.25f});
    check(close && !close->inside && glm::distance(close->uv, glm::vec2(.5f)) < 1e-6f,
          "Between eye and near clip projects but is clipped");
    const auto beyond = lens.project({0, 0, -41});
    check(beyond && !beyond->inside && beyond->depth == 41, "Beyond the far clip is clipped");
    const auto wide = lens.project({100, 0, -2});
    check(wide && !wide->inside && wide->uv.x > 1, "Offscreen UV is reported without clamping");
}

void checkOrthographic() {
    // Height 2, unit aspect, eye at the origin. The image spans [-1,1] exactly.
    Perspective lens{{0, 0, 0}, {0, 0, -1}, 0, 1, .5f, 10, {0, 1, 0}, 2};
    check(lens.valid() && lens.orthographic(), "Parallel lens accepts any finite fovY");
    const auto corner = lens.project({1, 1, -5});
    check(corner && corner->uv == glm::vec2(1, 0) && corner->depth == 5 && corner->inside,
          "The top-right edge is inside inclusively");
    const auto other = lens.project({-1, -1, -.5f});
    check(other && other->uv == glm::vec2(0, 1) && other->inside, "The bottom-left edge and near plane");
    const auto past = lens.project({1.001f, 0, -5});
    check(past && !past->inside && past->uv.x > 1, "Just past the edge is offscreen");
    const auto behind = lens.project({.5f, 0, 3});
    check(behind && !behind->inside && behind->depth == -3 && behind->uv == glm::vec2(.75f, .5f),
          "A parallel lens places points behind the eye as clipped");
    const auto a = lens.project({.3f, -.2f, -1}), b = lens.project({.3f, -.2f, -9});
    check(a && b && a->uv == b->uv, "Parallel projection ignores depth");
    const auto ray = lens.ray(1, 0);
    check(ray && glm::distance(ray->origin, glm::vec3(1, 1, -.5f)) < 1e-6f && ray->distance == 9.5f,
          "Corner ray starts on the near plane");

    // Resizing keeps the vertical extent. Aspect scales only the width.
    lens.aspect = 2;
    const auto top = lens.project({2, 1, -5});
    check(top && top->uv == glm::vec2(1, 0) && top->inside, "Wide aspect doubles the horizontal extent");
    const auto centre = lens.project({0, 0, -5});
    check(centre && centre->uv == glm::vec2(.5f), "The axis stays centred after resize");
}

void checkInputs() {
    const auto valid = rolled(3);
    auto bad = valid;
    for (const float height : {-1.f, notNumber, unbounded}) {
        bad.orthoHeight = height;
        check(!bad.valid() && !bad.ray(.5f, .5f) && !bad.project({}), "Invalid orthoHeight accepted");
        rejects([&] { detail::validate(input(bad)); }, "Renderer accepted an invalid orthoHeight");
    }
    bad = valid;
    bad.fovY = notNumber;
    check(!bad.valid(), "Nonfinite fovY accepted by a parallel lens");
    bad = valid;
    bad.orthoHeight = 3e38f;
    bad.aspect = 10;
    check(!bad.valid(), "Overflowing parallel width accepted");
    bad = rolled(0);
    bad.fovY = 0;
    check(!bad.valid(), "Zero field of view accepted by a perspective lens");
    bad = valid;
    bad.forward *= 2;
    check(!bad.valid() && !bad.ray(.5f, .5f), "Non-unit forward accepted");
    bad = valid;
    bad.up = bad.forward;
    check(!bad.valid() && !bad.project(bad.eye + bad.forward), "Degenerate up accepted");
    bad = valid;
    bad.nearClip = 0;
    check(!bad.valid(), "Zero near clip accepted");
    // Extents and matrices that overflow or collapse would split image, project and ray.
    const auto tiny = std::numeric_limits<float>::denorm_min();
    bad = valid;
    bad.aspect = tiny;
    check(!bad.valid() && !bad.ray(.5f, .5f) && !bad.project(bad.eye + bad.forward),
          "Collapsed width accepted");
    bad = valid;
    bad.orthoHeight = tiny;
    check(!bad.valid(), "Collapsed parallel height accepted");
    bad = valid;
    bad.nearClip = tiny;
    bad.farClip = 2 * tiny;
    check(!bad.valid(), "Parallel depth scale overflow accepted");
    bad = rolled(0);
    bad.fovY = 3;
    bad.aspect = 3e38f;
    check(!bad.valid(), "Overflowing perspective width accepted");
    bad = rolled(0);
    bad.nearClip = 1e30f;
    bad.farClip = 3e38f;
    check(!bad.valid(), "Overflowing perspective depth scale accepted");
    rejects([&] { detail::validate(input(bad)); }, "Renderer accepted an overflowing projection");
    check(!valid.project({notNumber, 0, 0}) && !valid.project({0, unbounded, 0}), "Nonfinite point accepted");
    check(!valid.ray(-.01f, 0) && !valid.ray(0, notNumber), "Invalid cursor accepted");
    detail::validate(input(valid));
}

void checkJitter() {
    Scene empty;
    for (const float height : {0.f, 4.f}) {
        const auto lens = rolled(height);
        Renderer<> renderer(empty);
        const auto steady = lens.projection() * lens.view();
        const glm::vec3 nearPoint = lens.eye + lens.forward * 1.f + glm::vec3(0, .3f, .2f);
        const glm::vec3 farPoint = lens.eye + lens.forward * 20.f + glm::vec3(0, -.4f, .1f);
        auto in = input(lens);
        glm::vec2 last{};
        for (unsigned sample = 1; sample <= 4; ++sample) {
            const auto& view = renderer.prepare(in).view;
            check(view.sample == sample && view.reset == (sample == 1), "Temporal samples advance");
            const auto shift = glm::vec2(view.jitter);
            // The image moves by the reported UV jitter at every depth, without shear.
            for (const auto point : {nearPoint, farPoint})
                check(glm::distance(uvOf(view.viewProjection, point) - uvOf(steady, point), shift) < 5e-6f,
                      "Jitter is a uniform image shift");
            // The image moves against the sample offset in NDC. Top-left UV flips Y.
            const auto offset = haltonJitter(sample);
            check(glm::distance(shift, glm::vec2(-offset.x / 640, offset.y / 360)) < 1e-7f,
                  "Halton jitter in UV");
            check(glm::distance(lens.project(nearPoint)->uv, uvOf(steady, nearPoint)) < 5e-6f,
                  "HUD projection ignores jitter");
            if (sample > 1)
                check(glm::vec2(view.jitter.z, view.jitter.w) == shift - last, "Jitter delta");
            if (height == 0) {
                // Bitwise equal to the original perspective formula, signed zeros included.
                auto legacy = lens.projection();
                legacy[2][0] += 2 * offset.x / 640;
                legacy[2][1] += 2 * offset.y / 360;
                check(same(view.viewProjection, legacy * lens.view()) &&
                          same(shift, glm::vec2(-.5f * legacy[2][0], .5f * legacy[2][1])),
                      "Perspective jitter changed");
            }
            last = shift;
        }
        in.sampling = Sampling::single;
        const auto& single = renderer.prepare(in).view;
        check(single.reset && single.jitter == glm::vec4(0) && single.viewProjection == steady,
              "Single sampling is unjittered");
        if (height == 0) {
            // The original unjittered default, including its signed zeros.
            const auto p = lens.projection();
            const glm::vec4 legacy(-.5f * p[2][0], .5f * p[2][1], 0, 0);
            check(same(single.jitter, legacy) && same(single.viewProjection, p * lens.view()),
                  "Unjittered perspective changed");
            in.sampling = Sampling::temporal;
            in.jitter = false;
            renderer.prepare(in);
            const auto& still = renderer.prepare(in).view;
            const glm::vec4 kept(legacy.x, legacy.y, legacy.x - legacy.x, legacy.y - legacy.y);
            check(!still.reset && same(still.jitter, kept) && same(still.viewProjection, p * lens.view()),
                  "Temporal frames without jitter changed");
        }
    }
}

// The previous height is zero on a first parallel frame and after a
// perspective frame. Both must reset without forming a zoom ratio.
void checkLensTransitions() {
    Scene empty;
    for (const auto sampling : {Sampling::temporal, Sampling::progressive}) {
        Renderer<> renderer(empty);
        auto in = input(rolled(4), sampling);
        const auto& first = renderer.prepare(in).view;
        check(first.reset && first.sample == 1 && finiteMatrix(first.viewProjection) &&
                  finiteMatrix(first.inverseVP) && first.previousVP == first.viewProjection &&
                  first.jitter.z == 0 && first.jitter.w == 0,
              "A first parallel frame starts a clean finite history");
        const auto& second = renderer.prepare(in).view;
        check(!second.reset && second.sample == 2, "A steady parallel view keeps history");

        in.camera.orthoHeight = 0;
        const auto& toPerspective = renderer.prepare(in).view;
        check(toPerspective.reset && toPerspective.sample == 1 && finiteMatrix(toPerspective.viewProjection),
              "Parallel to perspective resets");
        check(!renderer.prepare(in).view.reset, "A steady perspective view keeps history");

        in.camera.orthoHeight = 4;
        const auto& toParallel = renderer.prepare(in).view;
        check(toParallel.reset && toParallel.sample == 1 && finiteMatrix(toParallel.viewProjection) &&
                  toParallel.jitter.z == 0 && toParallel.jitter.w == 0,
              "Perspective to parallel resets without a zoom ratio");
        const auto switched = toParallel.viewProjection; // The packet is reused by the next prepare.
        const auto& after = renderer.prepare(in).view;
        check(!after.reset && after.sample == 2 && after.previousVP == switched,
              "History resumes after a lens switch");
    }
    // A lens switch within the translation and direction limits still resets.
    Renderer<> renderer(empty);
    auto in = input(rolled(0));
    renderer.prepare(in);
    in.camera.orthoHeight = 1e-3f;
    check(renderer.prepare(in).view.reset, "A tiny parallel lens after perspective resets");
    in.camera.orthoHeight = 1e5f;
    check(renderer.prepare(in).view.reset, "A huge zoom resets");
}

void checkHistory() {
    Scene empty;
    Renderer<> renderer(empty);
    auto in = input(rolled(4));
    check(renderer.prepare(in).view.reset, "First frame resets");
    const auto first = renderer.prepare(in).view.viewProjection;
    in.camera.eye.y += .1f;
    const auto& pan = renderer.prepare(in).view;
    check(!pan.reset && pan.previousVP == first, "A small pan keeps parallel history");
    in.camera.fovY = 2;
    check(!renderer.prepare(in).view.reset, "fovY is ignored by a parallel lens");
    in.camera.orthoHeight *= 1.01f;
    check(!renderer.prepare(in).view.reset, "A small zoom reprojects");
    in.camera.orthoHeight *= 1.05f;
    check(renderer.prepare(in).view.reset, "A large zoom resets");
    renderer.prepare(in);
    in.width *= 2;
    in.height *= 2;
    check(renderer.prepare(in).view.reset, "Resize resets parallel history");
    renderer.prepare(in);
    in.camera.orthoHeight = 0;
    in.camera.fovY = 1.1f;
    check(renderer.prepare(in).view.reset, "Switching to perspective resets");
    renderer.prepare(in);
    in.camera.orthoHeight = 4;
    check(renderer.prepare(in).view.reset, "Switching to parallel resets");
    in.sampling = Sampling::progressive;
    renderer.prepare(in);
    check(renderer.prepare(in).view.sample == 2, "Frozen parallel view accumulates");
    in.camera.orthoHeight *= 1.001f;
    check(renderer.prepare(in).view.sample == 1, "Any zoom restarts progressive accumulation");
    in.camera.fovY = .5f;
    check(renderer.prepare(in).view.sample == 2, "fovY does not restart a parallel accumulation");
    auto bad = in;
    bad.camera.orthoHeight = notNumber;
    rejects([&] { (void)renderer.prepare(bad); }, "Renderer accepted a NaN orthoHeight");
    check(renderer.prepare(in).view.sample == 3, "A rejected view consumed a sample");
}

// project and ray agree at extreme fields of view, aspects, heights and clip
// ratios. The axis-aligned pose keeps lateral offsets representable.
void checkExtremes() {
    const float nearClip = 1e-3f, farClip = 1e5f;
    const Perspective lenses[] = {
        {{0, 0, 0}, {0, 0, -1}, 1e-3f, 1e-3f, nearClip, farClip},
        {{0, 0, 0}, {0, 0, -1}, 3.1f, 1e3f, nearClip, farClip},
        {{0, 0, 0}, {0, 0, -1}, 0, 1e-3f, nearClip, farClip, {0, 1, 0}, 1e-3f},
        {{0, 0, 0}, {0, 0, -1}, 0, 1e3f, nearClip, farClip, {0, 1, 0}, 1e5f},
    };
    for (const auto& lens : lenses) {
        check(lens.valid(), "Extreme but finite lens rejected");
        for (const auto uv : {glm::vec2{0, 0}, glm::vec2{.25f, .7f}, glm::vec2{1, 1}})
            for (const float depth : {2 * nearClip, 10.f}) {
                const auto ray = lens.ray(uv.x, uv.y);
                check(ray.has_value(), "Extreme lens has no pick ray");
                const auto point =
                    ray->origin +
                    ray->direction * (ray->distance * ((depth - nearClip) / (farClip - nearClip)));
                const auto placed = lens.project(point);
                check(placed && glm::distance(placed->uv, uv) < 1e-4f &&
                          std::abs(placed->depth - depth) < 1e-4f * depth,
                      "project and ray disagree at an extreme lens");
            }
    }
    // view() rounds eye + forward this far out. Picking must follow the image.
    for (const float height : {0.f, 10.f}) {
        const Perspective lens{{20000.3f, 5.7f, -30000.9f},
                               glm::normalize(glm::vec3(.3f, -.5f, -.8f)),
                               1.1f,
                               1.5f,
                               .1f,
                               500,
                               {0, 1, 0},
                               height};
        for (const auto uv : {glm::vec2{.1f, .2f}, glm::vec2{.5f, .5f}, glm::vec2{.9f, .7f}}) {
            const auto ray = lens.ray(uv.x, uv.y);
            check(ray.has_value(), "A distant eye has no pick ray");
            const auto placed = lens.project(ray->origin + ray->direction * 100.f);
            check(placed && glm::distance(placed->uv, uv) < 5e-3f,
                  "project and ray disagree far from the origin");
        }
    }
    // Beyond float spacing the direction vanishes. An extreme up vector collapses the side axis.
    for (const float height : {0.f, 4.f}) {
        auto bad = rolled(height);
        bad.eye = glm::vec3(1e9f);
        check(!bad.valid() && !bad.ray(.5f, .5f) && !bad.project({}), "Vanished view direction accepted");
        bad = rolled(height);
        bad.up = {0, 0, 1e25f};
        check(!bad.valid() && !bad.ray(.5f, .5f), "Collapsed side axis accepted");
    }
}

// Device::render draws the packet's unjittered single-sample matrix with
// [0,1] depth. Its forward shaders detect a parallel view from an exactly zero
// W row and look along the null space of the X and Y rows.
// How often a view starts again while a camera moves along `pose`, after its first frame.
// `pose` takes the time in seconds. `steps` are the lengths of the frames.
unsigned restarts(auto pose, const std::vector<float>& steps, bool frozen = false) {
    Scene empty;
    Renderer<> renderer(empty);
    float time = 0;
    unsigned count = 0;
    auto in = input(pose(0.f));
    in.time = 5;
    renderer.prepare(in);
    for (const float step : steps) {
        time += step;
        in.camera = pose(time);
        in.time = frozen ? 5 : 5 + time;
        count += renderer.prepare(in).view.reset;
    }
    return count;
}

// A jump is movement that the frames before do not explain. Speed alone is none.
void checkFastCamera() {
    const Perspective still{{0, 2, 0}, {0, 0, -1}, 1.f, 1.5f, .1f, 500};
    const std::vector<float> smooth(180, 1.f / 60), slow(90, 1.f / 30);
    std::vector<float> uneven;
    for (int i = 0; i < 120; ++i)
        uneven.push_back(i % 17 == 9 ? .05f : i % 3 ? 1.f / 60 : 1.f / 90); // Hitches and an unsteady clock.
    const auto expect = [](unsigned count, unsigned wanted, const char* what) {
        if (count != wanted)
            throw std::runtime_error(std::string(what) + ": " + std::to_string(count) + " restarts, not " +
                                     std::to_string(wanted));
    };
    // From rest to 60 m/s in one second, then steady.
    const auto drive = [&](float t) {
        auto c = still;
        c.eye.z = t < 1 ? -30 * t * t : -30 - 60 * (t - 1);
        return c;
    };
    expect(restarts(drive, smooth), 0, "A car at 60 frames a second");
    expect(restarts(drive, slow), 0, "A car at 30 frames a second");
    expect(restarts(drive, uneven), 0, "A car through hitches");
    expect(restarts(drive, smooth, true), 0, "A flight while the clock of the game stands");
    const auto brake = [&](float t) {
        auto c = still;
        c.eye.z = -60 * std::min(t, 1.f); // Hits a wall after a second.
        return c;
    };
    expect(restarts(brake, smooth), 1, "A start at full speed restarts once, a sudden stop never");
    // Physics at a fixed rate, drawn without interpolation. It judders, and it keeps its history.
    for (const float screen : {50.f, 144.f, 165.f, 240.f})
        for (const float rate : {30.f, 60.f}) {
            const auto stepped = [&](float t) {
                auto c = still;
                c.eye.z = -40 * std::floor(t * rate + .01f) / rate;
                return c;
            };
            const auto count = restarts(stepped, std::vector<float>(std::size_t(2 * screen), 1 / screen));
            if (count > 2)
                throw std::runtime_error("Physics at " + std::to_string(int(rate)) + " Hz on a screen at " +
                                         std::to_string(int(screen)) + " Hz: " + std::to_string(count) + " restarts");
        }
    const auto roll = [&](float t) {
        auto c = still;
        const float angle = 1.5f * std::sin(2 * t) + .02f * std::sin(47 * t); // A bank with a shake on top.
        c.up = {std::sin(angle), std::cos(angle), 0};
        return c;
    };
    expect(restarts(roll, smooth), 0, "A rolling, shaking view");
    expect(restarts(roll, uneven), 0, "A rolling view through hitches");
    const auto spin = [&](float t) {
        auto c = still;
        const float angle = 14 * t * t; // Reaches 84 radians a second, 80 degrees a frame.
        c.forward = {std::sin(angle), 0, -std::cos(angle)};
        return c;
    };
    expect(restarts(spin, smooth), 0, "A spin that gathers speed");
    const auto zoom = [&](float t) {
        auto c = still;
        c.fovY = 1.f - .7f * std::cos(4 * t); // Up to 160 degrees a second.
        return c;
    };
    expect(restarts(zoom, smooth), 0, "A fast zoom");
    // An up vector of another length or tilt in the plane of the view is the same picture.
    const auto tilted = [&](float t) {
        auto c = still;
        c.up = glm::vec3(0, 1 + t, -t);
        return c;
    };
    expect(restarts(tilted, smooth), 0, "The same view from another up vector");

    const auto once = [&](auto pose, const char* what) {
        expect(restarts(pose, smooth), 1, what);
        expect(restarts(pose, uneven), 1, what);
        expect(restarts(pose, smooth, true), 1, what);
    };
    once([&](float t) {
        auto c = still;
        c.eye.x = t > .5f ? 1.f : 0.f;
        return c;
    }, "A respawn one metre away");
    // The same jump again after a while is a jump again.
    expect(restarts([&](float t) {
        auto c = still;
        c.eye.x = 5 * std::floor(2 * t);
        return c;
    }, std::vector<float>(130, 1.f / 60)), 4, "Four leaps half a second apart");
    once([&](float t) {
        auto c = drive(t);
        c.eye.x = t > 1.5f ? 12.f : 0.f;
        return c;
    }, "A camera change beside a fast car");
    once([&](float t) {
        auto c = still;
        c.forward.z = t > .5f ? 1.f : -1.f;
        return c;
    }, "A sudden look behind");
    once([&](float t) {
        auto c = still;
        c.up = t > .5f ? glm::vec3(1, 0, 0) : glm::vec3(0, 1, 0);
        return c;
    }, "A sudden quarter roll");
    once([&](float t) {
        auto c = still;
        c.fovY = t > .5f ? .4f : 1.f;
        return c;
    }, "Another lens");

    // The game knows better than any guess.
    Scene empty;
    Renderer<> renderer(empty);
    auto in = input(still);
    renderer.prepare(in);
    in.cut = true;
    check(renderer.prepare(in).view.reset, "A declared cut restarts a view that stands still");
    in.cut = false;
    check(!renderer.prepare(in).view.reset, "The frame after a declared cut goes on");
    // A shot number says the same without a flag that a skipped frame could lose. The renderer stops guessing.
    in.shot = 7;
    check(renderer.prepare(in).view.reset, "The first shot number is a cut");
    in.camera.eye.x += 30;
    check(!renderer.prepare(in).view.reset, "Nothing else is a cut within a shot");
    in.shot = 9;
    check(renderer.prepare(in).view.reset, "A new shot number is a cut");
    check(!renderer.prepare(in).view.reset, "Once");
    in.shot = 0;
    check(!renderer.prepare(in).view.reset, "Giving up the numbers is no cut");
    in.camera.eye.x += 30;
    check(renderer.prepare(in).view.reset, "Without a number the renderer guesses again");
    // A cut to a camera on a fast car costs one frame, not two.
    in.cut = true;
    in.camera.eye.x = 500;
    renderer.prepare(in);
    in.cut = false;
    for (int i = 0; i < 4; ++i) {
        in.time += 1.f / 60;
        in.camera.eye.x += 1;
        check(!renderer.prepare(in).view.reset, "A declared cut to a fast camera restarts once");
    }
}

void checkForwardDevice() {
    Scene empty;
    Renderer<> renderer(empty);
    auto lens = rolled(6);
    auto in = input(lens, Sampling::single);
    const auto wRow = [](const glm::mat4& m) { return glm::vec3(m[0][3], m[1][3], m[2][3]); };
    const auto& view = renderer.prepare(in).view;
    const auto& m = view.viewProjection;
    check(wRow(m) == glm::vec3(0) && m[3][3] == 1 && view.jitter == glm::vec4(0) &&
              view.sampling == Sampling::single && view.screen == glm::vec4(640, 360, 1.f / 640, 1.f / 360),
          "Single parallel frame for the forward device");
    const glm::vec3 xRow(m[0][0], m[1][0], m[2][0]), yRow(m[0][1], m[1][1], m[2][1]);
    check(glm::length(glm::cross(glm::normalize(glm::cross(xRow, yRow)), lens.forward)) < 1e-5f,
          "The X and Y rows leave only the view axis");
    const auto clip = [&](float depth) { return m * glm::vec4(lens.eye + lens.forward * depth, 1); };
    check(std::abs(clip(lens.nearClip).z) < 1e-5f && std::abs(clip(lens.farClip).z - 1) < 1e-5f,
          "Forward depth maps near to 0 and far to 1");
    in.sampling = Sampling::temporal;
    renderer.prepare(in);
    check(wRow(renderer.prepare(in).view.viewProjection) == glm::vec3(0), "Jitter keeps the W row zero");
    lens.orthoHeight = 0;
    in = input(lens, Sampling::single);
    const auto& perspective = renderer.prepare(in).view.viewProjection;
    check(glm::distance(wRow(perspective), lens.forward) < 1e-6f, "A perspective W row is the view axis");
}

// Compare the photometric shader's row-based receiver and previous depth
// against independent pick rays and camera-space distances.
void checkParallelReceivers() {
    Scene scene;
    Renderer<> renderer(scene);
    auto old = rolled(8);
    old.aspect = 640.f / 360.f;
    old.forward = glm::normalize(glm::vec3(1, .27f, -.15f));
    renderer.prepare(input(old));
    auto lens = old;
    lens.eye += glm::vec3(.11f, -.03f, .05f);
    lens.forward = glm::normalize(lens.forward + glm::vec3(0, .04f, .03f));
    const auto& view = renderer.prepare(input(lens)).view;
    const auto rows = glm::transpose(view.viewProjection);
    const glm::vec3 x(rows[0]), y(rows[1]), z(rows[2]);
    const auto forward = glm::normalize(z);
    check(!view.reset && glm::distance(forward, lens.forward) < 1e-6f, "Parallel camera axis or cut");
    for (auto pixel : {glm::vec2{4.125f, 5.625f}, glm::vec2{320.5f, 180.5f}, glm::vec2{636.875f, 358.375f}}) {
        const auto uv = pixel * glm::vec2(view.screen.z, view.screen.w) - glm::vec2(view.jitter);
        const auto xy = (uv - .5f) * glm::vec2(2, -2);
        const auto origin = x * (xy.x / glm::dot(x, x)) + y * (xy.y / glm::dot(y, y));
        const auto ray = lens.ray(uv.x, uv.y);
        check(ray && glm::distance(ray->direction, forward) < 2e-6f, "Parallel receiver view vector");
        for (const auto distance : {.3f, 9.f, 24.f}) {
            const auto p = ray->origin + ray->direction * (distance - lens.nearClip);
            const auto prior = p + glm::vec3(.25f, -.07f, .865f);
            const auto clip = view.viewProjection * glm::vec4(p, 1);
            const auto previous = view.previousVP * glm::vec4(prior, 1);
            const float depth = glm::dot(forward, p - lens.eye);
            const float previousDepth = depth + (previous.z - clip.z) / glm::length(z);
            check(clip.w == 1 && previous.w == 1 &&
                      glm::distance(p - lens.eye, origin + forward * depth) < 1e-5f &&
                      std::abs(previousDepth - glm::dot(prior - old.eye, old.forward)) < 1e-5f,
                  "Parallel spot receiver or history depth");
        }
    }
}

glm::mat4 at(float x, float depth) {
    return glm::translate(glm::mat4(1), glm::vec3(x, 0, -depth));
}

void checkCulling() {
    Scene scene;
    scene.vertices.resize(3);
    scene.indices = {0, 1, 2};
    scene.nodes = {{"centre", -1, at(0, 3)}, {"side", -1, at(12, 3)}, {"distant", -1, at(0, 30)}};
    scene.updateWorld();
    scene.materials.resize(1);
    for (unsigned i = 0; i < 3; ++i)
        scene.draws.push_back({i, 0, 0, 3, {-.5f, -.5f, 0}, {.5f, .5f, 0}});
    Renderer<> renderer(scene);
    Perspective camera{{0, 0, 0}, {0, 0, -1}, 1.f, 1, .1f, 20, {0, 1, 0}, 4};
    check(renderer.prepare(input(camera)).opaque == std::vector<unsigned>{0}, "Narrow parallel view");
    camera.orthoHeight = 30;
    auto wide = renderer.prepare(input(camera)).opaque;
    std::ranges::sort(wide);
    check(wide == std::vector<unsigned>{0, 1}, "Wide parallel view keeps the far clip");
    camera.orthoHeight = 0;
    check(renderer.prepare(input(camera)).opaque == std::vector<unsigned>{0},
          "Perspective culling unchanged");
}
} // namespace

int main() try {
    checkRoundTrip();
    checkPerspectiveLimits();
    checkOrthographic();
    checkInputs();
    checkExtremes();
    checkJitter();
    checkLensTransitions();
    checkHistory();
    checkFastCamera();
    checkForwardDevice();
    checkParallelReceivers();
    checkCulling();
    std::cout << "camera tests passed\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
