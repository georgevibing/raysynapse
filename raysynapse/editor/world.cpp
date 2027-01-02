#include "world.hpp"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <initializer_list>
#include <limits>
#include <set>
#include <stdexcept>

namespace raysynapse::editor {
namespace {
using Json = nlohmann::json;
using Kind = WorldEdit::Kind;
using Id = std::uint64_t;
void require(bool ok, const char* message) {
    if (!ok)
        throw std::invalid_argument(message);
}
bool validName(std::string_view text, std::size_t limit) {
    return !text.empty() && text.size() <= limit &&
           std::ranges::all_of(text, [](char c) { return c >= 33 && c <= 126 && c != '"' && c != '\\'; });
}
bool scalar(double n) {
    return std::abs(n) <= std::numeric_limits<float>::max();
}
void validate(const WorldObject& o, const world::Grid& grid) {
    require(o.id != 0 && grid.valid(o.position), "Invalid object ID or cell offset");
    require(std::abs(glm::dot(o.rotation, o.rotation) - 1.) <= 1e-6, "Expected a unit rotation");
    for (double n : {o.scale.x, o.scale.y, o.scale.z})
        require(scalar(n) && std::abs(n) >= std::numeric_limits<float>::min(), "Invalid object scale");
    require(o.properties.size() <= WorldDocument::MAX_PROPERTIES, "Too many object properties");
    for (const auto& [key, value] : o.properties)
        require(validName(key, 32) && scalar(value), "Invalid object property");
}
WorldEdit erase(Kind kind, Id id) {
    WorldEdit edit{};
    edit.kind = kind;
    edit.object.id = id;
    return edit;
}

// Version 1 uses the default JSON key ordering and double representation. Only names
// accepted by validName() can reach this writer, so no string requires escaping.
void appendNumber(std::string& out, double value) {
#if NLOHMANN_JSON_VERSION_MAJOR == 3 && NLOHMANN_JSON_VERSION_MINOR == 12 && NLOHMANN_JSON_VERSION_PATCH == 0
    // Same Grisu2 formatter as dump() on the pinned dependency, without a new
    // serializer per component. Use the public API for any host-supplied version.
    char buffer[32];
    out.append(buffer, nlohmann::detail::to_chars(buffer, buffer + sizeof(buffer), value));
#else
    out += Json(value).dump();
#endif
}

template <class T> void appendInteger(std::string& out, T value) {
    char buffer[std::numeric_limits<T>::digits10 + 3];
    out.append(buffer, std::to_chars(buffer, buffer + sizeof(buffer), value).ptr);
}

void appendTuple(std::string& out, std::initializer_list<double> values) {
    out += '[';
    for (double value : values) {
        if (out.back() != '[')
            out += ',';
        appendNumber(out, value);
    }
    out += ']';
}

void appendEdit(std::string& out, const WorldEdit& edit) {
    const auto& o = edit.object;
    if (edit.kind == Kind::Remove) {
        out += R"({"id":")";
        appendInteger(out, o.id);
        out += R"(","kind":"remove"})";
        return;
    }
    const auto& c = o.position.cell;
    out += R"({"cell":[")";
    appendInteger(out, c.x);
    out += R"(",")";
    appendInteger(out, c.y);
    out += R"(",")";
    appendInteger(out, c.z);
    out += R"("],"id":")";
    appendInteger(out, o.id);
    out += edit.kind == Kind::Add ? R"(","kind":"add","local":)" : R"(","kind":"replace","local":)";
    const auto& p = o.position.local;
    appendTuple(out, {p.x, p.y, p.z});
    out += R"(,"properties":{)";
    for (const auto& [key, value] : o.properties) {
        if (out.back() != '{')
            out += ',';
        out += '"';
        out += key;
        out += R"(":)";
        appendNumber(out, value);
    }
    out += R"(},"prototype":)";
    appendInteger(out, o.prototype);
    out += R"(,"rotation":)";
    appendTuple(out, {o.rotation.w, o.rotation.x, o.rotation.y, o.rotation.z});
    out += R"(,"scale":)";
    appendTuple(out, {o.scale.x, o.scale.y, o.scale.z});
    out += '}';
}

