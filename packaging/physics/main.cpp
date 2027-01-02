#include <raysynapse/physics/character.hpp>
#include <raysynapse/physics/physics.hpp>

#include <cmath>
#include <cstdio>

int main() {
    using namespace raysynapse::physics;
    World world;
    world.add(box({40, 1, 40}), {.at = {0, -.5f, 0}, .motion = Motion::still});
    const auto crate = world.add(box({1, 1, 1}), {.at = {0, 5, 0}, .mass = 20});
    Character hero(world, {.at = {3, 0, 0}});
    for (int i = 0; i < 180; ++i)
        world.update(1.f / 60);
    std::printf("The crate rests at a height of %.2f metres\n", double(world.where(crate).at.y));
    return std::abs(world.where(crate).at.y - .5f) < .03f && hero.grounded() ? 0 : 1;
}
