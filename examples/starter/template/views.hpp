#pragma once
// Selects the active camera. Every frame update() offers the cameras that want the view and the
// highest priority wins. To add a camera, such as a cutscene or an aiming view, offer it there.
// See docs/game-cameras.md in the RaySynapse repository.
#include "host/game.hpp"
#include "host/world.hpp"

#include <raysynapse/render/camera-director.hpp>

#include <algorithm>
#include <vector>

class Views {
    enum class View : unsigned { play, fly, level }; // level + n is camera n of the level.
    static constexpr float narrowest = .6f;          // Lens::frame: a window narrower than 3:5 still shows this width.

  public:
    raysynapse::camera::Director cameras;
    raysynapse::camera::Subject hero;
    raysynapse::camera::Orbit follow{.distance = 4.382066f, .settle = .3f, .pitch = -.289271f, .lens = {.frame = narrowest}};
    raysynapse::camera::Fly fly{.lens = {.frame = narrowest}};
    bool flying = false;

    // Everything except the player and its copies blocks the camera.
    Views(host::World& world, const std::vector<raysynapse::stage::Object>& copies) {
        cameras.farClip = 120;
        cameras.walls = [&](const raysynapse::render::Ray& ray) {
            const auto hit = world.stage.pick(ray, [&](raysynapse::stage::Object object) {
                return object != world.models.front().object && std::ranges::find(copies, object) == copies.end();
            });
            return hit ? hit->distance : ray.distance;
        };
    }
    // Backtick enters free flight from the current view and returns.
    bool flies(const host::Input& input) {
        if (input.pressed(host::Key::backtick)) {
            flying = !flying;
            fly.begin(cameras.shown());
        }
        return flying;
    }
    // Ground direction of `stick`. Up on the stick points away from the camera.
    [[nodiscard]] glm::vec3 way(glm::vec2 stick) const {
        const float s = std::sin(follow.yaw), c = std::cos(follow.yaw);
        return {stick.x * c + stick.y * s, 0, stick.x * s - stick.y * c};
    }
    // Call once per frame, after the player has moved.
    void update(const host::Input& input, const host::World& world, glm::vec3 player, float seconds) {
        hero.move(player + glm::vec3(0, .85f, 0));
        cameras.offer(View::play, follow.update(hero, flying ? glm::vec2(0) : input.look, seconds), {.name = "follow"});
        if (const auto view = world.levelView(1)) { // C selects one.
            auto shot = raysynapse::camera::from(*view);
            shot.lens.frame = narrowest;
            cameras.farClip = std::max(cameras.farClip, view->farClip);
            cameras.offer(std::size_t(View::level) + world.view, shot, {.priority = 1, .name = "level camera"});
        }
        if (flying) {
            const auto stick = input.move();
            const float rise = float(input.down(host::Key::e)) - float(input.down(host::Key::q));
            fly.speed = input.down(host::Key::shift) ? 15.f : 5.f;
            cameras.offer(View::fly, fly.update({stick.x, rise, stick.y}, input.look, seconds),
                          {.priority = 2, .leave = .4f, .name = "free flight"});
        }
        cameras.step(seconds);
    }
};
