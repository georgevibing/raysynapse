#pragma once

#include "fx.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace engine::render::fx {

inline constexpr std::uint32_t ticksPerSecond = 60;
inline constexpr std::uint32_t maxLogs = 16;
inline constexpr std::uint32_t runtimeVersion = 1;

struct Log {
    glm::vec3 a{}, b{};
    float radius = 0.f;
};

struct Sparks {
    glm::vec3 velocityMin{-.25f, .8f, -.25f};
    glm::vec3 velocityMax{.25f, 1.8f, .25f};
    float minLifetime = .35f;
    float maxLifetime = 1.15f;
    float radius = .0015f;
    float gravity = -2.2f; // Signed vertical acceleration in m/s^2.
    float drag = 1.6f;     // Linear drag relative to moving air, in 1/s.
};

// CPU source controls and airborne sparks. The host chooses how to render the plume.
struct WoodFire {
    Sparks sparks{};
    std::uint32_t sparksPerSecond = 12;
    std::uint32_t heatTicks = 30;
    std::uint32_t smokeTicks = 150;
};

namespace presets {
[[nodiscard]] inline Sparks sparks() { return {}; }
[[nodiscard]] inline WoodFire woodFire() { return {}; }
} // namespace presets

namespace woodFire {
struct Wind {
    static constexpr std::string_view unit = "m/s";
    static constexpr float maxComponent = 100.f;
};
struct Fuel {};
inline constexpr Wind wind{};
inline constexpr Fuel fuel{};
} // namespace woodFire

struct Ignition {
    std::span<const Log> source{};
    std::uint32_t seed = 1;
    glm::vec3 wind{};
    bool fuel = true;
};

struct Burst {
    glm::vec3 position{};
    std::uint32_t count = 1;
    std::uint32_t seed = 1;
    glm::vec3 wind{};
};

struct Handle {
    std::uint32_t slot = 0;
    std::uint64_t generation = 0; // Zero identifies an unattached particle.
    bool operator==(const Handle&) const = default;
};

enum class Stop { Drain, Kill };

struct FireView {
    std::span<const Log> source;
    std::uint32_t seed;
    std::uint64_t tick;
    glm::vec3 wind;
    bool fuel;
    float heat, smoke;
    bool draining, paused;
    static constexpr auto windUnit = woodFire::wind.unit;
};

struct Particle {
    glm::vec3 position{}, previous{}, velocity{};
    float age = 0.f;
    float lifetime = 0.f;
    float radius = 0.f;
    float heat = 1.f;
    std::uint64_t id = 0;
    std::uint64_t event = 0;
    Handle owner{};

    [[nodiscard]] glm::vec3 interpolate(float alpha) const {
        if (!(alpha >= 0.f && alpha <= 1.f))
            throw std::invalid_argument("fx.alpha must be in [0,1]");
        return glm::mix(previous, position, alpha);
    }

    bool operator==(const Particle&) const = default;
};

struct Limits {
    std::uint32_t particles = 4096;
    std::uint32_t effects = 16;
};

struct Statistics {
    Limits limits;
    std::uint32_t live, active;
    std::uint64_t events, emitted, dropped, reservedBytes;
};

class World {
    // Closed-form coefficients for dv/dt = gravity + drag * (wind - v).
    // Compute once per recipe, including the drag-free limit.
    struct Motion {
        float drag, gravity, velocityScale, positionScale;
    };
    struct Flight {
        Motion motion;
        glm::vec3 wind;
        std::uint32_t ticks = 0;
    };
    struct Fire {
        std::array<Log, maxLogs> logs{};
        std::uint32_t count = 0;
        Handle handle{};
        WoodFire recipe{};
        Motion motion{};
        std::uint32_t seed = 0;
        glm::vec3 initialWind{}, wind{};
        bool initialFuel = false, fuel = false, draining = false, paused = false;
        std::uint64_t tick = 0, ordinal = 0;
        std::uint32_t heat = 0, smoke = 0, remainder = 0, live = 0;
    };

  public:
    [[nodiscard]] static std::uint64_t requiredBytes(Limits limits) {
        if (limits.particles > (1u << 20))
            throw std::invalid_argument("fx.limits.particles must be in [0,1048576]");
        if (limits.effects > 1024)
            throw std::invalid_argument("fx.limits.effects must be in [0,1024]");
        return limits.effects * sizeof(Fire) + limits.particles * (sizeof(Particle) + sizeof(Flight));
    }

