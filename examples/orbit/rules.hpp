// SPDX-License-Identifier: MIT
// Tidal Relay rules. GLM only, no renderer and no allocation. The lagoon is the
// XZ plane and vec2 holds (x, z). Screen up is negative z. One seed and the
// same input sequence always replay the same shift.
#pragma once

#include <glm/glm.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <span>

namespace tidal {
using glm::vec2;

inline constexpr float pi = std::numbers::pi_v<float>;
inline constexpr float stepSeconds = 1.f / 120, maxFrame = .1f;
inline constexpr vec2 arena{16.5f, 9.f}; // Half extents of the playable lagoon.
inline constexpr float tugRadius = .55f, buoyRadius = .42f, mantaRadius = .55f;
inline constexpr float dockRadius = 3.9f, linkLength = 1.05f;
inline constexpr float tideSeconds = 60, dashSeconds = .28f, dashCost = .5f, buoyLife = 24;
inline constexpr int hullFull = 4, tides = 5;
inline constexpr std::array<int, tides> quotas{5, 7, 9, 11, 14};
inline constexpr std::size_t maxBuoys = 32, maxMantas = 64, maxPulses = 12, maxTow = 12, maxEvents = 64;

struct Reef {
    vec2 at;
    float radius;
};
// The first reef carries the relay lighthouse.
inline constexpr std::array<Reef, 5> reefs{Reef{{0, 0}, 2.1f}, Reef{{-9.8f, -4.4f}, 1.6f}, Reef{{10.2f, 4.2f}, 1.7f},
                                           Reef{{-8.2f, 5.4f}, 1.3f}, Reef{{8.4f, -5.2f}, 1.35f}};
inline constexpr std::array<vec2, 4> ventSites{vec2{-4.8f, -6.4f}, vec2{5.f, 6.5f}, vec2{-14.f, .8f}, vec2{14.f, -.6f}};

enum class Phase { title, play, clear, won, lost };
enum class Kind { pickup, deliver, severed, hit, dash, ride, shelter, pulse, tide, clear, won, lost };

struct Input {
    vec2 move{0};
    bool dash = false, start = false, restart = false,
         pause = false; // Press edges.
};
struct Event {
    Kind kind = Kind::tide;
    vec2 at{0};
    int value = 0;
};
struct Tug {
    vec2 at{0, 4.6f}, velocity{0}, dashDirection{1, 0};
    float heading = 0, dash = 0, invulnerable = 0;
};
enum class Float { none, loose, towed };
struct Buoy {
    Float state = Float::none;
    vec2 at{0}, velocity{0};
    float age = 0, grace = 0;
    std::uint32_t serial = 0;
};
struct Manta {
    bool alive = false, leader = false;
    vec2 at{0}, direction{1, 0};
    float speed = 0, heading = 0, age = 0, phase = 0;
    std::uint32_t serial = 0;
};
struct Pulse {
    bool alive = false, spent = false;
    vec2 at{0};
    float radius = 0, reach = 0;
    std::uint32_t serial = 0;
};
struct Vent {
    bool active = false;
    float timer = 0;
};

inline float length2(vec2 v) {
    return glm::dot(v, v);
}
inline vec2 unit(vec2 v, vec2 fallback = {1, 0}) {
    const float size = glm::length(v);
    return std::isfinite(size) && size > 1e-5f ? v / size : fallback;
}
inline bool finite(vec2 v) {
    return std::isfinite(v.x) && std::isfinite(v.y);
}
inline float segmentDistance(vec2 a, vec2 b, vec2 p) {
    const auto ab = b - a;
    const float size = length2(ab);
    const float t = size > 1e-8f ? std::clamp(glm::dot(p - a, ab) / size, 0.f, 1.f) : 0.f;
    return glm::length(p - (a + ab * t));
}

struct Rules {
    Phase phase = Phase::title;
    bool paused = false;
    std::uint64_t totalRescued = 0; // Across runs, for the automated pilot.
    int tide = 0, delivered = 0, rescued = 0, hull = hullFull, score = 0, best = 0, combo = 0;
    float time = 0, left = tideSeconds, charge = 1, intermission = 0, finished = 0;
    Tug tug;
    std::array<Buoy, maxBuoys> buoys{};
    std::array<Manta, maxMantas> mantas{};
    std::array<Pulse, maxPulses> pulses{};
    std::array<Vent, ventSites.size()> vents{};
    std::array<std::uint8_t, maxTow> tow{}; // Buoy slots from the tug outward.
    int towed = 0;

