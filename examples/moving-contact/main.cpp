#include <engine/animation/animation.hpp>
#include <engine/render/fx-runtime.hpp>

#include <array>
#include <iostream>
#include <stdexcept>

namespace anim = engine::animation;
namespace fx = engine::render::fx;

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
}