    World() : World(Limits{}) {}
    explicit World(Limits limits) : limits_(limits) {
        (void)requiredBytes(limits);
        fires_.resize(limits.effects);
        particles_.reserve(limits.particles);
        flights_.reserve(limits.particles);
    }
    World(const World&) = delete;
    World& operator=(const World&) = delete;
    World(World&&) noexcept = default;
    World& operator=(World&&) noexcept = default;

    [[nodiscard]] Handle play(const WoodFire& recipe, const Ignition& start) {
        validate(start.source);
        validateWind(start.wind);
        const auto motion = compile(recipe.sparks);
        if (recipe.sparksPerSecond > 65536)
            throw std::invalid_argument("woodFire.sparksPerSecond must be in [0,65536]");
        if (recipe.heatTicks == 0 || recipe.smokeTicks == 0)
            throw std::invalid_argument("woodFire.heatTicks and smokeTicks must be positive");
        for (std::uint32_t slot = 0; slot < fires_.size(); ++slot) {
            Fire& fire = fires_[slot];
            if (fire.handle.generation)
                continue;
            fire = {};
            fire.handle = {slot, ++generation_};
            fire.recipe = recipe;
            fire.motion = motion;
            fire.seed = start.seed;
            fire.initialWind = start.wind;
            fire.initialFuel = start.fuel;
            assign(fire, start.source);
            ignite(fire);
            ++active_;
            return fire.handle;
        }
        throw std::invalid_argument("fx.limits.effects exhausted, kill a fire or increase the limit");
    }

    [[nodiscard]] bool alive(Handle h) const noexcept {
        return h.generation != 0 && h.slot < fires_.size() && fires_[h.slot].handle == h;
    }

    [[nodiscard]] FireView inspect(Handle h) const {
        const auto& fire = lookup(h);
        return {{fire.logs.data(), fire.count}, fire.seed, fire.tick, fire.wind, fire.fuel,
                float(fire.heat) / float(fire.recipe.heatTicks),
                float(fire.smoke) / float(fire.recipe.smokeTicks), fire.draining, fire.paused};
    }

    void set(Handle h, woodFire::Wind, glm::vec3 value) {
        validateWind(value);
        lookup(h).wind = value;
    }
    void set(Handle h, woodFire::Fuel, bool value) {
        auto& fire = lookup(h);
        if (fire.draining && value)
            throw std::invalid_argument("woodFire.fuel requires restart during drain");
        fire.fuel = value;
    }

    // Replace the source in world metres. Airborne particles stay in world space.
    void attach(Handle h, std::span<const Log> source) {
        validate(source);
        assign(lookup(h), source);
    }
    void restart(Handle h) {
        Fire& fire = lookup(h);
        removeParticles(h);
        ignite(fire);
    }
    void stop(Handle h, Stop mode) {
        Fire& fire = lookup(h);
        if (mode == Stop::Drain) {
            fire.draining = true;
            fire.fuel = false;
            fire.paused = false;
        } else {
            removeParticles(h);
            retire(fire);
        }
    }

    // Invalid input rejects the entire batch before allocating any event IDs.
    // Capacity pressure accepts the prefix that fits, in caller order.
    std::uint32_t emit(const Sparks& recipe, std::span<const Burst> bursts) {
        const auto motion = compile(recipe);
        for (const auto& burst : bursts) {
            validatePosition(burst.position);
            validateWind(burst.wind);
        }
        const auto before = particles_.size();
        for (const auto& burst : bursts)
            spawn(recipe, motion, burst, nullptr);
        return static_cast<std::uint32_t>(particles_.size() - before);
    }
    std::uint32_t emit(const Sparks& recipe, const Burst& burst) {
        return emit(recipe, std::span{&burst, 1});
    }

    void pause(bool paused) noexcept { paused_ = paused; }
    void pause(Handle h, bool paused) { lookup(h).paused = paused; }
    [[nodiscard]] bool paused() const noexcept { return paused_; }
    [[nodiscard]] std::uint64_t tick() const noexcept { return tick_; }
    [[nodiscard]] std::span<const Particle> particles() const noexcept { return particles_; }
    [[nodiscard]] Statistics stats() const noexcept {
        return {limits_, static_cast<std::uint32_t>(particles_.size()), active_, events_, emitted_,
                dropped_, fires_.capacity() * sizeof(Fire) + particles_.capacity() * sizeof(Particle) +
                              flights_.capacity() * sizeof(Flight)};
    }

    void advance() {
        if (!paused_)
            step();
    }