    explicit Rules(std::uint32_t value = 0x71de1u) : seed(value ? value : 1u), random(seed) {}

    [[nodiscard]] std::span<const Event> events() const { return std::span(log).first(logged); }
    [[nodiscard]] int quota() const { return quotas[std::size_t(std::clamp(tide, 0, tides - 1))]; }
    [[nodiscard]] bool running() const { return phase == Phase::play || phase == Phase::clear; }
    [[nodiscard]] vec2 flow() const {
        const float angle = .6f + 1.1f * float(tide);
        return vec2(std::cos(angle), std::sin(angle)) * ((.35f + .2f * float(tide)) * std::sin(time * 2 * pi / 24));
    }
    // 0 while idle, rising to 1 as the next pulse is about to leave the vent.
    [[nodiscard]] float ventCharge(std::size_t i) const {
        return vents[i].active ? std::clamp(1 - vents[i].timer / 1.2f, 0.f, 1.f) : 0.f;
    }
    [[nodiscard]] static bool sheltered(vec2 from, vec2 to) {
        return std::ranges::any_of(reefs,
                                   [&](const Reef& r) { return segmentDistance(from, to, r.at) < r.radius * .8f; });
    }

    // Advances by a real frame in fixed steps. Nonfinite input becomes neutral
    // and a long stall is shortened, so a bad device report cannot break a run.
    void step(Input input, float dt) {
        logged = 0;
        if (!finite(input.move))
            input.move = {0, 0};
        if (length2(input.move) > 1)
            input.move = unit(input.move);
        // Hold the result briefly so a late dash press cannot skip it.
        const bool ended = phase == Phase::won || phase == Phase::lost;
        if (input.restart || (input.start && ended && time - finished > .8f))
            restart();
        else if (input.start && phase == Phase::title)
            restart();
        if (input.pause && running())
            paused = !paused;
        if (paused)
            return;
        if (input.dash)
            dashBuffer = .14f;
        pending += std::isfinite(dt) ? double(std::clamp(dt, 0.f, maxFrame)) : 0.;
        while (pending >= double(stepSeconds) - 1e-6) {
            pending -= double(stepSeconds);
            tick(input.move);
        }
    }

    void restart() {
        const int keep = std::max(best, score);
        const auto lifetime = totalRescued;
        const auto serial = serials;
        const auto value = seed;
        const auto count = logged;
        const auto history = log;
        *this = Rules(value);
        log = history;
        logged = count;
        totalRescued = lifetime;
        serials = serial; // Never reuse an actor identity after a restart.
        best = keep;
        begin(0);
    }

    // Plays with ordinary input. Used by the smoke run and the tests.
    [[nodiscard]] Input autopilot() const {
        Input out;
        if (phase == Phase::title || phase == Phase::won || phase == Phase::lost) {
            out.start = true;
            return out;
        }
        vec2 goal{0};
        const int wanted = std::min({5, quota() - delivered, int(maxTow)});
        const bool docked = glm::length(tug.at) < dockRadius && towed > 0;
        if (!docked && towed < std::max(1, wanted)) {
            float nearest = 1e9f;
            for (const auto& b : buoys) {
                const float d = length2(b.at - tug.at);
                if (b.state == Float::loose && b.age < buoyLife - 3 && d < nearest) {
                    nearest = d;
                    goal = b.at;
                }
            }
        }
        auto steer = unit(goal - tug.at, {0, 0});
        for (const auto& r : reefs) {
            const auto away = tug.at - r.at;
            const float gap = glm::length(away) - r.radius - tugRadius;
            const bool seeking = glm::length(goal - r.at) < r.radius;
            if (gap > 1.4f || seeking || glm::dot(steer, away) >= 0)
                continue;
            const auto n = unit(away);
            vec2 side{-n.y, n.x};
            if (glm::dot(side, goal - tug.at) < 0)
                side = -side;
            steer += side * (1.5f * (1.4f - gap)) + n * .5f;
        }
        for (const auto& m : mantas) {
            const auto away = tug.at - (m.at + m.direction * (m.speed * .25f));
            const float d = glm::length(away);
            if (m.alive && d < 3.4f)
                steer += unit(away) * (2.2f * (3.4f - d) / 3.4f);
        }
        for (const auto& p : pulses) {
            const float gap = glm::length(tug.at - p.at) - p.radius;
            if (p.alive && !p.spent && gap > 0 && gap < 1.1f)
                out.dash = charge >= dashCost;
        }
        out.move = length2(steer) > 1 ? unit(steer) : steer;
        return out;
    }

