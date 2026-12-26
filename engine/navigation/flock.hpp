#pragma once
// Many who fly or swim at once: each to its own goal, in smooth curves and around each other in all three dimensions.
//
//     engine::navigation::Flock flock(air); // A Volume.
//     const auto bird = flock.add({.at = nest, .speed = 8});
//     flock.go(bird, tree);
//     ...
//     map.update();        // In every step of the game, in this order.
//     flock.update(tick);
//     for (const auto& flyer : flock.flyers())
//         draw(flyer.tag, flyer.at, flyer.facing);
//
// It works like Crowd. The same steps with the same calls give the same places on every computer, and nothing throws
// while the game plays. All of them can hover: who has nothing to do stays where it is.

#include "crowd.hpp"
#include "volume.hpp"

namespace engine::navigation {
struct FlyerSettings {
    glm::vec3 at{0};         // The middle of its body.
    float radius = 0;        // 0 is that of the volume. It cannot be more.
    float speed = 6;         // Metres in a second.
    float acceleration = 10; // Metres in a second, for each second. Also how it stops, and how narrow its curves are.
    float turning = 6;       // Radians in a second, for `facing`.
    float weight = 1;        // Lighter ones make way for heavier ones. 1000 makes way for nobody.
    bool driven = false;     // The game moves it: use `wanted` and call moved().
    std::uint64_t tag = 0;   // Your number for it. The flock only hands it back.
};
struct Flyer {
    Member member;
    std::uint64_t tag = 0;
    glm::vec3 at{0};
    glm::vec3 velocity{0}; // As it really moved, for its animation.
    glm::vec3 wanted{0};   // As it wants to move, for a body that the game moves.
    glm::vec3 facing{0, 0, 1}; // Also up and down.
    Doing doing = Doing::standing; // Never waiting or crossing.
    Why why = Why::nothing; // `noGround` is a place without free air or water.
    float left = 0; // Metres to the goal.
    float held = 0; // Seconds without getting on.
};
struct FlockSettings {
    unsigned most = 4096;  // How many members it takes.
    float sideways = .5f;  // How much they like to pass each other on the right.
};

namespace detail {
struct Flyers;
}
class Flock {
  public:
    explicit Flock(Volume& volume, const FlockSettings& settings = {}); // The volume has to live as long as the flock is used.
    ~Flock();
    Flock(Flock&&) noexcept;
    Flock& operator=(Flock&&) noexcept;

    Member add(const FlyerSettings& settings);
    void remove(Member member);
    void change(Member member, const FlyerSettings& settings); // Everything but the place.

    void go(Member member, glm::vec3 goal, const Go& how = {}); // As often as you like, also in every step.
    void go(std::span<const Member> members, glm::vec3 goal, const Go& how = {}); // Together: each to its own place around the goal, at the pace of the slowest.
    void follow(Member member, Member whom, float distance = 1.5f);
    void stop(Member member);
    void place(Member member, glm::vec3 at); // Without flying.

    void update(float seconds); // After Map::update().
    void moved(Member member, glm::vec3 at, glm::vec3 velocity); // Where a driven body really is.

    // As of the last update(). What go(), stop() and place() change shows at once.
    [[nodiscard]] std::span<const Flyer> flyers() const; // In the order of add().
    [[nodiscard]] Flyer state(Member member) const;

    void draw(render::DebugLines& lines, glm::vec3 eye, float distance = 60) const; // Bodies, ways and velocities.
    [[nodiscard]] std::vector<std::byte> save() const; // Members, goals and places, but not the volume.
    bool restore(std::span<const std::byte> bytes);    // False if they are damaged, and then nothing changes.
    [[nodiscard]] std::uint32_t id() const; // To make a handle again from a number that was saved: Member{number, flock.id()}.

  private:
    std::unique_ptr<detail::Flyers> all;
};
} // namespace engine::navigation
