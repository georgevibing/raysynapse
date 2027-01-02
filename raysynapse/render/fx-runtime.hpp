#pragma once

#include "fx.hpp"
#include "fx-contact.hpp"
#include "fx-curves.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <span>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace raysynapse::render::fx {

inline constexpr std::uint32_t ticksPerSecond = 60;
inline constexpr std::uint32_t maxSources = 16;
inline constexpr std::uint32_t runtimeVersion = 2;

// World-space positions and radii in metres. A segment with radius zero emits
// along the line. A positive radius samples the lateral surface of a cylinder.
struct Source {
    glm::vec3 a{}, b{};
    float radius = 0.f;

    [[nodiscard]] static Source point(glm::vec3 position) { return {position, position, 0.f}; }
    [[nodiscard]] static Source segment(glm::vec3 start, glm::vec3 end, float r = 0.f) {
        return {start, end, r};
    }
};

struct ParticleSpec {
    glm::vec3 velocityMin{}, velocityMax{}; // m/s
    float minLifetime = 1.f, maxLifetime = 1.f; // seconds
    float radius = .5f; // metres
    glm::vec3 acceleration{}; // m/s^2
    float drag = 0.f; // Linear drag relative to moving air, in 1/s.
};

struct Emitter {
    ParticleSpec particle{};
    std::uint32_t particlesPerSecond = 1;
};

struct Start {
    std::span<const Source> source{};
    std::uint32_t seed = 1;
    glm::vec3 wind{};
    bool enabled = true;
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

enum class Trigger { impact, death };
inline constexpr std::uint32_t maxChildDepth = 8;

struct Child {
    Trigger trigger = Trigger::death;
    ParticleSpec particle{};
    std::uint32_t count = 1;
    std::uint32_t seed = 1;
    float minImpactSpeed = 0.f; // Inward normal speed in m/s. Ignored for death.
};

struct ParticleEvent {
    Trigger trigger;
    std::uint64_t id;
    Handle owner;
    std::uint32_t depth;
    glm::vec3 position, normal, velocity;
    std::uint32_t triangle; // Mesh input order. UINT32_MAX for a death.
    std::uint32_t seed;
    glm::vec3 surfaceVelocity{}; // World m/s at the contact point.
    float tickFraction = 1.f;    // Time from the beginning of this tick.
    bool operator==(const ParticleEvent&) const = default;
};

struct EmitterView {
    std::span<const Source> source;
    std::uint32_t seed;
    std::uint64_t tick;
    glm::vec3 wind;
    bool enabled, draining, paused;
    static constexpr std::string_view windUnit = "m/s";
};

struct Particle {
    glm::vec3 position{}, previous{}, velocity{};
    float age = 0.f;
    float lifetime = 0.f;
    float radius = 0.f;
    std::uint64_t id = 0;
    std::uint64_t event = 0;
    Handle owner{};
    std::uint32_t depth = 0;

    [[nodiscard]] glm::vec3 interpolate(float alpha) const {
        if (!(alpha >= 0.f && alpha <= 1.f))
            throw std::invalid_argument("fx.alpha must be in [0,1]");
        return glm::mix(previous, position, alpha);
    }

