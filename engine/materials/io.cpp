#include "json.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <unordered_set>

namespace engine::materials {
using detail::Json;
namespace {
// v2 adds the lobe fields. A library or snapshot without them is still written as v1.
constexpr auto FORMAT = "engine.materials.v1", FORMAT_LOBES = "engine.materials.v2";
void require(bool condition, const char* message) {
    if (!condition)
        throw std::invalid_argument(message);
}
void validateScope(const Scope& scope) {
    for (const auto* key : {&scope.project, &scope.scene})
        require(!key->empty() && key->size() <= 80 && key->front() >= 'a' && key->front() <= 'z' &&
                    key->back() != '.' &&
                    key->find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789-_.") == std::string::npos,
                "Invalid project or scene ID");
}
const char* mode(Alpha alpha) {
    switch (alpha) {
    case Alpha::opaque:
        return "opaque";
    case Alpha::mask:
        return "mask";
    case Alpha::blend:
        return "blend";
    }
    throw std::invalid_argument("Invalid alpha mode");
}

template <class T> void scalar(Json& doc, const char* id, const std::optional<T>& v) {
    if (v)
        doc[id] = *v;
}

Json fields(const Patch& p) {
    Json doc = Json::object();
    if (p.base)
        doc["base"] = {p.base->r, p.base->g, p.base->b, p.base->a};
    if (p.emissive)
        doc["emissive"] = {p.emissive->r, p.emissive->g, p.emissive->b};
    scalar(doc, "roughness", p.roughness);
    scalar(doc, "metallic", p.metallic);
    scalar(doc, "normalScale", p.normalScale);
    scalar(doc, "coat", p.coat);
    scalar(doc, "anisotropy", p.anisotropy);
    scalar(doc, "rotation", p.rotation);
    if (p.alpha)
        doc["alpha"] = mode(*p.alpha);
    scalar(doc, "cutoff", p.cutoff);
    scalar(doc, "doubleSided", p.doubleSided);
    scalar(doc, "unlit", p.unlit);
    scalar(doc, "albedo", p.albedo);
    scalar(doc, "normal", p.normal);
    scalar(doc, "orm", p.orm);
    const auto colour = [&](const char* id, const std::optional<glm::vec3>& v) {
        if (v)
            doc[id] = {v->r, v->g, v->b};
    };
    scalar(doc, "transmission", p.transmission);
    scalar(doc, "ior", p.ior);
    scalar(doc, "thickness", p.thickness);
    colour("attenuationColour", p.attenuationColour);
    if (p.attenuationDistance) // 0 means infinite, as in the scene pack.
        doc["attenuationDistance"] = std::isinf(*p.attenuationDistance) ? 0.f : *p.attenuationDistance;
    colour("sheenColour", p.sheenColour);
    scalar(doc, "sheenRoughness", p.sheenRoughness);
    scalar(doc, "specular", p.specular);
    colour("specularColour", p.specularColour);
    return doc;
}

float number(const Json& v) {
    require(v.is_number(), "Expected a number");
    return v.get<float>();
}
template <int N> auto vector(const Json& v) {
    require(v.is_array() && v.size() == N, "Wrong number of colour components");
    glm::vec<N, float> result;
    for (int i = 0; i < N; ++i)
        result[i] = number(v.at(static_cast<size_t>(i)));
    return result;
}
} // namespace

Json detail::parse(std::string_view text, size_t maxBytes) {
    require(!text.empty() && text.size() <= maxBytes && !text.contains('\0'), "Empty or oversized document");
    std::vector<std::unordered_set<std::string>> keys;
    return Json::parse(text, [&](int level, Json::parse_event_t event, const Json& value) {
        require(level <= 6, "Unexpected nesting in material document");
        if (event == Json::parse_event_t::object_start)
            keys.emplace_back();
        if (event == Json::parse_event_t::key)
            require(keys.back().insert(value.get<std::string>()).second, "Duplicate material field");
        if (event == Json::parse_event_t::object_end)
            keys.pop_back();
        return true;
    });
}

// Every field, lobes included, for the editor panel.
Json detail::values(const Surface& value) {
    auto p = Patch::complete(value);
    p.transmission = value.transmission;
    p.ior = value.ior;
    p.thickness = value.thickness;
    p.attenuationColour = value.attenuationColour;
    p.attenuationDistance = value.attenuationDistance;
    p.sheenColour = value.sheenColour;
    p.sheenRoughness = value.sheenRoughness;
    p.specular = value.specular;
    p.specularColour = value.specularColour;
    return fields(p);
}

Patch detail::patch(const Json& value) {
    require(value.is_object(), "Expected material properties");
    Patch result;
    for (const auto& [id, v] : value.items()) {
        if (id == "base")
            result.base = vector<4>(v);
        else if (id == "emissive")
            result.emissive = vector<3>(v);
        else if (id == "roughness")
            result.roughness = number(v);
        else if (id == "metallic")
            result.metallic = number(v);
        else if (id == "normalScale")
            result.normalScale = number(v);
        else if (id == "coat")
            result.coat = number(v);
        else if (id == "anisotropy")
            result.anisotropy = number(v);
        else if (id == "rotation")
            result.rotation = number(v);
        else if (id == "alpha") {
            if (v == "opaque")
                result.alpha = Alpha::opaque;
            else if (v == "mask")
                result.alpha = Alpha::mask;
            else if (v == "blend")
                result.alpha = Alpha::blend;
            else
                throw std::invalid_argument("Unknown alpha mode");
        } else if (id == "cutoff")
            result.cutoff = number(v);
        else if (id == "doubleSided")
            result.doubleSided = v.get<bool>();
        else if (id == "unlit")
            result.unlit = v.get<bool>();
        else if (id == "albedo")
            result.albedo = v.get<std::string>();
        else if (id == "normal")
            result.normal = v.get<std::string>();
        else if (id == "orm")
            result.orm = v.get<std::string>();
        else if (id == "transmission")
            result.transmission = number(v);
        else if (id == "ior")
            result.ior = number(v);
        else if (id == "thickness")
            result.thickness = number(v);
        else if (id == "attenuationColour")
            result.attenuationColour = vector<3>(v);
        else if (id == "attenuationDistance") {
            const auto d = number(v);
            result.attenuationDistance = d == 0 ? std::numeric_limits<float>::infinity() : d;
        } else if (id == "sheenColour")
            result.sheenColour = vector<3>(v);
        else if (id == "sheenRoughness")
            result.sheenRoughness = number(v);
        else if (id == "specular")
            result.specular = number(v);
        else if (id == "specularColour")
            result.specularColour = vector<3>(v);
        else
            throw std::invalid_argument("Unknown material property: " + id);
    }
    return result;
}

namespace {
constexpr auto SNAPSHOT = "engine.material-snapshot.v1", SNAPSHOT_LOBES = "engine.material-snapshot.v2";
bool anyLobes(const Library& library) {
    return std::ranges::any_of(library.definitions(), [](const auto& entry) { return entry.second.values.hasLobes(); });
}
// lobes: the document is v2. A v1 document with lobe fields is refused by name.
Library readMaterials(const Json& doc, const Scope& expected, bool complete, bool lobes) {
    require(doc.at("project") == expected.project && doc.at("scene") == expected.scene,
            "Material library belongs to another project or scene");
    const auto& materials = doc.at("materials");
    require(materials.is_object() && !materials.empty() && materials.size() <= 16384,
            "Invalid material count");
    Library library;
    for (const auto& [name, fields] : materials.items()) {
        if (complete) {
            require(fields.is_object() && fields.size() >= 15, "Incomplete material snapshot");
            const auto values = detail::patch(fields);
            require(lobes || !values.hasLobes(), "Material lobe fields need engine.material-snapshot.v2");
            require(values.base && values.emissive &&
                        values.roughness && values.metallic && values.normalScale && values.coat &&
                        values.anisotropy && values.rotation && values.alpha && values.cutoff &&
                        values.doubleSided && values.unlit && values.albedo && values.normal && values.orm,
                    "Incomplete material snapshot");
            library.define(name, values);
            continue;
        }
        const auto parent = fields.value("extends", std::string{});
        require(!fields.contains("extends") || !parent.empty(), "Empty parent ID");
        auto overrides = fields;
        overrides.erase("extends");
        const auto values = detail::patch(overrides);
        require(lobes || !values.hasLobes(), "Material lobe fields need engine.materials.v2");
        library.define(name, values, parent);
    }
    library.validateAll();
    return library;
}

Json writeMaterials(const Library& library) {
    library.validateAll();
    const auto& list = library.definitions();
    require(!list.empty() && list.size() <= 16384, "Invalid material count");
    Json materials = Json::object();
    for (const auto& [id, definition] : list) {
        auto props = fields(definition.values);
        if (!definition.parent.empty())
            props["extends"] = definition.parent;
        materials[id] = std::move(props);
    }
    return materials;
}

std::string encode(const Json& document) {
    const auto output = document.dump(2);
    require(output.size() <= MAX_BYTES, "Material library exceeds 1 MiB");
    return output;
}
// The format and count bounds match the portable static scene pack. Check
// host keys before allocating any per-draw storage from the supplied data.
std::map<std::string_view, size_t> indexDraws(const Policy& policy, std::span<const std::string> ids) {
    require(ids.size() == policy.scene().draws.size() && ids.size() <= 65536, "Draw count mismatch");
    std::map<std::string_view, size_t> index;
    size_t bytes = 0;
    for (const auto& id : ids) {
        require(!id.empty() && id.size() <= 4096 && !id.contains('\0'), "Invalid draw ID");
        bytes += id.size();
        require(bytes <= MAX_BYTES && index.emplace(id, index.size()).second,
                "Repeated or oversized draw IDs");
    }
    return index;
}
} // namespace

Library parseLibrary(std::string_view text, const Scope& expected) try {
    validateScope(expected);
    const auto doc = detail::parse(text, MAX_BYTES);
    const bool lobes = doc.contains("format") && doc.at("format") == FORMAT_LOBES;
    require(doc.size() == 4 && (lobes || doc.at("format") == FORMAT),
            "Expected engine.materials.v1 or engine.materials.v2");
    return readMaterials(doc, expected, false, lobes);
} catch (const Json::exception&) {
    throw std::invalid_argument("Invalid material JSON or field type");
}

std::string serializeLibrary(const Library& library, const Scope& scope) {
    validateScope(scope);
    return encode({{"format", anyLobes(library) ? FORMAT_LOBES : FORMAT},
                   {"project", scope.project},
                   {"scene", scope.scene},
                   {"materials", writeMaterials(library)}});
}

struct detail::Snapshot {
    static Json captureLayout(const Policy& policy, std::span<const std::string> ids) {
        const auto& scene = policy.scene();
        const auto base = scene.materials.size() - policy.splits.size();
        std::vector<uint32_t> assignments;
        assignments.reserve(ids.size());
        for (const auto& item : scene.draws)
            assignments.push_back(item.material);

        // Recover the source bindings in reverse split order. The physical
        // array order of the next pack is deliberately absent from the file.
        auto instances = Json::array();
        size_t bytes = 0;
        for (size_t i = policy.splits.size(); i > 0; --i) {
            const auto [draw, previous] = policy.splits[i - 1];
            const auto slot = base + i - 1;
            require(draw < ids.size() && assignments[draw] == slot, "Material assignments changed");
            assignments[draw] = previous;
            bytes += ids[draw].size() + scene.materials[slot].name.size();
            require(bytes <= MAX_BYTES, "Instance list too large");
            instances.push_back(Json::array({ids[draw], scene.materials[slot].name}));
        }
        std::reverse(instances.begin(), instances.end());
        auto draws = Json::object();
        for (size_t i = 0; i < ids.size(); ++i) {
            require(assignments[i] < base, "Invalid source material assignment");
            const auto& name = scene.materials[assignments[i]].name;
            bytes += ids[i].size() + name.size();
            require(bytes <= MAX_BYTES, "Draw list too large");
            draws[ids[i]] = name;
        }
        return {{"draws", std::move(draws)}, {"instances", std::move(instances)}};
    }

