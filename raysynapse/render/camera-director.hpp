#pragma once

#include <raysynapse/render/camera-rig.hpp>

#include <array>
#include <atomic>
#include <concepts>
#include <cstdio>
#include <functional>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace raysynapse::camera {
// Priority and blend times of an offered camera. The highest priority wins. Among equal priorities, the
// camera that started last wins.
struct Offer {
    int priority = 0;
    float enter = 0; // Blend time in seconds when this camera becomes active. 0 cuts.
    float leave = 0; // Blend time in seconds when it ends. 0 cuts.
    const char* name = nullptr; // For Director::why. Must outlive the director, for example a literal.
};

// Camera data for the renderer.
struct Frame {
    Perspective camera;
    std::uint64_t number = 0; // For ViewInput::shot. A new value resets all temporal history.
    render::LensBlur blur;    // For gpu::Finish::blur. No effect without an aperture or a shutter.
};

// Strength of camera effects from 0 (off) to 1. Accessibility settings for players: camera shake, sway and
// blur can cause motion sickness.
struct Comfort {
    float shake = 1, motionBlur = 1, focusBlur = 1;
};

enum class Change { none, first, cut, jump, guess, blend }; // Transition of the last step.

// Selects and blends the active camera. Each frame the game offers the candidate cameras, then calls step()
// once. A camera ends when it is no longer offered. Without any offer the last view is kept.
class Director {
  public:
    // Shared by all cameras, so that cuts and blends do not change the depth range.
    float nearClip = .05f, farClip = 1000;

    // Obstruction query: distance to the first hit along the ray, or ray.distance if it is unobstructed.
    // Exclude the subject itself. If it is not set, no camera avoids obstacles. Called five times per step,
    // from the subject to the eye and points around it, while a camera with State::walls is active. An
    // obstruction moves the eye closer immediately, so the view never starts inside a wall.
    std::function<float(const render::Ray&)> walls;
    float margin = .15f; // Minimum distance to an obstacle, metres.
    float hold = .35f;   // Delay in seconds before moving back out. Avoids oscillation along rows of thin obstacles.
    float back = 1.2f;   // Settling time in seconds for moving back out, as `settle`.
    Comfort comfort;

    // `id` identifies the camera across frames, for example an enum value. Each id can be offered once per
    // frame.
    template <class Id>
        requires std::integral<Id> || std::is_enum_v<Id>
    void offer(Id id, const State& state, const Offer& how = {}) {
        const auto key = static_cast<std::uint64_t>(id);
        for (const auto& c : now)
            if (c.id == key)
                throw std::invalid_argument("Camera " + label(c) + " was offered twice in one frame");
        if (!(how.enter >= 0 && how.leave >= 0) || !std::isfinite(how.enter) || !std::isfinite(how.leave))
            throw std::invalid_argument("Offer::enter and Offer::leave must be finite and not negative seconds");
        now.push_back({key, state, how, 0});
    }

    // Call once per frame, after the last offer.
    void step(float seconds) {
        if (!(seconds >= 0) || !std::isfinite(seconds))
            throw std::invalid_argument("Director::step needs a finite time of zero or more seconds");
        for (auto& c : now) {
            const auto* old = find(before, c.id);
            c.started = old ? old->started : ++starts;
        }
        const Camera* best = nullptr;
        for (const auto& c : now)
            if (!best || std::pair(c.how.priority, c.started) > std::pair(best->how.priority, best->started))
                best = &c;
        change = Change::none;
        refused = best && !best->state.view(1, nearClip, farClip).valid();
        idle = !best;
        frameTime = seconds;
        if (best && !refused)
            show(*best, seconds);
        tremble(seconds);
        offers = now.size();
        std::swap(before, now);
        now.clear();
    }

    // View for a render target of this size. Can be called for several targets per frame.
    [[nodiscard]] Frame frame(unsigned width, unsigned height) const {
        const float aspect = float(std::max(width, 1u)) / float(std::max(height, 1u));
        auto s = picture;
        s.yaw += quake.x, s.roll += quake.z;
        s.pitch = std::clamp(s.pitch + quake.y, -1.5707f, 1.5707f);
        auto blur = picture.blur(float(std::max(height, 1u)), aspect, frameTime);
        blur.defocus *= std::clamp(comfort.focusBlur, 0.f, 1.f);
        blur.shutter *= std::clamp(comfort.motionBlur, 0.f, 1.f);
        return {s.view(aspect, nearClip, farClip), number, blur};
    }
    // The displayed camera including blends, without shake. Suitable for aiming.
    [[nodiscard]] const State& shown() const { return picture; }
    // Adds rotational camera shake. 1 suits a nearby explosion, .3 a heavy step. Impulses add up to at most 1
    // and decay within a second. The position is not affected.
    void shake(float strength) { blow = std::clamp(blow + strength, 0.f, 1.f); }
    template <class Id>
    [[nodiscard]] bool live(Id id) const { return started && current.id == static_cast<std::uint64_t>(id); }
    // Progress of the current blend, 0 to 1. 1 without a blend.
    [[nodiscard]] float progress() const { return length > 0 ? std::min(clock / length, 1.f) : 1; }
    [[nodiscard]] Change changed() const { return change; }
    // Distance in metres by which an obstacle has moved the eye toward the subject. Useful for fading the
    // subject when room() is small.
    [[nodiscard]] float pulled() const { return pull.value; }
    [[nodiscard]] float room() const { return picture.pivot ? glm::distance(picture.eye, seen(picture)) : 0; }

