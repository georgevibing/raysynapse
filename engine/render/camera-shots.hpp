#pragma once

#include <engine/render/camera-rig.hpp>

#include <limits>
#include <memory>
#include <span>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

// Film shots: a camera that moves through keys, a rail it can ride on and a list of shots with cuts.
// The keys are yours. Times are in seconds, lengths in metres and focal lengths in millimetres.
namespace engine::camera {
// One moment of a shot. Between two keys everything travels on one smooth curve.
struct Key {
    float at = 0; // Seconds since the start of the shot. Every key comes later than the one before.
    glm::vec3 eye{0};
    glm::vec3 target{0, 0, -1};
    float roll = 0;
    float focal = 35;
    float stop = 0;                 // The f-number. 0 keeps everything sharp.
    std::optional<glm::vec3> focus{}; // What is sharp. Without it the target is.
    bool rest = false;              // The camera comes to rest here. Without it the first and the last key are in motion.
};

namespace shot_detail {
// A curve through the points of the keys. It never swings far past a key, and two equal keys stand still.
template <class T, class Read>
[[nodiscard]] T curve(std::span<const Key> keys, std::size_t i, float t, const Read& read) {
    const auto size = [](const T& v) {
        if constexpr (std::is_same_v<T, float>)
            return std::abs(v);
        else
            return glm::length(v);
    };
    const auto slope = [&](std::size_t k) { return (read(keys[k + 1]) - read(keys[k])) / (keys[k + 1].at - keys[k].at); };
    const auto speed = [&](std::size_t k) -> T {
        if (keys[k].rest)
            return T(0);
        if (k == 0)
            return slope(0);
        if (k + 1 == keys.size())
            return slope(k - 1);
        const T in = slope(k - 1), out = slope(k);
        const float a = keys[k].at - keys[k - 1].at, b = keys[k + 1].at - keys[k].at;
        const T middle = (in * b + out * a) / (a + b);
        const float most = 2 * std::min(size(in), size(out)), now = size(middle);
        return now > most ? middle * (most / now) : middle;
    };
    const float span = keys[i + 1].at - keys[i].at, u = (t - keys[i].at) / span, w = 1 - u;
    const T from = read(keys[i]), to = read(keys[i + 1]);
    return from * (w * w * (1 + 2 * u)) + to * (u * u * (3 - 2 * u)) + speed(i) * (span * u * w * w) - speed(i + 1) * (span * u * u * w);
}
} // namespace shot_detail

namespace shot_detail {
inline void check(std::span<const Key> keys) {
    if (keys.empty())
        throw std::invalid_argument("A shot needs a key");
    for (std::size_t i = 1; i < keys.size(); ++i)
        if (!(keys[i].at > keys[i - 1].at))
            throw std::invalid_argument("Key " + std::to_string(i) + " of a shot must come later than the key before it");
    for (std::size_t i = 0; i < keys.size(); ++i)
        if (const float way = glm::distance(keys[i].eye, keys[i].target); !(way > 0) || !std::isfinite(way))
            throw std::invalid_argument("Key " + std::to_string(i) + " of a shot needs a target away from its eye");
}
// For keys that were checked. A shot from Blender has one for every picture.
[[nodiscard]] inline State at(std::span<const Key> keys, float time) {
    std::size_t i = 0;
    if (keys.size() > 2)
        i = std::size_t(std::upper_bound(keys.begin() + 1, keys.end() - 1, time, [](float t, const Key& k) { return t < k.at; }) - keys.begin()) - 1;
    const float t = std::clamp(time, keys.front().at, keys.back().at);
    const auto read = [&]<class T>(T, const auto& value) -> T {
        return keys.size() == 1 ? T(value(keys[0])) : curve<T>(keys, i, t, value);
    };
    const auto sharp = [](const Key& k) { return k.focus.value_or(k.target); };
    Lens lens;
    lens.focal = std::exp(read(0.f, [](const Key& k) { return std::log(k.focal); }));
    const float open = read(0.f, [](const Key& k) { return k.stop > 0 ? 1 / k.stop : 0.f; });
    lens.stop = open > 1e-3f ? 1 / open : 0;
    const auto eye = read(glm::vec3(0), [](const Key& k) { return k.eye; });
    auto target = read(glm::vec3(0), [](const Key& k) { return k.target; });
    // Between two keys that look opposite ways the target passes through the eye. The view of the key holds.
    const auto ahead = keys[i].target - keys[i].eye;
    if (glm::distance(target, eye) < 1e-3f * glm::length(ahead))
        target = eye + ahead;
    auto s = look(eye, target, lens, read(0.f, [](const Key& k) { return k.roll; }));
    s.focus = read(glm::vec3(0), sharp);
    return s;
}
} // namespace shot_detail

// The camera `time` seconds into a shot. The same time always gives the same picture. Before the first
// key and after the last one it stands still.
[[nodiscard]] inline State sample(std::span<const Key> keys, float time) {
    shot_detail::check(keys);
    if (std::isnan(time))
        throw std::invalid_argument("The time of a shot is not a number");
    return shot_detail::at(keys, time);
}

// The same camera beside something that stands or moves in the world, like a door or a ship.
// `place` turns and moves. It must not scale.
[[nodiscard]] inline State within(const glm::mat4& place, State s) {
    const auto put = [&](glm::vec3 p) { return glm::vec3(place * glm::vec4(p, 1)); };
    const auto axes = glm::mat3(place) * s.axes();
    auto out = from(Perspective{put(s.eye), glm::normalize(-axes[2]), .75f, 1, .05f, 1000, glm::normalize(axes[1])});
    out.lens = s.lens, out.orthoHeight = s.orthoHeight, out.handheld = s.handheld;
    out.walls = s.walls, out.jumps = s.jumps;
    if (s.pivot)
        out.pivot = put(*s.pivot);
    if (s.focus)
        out.focus = put(*s.focus);
    return out;
}

// A smooth path through points, measured in metres. Slide a camera along it at a steady speed, or let it
// follow someone from the nearest place on the rail.
class Rail {
    static constexpr int steps = 32; // Between two points.
    std::vector<glm::vec3> path;
    std::vector<float> metres;