    bool operator==(const Particle&) const = default;
};

struct Limits {
    std::uint32_t particles = 4096;
    std::uint32_t emitters = 16;
    std::uint32_t events = 0; // Per tick. Zero disables event storage and child spawning.
    std::uint32_t triangles = 0;
    std::uint32_t motionSegments = 1; // Up to 32 equal collider intervals per particle tick.
};

struct Statistics {
    Limits limits;
    std::uint32_t live, active;
    std::uint64_t events, emitted, dropped, reservedBytes;
    std::uint64_t impacts, deaths, droppedEvents, contactClamps;
};

class World {
    // Closed-form coefficients for dv/dt = acceleration + drag * (wind - v).
    // Compute once per recipe, including the drag-free limit.
    struct Motion {
        glm::vec3 acceleration;
        float drag, velocityScale, positionScale;
    };
    struct Flight {
        Motion motion;
        glm::vec3 wind;
        std::uint32_t ticks = 0;
        std::uint64_t lineage = 0;
    };
    struct Rule {
        Child child;
        Motion motion;
    };
    struct Instance {
        std::array<Source, maxSources> sources{};
        std::uint32_t count = 0;
        Handle handle{};
        Emitter recipe{};
        Motion motion{};
        std::uint32_t seed = 0;
        glm::vec3 initialWind{}, wind{};
        bool initialEnabled = false, enabled = false, draining = false, paused = false;
        std::uint64_t tick = 0, ordinal = 0;
        std::uint32_t remainder = 0, live = 0;
        LifetimeCurve curve;
        std::array<Rule, maxChildDepth> chain{};
        std::uint32_t ruleCount = 0;
    };

  public:
    [[nodiscard]] static std::uint64_t requiredBytes(Limits limits) {
        if (limits.particles > (1u << 20))
            throw std::invalid_argument("fx.limits.particles must be in [0,1048576]");
        if (limits.emitters > 1024)
            throw std::invalid_argument("fx.limits.emitters must be in [0,1024]");
        if (limits.events > (1u << 20))
            throw std::invalid_argument("fx.limits.events must be in [0,1048576]");
        if (limits.triangles > 65536)
            throw std::invalid_argument("fx.limits.triangles must be in [0,65536]");
        if (!limits.motionSegments || limits.motionSegments > 32)
            throw std::invalid_argument("fx.limits.motionSegments must be in [1,32]");
        const auto extra = limits.motionSegments > 1
                               ? limits.triangles * (limits.motionSegments - 1) * sizeof(Triangle) +
                                     limits.events * sizeof(glm::vec3)
                               : 0;
        return extra + limits.emitters * sizeof(Instance) +
               limits.particles * (sizeof(Particle) + sizeof(Flight)) +
               limits.events * sizeof(ParticleEvent) + limits.triangles * detail::Collider::bytesPerTriangle;
    }

    World() : World(Limits{}) {}
    explicit World(Limits limits) : limits_(limits) {
        (void)requiredBytes(limits);
        emitters_.resize(limits.emitters);
        particles_.reserve(limits.particles);
        flights_.reserve(limits.particles);
        signals_.reserve(limits.events);
        collider_.reserve(limits.triangles, limits.motionSegments);
        if (limits.motionSegments > 1)
            anchors_.reserve(limits.events);
    }
    World(const World&) = delete;
    World& operator=(const World&) = delete;
    World(World&&) noexcept = default;
    World& operator=(World&&) noexcept = default;

    // Copy host shapes and parameters on entry. Only the handle is needed for subsequent edits.
    [[nodiscard]] Handle play(const Emitter& recipe, const Start& start) {
        validate(start.source);
        validateWind(start.wind);
        const auto motion = compile(recipe.particle);
        if (recipe.particlesPerSecond > 65536)
            throw std::invalid_argument("fx.particlesPerSecond must be in [0,65536]");
        for (std::uint32_t slot = 0; slot < emitters_.size(); ++slot) {
            Instance& emitter = emitters_[slot];
            if (emitter.handle.generation)
                continue;
            emitter = {};
            emitter.handle = {slot, ++generation_};
            emitter.recipe = recipe;
            emitter.motion = motion;
            emitter.seed = start.seed;
            emitter.initialWind = start.wind;
            emitter.initialEnabled = start.enabled;
            assign(emitter, start.source);
            reset(emitter);
            ++active_;
            return emitter.handle;
        }
        throw std::invalid_argument("fx.limits.emitters exhausted, kill an emitter or increase the limit");
    }

    [[nodiscard]] bool alive(Handle h) const noexcept {
        return h.generation != 0 && h.slot < emitters_.size() && emitters_[h.slot].handle == h;
    }