    // Public so a test or a level script can stage an exact situation.
    bool addBuoy(vec2 at) {
        for (auto& b : buoys)
            if (b.state == Float::none) {
                b = {Float::loose, at, {0, 0}, 0, 0, ++serials};
                return true;
            }
        return false;
    }
    bool addPulse(vec2 at) {
        for (auto& p : pulses)
            if (!p.alive) {
                p = {true, false, at, .3f, 7 + .5f * float(tide), ++serials};
                emit(Kind::pulse, at);
                return true;
            }
        return false;
    }
    bool addManta(vec2 at, vec2 direction, float speed, float wave = 0, bool leader = true) {
        for (auto& m : mantas)
            if (!m.alive) {
                direction = unit(direction);
                m = {true, leader, at, direction, speed, std::atan2(direction.y, direction.x), 0, wave, ++serials};
                return true;
            }
        return false;
    }

  private:
    std::uint32_t seed, random, serials = 0;
    double pending = 0;
    float dashBuffer = 0, buoyTimer = 0, flockTimer = 0, unloadTimer = 0;
    std::array<Event, maxEvents> log{};
    std::size_t logged = 0;

    float chance() { // [0, 1)
        random ^= random << 13;
        random ^= random >> 17;
        random ^= random << 5;
        return float(random >> 8) * (1.f / 16777216.f);
    }
    float between(float low, float high) { return low + (high - low) * chance(); }
    void emit(Kind kind, vec2 at, int value = 0) {
        if (logged < log.size()) // Presentation only. Dropping one never changes play.
            log[logged++] = {kind, at, value};
    }

    void begin(int next) {
        phase = Phase::play;
        tide = next;
        delivered = 0;
        left = tideSeconds;
        buoyTimer = 0;
        flockTimer = 4;
        const std::size_t active = std::min(vents.size(), std::size_t(1 + tide));
        for (std::size_t i = 0; i < vents.size(); ++i)
            vents[i] = {i < active, 3.5f + 1.7f * float(i)};
        for (int i = 0; i < 4; ++i)
            scatterBuoy();
        emit(Kind::tide, tug.at, tide + 1);
    }

    void scatterBuoy() {
        for (int attempt = 0; attempt < 12; ++attempt) {
            const vec2 at{between(-arena.x + 1, arena.x - 1), between(-arena.y + 1, arena.y - 1)};
            const bool blocked =
                std::ranges::any_of(reefs, [&](const Reef& r) { return glm::length(at - r.at) < r.radius + 1; }) ||
                glm::length(at) < dockRadius + .8f || glm::length(at - tug.at) < 3.5f;
            if (!blocked) {
                addBuoy(at);
                return;
            }
        }
    }

    void launchFlock() {
        const int side = int(chance() * 4) & 3;
        const float sign = side & 1 ? 1.f : -1.f;
        const vec2 from = side < 2 ? vec2{sign * (arena.x + 5), between(-arena.y, arena.y)}
                                   : vec2{between(-arena.x, arena.x), sign * (arena.y + 5)};
        const vec2 target{between(-.6f, .6f) * arena.x, between(-.6f, .6f) * arena.y};
        const auto direction = unit(target - from);
        const vec2 across{-direction.y, direction.x};
        const float speed = 4.2f + .45f * float(tide), wave = between(0, 2 * pi);
        const int count = 3 + tide;
        for (int i = 0; i < count; ++i) {
            const float row = float((i + 1) / 2), wing = i & 1 ? 1.f : -1.f;
            if (!addManta(from - direction * (row * 1.15f) + across * (wing * row * 1.1f), direction, speed, wave,
                          i == 0))
                return;
        }
    }

    void sever(int from) {
        from = std::clamp(from, 0, towed);
        if (from == towed)
            return;
        emit(Kind::severed, buoys[tow[std::size_t(from)]].at, towed - from);
        for (int i = from; i < towed; ++i) {
            auto& b = buoys[tow[std::size_t(i)]];
            const float angle = between(0, 2 * pi);
            b.state = Float::loose;
            b.velocity = vec2(std::cos(angle), std::sin(angle)) * 3.2f;
            b.age = 0;
            b.grace = .7f;
        }
        towed = from;
    }