    // Discards the current view. The next step cuts.
    void cut() { started = false; }

    // One line of debug text: the active camera and the last transition.
    [[nodiscard]] std::string why() const {
        if (!started)
            return "No camera yet";
        auto text = label(current) + ", priority " + std::to_string(current.how.priority) + " of " +
                    std::to_string(offers) + (offers == 1 ? " offer" : " offers");
        if (length > 0)
            text += ". Blends from " + from + ", " + std::to_string(int(100 * progress())) + "%";
        else if (!reason.empty())
            text += ". " + reason;
        if (pull.value > .01f) {
            char part[64];
            std::snprintf(part, sizeof(part), ". A wall shortens its distance by %.1f m", double(pull.value));
            text += part;
        }
        if (idle)
            text += ". No camera was offered. The last view is kept";
        if (refused)
            text += ". The offered camera has no valid view. The last view is kept";
        return text;
    }

  private:
    struct Camera {
        std::uint64_t id = 0;
        State state;
        Offer how;
        std::uint64_t started = 0;
    };
    // Camera parameters as scalars relative to a pivot, so that a blend can fade their differences
    // independently.
    enum { place = 0, arm = 3, yaw = 6, pitch, roll, zoom, frame_, aperture, shutter, near_, sway, count };
    using Values = std::array<float, count>;

    std::vector<Camera> now, before;
    Camera current;
    State picture, last;       // Displayed now and in the previous frame.
    float gone = 0;            // Seconds between the two. 0 across a cut.
    bool started = false, idle = true, refused = false, curved = false, paced = false;
    bool same = false;         // Both or neither of `picture` and `last` have a pivot.
    Values offset{}, drift{};  // Offset of the view from the active camera at the start of a blend, and its rate.
    Values wanted{};           // Rate of change of the view at that time.
    float clock = 0, length = 0;
    std::uint64_t number = 0, drawn = 0, starts = 0; // `drawn` is the number of `picture`.
    std::size_t offers = 0;
    Change change = Change::none;
    glm::vec3 pace{0}, other{0}; // Last displacement of the active camera (or its sight), and that before a change.
    unsigned held = 0;
    Smooth<float> pull;          // Distance in metres by which obstacles shorten the arm.
    float clear = 0;             // Seconds since the last obstruction.
    bool easing = false;         // The previous camera ignored obstacles: fade the correction in with the blend.
    std::string from, reason;
    float frameTime = 0, blow = 0, rattled = 0, swayed = 0;
    glm::vec3 quake{0}; // Yaw, pitch and roll offsets.

    // Deterministic gradient noise in -1 to 1, about one oscillation per second.
    static float noise(float t, std::uint32_t seed) {
        const auto slope = [&](float at) {
            auto h = std::uint32_t(std::int32_t(at)) * 0x9E3779B9u ^ seed * 0x85EBCA6Bu;
            h = (h ^ h >> 15) * 0xC2B2AE35u;
            return float(h >> 16) / 32768 - 1;
        };
        const float cell = std::floor(t), x = t - cell, a = slope(cell) * x, b = slope(cell + 1) * (x - 1);
        return 2 * (a + (b - a) * x * x * x * (10 - 15 * x + 6 * x * x));
    }
    void tremble(float seconds) {
        const float scale = std::clamp(comfort.shake, 0.f, 1.f), hand = picture.handheld * scale;
        // The shake clock restarts after each shake. Both clocks wrap to keep float precision.
        rattled = blow > 0 ? std::fmod(rattled + seconds, 1000.f) : 0;
        swayed = std::fmod(swayed + seconds, 1000.f);
        const float hit = blow * blow * scale;
        const auto part = [&](std::uint32_t axis) {
            float a = 0;
            if (hit > 0)
                a += hit * .06f * (noise(rattled * 11, axis) + .5f * noise(rattled * 23, axis + 8));
            if (hand > 0)
                a += hand * .012f * (noise(swayed * .45f, axis + 16) + .35f * noise(swayed * 1.7f, axis + 24));
            return a;
        };
        quake = hit > 0 || hand > 0 ? glm::vec3(part(1), part(2), .8f * part(3)) : glm::vec3(0);
        blow = std::max(blow - seconds / .9f, 0.f);
    }

