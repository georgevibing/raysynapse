#pragma once
// Things that break into pieces: walls, windows, vases, crates.
//
// You bring the pieces. They fit together, and what lies against each other holds. A blow breaks the joints near it, and
// what no longer hangs together falls.
//
//     const Cracks wall(pieces);                       // Once for a model.
//     Breakables things(world);
//     things.add(wall, {.strength = 200}, {.at = place, .motion = Motion::still});
//
//     world.update(seconds);
//     things.update(seconds);
//     for (const auto& one : things.broke()) crash(one.at, one.impulse);
//
// CMake: engine::physics.
#include "physics.hpp"

#include <vector>

namespace engine::physics {
struct Piece {
    Shape shape{};     // A hull, a box or a compound.
    Pose pose{};       // In the thing.
    bool held = false; // Fixed to the world. When none is, a thing that stands is held where it touches what stands.
};
// Two pieces that hold each other.
struct Bond {
    std::uint32_t a = 0, b = 0;
    glm::vec3 at{0};    // In the thing.
    float strength = 1; // A factor. bondsOf() takes the area on which they touch, by the average.
};
// Which pieces lie against each other, with at most `gap` metres between them.
[[nodiscard]] std::vector<Bond> bondsOf(std::span<const Piece> pieces, float gap = .01f);

// The pieces of one thing and what holds them together. Cheap to copy. Make it once, on any thread, and use it for every
// copy of the thing.
class Cracks {
  public:
    Cracks() = default;
    explicit Cracks(std::span<const Piece> pieces, float gap = .01f) : Cracks(pieces, bondsOf(pieces, gap)) {}
    // With joints of yours. A piece without any hangs on the nearest one.
    Cracks(std::span<const Piece> pieces, std::span<const Bond> bonds);
    [[nodiscard]] std::span<const Piece> pieces() const;
    [[nodiscard]] std::span<const Bond> bonds() const;
    [[nodiscard]] Shape whole() const; // All pieces as one.
    [[nodiscard]] explicit operator bool() const noexcept { return data != nullptr; }

  private:
    struct Data;
    std::shared_ptr<const Data> data;
    friend class Breakables;
};

struct BreakSettings {
    float strength = 50;     // The blow that breaks one joint of average size, in newton seconds. 10 kg at 5 m/s make 50.
    bool shatters = false;   // Such a blow breaks all of them: glass, a vase.
    float carries = 0;       // Kilograms that may hang on a joint of average size of a thing that stands. 0 is any weight.
    float life = 0;          // Seconds until what broke off goes. 0 leaves that to Breakables::most.
    std::optional<Id> rubble{}; // The layer of what breaks off, when it should pass through the player, for example.
};
struct Thing {
    std::uint32_t slot = UINT32_MAX, version = 0;
    bool operator==(const Thing&) const = default;
    [[nodiscard]] explicit operator bool() const noexcept { return version != 0; }
};
struct Broke {
    Thing thing{};
    std::uint64_t tag = 0;   // Of its body.
    Id material{};
    glm::vec3 at{0};
    float impulse = 0;       // The blow. 0 when it broke under its own weight.
    std::uint32_t pieces = 0; // That came loose.
    bool first = false;      // It was whole until now.
};

// All that can break in one world, which must outlive it.
class Breakables {
  public:
    // At most so many pieces lie around. Then the oldest go.
    explicit Breakables(World& world, std::size_t most = 500);
    ~Breakables();
    Breakables(Breakables&&) noexcept;
    Breakables& operator=(Breakables&&) noexcept;

    // Motion::still for a wall, Motion::moving for a vase. BodySettings::mass is that of all pieces together.
    Thing add(const Cracks& cracks, const BreakSettings& how, const BodySettings& body);
    bool remove(Thing thing); // With all pieces.

    // Once a frame, after World::update. Breaks what was hit.
    void update(float seconds);
    // In place of World::push and World::blast, for a bullet and a bomb. They push what cannot break too.
    bool hit(Body body, glm::vec3 impulse, glm::vec3 at);
    unsigned blast(glm::vec3 at, float radius, float impulse, const Filter& filter = {});
    // What broke since the last update, for sound and dust.
    [[nodiscard]] std::span<const Broke> broke() const;

    [[nodiscard]] bool alive(Thing thing) const;
    [[nodiscard]] bool whole(Thing thing) const;
    // The body of a piece. Many pieces share one while they hang together. An empty one when the piece is gone.
    [[nodiscard]] Body body(Thing thing, std::uint32_t piece = 0) const;
    [[nodiscard]] Pose where(Thing thing, std::uint32_t piece) const; // To draw it at.
    [[nodiscard]] float size(Thing thing, std::uint32_t piece) const; // 1, and down to 0 while it goes.
    struct Part {
        Thing thing{};
        std::span<const std::uint32_t> pieces{}; // That move together as this body.
    };
    [[nodiscard]] Part part(Body body) const; // An empty one for a body of something else.
    [[nodiscard]] std::uint32_t loose() const; // Bodies that broke off.
    [[nodiscard]] World& world() const;
    // What holds the pieces together, from green to red as it gives way.
    void draw(render::DebugDraw& draws, const Picture& picture = {}) const;

    // Load both in place of World::load. Things that are gone are back. In a new session, use the same Cracks as then
    // first, in the same order: know() is enough for those that no thing uses yet.
    [[nodiscard]] std::vector<std::byte> save() const;
    bool load(const Save& world, std::span<const std::byte> own, const std::function<Shape(std::uint64_t tag)>& shape = {});
    void know(const Cracks& cracks);

  private:
    struct Data;
    std::unique_ptr<Data> data;
    friend class Shards;
    [[nodiscard]] std::uint32_t changes() const; // Counts loads.
};
} // namespace engine::physics