template <class T> T integer(std::string_view text) {
    T number{};
    const auto end = text.data() + text.size();
    const auto result = std::from_chars(text.data(), end, number);
    // from_chars already rejects leading '+', whitespace and overflow.
    require(result.ec == std::errc{} && result.ptr == end && !text.starts_with("-0") &&
                (text.size() == 1 || text.front() != '0'),
            "Expected a canonical decimal ID or cell coordinate");
    return number;
}

// Let nlohmann handle JSON syntax, UTF-8 and numeric conversion. Bind the small,
// closed v1 schema directly from SAX events. No value can contain a child other
// than the fixed header -> edits -> object -> tuple or properties chain.
template <class Insert> struct Reader {
    std::string_view project, scene;
    double cellSize;
    Insert insert;

    enum class Scope { Start, Header, Edits, Object, Tuple, Properties, End };
    Scope scope{};
    static constexpr std::array<std::string_view, 5> headerKeys{"version", "project", "scene", "cellSize",
                                                                "edits"};
    static constexpr std::array<std::string_view, 8> editKeys{"id",    "kind",     "prototype", "cell",
                                                              "local", "rotation", "scale",     "properties"};
    std::string_view field{};
    std::string property{};
    unsigned headerMask{}, editMask{};
    WorldEdit edit{};
    std::size_t component{};
    std::array<double, 4> values{};
    std::array<std::int64_t, 3> cells{};

    bool key(std::string& name) {
        if (scope == Scope::Properties) {
            if (!validName(name, 32) || edit.object.properties.size() == WorldDocument::MAX_PROPERTIES)
                return false;
            property = name;
            return true;
        }
        const auto keys = scope == Scope::Header ? std::span<const std::string_view>(headerKeys)
                                                 : std::span<const std::string_view>(editKeys);
        auto& mask = scope == Scope::Header ? headerMask : editMask;
        const auto it = std::ranges::find(keys, name);
        if (it == keys.end())
            return false;
        const auto bit = 1u << (it - keys.begin());
        if (mask & bit)
            return false;
        mask |= bit;
        field = *it;
        return true;
    }
    bool start_object(std::size_t) {
        if (scope == Scope::Start)
            scope = Scope::Header;
        else if (scope == Scope::Edits) {
            scope = Scope::Object;
            editMask = 0;
            edit = {};
        } else if (scope == Scope::Object && field == "properties")
            scope = Scope::Properties;
        else
            return false;
        return true;
    }
    bool end_object() {
        if (scope == Scope::Header) {
            scope = Scope::End;
            return headerMask == (1u << headerKeys.size()) - 1;
        }
        if (scope == Scope::Properties) {
            scope = Scope::Object;
            return true;
        }
        // A tombstone contains only the first two fields, ID and kind.
        const auto fields = edit.kind == Kind::Remove ? 2 : editKeys.size();
        if (editMask != (1u << fields) - 1 || !edit.object.id)
            return false;
        insert(std::move(edit));
        scope = Scope::Edits;
        return true;
    }
    bool start_array(std::size_t) {
        if (scope == Scope::Header && field == "edits")
            scope = Scope::Edits;
        else if (scope == Scope::Object &&
                 (field == "cell" || field == "local" || field == "rotation" || field == "scale")) {
            scope = Scope::Tuple;
            component = 0;
        } else
            return false;
        return true;
    }
    bool end_array() {
        if (scope == Scope::Edits) {
            scope = Scope::Header;
            return true;
        }
        if (component != (field == "rotation" ? 4 : 3))
            return false;
        if (field == "cell")
            edit.object.position.cell = {cells[0], cells[1], cells[2]};
        else if (field == "rotation")
            edit.object.rotation = glm::dquat(values[0], values[1], values[2], values[3]);
        else if (field == "local")
            edit.object.position.local = {values[0], values[1], values[2]};
        else
            edit.object.scale = {values[0], values[1], values[2]};
        scope = Scope::Object;
        return true;
    }
    bool string(std::string& text) {
        if (scope == Scope::Header)
            return (field == "project" && text == project) || (field == "scene" && text == scene);
        if (scope == Scope::Tuple && field == "cell" && component < cells.size()) {
            cells[component++] = integer<std::int64_t>(text);
            return true;
        }
        if (scope != Scope::Object)
            return false;
        if (field == "id")
            edit.object.id = integer<Id>(text);
        else if (field == "kind" && text == "add")
            edit.kind = Kind::Add;
        else if (field == "kind" && text == "replace")
            edit.kind = Kind::Replace;
        else if (field == "kind" && text == "remove")
            edit.kind = Kind::Remove;
        else
            return false;
        return true;
    }
    bool numeric(double value) {
        if (scope == Scope::Header)
            return field == "cellSize" && value == cellSize;
        if (scope == Scope::Properties)
            return edit.object.properties.emplace(property, value).second;
        if (scope != Scope::Tuple || field == "cell" || component == values.size())
            return false;
        values[component++] = value;
        return true;
    }
    bool number_unsigned(Json::number_unsigned_t value) {
        if (scope == Scope::Header && field == "version")
            return value == 1;
        if (scope == Scope::Object && field == "prototype" && value <= UINT32_MAX) {
            edit.object.prototype = static_cast<std::uint32_t>(value);
            return true;
        }
        return numeric(static_cast<double>(value));
    }
    bool number_integer(Json::number_integer_t value) { return numeric(static_cast<double>(value)); }
    bool number_float(double value, const std::string&) { return numeric(value); }
    bool null() { return false; }
    bool boolean(bool) { return false; }
    bool binary(Json::binary_t&) { return false; }
    bool parse_error(std::size_t byte, const std::string&, const Json::exception&) {
        throw std::invalid_argument("Invalid world JSON at byte " + std::to_string(byte));
    }
};
} // namespace