    static std::uint64_t ticket() {
        static std::atomic<std::uint64_t> next{0};
        return ++next;
    }
    static std::string label(const Camera& c) { return c.how.name ? c.how.name : "camera " + std::to_string(c.id); }
    static const Camera* find(const std::vector<Camera>& list, std::uint64_t id) {
        for (const auto& c : list)
            if (c.id == id)
                return &c;
        return nullptr;
    }

    static Values values(const State& s, glm::vec3 pivot) {
        const auto local = (s.eye - pivot) * s.axes();
        const float far = s.focusing(), open = s.orthoHeight > 0 ? s.orthoHeight : s.lens.sensor / (2 * s.lens.focal);
        return {pivot.x, pivot.y, pivot.z, local.x, local.y, local.z, s.yaw, s.pitch, s.roll, std::log(open), s.lens.frame,
                s.lens.stop > 0 ? 1 / s.lens.stop : 0, s.lens.shutter, far > 0 ? 1 / std::max(far, .05f) : 0, s.handheld};
    }
    static float wrap(float angle) { return std::remainder(angle, 2 * std::numbers::pi_v<float>); }
    static Values minus(const Values& a, const Values& b) {
        Values d;
        for (int i = 0; i < count; ++i)
            d[i] = i == yaw || i == roll ? wrap(a[i] - b[i]) : a[i] - b[i];
        return d;
    }
    // Two cameras share a subject if their pivots are closer than half of the longer arm.
    static bool shares(const State& a, const State& b) {
        return a.pivot && b.pivot && glm::distance(*a.pivot, *b.pivot) <=
               .5f * std::max(glm::distance(a.eye, *a.pivot), glm::distance(b.eye, *b.pivot));
    }
    static glm::vec3 seen(const State& s) { return s.sight ? *s.sight : *s.pivot; }
    [[nodiscard]] glm::vec3 center(const State& s) const { return curved && s.pivot ? *s.pivot : s.eye; }

    // Detects an unannounced cut: a displacement that matches neither the last one nor the alternative recent
    // one. For a camera with a sight, the displacement of the sight is used, because an orbiting eye can move
    // fast.
    bool leaps(glm::vec3 travel, float seconds, float was) {
        const auto near = [&](glm::vec3 a) {
            const float ratio = seconds > 0 && was > 0 ? std::min(seconds / was, 16.f) : 1;
            return std::min(glm::length(travel - a), glm::length(travel - a * ratio)) <= .25f;
        };
        const bool steady = !paced || near(pace);
        const bool known = steady || glm::length(travel) <= .25f || near(other);
        if (!paced)
            other = travel;
        else if (!steady)
            other = pace, held = 0;
        else if (++held > 8)
            other = travel;
        pace = travel;
        paced = true;
        return !known;
    }

    void begin(const State& s, float seconds, float time) {
        // Blend on an arc around a shared subject, otherwise on a straight line.
        curved = shares(picture, s);
        const auto was = values(picture, center(picture));
        const auto pivot = curved ? (same && last.pivot ? *last.pivot : *picture.pivot) : last.eye;
        wanted = minus(was, values(last, pivot));
        for (auto& v : wanted)
            v = gone > 0 ? v / gone : 0;
        // Extrapolate the view by one frame, then fade the difference.
        easing = !current.state.walls;
        pull.snap(0); // The view already includes the correction, which is part of the offset.
        offset = minus(was, values(s, center(s)));
        for (int i = 0; i < count; ++i)
            offset[i] += wanted[i] * seconds;
        // Without an aperture there is no focus distance to blend from. Use that of the new camera.
        if (!(picture.lens.stop > 0))
            offset[near_] = wanted[near_] = 0;
        drift = {};
        clock = 0;
        length = time;
    }
    void restart(Change what, std::string text) {
        change = what;
        reason = std::move(text);
        number = ticket();
        length = clock = 0;
        curved = false;
    }