    static void restore(Policy& policy, const Library& library,
                        const std::vector<std::pair<size_t, std::string>>& instances) {
        policy.install(library, instances);
    }
};

std::string serializeSnapshot(const Policy& policy, const Scope& scope,
                              std::span<const std::string> drawIds) try {
    validateScope(scope);
    (void)indexDraws(policy, drawIds);
    const auto& scene = policy.scene();
    require(scene.materials.size() <= 16384, "Too many materials");
    policy.checkBindings();
    auto doc = detail::Snapshot::captureLayout(policy, drawIds);
    doc["format"] = SNAPSHOT;
    doc["project"] = scope.project;
    doc["scene"] = scope.scene;
    // A compact scene can reuse one long texture ID across many slots.
    // Bound expanded names before creating the full JSON tree. Field names
    // alone occupy over 128 bytes per complete surface. Escaping, indentation
    // and numeric precision are checked by the final exact byte limit.
    size_t minimum = 0;
    Library slots;
    for (size_t i = 0; i < scene.materials.size(); ++i) {
        const auto value = policy.read(i);
        const auto& id = scene.materials[i].name;
        minimum += 128 + id.size() + value.albedo.size() + value.normal.size() + value.orm.size();
        require(minimum <= MAX_BYTES, "Material snapshot exceeds 1 MiB");
        slots.define(id, Patch::complete(value));
    }
    doc["materials"] = writeMaterials(slots);
    if (anyLobes(slots))
        doc["format"] = SNAPSHOT_LOBES;
    return encode(doc);
} catch (const Json::exception&) {
    throw std::invalid_argument("Invalid UTF-8 in material snapshot");
}

void restoreSnapshot(Policy& policy, std::string_view text, const Scope& scope,
                     std::span<const std::string> drawIds) try {
    validateScope(scope);
    const auto doc = detail::parse(text, MAX_BYTES);
    const bool lobes = doc.contains("format") && doc.at("format") == SNAPSHOT_LOBES;
    require(doc.size() == 6 && (lobes || doc.at("format") == SNAPSHOT),
            "Expected engine.material-snapshot.v1 or engine.material-snapshot.v2");
    const auto& draws = doc.at("draws");
    const auto& instances = doc.at("instances");
    const auto& scene = policy.scene();
    require(draws.is_object() && draws.size() == drawIds.size(), "Invalid snapshot draw count");
    require(instances.is_array() && instances.size() <= 16384 &&
                scene.materials.size() <= 16384 - instances.size(),
            "Invalid snapshot instance count");
    const auto ids = indexDraws(policy, drawIds);
    for (const auto& [key, index] : ids) {
        const auto slot = scene.draws[index].material;
        require(slot < scene.materials.size() && draws.at(key) == scene.materials[slot].name,
                "Draw no longer uses the expected source material");
    }
    std::vector<std::pair<size_t, std::string>> splits;
    splits.reserve(instances.size());
    for (const auto& split : instances) {
        require(split.is_array() && split.size() == 2, "Invalid instance record");
        const auto found = ids.find(split.at(0).get_ref<const std::string&>());
        require(found != ids.end(), "Missing instance draw");
        splits.emplace_back(found->second, split.at(1).get<std::string>());
    }
    detail::Snapshot::restore(policy, readMaterials(doc, scope, true, lobes), splits);
} catch (const Json::exception&) {
    throw std::invalid_argument("Invalid material snapshot JSON or field type");
}
} // namespace engine::materials