    // Apply tick-stamped host events on arrival at each tick, including the target.
    // Reconstruct from a fresh world so seeking backwards needs no saved GPU state.
    template <class Timeline, class Apply>
    void replayTo(std::uint64_t target, const Timeline& cues, Apply&& apply) {
        if (tick_)
            throw std::invalid_argument("fx.replay requires a fresh world at tick zero");
        std::uint64_t last = 0;
        for (const auto& cue : cues) {
            if (cue.tick < last)
                throw std::invalid_argument("fx.replay cues must be ordered by tick");
            last = cue.tick;
        }
        for (const auto& cue : cues) {
            if (cue.tick > target)
                break;
            while (tick_ < cue.tick)
                step();
            apply(*this, cue);
        }
        while (tick_ < target)
            step();
    }

    void step() {
        ++tick_;
        compact([&](Particle& p, Flight& flight) {
            auto* fire = p.owner.generation ? &fires_[p.owner.slot] : nullptr;
            if (fire && fire->paused)
                return true;
            p.age = float(++flight.ticks) / ticksPerSecond;
            if (p.age >= p.lifetime) {
                if (fire)
                    --fire->live;
                return false;
            }
            p.previous = p.position;
            const auto& m = flight.motion;
            auto acceleration = ((fire ? fire->wind : flight.wind) - p.velocity) * m.drag;
            acceleration.y += m.gravity;
            p.position += p.velocity * dt + acceleration * m.positionScale;
            p.velocity += acceleration * m.velocityScale;
            p.heat = 1.f - p.age / p.lifetime;
            return true;
        });
        for (auto& fire : fires_)
            if (fire.handle.generation && !fire.paused)
                update(fire);
    }

  private:
    static constexpr float dt = 1.f / ticksPerSecond;
    Limits limits_;
    std::vector<Fire> fires_;
    std::vector<Particle> particles_;
    std::vector<Flight> flights_;
    std::uint64_t generation_ = 0, tick_ = 0, events_ = 0, emitted_ = 0, dropped_ = 0;
    std::uint32_t active_ = 0;
    bool paused_ = false;

