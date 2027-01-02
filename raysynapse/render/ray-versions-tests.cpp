// Selection of the mesh version for ray-traced shadows of animated meshes.
#include "ray-versions.hpp"
#include <glm/gtc/matrix_transform.hpp>
#include <iostream>
#include <stdexcept>

namespace {
using namespace raysynapse::render;
using glm::vec3;

void require(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}
bool near(double a, double b, double share = .02) { return std::abs(a - b) <= share * std::abs(b); }

constexpr float FOV = 1;
constexpr glm::vec2 SIZE{1600, 900};
// Pixels of a metre at a distance of one.
const double METRE = SIZE.y / (2 * std::tan(FOV / 2));
const vec3 EYE{0, 1.7f, 0};
// Looks along -z.
ShadowScale view(vec3 eye = EYE) {
    return {glm::perspective(FOV, SIZE.x / SIZE.y, .05f, 200.f) * glm::lookAt(eye, eye + vec3(0, 0, -1), {0, 1, 0}), SIZE, eye};
}
Bounds ball(vec3 center, float radius = .01f) { return {center, vec3(radius / std::sqrt(3.f))}; }

void reach() {
    const auto body = ball({0, 1.7f, -20});
    require(near(view().pixels(body), METRE / 20), "Without a light only the body counts");
    // Towards the camera and down: the shadow leaves the picture at its lower edge.
    auto low = view();
    low.sun({0, .2f, -1});
    const double edge = 20 * .2 / (.2 + std::tan(FOV / 2)); // Where 0.2 (20 - d) = d tan(half the angle).
    require(near(low.pixels(body), METRE / edge), "A shadow towards the camera counts where it is closest in the view");
    auto away = view();
    away.sun({0, .2f, 1});
    require(near(away.pixels(body), METRE / 20), "A shadow that goes away counts no more than its body");
    auto past = view();
    past.sun({0, 0, -1});
    require(past.pixels(body) > METRE, "A shadow into the camera needs every triangle");
    // Behind the camera, light from behind: the body is out of the picture and its shadow is not.
    const auto behind = ball({3, 1.7f, 10});
    require(near(view().pixels(behind), METRE / std::hypot(3., 10.)), "A body out of view counts by its distance");
    auto forward = view();
    forward.sun({0, .1f, 1});
    require(forward.pixels(behind) > 3 * METRE / 10, "The shadow of a body behind the camera counts where it comes into view");

    // The projected error of a lamp shadow grows with the distance behind the caster.
    const auto beside = ball({0, 1.7f, -10});
    auto lamp = view();
    lamp.lamp({0, 1.7f, -11}, 5); // One metre behind the body, so the shadow comes four metres towards the camera.
    require(near(lamp.pixels(beside), METRE * 5 / 6), "The shadow of a lamp grows with its distance");
    auto far = view();
    far.lamp({0, 1.7f, -30}, 5);
    require(near(far.pixels(beside), METRE / 10), "A lamp that does not reach the body does not count");
    auto inside = view();
    inside.lamp({0, 1.7f, -10}, 5);
    require(std::isinf(inside.pixels(beside)), "A lamp inside the body needs every triangle");
}

const std::array<MeshLevel, 3> LEVELS{{{0, 3 * 50'000, .001f}, {0, 3 * 25'000, .002f}, {0, 3 * 12'000, .004f}}};
RayVersions::Caster caster(std::uint32_t id, double pixels, double allowed = 1) { return {id, LEVELS, 100'000, pixels, allowed}; }

void choice() {
    RayVersions versions;
    const auto frame = [&](double pixels, bool cut = false) {
        const std::array one{caster(0, pixels)};
        versions.choose(one, 0, cut);
        return versions.level(0);
    };
    const auto rest = [&](double pixels) { // Requirements of earlier frames decay.
        for (int i = 0; i < 99; ++i)
            (void)frame(pixels);
        return frame(pixels);
    };
    require(versions.level(0) == 0 && versions.level(7) == 0, "Nobody chose yet, so every triangle");
    require(frame(100) == 3, "A new mesh takes the simplest version within the error");
    require(frame(240) == 3, "Up to the allowed error it keeps its tree");
    require(frame(300) == 2 && frame(600) == 1 && frame(1100) == 0, "Closer takes a finer version in the same frame");
    require(rest(850) == 0 && rest(760) == 0, "A small step back changes nothing");
    require(rest(700) == 1 && rest(360) == 2 && rest(180) == 3, "Further away takes a simpler one");
    require(frame(1e9) == 0 && frame(std::numeric_limits<double>::infinity()) == 0, "In the camera every triangle");
    require(rest(180) == 3, "It leaves the camera again");
    (void)frame(1e9);
    versions.choose({}, 0, false); // Without it.
    require(frame(200) == 3, "One that comes back takes what it needs");
    const auto alone = [&](RayVersions::Caster one) {
        RayVersions fresh;
        fresh.choose(std::span(&one, 1), 0, false);
        return fresh.level(one.id);
    };
    require(alone(caster(0, 400, 2)) == 3, "A caster that allows two pixels takes a simpler version");
    require(alone(caster(0, 1, 0)) == 0, "A caster that allows no error keeps its triangles");
    require(alone({.id = 0, .triangles = 9, .pixels = 1}) == 0, "A mesh without versions keeps its triangles");
}

// A mesh that covers a large part of the view keeps full detail, independent of the error of its versions.
void close() {
    RayVersions versions;
    const auto frame = [&](double metre) {
        auto one = caster(0, 1);
        one.metre = metre * RayVersions::CLOSE;
        versions.choose(std::span(&one, 1), 0, false);
        return versions.level(0);
    };
    require(frame(.99) == 3, "Just behind the border the versions decide");
    require(frame(1.01) == 0, "Closer than the border takes every triangle in the same frame");
    for (int i = 0; i < 99; ++i)
        require(frame(i % 2 ? .8 : 1.01) == 0, "Steps over the border and back change nothing");
    for (int i = 0; i < 99; ++i)
        (void)frame(.76);
    require(versions.level(0) == 0, "It rests until it is well behind the border");
    for (int i = 0; i < 9; ++i)
        (void)frame(.7);
    require(versions.level(0) == 3, "Then the versions decide again");
    require(frame(std::numeric_limits<double>::infinity()) == 0, "In the camera every triangle");

    const Bounds box{{0, 1, 0}, {.5f, 1, .25f}};
    const auto metre = [&](float distance, float fov, float height) {
        const vec3 eye(0, 1, distance);
        return ShadowScale(glm::perspective(fov, 16 / 9.f, .1f, 100.f) * glm::lookAt(eye, vec3(0, 1, 0), {0, 1, 0}), {height * 16 / 9, height}, eye).metre(box);
    };
    const double there = 540 / std::tan(.55);
    require(std::abs(metre(4.25f, 1.1f, 1080) - there / 4) < .01 * there, "Pixels of a metre at the front of the box");
    require(std::abs(metre(8.25f, 1.1f, 2160) - metre(4.25f, 1.1f, 1080)) < .5, "Twice the pixels reach twice as far");
    require(metre(4.25f, .5f, 1080) > 2 * metre(4.25f, 1.1f, 1080), "So does a narrow view");
    require(std::isinf(metre(.1f, 1.1f, 1080)), "The camera stands in the box");
}

void views() {
    RayVersions versions;
    const auto frame = [&](double first, double second) {
        const std::array a{caster(0, first)}, b{caster(0, second)};
        versions.choose(a, 0, false);
        const auto one = versions.level(0);
        if (second > 0)
            versions.choose(b, 1, false);
        return std::pair(one, versions.level(0));
    };
    (void)frame(100, 1200);
    for (int i = 0; i < 4; ++i)
        require(frame(100, 1200) == std::pair(0u, 0u), "Two views share the finer version and do not take turns");
    for (int i = 0; i < 12; ++i)
        require(frame(100, i % 4 ? 0 : 1200) == std::pair(0u, 0u), "Nor does one that draws every fourth frame");
}

void budget() {
    constexpr unsigned MANY = 60;
    RayVersions versions;
    std::vector<RayVersions::Caster> crowd;
    const auto frame = [&](double pixels, bool cut) {
        std::vector<unsigned> before;
        for (unsigned i = 0; i < MANY; ++i)
            before.push_back(versions.level(i));
        crowd.clear();
        for (unsigned i = 0; i < MANY; ++i)
            crowd.push_back(caster(i, pixels * (1 + .001 * i)));
        versions.choose(crowd, 0, cut);
        std::uint64_t built = 0;
        for (unsigned i = 0; i < MANY; ++i)
            if (const auto level = versions.level(i); level != before[i])
                built += level ? LEVELS[level - 1].indexCount / 3 : 100'000;
        return built;
    };
    (void)frame(100, true);
    require(versions.level(0) == 3 && versions.level(MANY - 1) == 3, "All start with the simplest version");
    // Just past the allowed error: they change over some frames, the worst first.
    const auto first = frame(255, false);
    require(first && first <= RayVersions::BUDGET && versions.level(MANY - 1) == 2 && versions.level(0) == 3, "A frame changes the worst ones and no more than it affords");
    int frames = 1;
    while (frame(255, false))
        require(++frames < 8, "All of them change within eight frames");
    require(versions.level(0) == 2, "In the end all have changed");
    // A camera jump without a cut requires finer versions of all meshes. These take precedence over simpler ones.
    int late = 0;
    for (std::uint64_t built = 1; built; ++late) {
        built = frame(1100, false);
        require(built <= RayVersions::BUDGET, "A jump builds no more in a frame than it affords");
    }
    require(late <= 13 && versions.level(0) == 0 && versions.level(MANY - 1) == 0, "All have settled after twelve frames");
    (void)frame(100, true);
    for (int i = 0; i < 99; ++i)
        (void)frame(100, false);
    require(versions.level(0) == 3, "All are simple again");
    // A cut changes all versions in the same frame.
    (void)frame(1100, true);
    require(versions.level(0) == 0 && versions.level(MANY - 1) == 0, "After a cut each has its version at once");
    for (int i = 0; i < 60; ++i)
        require(frame(100, i == 0) <= RayVersions::BUDGET, "What is too fine after a cut can wait");
    require(versions.level(0) == 3 && versions.level(MANY - 1) == 3, "In the end all are simple again");
}
} // namespace

int main() try {
    reach();
    choice();
    close();
    views();
    budget();
    std::cout << "ray versions: ok\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
