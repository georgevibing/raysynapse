#pragma once

#include "../world/coordinates.hpp"
#include <glm/gtc/quaternion.hpp>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace raysynapse::editor {
// Stable IDs belong to the host. Reserve separate IDs for authored additions
// and generated data, independent of residency, current transform and draw order.
struct WorldObject {
    std::uint64_t id{};
    std::uint32_t prototype{};
    world::Position position{};
    glm::dquat rotation{1., 0., 0., 0.};
    glm::dvec3 scale{1.};
    std::map<std::string, double> properties;
    bool operator==(const WorldObject&) const = default;
};

struct WorldEdit {
    enum class Kind { Add, Replace, Remove, Restore };
    Kind kind{};
    WorldObject object;
    bool operator==(const WorldEdit&) const = default;
};

// A sparse overlay on a host-owned source. A removed object still shadows
// the source. Restore forgets an edit and lets the source show through again.
// Call from a single thread, and copy any data needed by asynchronous loaders.
class WorldDocument {
  public:
    static constexpr std::size_t MAX_OBJECTS = 32768;
    static constexpr std::size_t MAX_PROPERTIES = 16;
    static constexpr std::size_t MAX_BYTES = 64 * 1024 * 1024;
    static constexpr std::size_t MAX_HISTORY = 64;

    WorldDocument(std::string project, std::string scene, world::Grid grid = world::Grid{});
    [[nodiscard]] const world::Grid& grid() const { return coordinates; }
    [[nodiscard]] std::uint64_t revision() const { return generation; }
    [[nodiscard]] std::size_t size() const { return records.size(); }
    // A load invalidates the entire document. Otherwise these are the IDs
    // of the most recently committed stroke, undo or redo.
    [[nodiscard]] std::span<const std::uint64_t> changedIds() const { return last; }
    [[nodiscard]] bool modified(std::uint64_t id) const { return records.contains(id); }
    [[nodiscard]] bool removed(std::uint64_t id) const;
    // Returned pointer is valid until a mutation. Null means missing or removed.
    [[nodiscard]] const WorldObject* find(std::uint64_t id) const;
    // Skip modified base IDs, then append this cell's additions and overrides in ID order.
    [[nodiscard]] std::vector<WorldObject> cell(world::Cell key) const;
    template <class Visitor> void forEach(Visitor visit) const {
        for (const auto& entry : records)
            visit(*entry.second);
    }
    void add(WorldObject object);
    void replace(WorldObject object);
    void remove(std::uint64_t id);
    void restore(std::uint64_t id);
    // One history entry. Each object may occur only once in the transaction.
    void apply(std::span<const WorldEdit> edits);
    [[nodiscard]] bool canUndo() const { return cursor != 0; }
    [[nodiscard]] bool canRedo() const { return cursor != history.size(); }
    bool undo();
    bool redo();

    [[nodiscard]] std::string serialize() const;
    // Failed imports throw without changing any record, revision or history.
    // Success establishes the new document as the root of a fresh history.
    void load(std::string_view json);

  private:
    using Record = std::shared_ptr<const WorldEdit>;
    using SpatialKey = std::pair<world::Cell, std::uint64_t>;
    struct Change {
        std::uint64_t id;
        Record before, after;
    };
    using Stroke = std::vector<Change>;

    std::string projectId, sceneId;
    world::Grid coordinates;
    std::uint64_t generation{};
    std::map<std::uint64_t, Record> records;
    std::map<SpatialKey, Record> spatial;
    std::vector<Stroke> history;
    std::vector<std::uint64_t> last;
    std::size_t cursor{}, changes{};

    void commit(const Stroke& stroke, bool forward);
};
} // namespace raysynapse::editor
