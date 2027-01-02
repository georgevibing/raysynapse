#include "editor.hpp"
#include "json.hpp"
#include <algorithm>
#include <stdexcept>
#include <utility>
#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
#endif

namespace raysynapse::materials {
using detail::Json;
namespace {
constexpr size_t MAX_UNDO = 64;
#ifdef __EMSCRIPTEN__
Editor* attached = nullptr;
std::string input;
#endif

Json fields(const Policy& policy, bool allowRebind) {
    auto result = Json::array();
    auto add = [&](const char* group, const char* id, const char* label, float min = 0, float max = 1,
                   float step = .01f, int component = -1) {
        result.push_back({{"group", group},
                          {"id", id},
                          {"label", label},
                          {"type", "number"},
                          {"component", component},
                          {"min", min},
                          {"max", max},
                          {"step", step}});
    };
    add("Base colour", "base", "Red", 0, 1, .001f, 0);
    add("Base colour", "base", "Green", 0, 1, .001f, 1);
    add("Base colour", "base", "Blue", 0, 1, .001f, 2);
    add("Base colour", "base", "Opacity", 0, 1, .01f, 3);
    add("Finish", "roughness", "Roughness");
    add("Finish", "metallic", "Metallic");
    add("Finish", "coat", "Clear coat");
    add("Finish", "coatRoughness", "Clear coat roughness (-1 as the base)", -1, 1);
    add("Finish", "anisotropy", "Anisotropy");
    add("Finish", "rotation", "Brush angle (rad)", -3.141593f, 3.141593f, .001f);
    add("Finish", "normalScale", "Normal strength", 0, 8);
    // Fields of render::MaterialLobes, drawn with gpu::Quality::lobes. The anisotropy above does not need it.
    add("Glass, cloth and tint", "transmission", "Transmission");
    add("Glass, cloth and tint", "ior", "Index of refraction", 1, 5);
    add("Glass, cloth and tint", "thickness", "Thickness (mesh units, 0 thin)", 0, 1000);
    add("Glass, cloth and tint", "attenuationColour", "Red after distance", 0, 1, .001f, 0);
    add("Glass, cloth and tint", "attenuationColour", "Green after distance", 0, 1, .001f, 1);
    add("Glass, cloth and tint", "attenuationColour", "Blue after distance", 0, 1, .001f, 2);
    add("Glass, cloth and tint", "attenuationDistance", "Attenuation distance (m, 0 none)", 0, 1000);
    add("Glass, cloth and tint", "sheenColour", "Sheen red", 0, 1, .001f, 0);
    add("Glass, cloth and tint", "sheenColour", "Sheen green", 0, 1, .001f, 1);
    add("Glass, cloth and tint", "sheenColour", "Sheen blue", 0, 1, .001f, 2);
    add("Glass, cloth and tint", "sheenRoughness", "Sheen roughness");
    add("Glass, cloth and tint", "specular", "Specular strength");
    add("Glass, cloth and tint", "specularColour", "Specular red", 0, 1, .001f, 0);
    add("Glass, cloth and tint", "specularColour", "Specular green", 0, 1, .001f, 1);
    add("Glass, cloth and tint", "specularColour", "Specular blue", 0, 1, .001f, 2);
    // `thickness` above adds transmission from behind.
    add("Skin and wax", "scatter", "Light below the surface");
    add("Skin and wax", "scatterDistance", "Red spreads (m)", .000001f, .05f, .0001f, 0);
    add("Skin and wax", "scatterDistance", "Green spreads (m)", .000001f, .05f, .0001f, 1);
    add("Skin and wax", "scatterDistance", "Blue spreads (m)", .000001f, .05f, .0001f, 2);
    // Set `ior` to 1.336 for an eye.
    add("Eye", "iris", "Radius of the iris in the texture (0 none)", 0, .5f);
    add("Eye", "irisCentre", "Its centre across", 0, 1, .001f, 0);
    add("Eye", "irisCentre", "Its centre down", 0, 1, .001f, 1);
    add("Eye", "irisDepth", "Depth of the iris (radii)", .01f, 2, .01f);
    add("Eye", "corneaShape", "Cornea falls with r2", 0, 1, .001f, 0);
    add("Eye", "corneaShape", "Cornea falls with r4", -1, 1, .001f, 1);
    add("Eye", "corneaShape", "Cornea falls with r6", -1, 1, .001f, 2);
    add("Eye", "pupilPainted", "Pupil in the texture (radii)", .01f, .99f, .01f);
    add("Eye", "pupil", "Pupil (radii, 0 as painted)", 0, .99f, .01f);
    add("Eye", "limbus", "Soft edge of the iris (radii)", 0, .5f, .01f);
    // Set `ior` to 1.55 for hair.
    add("Hair", "hair", "Light falls to a third in (m, 0 none)", 0, 1, .0001f);
    add("Hair", "hairAcross", "Roughness across the strands", 0, 1, .01f);
    add("Hair", "hairTilt", "Tilt of the scales (rad)", -.2f, .2f, .001f);
    add("Hair", "hairRotation", "Turn the strands (rad)", -3.1416f, 3.1416f, .01f);
    add("Emission", "emissive", "Red emission", 0, 65504, .01f, 0);
    add("Emission", "emissive", "Green emission", 0, 65504, .01f, 1);
    add("Emission", "emissive", "Blue emission", 0, 65504, .01f, 2);
    result.push_back({{"group", "Coverage"},
                      {"id", "alpha"},
                      {"label", "Alpha mode"},
                      {"type", "choice"},
                      {"options", {"opaque", "mask", "blend"}}});
    add("Coverage", "cutoff", "Alpha cutoff");
    result.push_back({{"group", "Coverage"},
                      {"id", "doubleSided"},
                      {"label", "Two-sided"},
                      {"type", "toggle"},
                      {"locked", !allowRebind}});
    result.push_back({{"group", "Coverage"}, {"id", "unlit"}, {"label", "Unlit"}, {"type", "toggle"}});
    auto map = [&](const char* id, const char* label, bool colour) {
        Json choices = Json::array({""});
        for (const auto& texture : policy.textures())
            if (accepts(texture.format, colour))
                choices.push_back(texture.name);
        result.push_back({{"group", "Texture maps"},
                          {"id", id},
                          {"label", label},
                          {"type", "choice"},
                          {"options", std::move(choices)},
                          {"locked", !allowRebind}});
    };
    map("albedo", "Base colour (sRGB)", true);
    map("normal", "Normal", false);
    map("orm", "Occlusion / roughness / metal", false);
    return result;
}
} // namespace

Editor::Editor(Policy& p, std::string project, std::string scene, bool permitRebind)
    : policy(p), scope{std::move(project), std::move(scene)}, allowRebind(permitRebind),
      original(snapshot()) {
    // Ensure every slot is addressable and exportable without touching the live scene.
    policy.checkBindings();
    (void)serializeLibrary(capture(policy), scope);
}

Editor::~Editor() {
#ifdef __EMSCRIPTEN__
    if (attached == this)
        attached = nullptr;
#endif
}

bool Editor::consumeRebind() {
    return std::exchange(rebind, false);
}

std::vector<Surface> Editor::snapshot() const {
    std::vector<Surface> list;
    list.reserve(policy.scene().materials.size());
    for (size_t i = 0; i < policy.scene().materials.size(); ++i)
        list.push_back(policy.read(i));
    return list;
}
void Editor::apply(std::span<const Surface> values) {
    rebind |= policy.apply(values, allowRebind);
}

void Editor::record(Entry entry) {
    if (entry.empty())
        return;
    history.resize(cursor);
    history.push_back(std::move(entry));
    if (history.size() > MAX_UNDO)
        history.pop_front();
    cursor = history.size();
}

void Editor::replace(const Surface& value) {
    const auto old = policy.read(selected);
    if (old == value)
        return;
    rebind |= policy.apply(selected, value, allowRebind);
    if (!drag)
        record({{selected, old, value}});
}

void Editor::finish() {
    if (drag) {
        auto after = policy.read(selected);
        if (after != *drag)
            record({{selected, *drag, std::move(after)}});
        drag.reset();
    }
}

void Editor::move(bool redo) {
    if ((redo && cursor == history.size()) || (!redo && !cursor))
        return;
    const auto& changes = history.at(redo ? cursor : cursor - 1);
    auto next = snapshot();
    for (const auto& change : changes)
        next[change.slot] = redo ? change.after : change.before;
    apply(next);
    if (redo)
        ++cursor;
    else
        --cursor;
}

std::string Editor::dispatch(std::string_view command) try {
    const auto request = detail::parse(command, 2 * MAX_BYTES + 1024);
    const auto op = request.at("op").get<std::string>();
    Json result;
    if (op != "set")
        finish();
    if (op == "attach") {
        result["slots"] = Json::array();
        for (const auto& material : policy.scene().materials)
            result["slots"].push_back(material.name);
        result["fields"] = fields(policy, allowRebind);
        result["scope"] = scope.project + "." + scope.scene;
        result["maxBytes"] = MAX_BYTES;
        mounted = true;
    } else if (op == "detach") {
        if (preview) {
            apply(*preview);
            preview.reset();
        }
        mounted = false;
    } else if (op == "compare") {
        if (preview) {
            apply(*preview);
            preview.reset();
        } else {
            auto current = snapshot();
            apply(original);
            preview.emplace(std::move(current));
        }
    } else if (op == "select") {
        const auto& slot = request.at("slot");
        if (!slot.is_number_unsigned() || slot.get<std::uint64_t>() >= original.size())
            throw std::invalid_argument("Unknown material slot");
        selected = slot.get<size_t>();
    } else if (op != "end" && op != "state") {
        if (preview)
            throw std::invalid_argument("Finish comparing before editing");
        if (op == "begin")
            drag = policy.read(selected);
        else if (op == "undo" || op == "redo")
            move(op == "redo");
        else if (op == "set")
            replace(detail::patch(request.at("patch")).apply(policy.read(selected)));
        else if (op == "restore")
            replace(original.at(selected));
        else if (op == "export")
            result["text"] = serializeLibrary(capture(policy), scope);
        else if (op == "reset" || op == "load") {
            const auto next =
                op == "reset"
                    ? original
                    : resolveSlots(policy, parseLibrary(request.at("text").get<std::string>(), scope));
            Entry changes;
            for (size_t i = 0; i < next.size(); ++i) {
                auto old = policy.read(i);
                if (old != next[i])
                    changes.push_back({i, std::move(old), next[i]});
            }
            apply(next);
            record(std::move(changes));
        } else
            throw std::invalid_argument("Unknown material action");
    }
    const auto current = policy.read(selected);
    result["slot"] = selected;
    result["values"] = detail::values(current);
    result["edited"] = current != original.at(selected);
    result["compare"] = preview.has_value();
    result["undo"] = cursor && !preview;
    result["redo"] = cursor < history.size() && !preview;
    return result.dump();
} catch (const Json::exception&) {
    return R"({"error":"Invalid material command or field type"})";
} catch (const std::exception& e) {
    return Json{{"error", e.what()}}.dump();
}

#ifdef __EMSCRIPTEN__
void attachEditor(Editor* editor) {
    attached = editor;
}
// Imports can exceed the Wasm stack. Let JS write UTF-8 directly to a bounded heap buffer.
extern "C" EMSCRIPTEN_KEEPALIVE char* materialInput(size_t size) {
    if (!attached || size == 0 || size > 2 * MAX_BYTES + 1024)
        return nullptr;
    input.resize(size);
    return input.data();
}
extern "C" EMSCRIPTEN_KEEPALIVE const char* materialAction() {
    static std::string response;
    if (!attached || input.empty())
        return R"({"error":"No material editor is active"})";
    response = attached->dispatch(input);
    input.clear();
    return response.c_str();
}
#endif
} // namespace raysynapse::materials