    // The source span borrows this slot until attach(), retirement or world destruction.
    [[nodiscard]] EmitterView inspect(Handle h) const {
        const auto& emitter = lookup(h);
        return {{emitter.sources.data(), emitter.count}, emitter.seed, emitter.tick, emitter.wind, emitter.enabled,
                emitter.draining, emitter.paused};
    }

    void setWind(Handle h, glm::vec3 value) {
        validateWind(value);
        lookup(h).wind = value;
    }

    // Replace CPU collision geometry for every particle, including unowned bursts.
    void setCollider(std::span<const Triangle> mesh, Response response = {}) {
        if (mesh.size() > limits_.triangles)
            throw std::invalid_argument("fx.limits.triangles exhausted, increase the world limit");
        collider_.set(mesh, response);
    }

    // Two poses of the same topology over one tick. Without another submission
    // the end pose remains stationary. Use setCollider for cuts or teleportation.
    void setMovingCollider(std::span<const Triangle> previous, std::span<const Triangle> current,
                           Response response = {}) {
        if (previous.size() != current.size())
            throw std::invalid_argument("fx.movingCollider requires matching triangle counts");
        if (current.size() > limits_.triangles)
            throw std::invalid_argument("fx.limits.triangles exhausted, increase the world limit");
        collider_.set(current, response, previous);
    }

    // Sample a non-linear trajectory at equal intervals, including both endpoints.
    // Only the collision query subdivides. Emission, forces and lifetimes stay at 60 Hz.
    void setSampledCollider(std::span<const std::span<const Triangle>> poses, Response response = {}) {
        if (poses.size() < 2 || poses.size() - 1 > limits_.motionSegments)
            throw std::invalid_argument("fx.sampledCollider requires 2 to limits.motionSegments + 1 poses");
        const auto size = poses.front().size();
        if (size > limits_.triangles)
            throw std::invalid_argument("fx.limits.triangles exhausted, increase the world limit");
        for (const auto triangles : poses)
            if (triangles.size() != size)
                throw std::invalid_argument("fx.sampledCollider requires matching triangle counts");
        collider_.set(poses.back(), response, poses.front(), poses.subspan(1, poses.size() - 2));
    }

    void setSampledCollider(std::span<const Triangle> previous, std::span<const Triangle> middle,
                            std::span<const Triangle> current, Response response = {}) {
        setSampledCollider(std::array{previous, middle, current}, response);
    }

    void setCurve(Handle h, std::span<const LifetimeKey> keys) { lookup(h).curve.set(keys); }
    [[nodiscard]] Appearance appearance(const Particle& p) const {
        if (!p.owner.generation)
            return {p.radius, glm::vec4(1)};
        if (!(p.lifetime > 0.f && p.lifetime <= 3600.f))
            throw std::invalid_argument("fx.appearance requires a live particle");
        return lookup(p.owner).curve.sample(p.age / p.lifetime, p.radius);
    }

    // Rule d acts only on particles at depth d and produces depth d+1. No links
    // to other emitters or back edges, including when a chain changes in flight.
    void setChain(Handle h, std::span<const Child> rules) {
        auto& emitter = lookup(h);
        if (!rules.empty() && !limits_.events)
            throw std::invalid_argument("fx.setChain requires nonzero fx.limits.events");
        if (rules.size() > maxChildDepth)
            throw std::invalid_argument("fx.chain exceeds the depth limit of 8");
        std::array<Rule, maxChildDepth> next{};
        for (std::size_t i = 0; i < rules.size(); ++i) {
            const auto& rule = rules[i];
            if (rule.trigger != Trigger::impact && rule.trigger != Trigger::death)
                throw std::invalid_argument("fx.chain.trigger must be impact or death");
            if (!rule.count || rule.count > 65536)
                throw std::invalid_argument("fx.chain.count must be in [1,65536]");
            if (!std::isfinite(rule.minImpactSpeed) || rule.minImpactSpeed < 0.f)
                throw std::invalid_argument("fx.chain.minImpactSpeed must be finite and nonnegative");
            next[i] = {rule, compile(rule.particle)};
        }
        emitter.chain = next;
        emitter.ruleCount = static_cast<std::uint32_t>(rules.size());
    }
    // Disable spawning only. Existing particles keep moving.
    void setEnabled(Handle h, bool value) {
        auto& emitter = lookup(h);
        if (emitter.draining && value)
            throw std::invalid_argument("fx.setEnabled requires restart during drain");
        emitter.enabled = value;
    }