WorldDocument::WorldDocument(std::string project, std::string scene, world::Grid grid)
    : projectId(std::move(project)), sceneId(std::move(scene)), coordinates(grid) {
    require(validName(projectId, 128) && validName(sceneId, 128), "Invalid world document scope");
}
bool WorldDocument::removed(Id id) const {
    const auto it = records.find(id);
    return it != records.end() && it->second->kind == Kind::Remove;
}
const WorldObject* WorldDocument::find(Id id) const {
    const auto it = records.find(id);
    return it == records.end() || it->second->kind == Kind::Remove ? nullptr : &it->second->object;
}
std::vector<WorldObject> WorldDocument::cell(world::Cell key) const {
    std::vector<WorldObject> result;
    for (auto it = spatial.lower_bound({key, 0}); it != spatial.end() && it->first.first == key; ++it)
        result.push_back(it->second->object);
    return result;
}
void WorldDocument::add(WorldObject object) {
    apply(std::array{WorldEdit{Kind::Add, std::move(object)}});
}
void WorldDocument::replace(WorldObject object) {
    apply(std::array{WorldEdit{Kind::Replace, std::move(object)}});
}
void WorldDocument::remove(Id id) {
    apply(std::array{erase(Kind::Remove, id)});
}
void WorldDocument::restore(Id id) {
    apply(std::array{erase(Kind::Restore, id)});
}

void WorldDocument::apply(std::span<const WorldEdit> edits) {
    require(edits.size() <= MAX_OBJECTS, "Oversized edit stroke");
    std::set<Id> touched;
    Stroke stroke;
    stroke.reserve(edits.size());
    std::size_t total = records.size();
    for (const auto& edit : edits) {
        const auto id = edit.object.id;
        require(id && touched.insert(id).second, "Invalid or repeated object ID");
        const auto it = records.find(id);
        const Record before = it == records.end() ? nullptr : it->second;
        Record after;
        switch (edit.kind) {
        case Kind::Add:
        case Kind::Replace: {
            require(edit.kind != Kind::Add || !before, "Object already edited");
            validate(edit.object, coordinates);
            const auto kind = before && before->kind == Kind::Add ? Kind::Add : edit.kind;
            after = std::make_shared<const WorldEdit>(kind, edit.object);
            break;
        }
        case Kind::Remove:
            if (!before || before->kind != Kind::Add)
                after = std::make_shared<const WorldEdit>(erase(Kind::Remove, id));
            break;
        case Kind::Restore:
            break;
        default:
            throw std::invalid_argument("Unknown edit kind");
        }
        if (before == after || (before && after && *before == *after))
            continue;
        if (!before)
            ++total;
        if (!after)
            --total;
        stroke.push_back({id, before, std::move(after)});
    }
    if (stroke.empty())
        return;
    require(total <= MAX_OBJECTS, "World edit budget exceeded");
    // Reserve history space before publishing so allocation failures leave redo intact.
    history.reserve(MAX_HISTORY + 1);
    commit(stroke, true);
    while (history.size() > cursor) {
        changes -= history.back().size();
        history.pop_back();
    }
    changes += stroke.size();
    history.push_back(std::move(stroke));
    while (history.size() > MAX_HISTORY || changes > MAX_OBJECTS) {
        changes -= history.front().size();
        history.erase(history.begin());
    }
    cursor = history.size();
}

