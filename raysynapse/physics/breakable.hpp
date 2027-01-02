#pragma once
// Destructible objects made of convex pieces that are held together by breakable joints.
//
// The caller supplies the pieces. Adjacent pieces are joined. A blow damages the joints near it, and parts that are no
// longer connected become separate bodies.
//
//     const Cracks wall(pieces);                       // Once per model.
//     Breakables things(world);
//     things.add(wall, {.strength = 200}, {.at = place, .motion = Motion::still});
//
//     world.update(seconds);
//     things.update(seconds);
//     for (const auto& one : things.broke()) crash(one.at, one.impulse);
//
// CMake: RaySynapse::physics.
#include "physics.hpp"

#include <vector>

namespace raysynapse::physics {
struct Piece {
    Shape shape{};     // A hull, a box or a compound.
    Pose pose{};       // In the space of the thing.
    bool held = false; // Attached to the world. When no piece is, a static thing is attached where it touches static bodies.
};
// A joint between two pieces.
struct Bond {
    std::uint32_t a = 0, b = 0;
    glm::vec3 at{0};    // In the space of the thing.
    float strength = 1; // Factor on BreakSettings::strength. bondsOf() uses contact area / average contact area.
};
// Finds adjacent pieces, at most `gap` metres apart.
[[nodiscard]] std::vector<Bond> bondsOf(std::span<const Piece> pieces, float gap = .01f);

// The pieces and joints of a model. Immutable and cheap to copy. Create it once, on any thread, and share it between
// all instances.
class Cracks {
  public:
    Cracks() = default;
    explicit Cracks(std::span<const Piece> pieces, float gap = .01f) : Cracks(pieces, bondsOf(pieces, gap)) {}
    // With custom joints. A piece without a joint is connected to the nearest one.
    Cracks(std::span<const Piece> pieces, std::span<const Bond> bonds);
    [[nodiscard]] std::span<const Piece> pieces() const;
    [[nodiscard]] std::span<const Bond> bonds() const;
    [[nodiscard]] Shape whole() const; // All pieces as one compound.
    [[nodiscard]] explicit operator bool() const noexcept { return data != nullptr; }

  private:
    struct Data;
    std::shared_ptr<const Data> data;
    friend class Breakables;
};

struct BreakSettings {
    float strength = 50;     // Impulse that breaks a joint of average size, N s. 10 kg at 5 m/s have 50.
    bool shatters = false;   // The first blow above `strength` breaks all joints at once, as for glass.
    float carries = 0;       // Load that a joint of average size of a static thing carries, kg. 0 is unlimited.
    float life = 0;          // Lifetime of loose pieces, s. 0 keeps them until the limit of the Breakables is reached.
    std::optional<Id> rubble{}; // Layer of loose pieces.
    float tap = .15f;        // Fraction of `strength` up to which a blow does no damage, 0 to 1. With 0 the damage of every blow adds up.
};
struct Thing {
    std::uint32_t slot = UINT32_MAX, version = 0;
    bool operator==(const Thing&) const = default;
    [[nodiscard]] explicit operator bool() const noexcept { return version != 0; }
};
struct Broke {
    Thing thing{};
    std::uint64_t tag = 0;   // Tag of its body.
    Id material{};
    glm::vec3 at{0};
    float impulse = 0;       // Impulse of the blow, N s. 0 when it broke under its own weight.
    std::uint32_t pieces = 0; // Number of pieces that separated.
    bool first = false;      // The thing was intact before.
};

// All destructible things of one world. The world must outlive it.
class Breakables {
  public:
    // `most` is the maximum number of bodies that broke off. The oldest are removed first.
    explicit Breakables(World& world, std::size_t most = 500);
    ~Breakables();
    Breakables(Breakables&&) noexcept;
    Breakables& operator=(Breakables&&) noexcept;

    // Motion::still attaches the thing to the world, Motion::moving makes it a dynamic body. BodySettings::mass is the
    // total mass.
    Thing add(const Cracks& cracks, const BreakSettings& how, const BodySettings& body);
    bool remove(Thing thing); // Including all pieces.

    // Call once per frame after World::update. Applies the contacts of the update to the joints.
    void update(float seconds);
    // Replace World::push and World::blast for bodies that can break. Other bodies are pushed as usual.
    bool hit(Body body, glm::vec3 impulse, glm::vec3 at);
    unsigned blast(glm::vec3 at, float radius, float impulse, const Filter& filter = {});
    // Breaks since the last update.
    [[nodiscard]] std::span<const Broke> broke() const;

    [[nodiscard]] bool alive(Thing thing) const;
    [[nodiscard]] bool whole(Thing thing) const;
    // The body that contains a piece. Connected pieces share one. Empty when the piece was removed.
    [[nodiscard]] Body body(Thing thing, std::uint32_t piece = 0) const;
    [[nodiscard]] Pose where(Thing thing, std::uint32_t piece) const; // Pose to draw the piece at.
    [[nodiscard]] float size(Thing thing, std::uint32_t piece) const; // Scale to draw the piece with: 1, and decreasing to 0 during removal.
    struct Part {
        Thing thing{};
        std::span<const std::uint32_t> pieces{}; // Pieces that belong to this body.
    };
    [[nodiscard]] Part part(Body body) const; // Empty when the body is not part of a thing.
    [[nodiscard]] std::uint32_t loose() const; // Number of bodies that broke off.
    [[nodiscard]] World& world() const;
    // Draws the joints, from green (intact) to red (about to break).
    void draw(render::DebugDraw& draws, const Picture& picture = {}) const;

    // Call instead of World::load. Restores removed things. In a new session, the same Cracks have to be registered in
    // the same order first. know() does this for those that no thing uses yet.
    [[nodiscard]] std::vector<std::byte> save() const;
    bool load(const Save& world, std::span<const std::byte> own, const std::function<Shape(std::uint64_t tag)>& shape = {});
    void know(const Cracks& cracks);

  private:
    struct Data;
    std::unique_ptr<Data> data;
    friend class Shards;
    [[nodiscard]] std::uint32_t changes() const; // Number of loads.
};
} // namespace raysynapse::physics
