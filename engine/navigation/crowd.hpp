#pragma once
// Many who walk at once: each to its own goal, around each other, through doors and over links.
//
//     engine::navigation::Crowd crowd(map);
//     const auto guard = crowd.add({.at = post, .speed = 2});
//     crowd.go(guard, gate);
//     ...
//     map.update();        // In every step of the game, in this order.
//     crowd.update(tick);
//     for (const auto& agent : crowd.agents())
//         draw(agent.tag, agent.at, agent.facing);
//
// The same steps with the same calls give the same places on every computer. Nothing throws while the game plays.

#include "navigation.hpp"

namespace engine::navigation {
using Member = Handle<struct MemberTag>;

struct AgentSettings {
    glm::vec3 at{0};
    Platform on{};           // `at` is in its space. Without it, `at` is in the world, and the agent is on whatever is there.
    float radius = 0;        // 0 is that of its body, which is Who::body. It cannot be more.
    float speed = 3.5f;      // Metres in a second.
    float creep = .5f;       // Of the speed, where it has to crouch.
    float acceleration = 8;  // Metres in a second, for each second. Also how it stops.
    float turning = 12;      // Radians in a second, for `facing`.
    float weight = 1;        // Lighter ones make way for heavier ones. 1000 makes way for nobody, such as the player.
    Who who{};               // Who::speed is set to `speed`.
    bool driven = false;     // The game moves it, for example with a physics character: use `wanted` and call moved().
    bool crosses = true;     // The crowd carries it over links in a straight line, and through jumps on their curve. Without it call finish().
    std::uint64_t tag = 0;   // Your number for it. The crowd only hands it back.
};
enum class Doing : std::uint8_t {
    standing,
    going,
    waiting,  // For room on a link. A long queue sends some another way.
    crossing, // On a link.
    arrived,  // Whoever is pushed away afterwards walks back on its own, and has still arrived.
    stopped, // It cannot get any nearer. Agent::why says why.
};
enum class Why : std::uint8_t {
    nothing,
    unreachable, // There is no way to the goal, or no ground. It goes to the nearest place.
    noGround,    // Under the agent.
    notLoaded,   // The way goes on over ground that is not loaded. It waits there, and goes on by itself when the ground has come.
};
[[nodiscard]] const char* name(Doing doing);
[[nodiscard]] const char* name(Why why);

struct Agent {
    Member member;
    std::uint64_t tag = 0;
    glm::vec3 at{0};       // On the ground.
    glm::vec3 velocity{0}; // As it really moved, for its animation.
    glm::vec3 wanted{0};   // As it wants to move, for a body that the game moves.
    glm::vec3 facing{0, 0, 1};
    Doing doing = Doing::standing;
    Why why = Why::nothing;
    float left = 0; // Metres to the goal.
    float held = 0; // Seconds without getting on, for example in a queue.
    Platform on{};  // It moves with this one. `velocity` is as seen from there.
    bool crouched = false; // It is under a low ceiling, or will be in a moment. For engine::physics::Character::crouch().
};
struct Go {
    float stop = .1f; // How near is there, in metres.
    float pace = 1;   // Of the speed: .4 to stroll.
    Platform on{};    // The goal is in its space, and moves with it. So does a goal in the world that is on a platform.
};
// Somebody has begun to cross a link in this update.
struct Crossing {
    Member member;
    std::uint64_t tag = 0;
    Link link;
    std::uint8_t kind = 0;
    glm::vec3 from{0}, to{0};
    float seconds = 0;
    bool jumps = false; // A jump that the map has found, without a link. Its curve is that of something thrown, with its
    float top = 0;      // highest point so many metres above the higher end.
    [[nodiscard]] glm::vec3 along(float t) const; // Its place from 0 at the start to 1: on the curve, or on the line of a link.
};
struct CrowdSettings {
    unsigned most = 4096;    // How many members it takes.
    unsigned near = 50;      // So many next to look() avoid others with full care. Without look() all do.
    unsigned middle = 200;   // So many after them do it with less care. All others only keep out of each other.
    float sideways = .75f;   // How much they like to pass each other on the right.
};

namespace detail {
struct Walkers;
}
class Crowd {
  public:
    explicit Crowd(Map& map, const CrowdSettings& settings = {}); // The map has to stay where it is, as long as the crowd is used.
    ~Crowd();
    Crowd(Crowd&&) noexcept;
    Crowd& operator=(Crowd&&) noexcept;

    Member add(const AgentSettings& settings);
    void remove(Member member);
    void change(Member member, const AgentSettings& settings); // Everything but the place.

    void go(Member member, glm::vec3 goal, const Go& how = {}); // As often as you like, also in every step.
    void go(std::span<const Member> members, glm::vec3 goal, const Go& how = {}); // Together: each to its own place around the goal, at the pace of the slowest.
    void follow(Member member, Member whom, float distance = 1.5f);
    void stop(Member member); // On a link it goes on to the other end.
    void place(Member member, glm::vec3 at); // Without walking.

    void update(float seconds); // After Map::update().
    void moved(Member member, glm::vec3 at, glm::vec3 velocity); // Where a driven body really is.
    void look(glm::vec3 from); // Who is near to this place is moved with most care.

    // As of the last update(). What go(), stop() and place() change shows at once.
    [[nodiscard]] std::span<const Agent> agents() const; // In the order of add().
    [[nodiscard]] Agent state(Member member) const;
    [[nodiscard]] std::span<const Crossing> crossings() const;
    [[nodiscard]] unsigned waiting(Link link) const; // How many stand in front of it, on both sides. Then a lift can come.
    void finish(Member member);              // It is at the other end of its link.
    void abort(Member member, glm::vec3 at); // It fell off, or turned back.

    void draw(render::DebugLines& lines, glm::vec3 eye, float distance = 40) const; // Bodies, ways and velocities.
    [[nodiscard]] std::vector<std::byte> save() const; // Members, goals and places, but not the map.
    bool restore(std::span<const std::byte> bytes);    // False if they are damaged, and then nothing changes.
    [[nodiscard]] std::uint32_t id() const; // To make a handle again from a number that was saved: Member{number, crowd.id()}.

  private:
    std::unique_ptr<detail::Walkers> walkers;
};
} // namespace engine::navigation