    void damage(vec2 from) {
        if (tug.invulnerable > 0 || tug.dash > 0 || phase != Phase::play)
            return;
        hull = std::max(0, hull - 1);
        tug.invulnerable = 1.6f;
        tug.velocity = unit(tug.at - from) * 9.f;
        emit(Kind::hit, tug.at, hull);
        sever(towed / 2);
        if (hull == 0)
            finish(Phase::lost);
    }

    void finish(Phase result) {
        phase = result;
        finished = time;
        best = std::max(best, score);
        emit(result == Phase::won ? Kind::won : Kind::lost, tug.at, score);
    }

    static void pushOut(vec2& at, vec2& velocity, float radius) {
        for (const auto& r : reefs) {
            const auto away = at - r.at;
            const float size = r.radius + radius;
            if (length2(away) >= size * size)
                continue;
            const auto n = unit(away);
            at = r.at + n * size;
            velocity -= n * std::min(0.f, glm::dot(velocity, n));
        }
        for (int axis = 0; axis < 2; ++axis) {
            const float limit = arena[axis] - radius;
            if (std::abs(at[axis]) > limit) {
                at[axis] = std::copysign(limit, at[axis]);
                velocity[axis] = 0;
            }
        }
    }

    void moveTug(vec2 move) {
        constexpr float h = stepSeconds;
        tug.invulnerable = std::max(0.f, tug.invulnerable - h);
        charge = std::min(1.f, charge + .2f * h);
        dashBuffer = std::max(0.f, dashBuffer - h);
        const bool steering = length2(move) > .0004f;
        if (dashBuffer > 0 && tug.dash <= 0 && charge >= dashCost) {
            charge -= dashCost;
            dashBuffer = 0;
            tug.dash = dashSeconds;
            tug.dashDirection = steering ? unit(move) : vec2(std::cos(tug.heading), std::sin(tug.heading));
            emit(Kind::dash, tug.at);
        }
        if (tug.dash > 0) {
            tug.dash = std::max(0.f, tug.dash - h);
            tug.velocity = tug.dashDirection * 18.f;
            if (tug.dash == 0) {
                tug.velocity = tug.dashDirection * 9.f;
                tug.invulnerable = std::max(tug.invulnerable, .12f);
            }
        } else
            tug.velocity += (move * 8.6f - tug.velocity) * (1 - std::exp(-h * (steering ? 7.f : 3.5f)));
        tug.at += (tug.velocity + flow()) * h;
        pushOut(tug.at, tug.velocity, tugRadius);
        if (length2(tug.velocity) > .2f) {
            const float wanted = std::atan2(tug.velocity.y, tug.velocity.x);
            tug.heading += std::remainder(wanted - tug.heading, 2 * pi) * (1 - std::exp(-h * 12));
            tug.heading = std::remainder(tug.heading, 2 * pi);
        }
    }

    void moveTow() {
        auto ahead = tug.at - vec2(std::cos(tug.heading), std::sin(tug.heading)) * .55f;
        for (int i = 0; i < towed; ++i) {
            auto& b = buoys[tow[std::size_t(i)]];
            const auto gap = b.at - ahead;
            if (length2(gap) > linkLength * linkLength)
                b.at = ahead + unit(gap) * linkLength;
            vec2 ignored{0};
            pushOut(b.at, ignored, buoyRadius * .7f);
            ahead = b.at;
        }
    }

    void moveBuoys() {
        constexpr float h = stepSeconds;
        for (std::size_t i = 0; i < buoys.size(); ++i) {
            auto& b = buoys[i];
            if (b.state != Float::loose)
                continue;
            b.age += h;
            b.grace = std::max(0.f, b.grace - h);
            b.velocity *= std::exp(-1.6f * h);
            b.at += (b.velocity + flow()) * h;
            pushOut(b.at, b.velocity, buoyRadius);
            if (b.age >= buoyLife) {
                b.state = Float::none;
                continue;
            }
            const float reach = tugRadius + buoyRadius + .35f;
            if (b.grace <= 0 && towed < int(maxTow) && length2(b.at - tug.at) < reach * reach) {
                b.state = Float::towed;
                tow[std::size_t(towed++)] = std::uint8_t(i);
                emit(Kind::pickup, b.at, towed);
            }
        }
    }