  public:
    explicit Rail(std::span<const glm::vec3> points) {
        if (points.size() < 2)
            throw std::invalid_argument("A rail needs two points");
        for (std::size_t i = 1; i < points.size(); ++i)
            if (!(glm::distance(points[i], points[i - 1]) > 1e-4f))
                throw std::invalid_argument("Point " + std::to_string(i) + " of a rail lies on the point before it");
        // A key for each point. Its time is the root of the distance, which keeps loops out of tight bends.
        std::vector<Key> keys;
        float at = 0;
        for (std::size_t i = 0; i < points.size(); ++i) {
            at += i ? std::sqrt(glm::distance(points[i], points[i - 1])) : 0;
            keys.push_back({.at = at, .eye = points[i]});
        }
        path.push_back(points.front()), metres.push_back(0);
        for (std::size_t i = 0; i + 1 < keys.size(); ++i)
            for (int k = 1; k <= steps; ++k) {
                const float t = glm::mix(keys[i].at, keys[i + 1].at, float(k) / steps);
                const auto p = k == steps ? keys[i + 1].eye
                                          : shot_detail::curve<glm::vec3>(keys, i, t, [](const Key& key) { return key.eye; });
                metres.push_back(metres.back() + glm::distance(p, path.back()));
                path.push_back(p);
            }
    }
    [[nodiscard]] float length() const { return metres.back(); }
    // The place this many metres from the start. It stops at both ends.
    [[nodiscard]] glm::vec3 at(float far) const {
        const auto next = std::upper_bound(metres.begin() + 1, metres.end() - 1, far) - metres.begin();
        const float gap = metres[next] - metres[next - 1];
        return glm::mix(path[next - 1], path[next], gap > 0 ? std::clamp((far - metres[next - 1]) / gap, 0.f, 1.f) : 1.f);
    }
    // How far along the rail its nearest place to `point` is.
    [[nodiscard]] float nearest(glm::vec3 point) const {
        float best = 0, least = std::numeric_limits<float>::max();
        for (std::size_t i = 1; i < path.size(); ++i) {
            const auto way = path[i] - path[i - 1];
            const float size = glm::dot(way, way), t = size > 0 ? std::clamp(glm::dot(point - path[i - 1], way) / size, 0.f, 1.f) : 0;
            const auto gap = point - path[i - 1] - way * t;
            if (const float far = glm::dot(gap, gap); far < least)
                least = far, best = glm::mix(metres[i - 1], metres[i], t);
        }
        return best;
    }
};

// One shot of a film.
struct Shot {
    std::span<const Key> keys; // Must outlive the film, unless the film keeps their owner.
    float seconds = 0;         // 0 ends with the last key.
    float shutter = 180;       // Motion blur, as Lens::shutter.
    float handheld = 0;        // As State::handheld.
    float frame = 16.f / 9;    // The picture that always fits, as Lens::frame.
};

// Plays shots one after another with a cut between them. Offer its state() to a director while it plays.
class Film {
    std::vector<Shot> shots;
    std::shared_ptr<const void> owner;
    std::vector<float> starts{0}; // One more than there are shots. The last is the length.
    float now = 0, before = 0;
    std::size_t current = 0;
    std::uint64_t cuts = 0;
    bool on = false, first = false;