void WorldDocument::commit(const Stroke& stroke, bool forward) {
    // Allocate new keys before publication. Property brushes and in-cell moves
    // retain both keys and need only replace their immutable record pointers.
    const auto sameCell = [](const Record& a, const Record& b) {
        return a && b && a->kind != Kind::Remove && b->kind != Kind::Remove &&
               a->object.position.cell == b->object.position.cell;
    };
    std::vector<Id> changed;
    changed.reserve(stroke.size());
    decltype(records) additions;
    decltype(spatial) positions;
    for (const auto& change : stroke) {
        changed.push_back(change.id);
        const auto& prior = forward ? change.before : change.after;
        const auto& next = forward ? change.after : change.before;
        if (!next)
            continue;
        if (!prior)
            additions.emplace(change.id, next);
        if (next->kind != Kind::Remove && !sameCell(prior, next))
            positions.emplace(SpatialKey{next->object.position.cell, change.id}, next);
    }
    for (const auto& change : stroke) {
        const auto& prior = forward ? change.before : change.after;
        if (!prior)
            continue;
        const auto& next = forward ? change.after : change.before;
        if (next)
            records.find(change.id)->second = next;
        else
            records.erase(change.id);
        if (prior->kind != Kind::Remove) {
            const SpatialKey key{prior->object.position.cell, change.id};
            if (sameCell(prior, next))
                spatial.find(key)->second = next;
            else
                spatial.erase(key);
        }
    }
    last.swap(changed);
    records.merge(additions);
    spatial.merge(positions);
    ++generation;
}
bool WorldDocument::undo() {
    if (!canUndo())
        return false;
    commit(history[cursor - 1], false);
    --cursor;
    return true;
}
bool WorldDocument::redo() {
    if (!canRedo())
        return false;
    commit(history[cursor], true);
    ++cursor;
    return true;
}

std::string WorldDocument::serialize() const {
    std::string text;
    text.reserve(128 + records.size() * 208);
    text += R"({"cellSize":)";
    appendNumber(text, coordinates.cellSize());
    text += R"(,"edits":[)";
    forEach([&](const WorldEdit& edit) {
        if (text.back() != '[')
            text += ',';
        appendEdit(text, edit);
    });
    text += R"(],"project":")";
    text += projectId;
    text += R"(","scene":")";
    text += sceneId;
    text += R"(","version":1})";
    require(text.size() <= MAX_BYTES, "Oversized world document");
    return text;
}
void WorldDocument::load(std::string_view text) {
    require(!text.empty() && text.size() <= MAX_BYTES && text.find('\0') == text.npos,
            "Invalid world document length");
    // Parse into detached indexes. A failed parse, even in a trailing header field,
    // discards both. Loading establishes a fresh root and needs no temporary stroke.
    decltype(records) pending;
    decltype(spatial) positions;
    auto insert = [&](WorldEdit&& edit) {
        require(pending.size() < MAX_OBJECTS, "Too many world edits");
        if (edit.kind != Kind::Remove)
            validate(edit.object, coordinates);
        const auto id = edit.object.id;
        const auto record = std::make_shared<const WorldEdit>(std::move(edit));
        require(pending.emplace(id, record).second, "Repeated world object ID");
        if (record->kind != Kind::Remove)
            positions.emplace(SpatialKey{record->object.position.cell, id}, record);
    };
    Reader reader{std::string_view(projectId), std::string_view(sceneId), coordinates.cellSize(), insert};
    require(Json::sax_parse(text, &reader), "Invalid world document scope, schema or data");
    records.swap(pending);
    spatial.swap(positions);
    history.clear();
    last.clear();
    cursor = changes = 0;
    ++generation;
}
} // namespace raysynapse::editor