    void unload() {
        unloadTimer = std::max(0.f, unloadTimer - stepSeconds);
        if (glm::length(tug.at) > dockRadius || towed == 0) {
            if (towed == 0 || glm::length(tug.at) > dockRadius + .4f)
                combo = 0;
            return;
        }
        if (unloadTimer > 0)
            return;
        unloadTimer = .13f;
        auto& b = buoys[tow[std::size_t(--towed)]];
        b.state = Float::none;
        ++combo;
        ++delivered;
        ++rescued;
        ++totalRescued;
        const int points = 50 * combo; // A longer chain in one visit is worth more per buoy.
        score += points;
        charge = std::min(1.f, charge + .3f);
        emit(Kind::deliver, b.at, points);
        if (delivered < quota())
            return;
        score += 5 * int(left);
        best = std::max(best, score);
        for (auto& m : mantas)
            m.alive = false;
        for (auto& p : pulses)
            p.alive = false;
        for (auto& v : vents)
            v.active = false;
        if (tide + 1 == tides) {
            finish(Phase::won);
            return;
        }
        phase = Phase::clear;
        intermission = 2.8f;
        hull = std::min(hullFull, hull + 1);
        emit(Kind::clear, tug.at, 5 * int(left));
    }

    void moveMantas() {
        constexpr float h = stepSeconds;
        for (auto& m : mantas) {
            if (!m.alive)
                continue;
            m.age += h;
            const vec2 across{-m.direction.y, m.direction.x};
            const auto velocity = m.direction * m.speed + across * (1.3f * std::cos(1.4f * m.age + m.phase));
            m.at += velocity * h;
            m.heading = std::atan2(velocity.y, velocity.x);
            const bool outside = std::abs(m.at.x) > arena.x + 6 || std::abs(m.at.y) > arena.y + 6;
            if ((m.age > 4 && outside) || m.age > 16) {
                m.alive = false;
                continue;
            }
            const float cut = mantaRadius + buoyRadius * .8f;
            for (int i = 0; i < towed; ++i)
                if (length2(buoys[tow[std::size_t(i)]].at - m.at) < cut * cut) {
                    sever(i);
                    break;
                }
            const float touch = mantaRadius + tugRadius * .8f;
            if (length2(tug.at - m.at) < touch * touch)
                damage(m.at);
            if (phase != Phase::play)
                return;
        }
    }

    void movePulses() {
        constexpr float h = stepSeconds;
        for (std::size_t i = 0; i < vents.size(); ++i) {
            if (!vents[i].active)
                continue;
            vents[i].timer -= h;
            if (vents[i].timer <= 0) {
                addPulse(ventSites[i]);
                vents[i].timer = 6.6f - .55f * float(tide);
            }
        }
        for (auto& p : pulses) {
            if (!p.alive)
                continue;
            p.radius += 5.2f * h;
            if (p.radius >= p.reach) {
                p.alive = false;
                continue;
            }
            if (p.spent || std::abs(glm::length(tug.at - p.at) - p.radius) > .42f)
                continue;
            if (sheltered(p.at, tug.at)) {
                p.spent = true;
                emit(Kind::shelter, tug.at);
            } else if (tug.dash > 0) {
                p.spent = true;
                score += 50;
                charge = std::min(1.f, charge + .3f);
                emit(Kind::ride, tug.at, 50);
            } else if (tug.invulnerable <= 0) {
                p.spent = true;
                damage(p.at);
                if (phase != Phase::play)
                    return;
            }
        }
    }

    void tick(vec2 move) {
        constexpr float h = stepSeconds;
        time += h;
        if (!running())
            return;
        moveTug(move);
        moveTow();
        if (phase == Phase::clear) {
            intermission -= h;
            if (intermission <= 0)
                begin(tide + 1);
            return;
        }
        moveBuoys();
        unload();
        if (phase != Phase::play)
            return;
        left = std::max(0.f, left - h);
        if (left == 0) {
            finish(Phase::lost);
            return;
        }
        buoyTimer -= h;
        if (buoyTimer <= 0) {
            buoyTimer = .9f;
            const auto loose = std::ranges::count_if(buoys, [](const Buoy& b) { return b.state == Float::loose; });
            if (loose < 5 + tide)
                scatterBuoy();
        }
        flockTimer -= h;
        if (flockTimer <= 0) {
            flockTimer = 7.2f - .8f * float(tide);
            launchFlock();
        }
        moveMantas();
        if (phase == Phase::play)
            movePulses();
    }
};
} // namespace tidal
