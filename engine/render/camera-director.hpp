#pragma once

#include <engine/render/camera-rig.hpp>

#include <array>
#include <atomic>
#include <concepts>
#include <cstdio>
#include <functional>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace engine::camera {
// How a camera takes the view. The highest priority wins. Among equals the one that started last wins.
struct Offer {
    int priority = 0;
    float enter = 0; // Seconds to blend in when this camera takes over. 0 cuts.
    float leave = 0; // Seconds to blend back when it ends. 0 cuts.
    const char* name = nullptr; // For Director::why. The text must outlive the director, like a literal.
};

// What the renderer gets.
struct Frame {
    Perspective camera;
    std::uint64_t number = 0; // For ViewInput::shot. A new one restarts every kind of history together.
    render::LensBlur blur;    // For gpu::Finish::blur. Without a stop and a shutter it draws nothing.
};

// How much the picture may do for effect, from 0 for none to 1. Give players these in the settings:
// shaking, swaying and blurred pictures make some people ill.
struct Comfort {
    float shake = 1, motionBlur = 1, focusBlur = 1;
};

enum class Change { none, first, cut, jump, guess, blend }; // What the last step did to the picture.

// One owner of the view. Each frame the game offers the cameras that want it, then calls step once.
// A camera ends when it is no longer offered. Without an offer the last view stays.
class Director {
  public:
    // One range for all cameras, so that neither a cut nor a blend changes the depth of the picture.
    float nearClip = .05f, farClip = 1000;

    // How far a ray gets until something blocks the view: the distance to the hit, or ray.distance when
    // the way is free. Leave out the subject itself. Without it no camera avoids anything. It is asked
    // five times a step, from the subject to the eye and its surroundings, while a camera with State::walls
    // has the picture. The view comes closer at once, so that no picture shows the inside of a wall.
    std::function<float(const render::Ray&)> walls;
    float margin = .15f; // Metres to keep from a wall.
    float hold = .35f;   // Seconds to wait before it moves back out, so that a row of posts does not pump.
    float back = 1.2f;   // Seconds until it is back out, as `settle`.
    Comfort comfort;

    // `id` is a name of the game's own, best an enum. One name offers one camera a frame.
    template <class Id>
        requires std::integral<Id> || std::is_enum_v<Id>
    void offer(Id id, const State& state, const Offer& how = {}) {
        const auto key = static_cast<std::uint64_t>(id);
        for (const auto& c : now)
            if (c.id == key)
                throw std::invalid_argument("Camera " + label(c) + " was offered twice in one frame");
        if (!(how.enter >= 0 && how.leave >= 0) || !std::isfinite(how.enter) || !std::isfinite(how.leave))
            throw std::invalid_argument("A blend takes zero or more seconds");
        now.push_back({key, state, how, 0});
    }