    void enter(float seconds) {
        now = std::clamp(seconds, 0.f, length());
        std::size_t next = 0;
        while (next + 1 < shots.size() && now >= starts[next + 1])
            ++next;
        cuts += next != current;
        current = next;
    }

  public:
    Film() = default;
    // `keep` is what the keys live in, if the film shall hold on to it.
    explicit Film(std::span<const Shot> list, std::shared_ptr<const void> keep = {})
        : shots(list.begin(), list.end()), owner(std::move(keep)) {
        for (std::size_t i = 0; i < shots.size(); ++i) {
            shot_detail::check(shots[i].keys); // Names a key that is out of order.
            const float time = shots[i].seconds > 0 ? shots[i].seconds : shots[i].keys.back().at;
            if (!(time > 0) || !std::isfinite(time))
                throw std::invalid_argument("Shot " + std::to_string(i) + " has no length. Set its seconds");
            starts.push_back(starts.back() + time);
        }
    }
    [[nodiscard]] float length() const { return starts.back(); }
    [[nodiscard]] float time() const { return now; }
    [[nodiscard]] std::size_t shot() const { return current; }
    [[nodiscard]] bool playing() const { return on; }

    // Starts, or goes to another moment. The next update shows exactly that moment, with a cut.
    void play(float seconds = 0) {
        if (shots.empty())
            throw std::logic_error("A film without shots cannot play");
        enter(seconds);
        ++cuts;
        on = first = true;
    }
    // Skips the rest. Without an offer the camera of the game takes over.
    void stop() { on = false; }

    // Once a frame, also while nothing plays. After the last shot playing() is false.
    void update(float seconds) {
        before = now;
        if (!on)
            return;
        if (std::exchange(first, false)) {
            before = std::nextafter(now, -1.f);
            return;
        }
        enter(now + seconds);
        on = now < length();
    }
    // True in the one frame that reaches this moment. Start a line of speech or a door with it.
    [[nodiscard]] bool passed(float at) const { return before < at && at <= now; }

    [[nodiscard]] State state() const {
        if (shots.empty())
            throw std::logic_error("A film without shots has no picture");
        const auto& shot = shots[current];
        auto s = shot_detail::at(shot.keys, now - starts[current]);
        s.lens.shutter = shot.shutter, s.lens.frame = shot.frame;
        s.handheld = shot.handheld;
        s.jumps = cuts;
        return s;
    }
};
} // namespace engine::camera
