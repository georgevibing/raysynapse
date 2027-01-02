#pragma once
// Flock simulation: many agents that fly or swim to their own goals in smooth curves, and avoid each other in 3D.
//
//     raysynapse::navigation::Flock flock(air); // A Volume.
//     const auto bird = flock.add({.at = nest, .speed = 8});
//     flock.go(bird, tree);
//     ...
//     map.update();        // In every step of the game, in this order.
//     flock.update(tick);
//     for (const auto& flyer : flock.flyers())
//         draw(flyer.tag, flyer.at, flyer.facing);
//
// It works like Crowd: the same steps with the same calls give the same positions on every computer, and nothing throws
// during play. All members can hover: without a goal they keep their position.

#include "crowd.hpp"
#include "volume.hpp"

namespace raysynapse::navigation {
struct FlyerSettings {
    glm::vec3 at{0};         // Centre of its body.
    float radius = 0;        // Metres. 0 takes the radius of the volume, which is also the maximum.
    float speed = 6;         // Metres per second.
    float acceleration = 10; // Metres per second squared, also for braking. Limits how narrow its curves are.
    float turning = 6;       // Radians per second, for `facing`.
    float weight = 1;        // Priority in avoidance: lighter agents yield to heavier ones. At 1000 it yields to nobody.
    bool driven = false;     // The game moves it: use `wanted` and call moved().
    std::uint64_t tag = 0;   // Caller-defined value. The flock only returns it.
};
struct Flyer {
    Member member;
    std::uint64_t tag = 0;
    glm::vec3 at{0};
    glm::vec3 velocity{0}; // Actual velocity, for its animation.
    glm::vec3 wanted{0};   // Desired velocity, for a driven body.
    glm::vec3 facing{0, 0, 1}; // In all three dimensions.
    Doing doing = Doing::standing; // Never waiting or crossing.
    Why why = Why::nothing; // `noGround`: there is no free air or water there.
    float left = 0; // Metres to the goal.
    float held = 0; // Seconds without progress.
};
struct FlockSettings {
    unsigned most = 4096;  // Maximum number of members.
    float sideways = .5f;  // Weight of the preference to pass each other on the right.
};

namespace detail {
struct Flyers;
}
class Flock {
  public:
    explicit Flock(Volume& volume, const FlockSettings& settings = {}); // The volume must outlive the flock.
    ~Flock();
    Flock(Flock&&) noexcept;
    Flock& operator=(Flock&&) noexcept;

    Member add(const FlyerSettings& settings);
    void remove(Member member);
    void change(Member member, const FlyerSettings& settings); // Everything but the position.

    void go(Member member, glm::vec3 goal, const Go& how = {}); // Can be called in every step.
    void go(std::span<const Member> members, glm::vec3 goal, const Go& how = {}); // Together: each to its own place around the goal, at the pace of the slowest.
    void follow(Member member, Member whom, float distance = 1.5f);
    void stop(Member member);
    void place(Member member, glm::vec3 at); // Moves it at once, without flying.

    void update(float seconds); // After Map::update(). More than 0.1 s is split into up to 10 equal steps, and time beyond 1 s is dropped.
    void moved(Member member, glm::vec3 at, glm::vec3 velocity); // Actual position and velocity of a driven member.

    // State after the last update(). Changes by go(), stop() and place() are visible at once.
    [[nodiscard]] std::span<const Flyer> flyers() const; // In the order of add().
    [[nodiscard]] Flyer state(Member member) const;

    void draw(render::DebugLines& lines, glm::vec3 eye, float distance = 60) const; // Bodies, paths and velocities.
    [[nodiscard]] std::vector<std::byte> save() const; // Members, goals and positions, but not the volume.
    bool restore(std::span<const std::byte> bytes);    // False if they are damaged, and then nothing changes.
    [[nodiscard]] std::uint32_t id() const; // To make a handle again from a number that was saved: Member{number, flock.id()}.

  private:
    std::unique_ptr<detail::Flyers> all;
};
} // namespace raysynapse::navigation