    // Once a frame, after the last offer.
    void step(float seconds) {
        if (!(seconds >= 0) || !std::isfinite(seconds))
            throw std::invalid_argument("A step takes zero or more seconds");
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

    // The view for a window or a target of this size. Call it as often as there are targets.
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
    // The camera on screen, in the middle of a blend too. It leaves shaking out, so aim with this one.
    [[nodiscard]] const State& shown() const { return picture; }
    // Shakes the picture. 1 is an explosion beside the camera and .3 a heavy step. Blows add up to 1 and
    // die away within a second. Only the direction shakes, so the camera cannot leave its place.
    void shake(float strength) { blow = std::clamp(blow + strength, 0.f, 1.f); }
    template <class Id>
    [[nodiscard]] bool live(Id id) const { return started && current.id == static_cast<std::uint64_t>(id); }
    // From 0 at the start of a blend to 1 when the live camera has the view for itself.
    [[nodiscard]] float progress() const { return length > 0 ? std::min(clock / length, 1.f) : 1; }
    [[nodiscard]] Change changed() const { return change; }
    // Metres that a wall has moved the camera towards its subject. Fade the subject when little room is left.
    [[nodiscard]] float pulled() const { return pull.value; }
    [[nodiscard]] float room() const { return picture.pivot ? glm::distance(picture.eye, seen(picture)) : 0; }

    // Forget the last picture. The next step cuts.
    void cut() { started = false; }

    // One line for a debug view: who has the picture and what happened last.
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
            std::snprintf(part, sizeof(part), ". A wall keeps it %.1f m closer", double(pull.value));
            text += part;
        }
        if (idle)
            text += ". Nothing was offered, so the last view stays";
        if (refused)
            text += ". The camera on offer has no valid view, so the last one stays";
        return text;
    }

  private:
    struct Camera {
        std::uint64_t id = 0;
        State state;
        Offer how;
        std::uint64_t started = 0;
    };
    // A camera as plain numbers around a pivot. The difference of two cameras then fades number by number.
    enum { place = 0, arm = 3, yaw = 6, pitch, roll, zoom, frame_, aperture, shutter, near_, sway, count };
    using Values = std::array<float, count>;

    std::vector<Camera> now, before;
    Camera current;
    State picture, last;       // On screen now and a frame ago.
    float gone = 0;            // Seconds between the two. 0 when they show different shots.
    bool started = false, idle = true, refused = false, curved = false, paced = false;
    bool same = false;         // `picture` and `last` turn around the same kind of pivot.
    Values offset{}, drift{};  // Of the picture from the live camera at the start of the blend, and its speed.
    Values wanted{};           // The speed of the picture at that time.
    float clock = 0, length = 0;
    std::uint64_t number = 0, drawn = 0, starts = 0; // `drawn` is the number of `picture`.
    std::size_t offers = 0;
    Change change = Change::none;
    glm::vec3 pace{0}, other{0}; // Travel of the live camera, or what it keeps in sight, in its last frame, and the one before a change.
    unsigned held = 0;
    Smooth<float> pull;          // How much closer a wall keeps the camera.
    float clear = 0;             // Seconds since something was in the way.
    bool easing = false;         // The camera before did not avoid walls, so the check fades in with the blend.
    std::string from, reason;
    float frameTime = 0, blow = 0, rattled = 0, swayed = 0;
    glm::vec3 quake{0}; // Yaw, pitch and roll on top of the picture.

    // Smooth noise from -1 to 1 with about one swing a second. The same time gives the same value.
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
        // The clocks stand still without a reason to move, and wrap long before they lose precision.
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
    // Two cameras share a subject when their pivots are close for the length of their arms.
    static bool shares(const State& a, const State& b) {
        return a.pivot && b.pivot && glm::distance(*a.pivot, *b.pivot) <=
               .5f * std::max(glm::distance(a.eye, *a.pivot), glm::distance(b.eye, *b.pivot));
    }
    static glm::vec3 seen(const State& s) { return s.sight ? *s.sight : *s.pivot; }
    [[nodiscard]] glm::vec3 center(const State& s) const { return curved && s.pivot ? *s.pivot : s.eye; }

    // Movement of the live camera that neither its last pace nor the other recent one explains. A camera
    // that turns around something in sight swings far and fast, so there the thing in sight counts.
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
        // Curve around the subject when both cameras have the same one. Otherwise go straight.
        curved = shares(picture, s);
        const auto was = values(picture, center(picture));
        const auto pivot = curved ? (same && last.pivot ? *last.pivot : *picture.pivot) : last.eye;
        wanted = minus(was, values(last, pivot));
        for (auto& v : wanted)
            v = gone > 0 ? v / gone : 0;
        // The picture goes on at its speed for this frame, then the difference fades.
        easing = !current.state.walls;
        pull.snap(0); // The picture is already closer. The difference fades like any other.
        offset = minus(was, values(s, center(s)));
        for (int i = 0; i < count; ++i)
            offset[i] += wanted[i] * seconds;
        // A sharp picture has no focus to travel from. The blur grows where the new camera is sharp.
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
            restart(Change::first, "First picture");
        } else if (switched) {
            const bool ended = !find(now, current.id);
            const float time = ended && find(before, next.id) ? current.how.leave : next.how.enter;
            from = label(current);
            if ((s.orthoHeight > 0) != (picture.orthoHeight > 0) && time > 0)
                restart(Change::cut, "Cut from " + from + ", because only one of the two has perspective");
            else if (!(time > 0))
                restart(Change::cut, "Cut from " + from);
            else {
                begin(s, seconds, time);
                change = Change::blend;
                reason.clear();
                fresh = true;
            }
        } else if (s.jumps != was.jumps) {
            restart(Change::jump, "It jumped to another place");
        }
        if (!started || switched || change == Change::jump)
            paced = false;
        else if (const auto travel = s.sight && was.sight ? *s.sight - *was.sight : s.eye - was.eye; leaps(travel, seconds, gone)) {
            char text[96];
            std::snprintf(text, sizeof(text), "Cut on a guess: the camera leapt %.1f m", double(glm::length(travel)));
            restart(Change::guess, text);
        }
        const bool kept = started && number == drawn;
        drawn = number;

        State out = s;
        if (length > 0) {
            // The live camera gained or lost its pivot during the blend. Take the rest of the way again.
            if (!fresh && curved && !s.pivot) {
                begin(s, seconds, std::max(length - clock, 1e-3f));
                fresh = true;
            }
            const auto to = values(s, center(s));
            if (!fresh) {
                if (clock == 0 && seconds > 0) { // Now the speed of the live camera is known too.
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
        const auto from = seen(out), way = out.eye - from;
        const float full = glm::length(way);
        if (!(full > 1e-3f))
            return pull.snap(0);
        // The middle and four points around the eye. One free ray past a corner is not enough.
        const auto axes = out.axes();
        float open = 1;
        for (int i = 0; i < 5; ++i) {
            const auto side = i ? axes[0] * (i & 1 ? margin : -margin) + axes[1] * (i & 2 ? margin : -margin) : glm::vec3(0);
            const auto to = way + side;
            const float reach = glm::length(to);
            const float got = walls({from, to / reach, reach});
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
        // The difference leaves slowly, hurries and arrives slowly. The speed of the old camera runs
        // out within half a second, so a long blend out of a fast ride does not drift away.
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
        // Focus travels as one over the distance, the way a lens turns.
        out.focus = out.eye + out.forward() / std::max(v[near_], 1e-4f);
        if (curved)
            out.pivot = pivot;
        return out;
    }
};
} // namespace engine::camera
