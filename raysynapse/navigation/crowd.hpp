#pragma once
// Crowd simulation: many agents that walk to their own goals, avoid each other, and use doors and links.
//
//     raysynapse::navigation::Crowd crowd(map);
//     const auto guard = crowd.add({.at = post, .speed = 2});
//     crowd.go(guard, gate);
//     ...
//     map.update();        // In every step of the game, in this order.
//     crowd.update(tick);
//     for (const auto& agent : crowd.agents())
//         draw(agent.tag, agent.at, agent.facing);
//
// Deterministic: the same steps with the same calls give the same positions on every computer. Nothing throws during play.

#include "navigation.hpp"

namespace raysynapse::navigation {
using Member = Handle<struct MemberTag>;

struct AgentSettings {
    glm::vec3 at{0};
    Platform on{};           // Space of `at`. Without it `at` is a world position, and the agent stands on the ground or platform found there.
    float radius = 0;        // Metres. 0 takes the radius of its body (Who::body), which is also the maximum.
    float speed = 3.5f;      // Metres per second.
    float creep = .5f;       // Fraction of `speed` where it has to crouch.
    float acceleration = 8;  // Metres per second squared, also for braking.
    float turning = 12;      // Radians per second, for `facing`.
    float weight = 1;        // Priority in avoidance: lighter agents yield to heavier ones. At 1000 it yields to nobody, for example the player.
    Who who{};               // Who::speed is set to `speed`.
    bool driven = false;     // The game moves it, for example with a physics character: use `wanted` and call moved().
    bool crosses = true;     // The crowd carries it over links in a straight line, and through jumps on their curve. Without it call finish().
    std::uint64_t tag = 0;   // Caller-defined value. The crowd only returns it.
};
enum class Doing : std::uint8_t {
    standing,
    going,
    waiting,  // For room on a link. A long queue makes other routes cheaper.
    crossing, // On a link.
    arrived,  // If it is pushed away afterwards it walks back by itself and stays in this state.
    stopped, // It cannot get any nearer. See Agent::why.
};
enum class Why : std::uint8_t {
    nothing,
    unreachable, // There is no route to the goal, or no ground at it. The agent goes to the nearest reachable point.
    noGround,    // There is no ground under the agent.
    notLoaded,   // The route leads over ground that is not loaded. The agent waits in front of it, and continues when it is loaded.
};
[[nodiscard]] const char* name(Doing doing);
[[nodiscard]] const char* name(Why why);

struct Agent {
    Member member;
    std::uint64_t tag = 0;
    glm::vec3 at{0};       // On the ground.
    glm::vec3 velocity{0}; // Actual velocity, for its animation.
    glm::vec3 wanted{0};   // Desired velocity, for a driven body.
    glm::vec3 facing{0, 0, 1};
    Doing doing = Doing::standing;
    Why why = Why::nothing;
    float left = 0; // Metres to the goal.
    float held = 0; // Seconds without progress, for example in a queue.
    Platform on{};  // Platform that carries it. `velocity` is relative to the platform.
    bool crouched = false; // It is under a low ceiling, or will be in a moment. For raysynapse::physics::Character::crouch().
};
struct Go {
    float stop = .1f; // Distance to the goal that counts as arrival, in metres.
    float pace = 1;   // Factor on the speed, for example .4 to stroll.
    Platform on{};    // Space of the goal, which then moves with it. A world goal that lies on a platform also moves with it.
};
// An agent that has begun to cross a link, or to jump, in this update.
struct Crossing {
    Member member;
    std::uint64_t tag = 0;
    Link link;
    std::uint8_t kind = 0;
    glm::vec3 from{0}, to{0};
    float seconds = 0;
    bool jumps = false; // A jump that the map has found, without a link. Its curve is ballistic.
    float top = 0;      // Height of the curve above the higher end, in metres.
    [[nodiscard]] glm::vec3 along(float t) const; // Position at `t` from 0 to 1, on the curve of a jump or on the line of a link.
};
struct CrowdSettings {
    unsigned most = 4096;    // Maximum number of members.
    unsigned near = 50;      // Number of agents nearest to look() with full avoidance. Without look() all have it.
    unsigned middle = 200;   // Number of agents after those with reduced avoidance. All others use the fewest neighbours and the lowest update rate.
    float sideways = .75f;   // Weight of the preference to pass each other on the right.
};

namespace detail {
struct Walkers;
}
class Crowd {
  public:
    explicit Crowd(Map& map, const CrowdSettings& settings = {}); // `map` must keep its address while the crowd is used.
    ~Crowd();
    Crowd(Crowd&&) noexcept;
    Crowd& operator=(Crowd&&) noexcept;

    Member add(const AgentSettings& settings);
    void remove(Member member);
    void change(Member member, const AgentSettings& settings); // Everything but the position.

    void go(Member member, glm::vec3 goal, const Go& how = {}); // Can be called in every step.
    void go(std::span<const Member> members, glm::vec3 goal, const Go& how = {}); // Together: each to its own place around the goal, at the pace of the slowest.
    void follow(Member member, Member whom, float distance = 1.5f);
    void stop(Member member); // On a link it goes on to the other end.
    void place(Member member, glm::vec3 at); // Moves it at once, without walking.

    void update(float seconds); // After Map::update(). More than 0.1 s is split into up to 10 equal steps, and time beyond 1 s is dropped.
    void moved(Member member, glm::vec3 at, glm::vec3 velocity); // Actual position and velocity of a driven agent.
    void look(glm::vec3 from); // Viewpoint. Agents near it get the most accurate avoidance.

    // State after the last update(). Changes by go(), stop() and place() are visible at once.
    [[nodiscard]] std::span<const Agent> agents() const; // In the order of add().
    [[nodiscard]] Agent state(Member member) const;
    [[nodiscard]] std::span<const Crossing> crossings() const;
    [[nodiscard]] unsigned waiting(Link link) const; // Number of agents that wait for it on both sides, for example to call a lift.
    void finish(Member member);              // It has reached the other end of its link.
    void abort(Member member, glm::vec3 at); // It has left its link before the other end.

    void draw(render::DebugLines& lines, glm::vec3 eye, float distance = 40) const; // Bodies, paths and velocities.
    [[nodiscard]] std::vector<std::byte> save() const; // Members, goals and positions, but not the map.
    bool restore(std::span<const std::byte> bytes);    // False if they are damaged, and then nothing changes.
    [[nodiscard]] std::uint32_t id() const; // To make a handle again from a number that was saved: Member{number, crowd.id()}.

  private:
    std::unique_ptr<detail::Walkers> walkers;
};
} // namespace raysynapse::navigation