    void require(Handle h) const {
        if (!alive(h))
            throw std::invalid_argument("fx.handle is stale, use the result of play()");
    }
    const Fire& lookup(Handle h) const {
        require(h);
        return fires_[h.slot];
    }
    Fire& lookup(Handle h) {
        require(h);
        return fires_[h.slot];
    }
    static void validateWind(glm::vec3 wind) {
        if (!detail::finite(wind) || glm::any(glm::greaterThan(glm::abs(wind), glm::vec3(woodFire::wind.maxComponent))))
            throw std::invalid_argument("fx.wind components must be in [-100,100] m/s");
    }
    static void validatePosition(glm::vec3 position) {
        if (!detail::finite(position) || glm::any(glm::greaterThan(glm::abs(position), glm::vec3(1e6f))))
            throw std::invalid_argument("fx.position components must be in [-1000000,1000000] m");
    }
    static void validate(std::span<const Log> source) {
        if (source.empty() || source.size() > maxLogs)
            throw std::invalid_argument("woodFire.source requires 1 to 16 log segments");
        for (const auto& log : source) {
            validatePosition(log.a);
            validatePosition(log.b);
            if (!(log.radius > 0.f && log.radius <= 100.f))
                throw std::invalid_argument("woodFire.source.radius must be in (0,100] m");
            if (glm::length(log.b - log.a) < 1e-5f)
                throw std::invalid_argument("woodFire.source endpoints must be at least 0.00001 m apart");
        }
    }
    static Motion compile(const Sparks& recipe) {
        if (!detail::finite(recipe.velocityMin) || !detail::finite(recipe.velocityMax) ||
            glm::any(glm::greaterThan(recipe.velocityMin, recipe.velocityMax)) ||
            glm::any(glm::lessThan(recipe.velocityMin, glm::vec3(-1000.f))) ||
            glm::any(glm::greaterThan(recipe.velocityMax, glm::vec3(1000.f))))
            throw std::invalid_argument("sparks.velocityMin/Max must be ordered in [-1000,1000] m/s");
        if (!(recipe.minLifetime > 0 && recipe.maxLifetime <= 3600 && recipe.minLifetime <= recipe.maxLifetime))
            throw std::invalid_argument("sparks.minLifetime/maxLifetime must be ordered in (0,3600] s");
        if (!(recipe.radius > 0 && recipe.radius <= 100))
            throw std::invalid_argument("sparks.radius must be in (0,100] m");
        if (!(std::abs(recipe.gravity) <= 1000))
            throw std::invalid_argument("sparks.gravity must be in [-1000,1000] m/s^2");
        if (!(recipe.drag >= 0 && recipe.drag <= 1000))
            throw std::invalid_argument("sparks.drag must be in [0,1000] /s");
        const double d = recipe.drag;
        const double v = d > 1e-6 ? -std::expm1(-d * dt) / d : dt;
        const double x = d > 1e-6 ? (dt - v) / d : .5 * dt * dt;
        return {recipe.drag, recipe.gravity, float(v), float(x)};
    }
    static void assign(Fire& fire, std::span<const Log> source) {
        // A caller may pass a subspan of inspect(h).source back to attach().
        for (std::size_t i = 0; i < source.size(); ++i)
            fire.logs[i] = source[i];
        fire.count = static_cast<std::uint32_t>(source.size());
    }
    static void ignite(Fire& fire) {
        fire.wind = fire.initialWind;
        fire.fuel = fire.initialFuel;
        fire.draining = fire.paused = false;
        fire.tick = fire.ordinal = 0;
        fire.live = fire.remainder = 0;
        fire.heat = fire.fuel ? fire.recipe.heatTicks : 0;
        fire.smoke = fire.fuel ? fire.recipe.smokeTicks : 0;
    }
    void retire(Fire& fire) {
        fire.handle = {};
        --active_;
    }
    void update(Fire& fire) {
        ++fire.tick;
        if (fire.fuel) {
            if (fire.heat < fire.recipe.heatTicks)
                ++fire.heat;
            fire.smoke = fire.recipe.smokeTicks;
            fire.remainder += fire.recipe.sparksPerSecond;
            const auto count = fire.remainder / ticksPerSecond;
            fire.remainder %= ticksPerSecond;
            if (count)
                spawn(fire.recipe.sparks, fire.motion, {{}, count, fire.seed, fire.wind}, &fire);
        } else if (fire.heat)
            --fire.heat;
        else if (fire.smoke)
            --fire.smoke;
        if (fire.draining && !fire.live && !fire.heat && !fire.smoke)
            retire(fire);
    }
    static glm::vec3 sample(const Fire& fire, std::uint64_t ordinal) {
        const auto& log = fire.logs[ordinal % fire.count];
        const auto axis = glm::normalize(log.b - log.a);
        const auto side = glm::normalize(glm::cross(std::abs(axis.y) < .999f ? glm::vec3(0, 1, 0)
                                                                            : glm::vec3(1, 0, 0), axis));
        const float u = detail::hash01(fire.seed, ordinal, 4);
        const float s = detail::hashRange(fire.seed, ordinal, 5, -.95f, .95f);
        const auto radial = side * s + glm::cross(axis, side) * std::sqrt(1.f - s * s);
        return glm::mix(log.a, log.b, u) + radial * log.radius;
    }
    void spawn(const Sparks& recipe, Motion motion, const Burst& burst, Fire* fire) {
        if (!burst.count)
            return;
        ++events_;
        const auto available = limits_.particles - static_cast<std::uint32_t>(particles_.size());
        const auto count = std::min(burst.count, available);
        for (std::uint32_t i = 0; i < count; ++i) {
            const auto ordinal = fire ? fire->ordinal + i : i;
            Particle p;
            p.id = emitted_ + dropped_ + i + 1;
            p.event = events_;
            p.owner = fire ? fire->handle : Handle{};
            p.position = p.previous = fire ? sample(*fire, ordinal) : burst.position;
            for (int j = 0; j < 3; ++j)
                p.velocity[j] = detail::hashRange(burst.seed, ordinal, static_cast<std::uint32_t>(j),
                                                 recipe.velocityMin[j], recipe.velocityMax[j]);
            p.lifetime = detail::hashRange(burst.seed, ordinal, 3, recipe.minLifetime, recipe.maxLifetime);
            p.radius = recipe.radius;
            particles_.push_back(p);
            flights_.push_back({motion, burst.wind});
        }
        emitted_ += count;
        dropped_ += burst.count - count;
        if (fire) {
            fire->ordinal += burst.count;
            fire->live += count;
        }
    }
    // Compact the draw stream and the simulation-only fields in the same stable order.
    template <class Keep> void compact(Keep keep) {
        std::size_t next = 0;
        for (std::size_t i = 0; i < particles_.size(); ++i) {
            if (!keep(particles_[i], flights_[i]))
                continue;
            if (next != i) {
                particles_[next] = particles_[i];
                flights_[next] = flights_[i];
            }
            ++next;
        }
        particles_.resize(next);
        flights_.resize(next);
    }
    void removeParticles(Handle h) {
        compact([&](const Particle& p, const Flight&) { return p.owner != h; });
    }
};

} // namespace engine::render::fx
