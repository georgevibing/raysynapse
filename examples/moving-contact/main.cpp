#include <raysynapse/animation/animation.hpp>
#include <raysynapse/render/fx-runtime.hpp>

#include <array>
#include <cmath>
#include <iostream>
#include <stdexcept>

namespace anim = raysynapse::animation;
namespace fx = raysynapse::render::fx;

// A 10 cm arm turns through ten degrees during one particle tick. A particle
// just outside the tip's circle is out of reach of the endpoint chord.
void hinge() {
    constexpr float tick = 1.f / fx::ticksPerSecond;
    constexpr double arm = .1, distance = .10015, radius = .00035;
    const double halfAngle = glm::radians(5.);
    const auto key = [](double angle) { return glm::vec4(0, 0, std::sin(angle * .5), std::cos(angle * .5)); };
    anim::Rig rig;
    rig.bones = {{"hinge"}};
    rig.bindings = {{0}};
    for (glm::vec3 p : {glm::vec3{arm, 0, 0}, glm::vec3{.09f, 0, -.03f}, glm::vec3{.09f, 0, .03f}}) {
        rig.vertices.push_back({p, {0, 1, 0}, {}, {1, 0, 0, 1}, glm::vec4(1)});
        rig.influences.push_back({{0}, {1}});
    }
    rig.clips = {{"turn",
                  tick,
                  {{anim::Channel::rotation,
                    0,
                    anim::Interpolation::linear,
                    {0, tick},
                    {key(-halfAngle), key(halfAngle)}}}}};
    anim::Player player;
    if (!player.bind(rig) || !player.play(rig.clip("turn"), false))
        throw std::runtime_error("Cannot play the hinge");
    auto vertices = rig.vertices;
    const auto pose = [&](double time) {
        if (!player.seek(time) || !player.skin(vertices))
            throw std::runtime_error("Cannot sample the hinge");
        return std::array{fx::Triangle{vertices[0].position, vertices[1].position, vertices[2].position}};
    };
    const auto before = pose(0), middle = pose(.5 * tick), after = pose(tick);
    fx::World direct({.particles = 1, .events = 4, .triangles = 1});
    fx::World sampled({.particles = 1, .events = 4, .triangles = 1, .motionSegments = 2});
    direct.setMovingCollider(before, after);
    sampled.setSampledCollider(before, middle, after);
    for (auto* world : {&direct, &sampled}) {
        world->emit({.radius = float(radius)}, {.position = {float(distance), 0, 0}});
        world->step();
    }
    if (!direct.events().empty() || sampled.events().empty())
        throw std::runtime_error("Expected a hit only with the midpoint");
    // At first contact the arm, hinge-to-centre distance and particle radius
    // form a triangle. Compare the measured time to the exact circular arc.
    const auto angle = std::acos((arm * arm + distance * distance - radius * radius) / (2 * arm * distance));
    const auto exact = .5 - angle / (2 * halfAngle);
    const auto measured = sampled.events().front().tickFraction;
    const auto microseconds = std::abs(measured - exact) * 1e6 / fx::ticksPerSecond;
    if (!(microseconds <= 7.))
        throw std::runtime_error("Hinge contact time outside tolerance");
    std::cout << "Hinge impact at " << measured << " of the tick, " << microseconds
              << " us from the circular arc\n";
}

int main() {
    // Stand-in for a loaded rig. A child joint raises one corner faster than the base.
    anim::Rig rig;
    rig.bones = {{"base"}, {"tip", 0}};
    rig.bindings = {{0}, {1}};
    for (glm::vec3 p : {glm::vec3{-2, -1, -2}, glm::vec3{2, -1, -2}, glm::vec3{0, -1, 2}})
        rig.vertices.push_back({p, {0, 1, 0}, {}, {1, 0, 0, 1}, glm::vec4(1)});
    rig.influences = {{{0}, {1}}, {{0}, {1}}, {{1}, {1}}};
    constexpr float tick = 1.f / fx::ticksPerSecond;
    rig.clips = {{"lift",
                  tick,
                  {{anim::Channel::translation,
                    0,
                    anim::Interpolation::linear,
                    {0, tick},
                    {{0, 0, 0, 0}, {0, 2, 0, 0}}},
                   {anim::Channel::translation,
                    1,
                    anim::Interpolation::linear,
                    {0, tick},
                    {{0, 0, 0, 0}, {0, 2, 0, 0}}}}}};
    anim::Player player;
    if (!player.bind(rig) || !player.play(rig.clip("lift"), false))
        throw std::runtime_error("Cannot play the test rig");

    // Assemble the same indexed triangles in world space at both tick boundaries.
    auto vertices = rig.vertices;
    const auto sample = [&](double seconds) {
        if (!player.seek(seconds) || !player.skin(vertices))
            throw std::runtime_error("Cannot sample joint motion");
        return std::array{fx::Triangle{vertices[0].position, vertices[1].position, vertices[2].position}};
    };
    const auto before = sample(0);
    const auto after = sample(tick);
    fx::World world({.particles = 1, .events = 4, .triangles = 1});
    world.emit({.radius = .01f}, fx::Burst{});
    world.setMovingCollider(before, after, {.restitution = 1});
    world.step();

    if (world.events().size() != 1 || world.events()[0].trigger != fx::Trigger::impact)
        throw std::runtime_error("Expected one contact between the sampled poses");
    const auto& hit = world.events()[0];
    if (!(hit.tickFraction > .32f && hit.tickFraction < .34f && hit.surfaceVelocity.y > 179 &&
          hit.surfaceVelocity.y < 181 && world.particles().front().velocity.y > 300))
        throw std::runtime_error("Check the pose timestamps and triangle ordering");
    std::cout << "Impact at " << hit.tickFraction << " of the tick, surface rising at "
              << hit.surfaceVelocity.y << " m/s\n";
    hinge();
}
