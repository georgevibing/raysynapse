#include <raysynapse/navigation/crowd.hpp>
#include <raysynapse/navigation/scene.hpp>

#include <cstdio>

int main() {
    using namespace raysynapse::navigation;
    const std::vector<glm::vec3> points{{0, 0, 0}, {20, 0, 0}, {0, 0, 20}, {20, 0, 20}};
    const std::vector<std::uint32_t> indices{0, 2, 3, 0, 3, 1};
    Map map;
    map.add({.points = points, .indices = indices});
    map.block(box({1, 2, 12}), {.at = {10, 1, 10}});
    map.finish();
    Crowd crowd(map);
    const auto guard = crowd.add({.at = {4, 0, 10}});
    crowd.go(guard, {16, 0, 10});
    for (int i = 0; i < 30 * 10; ++i)
        map.update(), crowd.update(1.f / 30);
    const auto path = map.path({4, 0, 10}, {16, 0, 10});
    const bool good = path && path.length > 15 && crowd.state(guard).doing == Doing::arrived;
    std::puts(good ? "Pathfinding with the installed SDK passed" : "Pathfinding with the installed SDK failed");
    return good ? 0 : 1;
}