    void show(const Camera& next, float seconds) {
        const State& s = next.state;
        const bool switched = started && next.id != current.id;
        const State was = current.state;
        bool fresh = false; // The first frame of a blend.
        if (!started) {
            restart(Change::first, "First view");
        } else if (switched) {
            const bool ended = !find(now, current.id);
            const float time = ended && find(before, next.id) ? current.how.leave : next.how.enter;
            from = label(current);
            if ((s.orthoHeight > 0) != (picture.orthoHeight > 0) && time > 0)
                restart(Change::cut, "Cut from " + from + ", because only one of the two cameras has perspective");
            else if (!(time > 0))
                restart(Change::cut, "Cut from " + from);
            else {
                begin(s, seconds, time);
                change = Change::blend;
                reason.clear();
                fresh = true;
            }
        } else if (s.jumps != was.jumps) {
            restart(Change::jump, "Cut because State::jumps changed");
        }
        if (!started || switched || change == Change::jump)
            paced = false;
        else if (const auto travel = s.sight && was.sight ? *s.sight - *was.sight : s.eye - was.eye; leaps(travel, seconds, gone)) {
            char text[96];
            std::snprintf(text, sizeof(text), "Cut because of a sudden move of %.1f m", double(glm::length(travel)));
            restart(Change::guess, text);
        }
        const bool kept = started && number == drawn;
        drawn = number;

        State out = s;
        if (length > 0) {
            // The active camera lost its pivot during the blend. Restart for the remaining time.
            if (!fresh && curved && !s.pivot) {
                begin(s, seconds, std::max(length - clock, 1e-3f));
                fresh = true;
            }
            const auto to = values(s, center(s));
            if (!fresh) {
                if (clock == 0 && seconds > 0) { // The rate of the new camera is known from its second frame.
                    const auto old = values(was, center(was));
                    const auto step = minus(to, old);
                    for (int i = 0; i < count; ++i)
                        drift[i] = wanted[i] - step[i] / seconds;
                }
                clock += seconds;
            }
            if (clock >= length) {
                length = clock = 0;
                reason = "Blended from " + from;
            } else {
                out = blended(s, to);
            }
        }
        if (walls && s.walls && out.pivot)
            avoid(out, seconds, !kept);
        else
            pull.snap(0);
        same = kept && !fresh && picture.pivot.has_value() == out.pivot.has_value();
        last = picture;
        gone = kept ? seconds : 0;
        picture = out;
        current = next;
        started = true;
    }

    void avoid(State& out, float seconds, bool cut) {
        const auto origin = seen(out), way = out.eye - origin;
        const float full = glm::length(way);
        if (!(full > 1e-3f))
            return pull.snap(0);
        // Test the centre and four points around the eye, to detect corners near the line of sight.
        const auto axes = out.axes();
        float open = 1;
        for (int i = 0; i < 5; ++i) {
            const auto side = i ? axes[0] * (i & 1 ? margin : -margin) + axes[1] * (i & 2 ? margin : -margin) : glm::vec3(0);
            const auto to = way + side;
            const float reach = glm::length(to);
            const float got = walls({origin, to / reach, reach});
            if (got < reach)
                open = std::min(open, std::max(got, 0.f) / reach);
        }
        const float need = open < 1 ? std::min(full, full * (1 - open) + margin) : 0;
        if (cut || need >= pull.value) {
            pull.snap(need);
            clear = 0;
        } else if ((clear += seconds) > hold) {
            pull.update(need, back, seconds);
        } else {
            pull.goal = need;
        }
        const float t = length > 0 && easing ? clock / length : 1;
        out.eye -= way * (std::min(pull.value, full) / full * t * t * (3 - 2 * t));
    }

    [[nodiscard]] State blended(const State& s, const Values& to) const {
        // Quintic ease of the offset. The initial rate fades within half a second, so that a long blend from
        // a fast camera does not overshoot.
        const float t = clock / length, rest = std::min(length, .5f), u = std::min(clock / rest, 1.f);
        const float fade = 1 - t * t * t * (10 - 15 * t + 6 * t * t);
        const float coast = rest * u * (1 - u * u * (6 - 8 * u + 3 * u * u));
        Values v;
        for (int i = 0; i < count; ++i)
            v[i] = to[i] + offset[i] * fade + drift[i] * coast;
        State out = s;
        const glm::vec3 pivot(v[place], v[place + 1], v[place + 2]);
        out.yaw = v[yaw];
        out.pitch = std::clamp(v[pitch], -std::numbers::pi_v<float> / 2, std::numbers::pi_v<float> / 2);
        out.roll = v[roll];
        out.eye = pivot + out.axes() * glm::vec3(v[arm], v[arm + 1], v[arm + 2]);
        if (s.orthoHeight > 0)
            out.orthoHeight = std::exp(v[zoom]);
        else
            out.lens.focal = s.lens.sensor / (2 * std::exp(v[zoom]));
        out.lens.frame = v[frame_];
        out.lens.stop = v[aperture] > 1e-3f ? 1 / v[aperture] : 0;
        out.lens.shutter = std::max(v[shutter], 0.f);
        out.handheld = std::max(v[sway], 0.f);
        // Focus is blended in reciprocal distance (dioptres).
        out.focus = out.eye + out.forward() / std::max(v[near_], 1e-4f);
        if (curved)
            out.pivot = pivot;
        return out;
    }
};
} // namespace raysynapse::camera
