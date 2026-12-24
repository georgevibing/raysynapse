#include "library.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <utility>
#include <unordered_set>

namespace engine::materials {
namespace {
bool named(std::string_view name) {
    return !name.empty() && name.size() <= 4096 && !name.contains('\0');
}
void check(float value, float low, float high, const char* channel) {
    if (!(value >= low && value <= high))
        throw std::invalid_argument(std::string("Invalid surface value for ") + channel);
}
} // namespace

Policy::Policy(render::Scene& scene) : source(scene), extra(scene.materials.size()) {
    if (scene.textures.size() > static_cast<size_t>(std::numeric_limits<int>::max()))
        throw std::length_error("Too many textures");
    // Upload may grow the scene's texture buffer. Own the keys so reallocations are safe.
    for (const auto& texture : scene.textures) {
        const auto index = static_cast<int>(images.size());
        if (!named(texture.name) || !images.emplace(texture.name, index).second)
            throw std::invalid_argument("Invalid or repeated texture ID: " + texture.name);
    }
}

std::span<const render::Texture> Policy::textures() const {
    checkTopology();
    return std::span<const render::Texture>(source.textures).first(images.size());
}

int Policy::findMap(std::string_view name, bool colour) const {
    if (name.empty())
        return -1;
    const auto it = images.find(name);
    if (it == images.end())
        throw std::invalid_argument("Missing texture: " + std::string(name));
    const auto& texture = source.textures.at(static_cast<size_t>(it->second));
    if (name != texture.name)
        throw std::logic_error("Recreate the material policy after renaming or reordering textures");
    if (!accepts(texture.format, colour))
        throw std::invalid_argument("Incompatible colour space: " + texture.name);
    return it->second;
}

void validate(const Surface& value) {
    for (int k = 0; k < 4; ++k)
        check(value.base[k], 0, 1, "base");
    for (int k = 0; k < 3; ++k)
        check(value.emissive[k], 0, 65504, "emissive");
    check(value.roughness, 0, 1, "roughness");
    check(value.metallic, 0, 1, "metallic");
    check(value.normalScale, 0, 8, "normal scale");
    check(value.coat, 0, 1, "coat");
    check(value.anisotropy, 0, 1, "anisotropy");
    if (!std::isfinite(value.rotation))
        throw std::invalid_argument("Invalid brush rotation");
    check(value.cutoff, 0, 1, "cutoff");
    if (value.alpha != Alpha::opaque && value.alpha != Alpha::mask && value.alpha != Alpha::blend)
        throw std::invalid_argument("Invalid alpha mode");
    for (const auto* id : {&value.albedo, &value.normal, &value.orm})
        if (!id->empty() && !named(*id))
            throw std::invalid_argument("Invalid texture name");
    render::lobes::validate(lobes(value), "surface");
}

render::MaterialLobes lobes(const Surface& s) {
    return {.transmission = s.transmission, .ior = s.ior, .thickness = s.thickness,
            .attenuationColour = s.attenuationColour, .attenuationDistance = s.attenuationDistance,
            .sheenColour = s.sheenColour, .sheenRoughness = s.sheenRoughness, .specular = s.specular,
            .specularColour = s.specularColour, .coatRoughness = s.coatRoughness,
            .scatter = s.scatter, .scatterDistance = s.scatterDistance, .iris = s.iris, .irisCentre = s.irisCentre,
            .irisDepth = s.irisDepth, .corneaShape = s.corneaShape, .pupilPainted = s.pupilPainted, .pupil = s.pupil,
            .limbus = s.limbus, .hair = s.hair, .hairAcross = s.hairAcross, .hairTilt = s.hairTilt, .hairRotation = s.hairRotation};
}

bool Patch::hasLobes() const {
    return transmission || ior || thickness || attenuationColour || attenuationDistance || sheenColour ||
           sheenRoughness || specular || specularColour || coatRoughness || scatter || scatterDistance ||
           iris || irisCentre || irisDepth || corneaShape || pupilPainted || pupil || limbus ||
           hair || hairAcross || hairTilt || hairRotation;
}

glm::vec3 linearFromSrgb(glm::vec3 colour) {
    for (int i = 0; i < 3; ++i) {
        const auto v = colour[i];
        check(v, 0, 1, "sRGB");
        colour[i] = v <= .04045f ? v / 12.92f : std::pow((v + .055f) / 1.055f, 2.4f);
    }
    return colour;
}

bool accepts(render::Format format, bool colour) {
    using render::Format;
    return colour ? format == Format::srgb8 || format == Format::bc7srgb
                  : format == Format::rgba8 || format == Format::rgba16f || format == Format::bc7;
}

// Lobe fields only where they differ from the default, so stock surfaces write none.
Patch Patch::complete(const Surface& s) {
    Patch p;
    p.base = s.base;
    p.emissive = s.emissive;
    p.roughness = s.roughness;
    p.metallic = s.metallic;
    p.normalScale = s.normalScale;
    p.coat = s.coat;
    p.anisotropy = s.anisotropy;
    p.rotation = s.rotation;
    p.alpha = s.alpha;
    p.cutoff = s.cutoff;
    p.doubleSided = s.doubleSided;
    p.unlit = s.unlit;
    p.albedo = s.albedo;
    p.normal = s.normal;
    p.orm = s.orm;
    const Surface neutral;
    const auto differs = [](auto& field, const auto& value, const auto& fallback) {
        if (value != fallback)
            field = value;
    };
    differs(p.transmission, s.transmission, neutral.transmission);
    differs(p.ior, s.ior, neutral.ior);
    differs(p.thickness, s.thickness, neutral.thickness);
    differs(p.attenuationColour, s.attenuationColour, neutral.attenuationColour);
    differs(p.attenuationDistance, s.attenuationDistance, neutral.attenuationDistance);
    differs(p.sheenColour, s.sheenColour, neutral.sheenColour);
    differs(p.sheenRoughness, s.sheenRoughness, neutral.sheenRoughness);
    differs(p.specular, s.specular, neutral.specular);
    differs(p.specularColour, s.specularColour, neutral.specularColour);
    differs(p.coatRoughness, s.coatRoughness, neutral.coatRoughness);
    differs(p.scatter, s.scatter, neutral.scatter);
    differs(p.scatterDistance, s.scatterDistance, neutral.scatterDistance);
    differs(p.iris, s.iris, neutral.iris);
    differs(p.irisCentre, s.irisCentre, neutral.irisCentre);
    differs(p.irisDepth, s.irisDepth, neutral.irisDepth);
    differs(p.corneaShape, s.corneaShape, neutral.corneaShape);
    differs(p.pupilPainted, s.pupilPainted, neutral.pupilPainted);
    differs(p.pupil, s.pupil, neutral.pupil);
    differs(p.limbus, s.limbus, neutral.limbus);
    differs(p.hair, s.hair, neutral.hair);
    differs(p.hairAcross, s.hairAcross, neutral.hairAcross);
    differs(p.hairTilt, s.hairTilt, neutral.hairTilt);
    differs(p.hairRotation, s.hairRotation, neutral.hairRotation);
    return p;
}

Surface Patch::apply(Surface s) const {
    if (base)
        s.base = *base;
    if (emissive)
        s.emissive = *emissive;
    if (roughness)
        s.roughness = *roughness;
    if (metallic)
        s.metallic = *metallic;
    if (normalScale)
        s.normalScale = *normalScale;
    if (coat)
        s.coat = *coat;
    if (anisotropy)
        s.anisotropy = *anisotropy;
    if (rotation)
        s.rotation = *rotation;
    if (alpha)
        s.alpha = *alpha;
    if (cutoff)
        s.cutoff = *cutoff;
    if (doubleSided)
        s.doubleSided = *doubleSided;
    if (unlit)
        s.unlit = *unlit;
    if (albedo)
        s.albedo = *albedo;
    if (normal)
        s.normal = *normal;
    if (orm)
        s.orm = *orm;
    const auto set = [](auto& field, const auto& value) {
        if (value)
            field = *value;
    };
    set(s.transmission, transmission);
    set(s.ior, ior);
    set(s.thickness, thickness);
    set(s.attenuationColour, attenuationColour);
    set(s.attenuationDistance, attenuationDistance);
    set(s.sheenColour, sheenColour);
    set(s.sheenRoughness, sheenRoughness);
    set(s.specular, specular);
    set(s.specularColour, specularColour);
    set(s.coatRoughness, coatRoughness);
    set(s.scatter, scatter);
    set(s.scatterDistance, scatterDistance);
    set(s.iris, iris);
    set(s.irisCentre, irisCentre);
    set(s.irisDepth, irisDepth);
    set(s.corneaShape, corneaShape);
    set(s.pupilPainted, pupilPainted);
    set(s.pupil, pupil);
    set(s.limbus, limbus);
    set(s.hair, hair);
    set(s.hairAcross, hairAcross);
    set(s.hairTilt, hairTilt);
    set(s.hairRotation, hairRotation);
    validate(s);
    return s;
}

void Library::define(std::string id, Patch values, std::string parent) {
    if (!named(id) || (!parent.empty() && !named(parent)))
        throw std::invalid_argument("Invalid material ID");
    if (!entries.emplace(std::move(id), Definition{std::move(parent), std::move(values)}).second)
        throw std::invalid_argument("Duplicate material ID");
}

void Library::include(const Library& other) {
    for (const auto& entry : other.entries)
        if (entries.contains(entry.first))
            throw std::invalid_argument("Duplicate material ID: " + entry.first);
    entries.insert(other.entries.begin(), other.entries.end());
}

Surface Library::resolve(std::string_view id) const {
    std::array<const Patch*, 64> chain;
    size_t count = 0;
    do {
        const auto it = entries.find(id);
        if (it == entries.end())
            throw std::invalid_argument("Missing material: " + std::string(id));
        if (count == chain.size())
            throw std::invalid_argument("Material inheritance cycle or too deep");
        chain[count++] = &it->second.values;
        id = it->second.parent;
    } while (!id.empty());
    Surface value;
    while (count)
        value = chain[--count]->apply(std::move(value));
    return value;
}

void Library::validateAll() const {
    for (const auto& entry : entries)
        (void)resolve(entry.first);
}

struct Policy::Prepared {
    const Surface& surface;
    int albedo, normal, orm;
    bool rebind(const render::Material& slot, const Extra& extension) const {
        return albedo != slot.albedo || normal != slot.normal || orm != slot.orm ||
               surface.doubleSided != slot.doubleSided || dressed(slot, extension).lobes.maps() != slot.lobes.maps();
    }
    struct Dressed {
        render::MaterialLobes lobes;
        std::array<int, 3> coatMaps;
        float coatNormalScale;
        int scatterMap;
    };
    // The lobes the slot gets, and the maps to keep for an undo.
    Dressed dressed(const render::Material& slot, const Extra& extension) const {
        // The brush is the stock anisotropy in Material detail, drawn the same with and
        // without Quality::lobes. glTF anisotropy (strength, rotation and direction map) stays
        // in Material::lobes unless the brush replaces all three.
        const auto& gltf = slot.lobes;
        Dressed next{lobes(surface), extension.coatMaps, extension.coatNormalScale, extension.scatterMap};
        if (!(surface.anisotropy > 0)) {
            next.lobes.anisotropy = gltf.anisotropy;
            next.lobes.anisotropyRotation = gltf.anisotropyRotation;
            next.lobes.anisotropyMap = gltf.anisotropyMap;
        }
        if (gltf.coatRoughness >= 0) {
            next.coatMaps = {gltf.coatMap, gltf.coatRoughnessMap, gltf.coatNormalMap};
            next.coatNormalScale = gltf.coatNormalScale;
        }
        if (surface.coatRoughness >= 0) {
            next.lobes.coatMap = next.coatMaps[0];
            next.lobes.coatRoughnessMap = next.coatMaps[1];
            next.lobes.coatNormalMap = next.coatMaps[2];
            next.lobes.coatNormalScale = next.coatNormalScale;
        }
        if (gltf.scatter > 0)
            next.scatterMap = gltf.scatterMap;
        if (surface.scatter > 0)
            next.lobes.scatterMap = next.scatterMap;
        return next;
    }
    void commit(render::Material& slot, Extra& extension) const {
        const auto next = dressed(slot, extension);
        slot.base = surface.base;
        slot.emissive = surface.emissive;
        slot.roughness = surface.roughness;
        slot.metallic = surface.metallic;
        slot.normalScale = surface.normalScale;
        slot.coat = surface.coat;
        slot.cutoff = surface.alpha == Alpha::mask ? surface.cutoff : 0;
        slot.blend = surface.alpha == Alpha::blend;
        slot.doubleSided = surface.doubleSided;
        slot.albedo = albedo;
        slot.normal = normal;
        slot.orm = orm;
        slot.lobes = next.lobes;
        extension = {surface.anisotropy * glm::vec2(std::cos(surface.rotation), std::sin(surface.rotation)),
                     surface.anisotropy,
                     surface.rotation,
                     surface.cutoff,
                     surface.unlit,
                     surface.alpha == Alpha::mask,
                     next.coatMaps,
                     next.coatNormalScale,
                     next.scatterMap};
    }
};

void Policy::checkTopology() const {
    if (extra.size() != source.materials.size() || images.size() > source.textures.size())
        throw std::logic_error("Recreate the material policy after changing topology");
}

Policy::Prepared Policy::prepare(const Surface& value) const {
    validate(value);
    return {value, findMap(value.albedo, true), findMap(value.normal, false), findMap(value.orm, false)};
}

Surface Policy::read(size_t slot) const {
    checkTopology();
    const auto& s = source.materials.at(slot);
    const auto& ext = extra[slot];
    const auto texture = [&](int id) {
        if (id == -1)
            return std::string{};
        if (static_cast<size_t>(id) >= images.size())
            throw std::invalid_argument("Invalid texture assignment");
        return source.textures[static_cast<size_t>(id)].name;
    };
    // Surface::anisotropy is the brush only. glTF anisotropy in Material::lobes is not a
    // library setting and survives an apply that leaves the brush at 0.
    const auto& l = s.lobes;
    Surface value{s.base,
            s.emissive,
            s.roughness,
            s.metallic,
            s.normalScale,
            s.coat < 0 ? 0.f : s.coat,
            ext.strength,
            ext.rotation,
            s.blend                        ? Alpha::blend
            : (s.cutoff > 0 || ext.masked) ? Alpha::mask
                                           : Alpha::opaque,
            s.cutoff > 0 ? s.cutoff : ext.cutoff,
            s.doubleSided,
            ext.unlit,
            texture(s.albedo),
            texture(s.normal),
            texture(s.orm)};
    value.transmission = l.transmission;
    value.ior = l.ior;
    value.thickness = l.thickness;
    value.attenuationColour = l.attenuationColour;
    value.attenuationDistance = l.attenuationDistance;
    value.sheenColour = l.sheenColour;
    value.sheenRoughness = l.sheenRoughness;
    value.specular = l.specular;
    value.specularColour = l.specularColour;
    value.coatRoughness = l.coatRoughness;
    value.scatter = l.scatter;
    value.scatterDistance = l.scatterDistance;
    value.iris = l.iris;
    value.irisCentre = l.irisCentre;
    value.irisDepth = l.irisDepth;
    value.corneaShape = l.corneaShape;
    value.pupilPainted = l.pupilPainted;
    value.pupil = l.pupil;
    value.limbus = l.limbus;
    value.hair = l.hair;
    value.hairAcross = l.hairAcross;
    value.hairTilt = l.hairTilt;
    value.hairRotation = l.hairRotation;
    return value;
}

void Policy::checkBindings() const {
    checkTopology();
    for (size_t i = 0; i < extra.size(); ++i) {
        const auto value = read(i);
        if (prepare(value).rebind(source.materials[i], extra[i]))
            throw std::invalid_argument("Invalid texture assignment");
    }
}

bool Policy::apply(size_t slot, const Surface& value, bool permitRebind) {
    checkTopology();
    auto& target = source.materials.at(slot);
    const auto binding = prepare(value);
    const auto changed = binding.rebind(target, extra[slot]);
    if (changed && !permitRebind)
        throw std::invalid_argument("This host locks texture and sidedness bindings");
    binding.commit(target, extra[slot]);
    return changed;
}

bool Policy::apply(std::span<const Surface> values, bool permitRebind) {
    checkTopology();
    if (values.size() != extra.size())
        throw std::invalid_argument("Surface count mismatch");
    std::vector<Prepared> bindings;
    bindings.reserve(values.size());
    bool changed = false;
    for (size_t i = 0; i < values.size(); ++i)
        changed |= bindings.emplace_back(prepare(values[i])).rebind(source.materials[i], extra[i]);
    if (changed && !permitRebind)
        throw std::invalid_argument("This host locks texture and sidedness bindings");
    for (size_t i = 0; i < values.size(); ++i)
        bindings[i].commit(source.materials[i], extra[i]);
    return changed;
}

size_t Policy::instantiate(size_t draw, std::string name, const Patch& overrides) {
    checkTopology();
    if (!named(name) ||
        std::ranges::find(source.materials, name, &render::Material::name) != source.materials.end())
        throw std::invalid_argument("Missing or repeated material instance name");
    auto& item = source.draws.at(draw);
    auto value = overrides.apply(read(item.material));
    auto slot = source.materials.at(item.material);
    slot.name = std::move(name);
    Extra data;
    prepare(value).commit(slot, data);
    if (extra.size() >= UINT32_MAX)
        throw std::length_error("Too many materials");
    if (extra.capacity() == extra.size())
        extra.reserve(extra.size() * 2);
    if (splits.capacity() == splits.size())
        splits.reserve(std::max<size_t>(1, splits.size() * 2));
    source.materials.push_back(std::move(slot));
    splits.push_back({draw, item.material});
    extra.push_back(data);
    item.material = static_cast<std::uint32_t>(extra.size() - 1);
    return item.material;
}

void Policy::install(const Library& book, std::span<const std::pair<size_t, std::string>> instances) {
    checkTopology();
    if (!splits.empty() || source.materials.size() + instances.size() != book.definitions().size())
        throw std::invalid_argument("A snapshot requires the matching unsplit source scene");

    // Begin with the original host flags and indices. Only stage slot metadata,
    // leaving geometry, texels and the last usable layout alone on failure.
    auto materials = source.materials;
    materials.reserve(book.definitions().size());
    std::vector<uint32_t> assignments;
    assignments.reserve(source.draws.size());
    for (const auto& item : source.draws)
        assignments.push_back(item.material);
    std::vector<Split> sequence;
    sequence.reserve(instances.size());
    for (const auto& [draw, name] : instances) {
        auto& index = assignments.at(draw);
        sequence.push_back({draw, index});
        auto clone = materials.at(index);
        clone.name = name;
        index = static_cast<uint32_t>(materials.size());
        materials.push_back(std::move(clone));
    }
    std::unordered_set<std::string_view> names;
    std::vector<Extra> values(materials.size());
    for (size_t i = 0; i < materials.size(); ++i) {
        auto& m = materials[i];
        if (!names.insert(m.name).second)
            throw std::invalid_argument("Duplicate snapshot material ID");
        const auto value = book.resolve(m.name);
        prepare(value).commit(m, values[i]);
    }
    source.materials.swap(materials);
    extra.swap(values);
    splits.swap(sequence);
    for (size_t i = 0; i < assignments.size(); ++i)
        source.draws[i].material = assignments[i];
}

Library capture(const Policy& policy) {
    Library result;
    const auto& slots = policy.scene().materials;
    for (size_t i = 0; i < slots.size(); ++i)
        result.define(slots[i].name, Patch::complete(policy.read(i)));
    return result;
}

std::vector<Surface> resolveSlots(const Policy& policy, const Library& library) {
    library.validateAll();
    std::vector<Surface> slots;
    slots.reserve(policy.scene().materials.size());
    std::unordered_set<std::string_view> names;
    for (const auto& material : policy.scene().materials) {
        if (!names.insert(material.name).second)
            throw std::invalid_argument("Duplicate scene material name");
        slots.push_back(library.resolve(material.name));
    }
    return slots;
}
} // namespace engine::materials
