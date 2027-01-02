#include "document.hpp"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <unordered_set>

namespace raysynapse::editor {
namespace {
using Json = nlohmann::json;
constexpr auto FORMAT = "render.look.v2";
constexpr size_t MAX_UNDO = 64;

bool inRange(float value, const Field& field) {
    return value >= field.min && value <= field.max;
}
float number(const Json& value, const Field& field) {
    if (value.is_number() && inRange(value.get<float>(), field))
        return value.get<float>();
    throw std::invalid_argument("Check the range for " + field.label + ".");
}
void require(bool valid, const char* message) {
    if (!valid)
        throw std::invalid_argument(message);
}
Registration validate(Registration model) {
    const auto scope = [](const std::string& id) {
        return !id.empty() && id.size() <= 80 && id.front() >= 'a' && id.front() <= 'z' && id.back() != '.' &&
               id.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789-_.") == std::string::npos;
    };
    require(scope(model.project) && scope(model.scene),
            "Use lowercase project and scene IDs starting with a letter.");
    std::unordered_set<std::string> ids;
    std::unordered_set<const void*> targets;
    auto unique = [&](const std::string& id, const void* target) {
        require(!id.empty() && !id.contains('\0') && ids.insert(id).second, "Missing or duplicate look ID.");
        require(targets.insert(target).second, "Duplicate look binding.");
    };
    for (const auto& [f, value] : model.settings) {
        unique(f.id, &value);
        require(!f.label.empty() && std::isfinite(f.max - f.min) && f.min < f.max && f.step > 0 &&
                    f.step <= f.max - f.min && inRange(value, f),
                "Invalid setting range or initial value.");
    }
    ids.clear();
    for (const auto& light : model.lights) {
        unique(light.id, &light.enabled);
        require(!light.label.empty(), "Missing light label.");
        if (light.softness)
            require(targets.insert(light.softness).second && inRange(*light.softness, Document::SOFTNESS),
                    "Invalid light softness binding.");
    }
    ids.clear();
    for (const auto& [id, material] : model.materials)
        unique(id, &material);
    return model;
}

std::array<float*, 8> channels(render::Material& m) {
    return {&m.roughness, &m.metallic, &m.normalScale, &m.reflection,
            &m.coat,      &m.base.r,   &m.base.g,      &m.base.b};
}
Json fieldInfo(const Field& f) {
    return {{"id", f.id},   {"label", f.label}, {"min", f.min},
            {"max", f.max}, {"step", f.step},   {"colour", f.colour}};
}
} // namespace

const std::array<Field, 8> Document::FACTORS{{{"roughness", "Roughness", 0, 1},
                                              {"metallic", "Metalness", 0, 1},
                                              {"normalScale", "Normal scale", 0, 3},
                                              {"reflection", "Reflections", 0, 3},
                                              {"coat", "Clear coat", -1, 1},
                                              {"red", "Red", 0, 2, .01f, true},
                                              {"green", "Green", 0, 2, .01f, true},
                                              {"blue", "Blue", 0, 2, .01f, true}}};
const Field Document::SOFTNESS{"softness", "Shadow softness", .1f, 10};

float Slider::fraction() const {
    return std::clamp((value - field.min) / (field.max - field.min), 0.f, 1.f);
}
float Slider::at(float fraction) const {
    const float t = std::clamp(fraction, 0.f, 1.f);
    if (t == 1)
        return field.max;
    const auto units = std::round(t * (field.max - field.min) / field.step);
    return std::clamp(field.min + units * field.step, field.min, field.max);
}

Document::Document(Registration registration)
    : model(validate(std::move(registration))), original(read()), history{original} {}

Slider Document::setting(size_t index) const {
    const auto& s = model.settings.at(index);
    return {s.field, s.value};
}
Slider Document::surface(size_t material, size_t index) const {
    return {FACTORS.at(index), *channels(model.materials.at(material).value).at(index)};
}
void Document::set(Slider slider, float value) {
    if (!std::isfinite(value))
        return;
    // During a drag the current value can differ from the last undo entry.
    const float next = std::clamp(value, slider.field.min, slider.field.max);
    if (slider.value != next)
        edit([&] { slider.value = next; });
}
void Document::setSetting(size_t index, float value) {
    if (index < model.settings.size())
        set(setting(index), value);
}
void Document::setLight(size_t index, bool enabled, float softness) {
    if (index >= model.lights.size())
        return;
    const auto& light = model.lights[index];
    if (light.softness) {
        if (!std::isfinite(softness))
            return;
        softness = std::clamp(softness, SOFTNESS.min, SOFTNESS.max);
    }
    if (light.enabled == enabled && (!light.softness || *light.softness == softness))
        return;
    edit([&] {
        light.enabled = enabled;
        if (light.softness)
            *light.softness = softness;
    });
}
void Document::setFactor(size_t material, size_t index, float value) {
    if (material < model.materials.size() && index < FACTORS.size())
        set(surface(material, index), value);
}

Document::Look Document::read() const {
    Look result;
    result.surfaces.reserve(model.materials.size());
    for (const auto& s : model.settings)
        result.settings.push_back(s.value);
    for (const auto& l : model.lights)
        result.lights.push_back({l.enabled, l.softness ? *l.softness : 0});
    for (const auto& m : model.materials) {
        auto& dst = result.surfaces.emplace_back();
        std::ranges::transform(channels(m.value), dst.begin(), [](const float* v) { return *v; });
    }
    return result;
}
void Document::invalidate() const {
    if (model.invalidate)
        model.invalidate();
}
void Document::apply(const Look& look) {
    for (size_t i = 0; i < model.settings.size(); ++i)
        model.settings[i].value = look.settings[i];
    for (size_t i = 0; i < model.lights.size(); ++i) {
        const auto& l = model.lights[i];
        l.enabled = look.lights[i].enabled;
        if (l.softness)
            *l.softness = look.lights[i].softness;
    }
    for (size_t i = 0; i < model.materials.size(); ++i) {
        const auto dst = channels(model.materials[i].value);
        for (size_t j = 0; j < dst.size(); ++j)
            *dst[j] = look.surfaces[i][j];
    }
    invalidate();
}

bool Document::modified(size_t index) const {
    return history[cursor].surfaces.at(index) != original.surfaces.at(index);
}
size_t Document::changedMaterials() const {
    size_t count = 0;
    for (size_t i = 0; i < original.surfaces.size(); ++i)
        count += modified(i);
    return count;
}
void Document::record() {
    auto next = read();
    if (history[cursor] == next)
        return;
    history.resize(cursor + 1);
    history.push_back(std::move(next));
    if (history.size() > MAX_UNDO + 1)
        history.pop_front();
    cursor = history.size() - 1;
}
void Document::end() {
    if (depth && !--depth && !comparing)
        record();
}
void Document::undo() {
    if (canUndo() && !depth)
        apply(history[--cursor]);
}
void Document::redo() {
    if (canRedo() && !depth)
        apply(history[++cursor]);
}
void Document::compare(bool showOriginal) {
    if (comparing == showOriginal || depth)
        return;
    comparing = showOriginal;
    apply(comparing ? original : history[cursor]);
}
void Document::reset() {
    if (!comparing && !depth) {
        apply(original);
        record();
    }
}
void Document::clear() {
    comparing = false;
    depth = 0;
    cursor = 0;
    history = {original};
    apply(original);
}
void Document::restore(size_t index) {
    auto& m = model.materials.at(index).value;
    edit([&] {
        const auto dst = channels(m);
        for (size_t j = 0; j < dst.size(); ++j)
            *dst[j] = original.surfaces[index][j];
        m.wireframe = false;
    });
}
std::string Document::describe() const {
    Json settings = Json::array(), lights = Json::array(), factors = Json::array();
    for (const auto& s : model.settings)
        settings.push_back(fieldInfo(s.field));
    for (const auto& l : model.lights)
        lights.push_back({{"id", l.id}, {"label", l.label}, {"softness", l.softness != nullptr}});
    for (const auto& field : FACTORS)
        factors.push_back(fieldInfo(field));
    return Json{{"project", model.project}, {"scene", model.scene}, {"settings", settings},
                {"lights", lights},         {"factors", factors},   {"softness", fieldInfo(SOFTNESS)}}
        .dump();
}

std::string Document::serialize() const {
    const auto look = read();
    Json settings = Json::object(), lights = Json::object(), materials = Json::object();
    for (const auto& s : model.settings)
        settings[s.field.id] = s.value;
    for (const auto& l : model.lights) {
        auto& entry = lights[l.id];
        entry["enabled"] = l.enabled;
        if (l.softness)
            entry["softness"] = *l.softness;
    }
    for (size_t i = 0; i < look.surfaces.size(); ++i) {
        const auto& m = look.surfaces[i];
        if (m == original.surfaces[i])
            continue;
        auto& entry = materials[model.materials[i].id];
        for (size_t k = 0; k < 5; ++k)
            entry[FACTORS[k].id] = m[k];
        entry["base"] = {m[5], m[6], m[7]};
    }
    return Json{{"format", FORMAT},
                {"project", model.project},
                {"scene", model.scene},
                {"settings", std::move(settings)},
                {"lights", std::move(lights)},
                {"materials", std::move(materials)}}
        .dump(2);
}

std::string Document::load(std::string_view json) {
    if (comparing || depth)
        return "Finish comparing or dragging before loading.";
    if (json.empty() || json.size() > MAX_BYTES || json.contains('\0'))
        return "Choose a non-empty JSON look up to 256 KiB.";
    try {
        std::vector<std::unordered_set<std::string>> keys;
        auto doc = Json::parse(json, [&](int level, Json::parse_event_t event, const Json& value) {
            require(level <= 5, "Unexpected nesting in look.");
            if (event == Json::parse_event_t::object_start)
                keys.emplace_back();
            if (event == Json::parse_event_t::key)
                require(keys.back().insert(value.get<std::string>()).second, "Duplicate field in look.");
            if (event == Json::parse_event_t::object_end)
                keys.pop_back();
            return true;
        });
        if (model.migrate && doc.at("format") != FORMAT)
            model.migrate(doc);
        require(doc.at("format") == FORMAT && doc.size() == 6, "Expected a render.look.v2 file.");
        require(doc.at("project") == model.project && doc.at("scene") == model.scene,
                "This look belongs to another project or scene.");
        auto next = original;
        const auto& settings = doc.at("settings");
        require(settings.is_object() && settings.size() == model.settings.size(),
                "Settings do not match this scene.");
        for (size_t i = 0; i < next.settings.size(); ++i) {
            const auto& f = model.settings[i].field;
            next.settings[i] = number(settings.at(f.id), f);
        }
        const auto& lights = doc.at("lights");
        require(lights.is_object() && lights.size() == model.lights.size(),
                "Lights do not match this scene.");
        for (size_t i = 0; i < next.lights.size(); ++i) {
            const auto& source = model.lights[i];
            const auto& l = lights.at(source.id);
            require(l.size() == (source.softness ? 2u : 1u), "Incorrect fields for this light.");
            next.lights[i].enabled = l.at("enabled").get<bool>();
            if (source.softness)
                next.lights[i].softness = number(l.at("softness"), SOFTNESS);
        }
        const auto& materials = doc.at("materials");
        require(materials.is_object(), "Expected materials keyed by ID.");
        const auto& list = model.materials;
        for (const auto& [id, values] : materials.items()) {
            const auto it = std::ranges::find(list, id, &Surface::id);
            require(it != list.end(), "Material missing. Check the scene version.");
            require(values.size() == 6, "Unexpected material fields.");
            auto& m = next.surfaces[static_cast<size_t>(it - list.begin())];
            for (size_t k = 0; k < 5; ++k)
                m[k] = number(values.at(FACTORS[k].id), FACTORS[k]);
            const auto& base = values.at("base");
            require(base.is_array() && base.size() == 3, "Expected three colour channels.");
            for (size_t k = 0; k < 3; ++k)
                m[k + 5] = number(base.at(k), FACTORS[k + 5]);
        }
        apply(next);
        record();
        return {};
    } catch (const std::invalid_argument& error) {
        return error.what();
    } catch (const Json::exception&) {
        return "Invalid look JSON. Check the file and try again.";
    }
}
} // namespace raysynapse::editor