    // Replace the source in world metres. Airborne particles stay in world space.
    void attach(Handle h, std::span<const Source> source) {
        validate(source);
        assign(lookup(h), source);
    }
    void restart(Handle h) {
        Instance& emitter = lookup(h);
        removeParticles(h);
        reset(emitter);
    }
    void stop(Handle h, Stop mode) {
        Instance& emitter = lookup(h);
        if (mode == Stop::Drain) {
            emitter.draining = true;
            emitter.enabled = false;
            emitter.paused = false;
        } else {
            removeParticles(h);
            retire(emitter);
        }
    }

    // Invalid input rejects the entire batch before allocating any event IDs.
    // Capacity pressure accepts the prefix that fits, in caller order.
    std::uint32_t emit(const ParticleSpec& recipe, std::span<const Burst> bursts) {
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
    std::uint32_t emit(const ParticleSpec& recipe, const Burst& burst) {
        return emit(recipe, std::span{&burst, 1});
    }

    // Use this emitter's sources and seed sequence, including for a zero-rate emitter.
    // An explicit burst can be prepared while paused. Disabled emitters reject births.
    std::uint32_t burst(Handle h, std::uint32_t count) {
        auto& emitter = lookup(h);
        if (!emitter.enabled)
            throw std::invalid_argument("fx.burst requires an enabled emitter");
        const auto before = particles_.size();
        spawn(emitter.recipe.particle, emitter.motion, {{}, count, emitter.seed, emitter.wind}, &emitter);
        return static_cast<std::uint32_t>(particles_.size() - before);
    }

    void pause(bool paused) noexcept { paused_ = paused; }
    void pause(Handle h, bool paused) { lookup(h).paused = paused; }
    [[nodiscard]] bool paused() const noexcept { return paused_; }
    [[nodiscard]] std::uint64_t tick() const noexcept { return tick_; }
    // Read before the next change to the pool. Particle IDs survive compaction.
    [[nodiscard]] std::span<const Particle> particles() const noexcept { return particles_; }
    // Borrowed snapshot from the last completed tick. IDs may have retired.
    [[nodiscard]] std::span<const ParticleEvent> events() const noexcept { return signals_; }
    [[nodiscard]] Statistics stats() const noexcept {
        return {limits_,
                static_cast<std::uint32_t>(particles_.size()),
                active_,
                events_,
                emitted_,
                dropped_,
                emitters_.capacity() * sizeof(Instance) + particles_.capacity() * sizeof(Particle) +
                    flights_.capacity() * sizeof(Flight) + signals_.capacity() * sizeof(ParticleEvent) +
                    collider_.bytes() + anchors_.capacity() * sizeof(glm::vec3),
                impacts_,
                deaths_,
                droppedEvents_,
                contactClamps_};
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
        signals_.clear();
        anchors_.clear();
        compact([&](Particle& p, Flight& flight) {
            auto* emitter = p.owner.generation ? &emitters_[p.owner.slot] : nullptr;
            if (emitter && emitter->paused)
                return true;
            p.age = float(++flight.ticks) / ticksPerSecond;
            if (p.age >= p.lifetime) {
                ++deaths_;
                record(p, flight, Trigger::death, p.position);
                if (emitter)
                    --emitter->live;
                return false;
            }
            p.previous = p.position;
            const auto& m = flight.motion;
            const auto wind = emitter ? emitter->wind : flight.wind;
            const auto acceleration = m.acceleration + (wind - p.velocity) * m.drag;
            p.position += p.velocity * dt + acceleration * m.positionScale;
            p.velocity += acceleration * m.velocityScale;
            if (!collider_.empty())
                collide(p, flight);
            return true;
        });
        collider_.finishStep();
        // All dead slots are available. Children start at age zero and can
        // first generate an event on the next tick.
        for (std::size_t i = 0; i < signals_.size(); ++i)
            children(signals_[i], i);
        for (auto& emitter : emitters_)
            if (emitter.handle.generation && !emitter.paused)
                update(emitter);
    }

  private:
    static constexpr float dt = 1.f / ticksPerSecond;
    Limits limits_;
    std::vector<Instance> emitters_;
    std::vector<Particle> particles_;
    std::vector<Flight> flights_;
    std::vector<ParticleEvent> signals_;
    std::vector<glm::vec3> anchors_; // Parallel to signals_ only on ticks with interior poses.
    detail::Collider collider_;
    std::uint64_t impacts_ = 0, deaths_ = 0, droppedEvents_ = 0, contactClamps_ = 0;
    std::uint64_t generation_ = 0, tick_ = 0, events_ = 0, emitted_ = 0, dropped_ = 0;
    std::uint32_t active_ = 0;
    bool paused_ = false;

    void require(Handle h) const {
        if (!alive(h))
            throw std::invalid_argument("fx.handle is stale, use the result of play()");
    }
    const Instance& lookup(Handle h) const {
        require(h);
        return emitters_[h.slot];
    }
    Instance& lookup(Handle h) {
        require(h);
        return emitters_[h.slot];
    }
    static void validateWind(glm::vec3 wind) {
        if (!detail::finite(wind) || glm::any(glm::greaterThan(glm::abs(wind), glm::vec3(100.f))))
            throw std::invalid_argument("fx.wind components must be in [-100,100] m/s");
    }
    static void validatePosition(glm::vec3 position) {
        if (!detail::finite(position) || glm::any(glm::greaterThan(glm::abs(position), glm::vec3(1e6f))))
            throw std::invalid_argument("fx.position components must be in [-1000000,1000000] m");
    }
    static void validate(std::span<const Source> source) {
        if (source.empty() || source.size() > maxSources)
            throw std::invalid_argument("fx.source requires 1 to 16 points or segments");
        for (const auto& shape : source) {
            validatePosition(shape.a);
            validatePosition(shape.b);
            if (!(shape.radius >= 0.f && shape.radius <= 100.f))
                throw std::invalid_argument("fx.source.radius must be in [0,100] m");
            if (shape.radius > 0.f && glm::length(shape.b - shape.a) < 1e-5f)
                throw std::invalid_argument("fx.source cylinder endpoints must be at least 0.00001 m apart");
        }
    }
    static Motion compile(const ParticleSpec& recipe) {
        if (!detail::finite(recipe.velocityMin) || !detail::finite(recipe.velocityMax) ||
            glm::any(glm::greaterThan(recipe.velocityMin, recipe.velocityMax)) ||
            glm::any(glm::lessThan(recipe.velocityMin, glm::vec3(-1000.f))) ||
            glm::any(glm::greaterThan(recipe.velocityMax, glm::vec3(1000.f))))
            throw std::invalid_argument("fx.velocityMin/Max must be ordered in [-1000,1000] m/s");
        if (!(recipe.minLifetime > 0 && recipe.maxLifetime <= 3600 && recipe.minLifetime <= recipe.maxLifetime))
            throw std::invalid_argument("fx.minLifetime/maxLifetime must be ordered in (0,3600] s");
        if (!(recipe.radius > 0 && recipe.radius <= 100))
            throw std::invalid_argument("fx.radius must be in (0,100] m");
        if (!detail::finite(recipe.acceleration) ||
            glm::any(glm::greaterThan(glm::abs(recipe.acceleration), glm::vec3(1000.f))))
            throw std::invalid_argument("fx.acceleration components must be in [-1000,1000] m/s^2");
        if (!(recipe.drag >= 0 && recipe.drag <= 1000))
            throw std::invalid_argument("fx.drag must be in [0,1000] /s");
        const double d = recipe.drag;
        const double v = d > 1e-6 ? -std::expm1(-d * dt) / d : dt;
        const double x = d > 1e-6 ? (dt - v) / d : .5 * dt * dt;
        return {recipe.acceleration, recipe.drag, float(v), float(x)};
    }
    static void assign(Instance& emitter, std::span<const Source> source) {
        // A caller may pass a subspan of inspect(h).source back to attach().
        for (std::size_t i = 0; i < source.size(); ++i)
            emitter.sources[i] = source[i];
        emitter.count = static_cast<std::uint32_t>(source.size());
    }
    static void reset(Instance& emitter) {
        emitter.wind = emitter.initialWind;
        emitter.enabled = emitter.initialEnabled;
        emitter.draining = emitter.paused = false;
        emitter.tick = emitter.ordinal = 0;
        emitter.live = emitter.remainder = 0;
    }
    void retire(Instance& emitter) {
        emitter.handle = {};
        --active_;
    }
    void update(Instance& emitter) {
        ++emitter.tick;
        if (emitter.enabled) {
            emitter.remainder += emitter.recipe.particlesPerSecond;
            const auto count = emitter.remainder / ticksPerSecond;
            emitter.remainder %= ticksPerSecond;
            if (count)
                spawn(emitter.recipe.particle, emitter.motion, {{}, count, emitter.seed, emitter.wind}, &emitter);
        }
        if (emitter.draining && !emitter.live)
            retire(emitter);
    }
    void record(const Particle& p, const Flight& flight, Trigger trigger, glm::vec3 position,
                glm::vec3 normal = {}, std::uint32_t triangle = UINT32_MAX, std::uint32_t hit = 0,
                glm::vec3 surfaceVelocity = {}, float tickFraction = 1.f, glm::vec3 endPosition = {}) {
        if (!limits_.events)
            return;
        if (signals_.size() == limits_.events) {
            ++droppedEvents_;
            return;
        }
        const auto key = (std::uint64_t(flight.ticks) << 32) | hit;
        const auto seed =
            static_cast<std::uint32_t>(detail::splitmix64(flight.lineage ^ detail::splitmix64(key)));
        signals_.push_back({trigger, p.id, p.owner, p.depth, position, normal, p.velocity, triangle, seed,
                            surfaceVelocity, tickFraction});
        if (collider_.sampled())
            anchors_.push_back(trigger == Trigger::impact ? endPosition : position);
    }

    // Sweep the analytic tick chord. Apply the same reflection to the unused
    // displacement and the integrated velocity, so contact consumes travel time.
    void collide(Particle& p, const Flight& flight) {
        using V = glm::dvec3;
        V start(p.previous), move = V(p.position) - start;
        double elapsed = 0.;
        for (std::uint32_t i = 0;; ++i) {
            const auto hit = collider_.sweep(start, move, p.radius, elapsed);
            if (hit.time > 1.) {
                if (i)
                    p.position = glm::vec3(start + move);
                return;
            }
            if (i == 4) {
                ++contactClamps_;
                p.position = glm::vec3(start);
                p.velocity = {};
                return;
            }
            ++impacts_;
            const V displacement = hit.surfaceDelta * (1. - elapsed);
            const V velocity = hit.surfaceDelta * double(ticksPerSecond);
            elapsed += (1. - elapsed) * hit.time;
            record(p, flight, Trigger::impact, glm::vec3(hit.point), glm::vec3(hit.normal), hit.triangle, i,
                   glm::vec3(velocity), float(elapsed), glm::vec3(hit.endPosition));
            start = hit.point + hit.normal * (double(p.radius) * (1. + 1e-6));
            move = collider_.respond((move - displacement) * (1. - hit.time), hit.normal) +
                   displacement * (1. - hit.time);
            p.velocity = glm::vec3(collider_.respond(V(p.velocity) - velocity, hit.normal) + velocity);
        }
    }

    void children(const ParticleEvent& event, std::size_t index) {
        if (!event.owner.generation)
            return;
        auto& emitter = emitters_[event.owner.slot];
        if (!emitter.enabled || event.depth >= emitter.ruleCount)
            return;
        const auto& rule = emitter.chain[event.depth];
        const auto& child = rule.child;
        if (child.trigger != event.trigger)
            return;
        if (event.trigger == Trigger::impact &&
            -glm::dot(event.velocity - event.surfaceVelocity, event.normal) < child.minImpactSpeed)
            return;
        // A sampled surface may change speed or bend after impact. Carry the
        // material point to the last pose instead of extrapolating across the seam.
        const auto anchor = anchors_.empty()
                                ? event.position + event.surfaceVelocity * ((1.f - event.tickFraction) * dt)
                                : anchors_[index];
        const auto start = anchor + event.normal * (child.particle.radius * (1.f + 1e-6f));
        spawn(child.particle, rule.motion, {start, child.count, event.seed ^ child.seed, emitter.wind},
              &emitter, event.depth + 1);
    }

    // Rotate through sources in caller order. Dropped particles still consume ordinals.
    static glm::vec3 sample(const Instance& emitter, std::uint64_t ordinal) {
        const auto& shape = emitter.sources[ordinal % emitter.count];
        if (shape.a == shape.b)
            return shape.a;
        const auto centre = glm::mix(shape.a, shape.b, detail::hash01(emitter.seed, ordinal, 4));
        if (shape.radius == 0.f)
            return centre;
        const auto axis = glm::normalize(shape.b - shape.a);
        const auto reference = std::abs(axis.y) < .999f ? glm::vec3(0, 1, 0) : glm::vec3(1, 0, 0);
        const auto side = glm::normalize(glm::cross(reference, axis));
        const float angle = 2.f * std::numbers::pi_v<float> * detail::hash01(emitter.seed, ordinal, 5);
        const auto radial = side * std::cos(angle) + glm::cross(axis, side) * std::sin(angle);
        return centre + radial * shape.radius;
    }
    void spawn(const ParticleSpec& recipe, Motion motion, const Burst& burst, Instance* emitter,
               std::uint32_t depth = 0) {
        if (!burst.count)
            return;
        ++events_;
        const auto available = limits_.particles - static_cast<std::uint32_t>(particles_.size());
        const auto count = std::min(burst.count, available);
        for (std::uint32_t i = 0; i < count; ++i) {
            const auto ordinal = emitter && !depth ? emitter->ordinal + i : i;
            Particle p;
            p.id = emitted_ + dropped_ + i + 1;
            p.event = events_;
            p.owner = emitter ? emitter->handle : Handle{};
            p.depth = depth;
            p.position = p.previous = emitter && !depth ? sample(*emitter, ordinal) : burst.position;
            for (int j = 0; j < 3; ++j)
                p.velocity[j] = detail::hashRange(burst.seed, ordinal, static_cast<std::uint32_t>(j),
                                                 recipe.velocityMin[j], recipe.velocityMax[j]);
            p.lifetime = detail::hashRange(burst.seed, ordinal, 3, recipe.minLifetime, recipe.maxLifetime);
            p.radius = recipe.radius;
            particles_.push_back(p);
            const auto lineage =
                limits_.events ? detail::splitmix64(burst.seed ^ detail::splitmix64(ordinal)) : 0;
            flights_.push_back({motion, burst.wind, 0, lineage});
        }
        emitted_ += count;
        dropped_ += burst.count - count;
        if (emitter) {
            if (!depth)
                emitter->ordinal += burst.count;
            emitter->live += count;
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

} // namespace raysynapse::render::fx
