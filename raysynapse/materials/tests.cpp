#include "library.hpp"
#include "../render/bindings.hpp"
#include <iostream>
#ifdef MATERIAL_GLTF_TESTS
#include "../assets/pack.hpp"
#include <fstream>
#include <sstream>
#endif
#include <limits>
#include <stdexcept>
#ifdef MATERIAL_IO_TESTS
#include "io.hpp"
#include <nlohmann/json.hpp>
#endif
#ifdef MATERIAL_EDITOR_TESTS
#include "editor.hpp"
#endif

namespace {
using namespace raysynapse;
using namespace raysynapse::materials;
void require(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}
void rejects(auto operation) {
    try {
        operation();
    } catch (const std::invalid_argument&) {
        return;
    }
    throw std::runtime_error("Accepted invalid surface");
}
render::Scene studio() {
    render::Scene scene;
    using render::Format;
    scene.textures = {{"Paper", 1, 1, 1, Format::srgb8, {128, 64, 32, 255}},
                      {"Grain", 1, 1, 1, Format::rgba8, {128, 128, 255, 255}}};
    scene.materials.resize(2);
    scene.materials[0].name = "Cover";
    scene.materials[1].name = "Pages";
    scene.materials[0].albedo = 0;
    scene.nodes.resize(1);
    scene.indices = {0, 1, 2};
    scene.vertices.resize(3);
    scene.draws.resize(2, {0, 0, 0, 3, {-1, -1, -3}, {1, 1, -3}});
    return scene;
}

Library presets() {
    Library library;
    library.define("Cover", {.roughness = .3f, .coat = .65f, .normal = "Grain"}, "Paper");
    library.define(
        "Paper",
        {.base = glm::vec4(.8f, .9f, .7f, 1), .metallic = 0.f, .doubleSided = true, .albedo = "Paper"});
    library.define("Pages", {.doubleSided = false, .albedo = ""}, "Paper");
    return library;
}

// Lobes through a Policy, from Library::define and resolve so the portable build runs it:
// they reach Material::lobes, the brush stays stock, and an edit keeps glTF anisotropy with its
// direction map until a brush replaces it.
void lobePolicy() {
    // Applied to a slot: Material::lobes carries the fields. The brush stays stock.
    Library library;
    Patch cloth{.roughness = .05f};
    cloth.transmission = 1;
    cloth.sheenColour = glm::vec3(.8f, .2f, .2f);
    cloth.sheenRoughness = .5f;
    library.define("Velvet", cloth);
    auto scene = studio();
    Policy policy(scene);
    auto surface = library.resolve("Velvet");
    surface.anisotropy = .5f;
    surface.rotation = .25f;
    policy.apply(0, surface);
    const auto& l = scene.materials[0].lobes;
    require(l.transmission == 1 && l.sheenRoughness == .5f && l.anisotropy == 0 && policy.read(0) == surface,
            "Lobes reach the material");
    // A brushed surface without other lobes leaves Material::lobes inactive, so the stock
    // program draws it with and without gpu::Quality::lobes.
    Surface brushed{.roughness = .3f, .metallic = 1, .anisotropy = .8f, .rotation = .4f};
    policy.apply(0, brushed);
    require(!scene.materials[0].lobes.active() && policy.read(0) == brushed, "The brush is not a lobe");
    // Negative control: glTF anisotropy is a lobe.
    auto packed = studio();
    packed.materials[0].lobes.anisotropy = .7f;
    packed.materials[0].lobes.anisotropyRotation = 1;
    packed.materials[0].lobes.anisotropyMap = 0;
    require(packed.materials[0].lobes.active(), "glTF anisotropy is a lobe");
    // It is not the brush and survives an apply that leaves the brush at 0.
    Policy imported(packed);
    auto read = imported.read(0);
    require(read.anisotropy == 0, "glTF anisotropy reads as no brush");
    read.roughness = .25f;
    imported.apply(0, read);
    require(packed.materials[0].lobes.anisotropy == .7f && packed.materials[0].lobes.anisotropyRotation == 1 &&
                packed.materials[0].lobes.anisotropyMap == 0,
            "An edit keeps glTF anisotropy, its rotation and its direction map");
    // A brush replaces it.
    read.anisotropy = .4f;
    imported.apply(0, read);
    require(packed.materials[0].lobes.anisotropy == 0 && packed.materials[0].lobes.anisotropyRotation == 0 &&
                packed.materials[0].lobes.anisotropyMap == -1 && imported.read(0).anisotropy == .4f,
            "The brush replaces glTF anisotropy, its rotation and its direction map");

    // Hair keeps its strand direction, which the renderer stores in place of the brush.
    auto wig = studio();
    wig.materials[0].lobes = {.ior = 1.55f, .hair = .004f};
    raysynapse::render::DrawStyle strands{};
    strands.detail = {.75f, 0, 0, 0};
    Policy(wig).configure(0, wig.materials[0], strands);
    require(strands.detail.x == .75f && strands.detail.y == 0, "The brush of a library leaves hair alone");

    // A coat with its own roughness keeps the maps of an imported coat through an edit. Back at -1
    // it follows the base without them, and an undo brings them back.
    auto car = studio();
    car.materials[0].coat = 1;
    car.materials[0].lobes.coatRoughness = .1f;
    car.materials[0].lobes.coatNormalScale = .5f;
    car.materials[0].lobes.coatNormalMap = 0;
    Policy paint(car);
    auto finish = paint.read(0);
    require(finish.coat == 1 && finish.coatRoughness == .1f, "The coat's roughness reads back");
    finish.coatRoughness = .2f;
    paint.apply(0, finish);
    require(car.materials[0].lobes.coatRoughness == .2f && car.materials[0].lobes.coatNormalMap == 0 &&
                car.materials[0].lobes.coatNormalScale == .5f,
            "An edit keeps the coat's maps");
    finish.coatRoughness = -1;
    paint.apply(0, finish);
    require(car.materials[0].lobes == render::MaterialLobes{} && car.materials[0].coat == 1, "The coat follows the base");
    finish.roughness = .8f;
    paint.apply(0, finish);
    finish.coatRoughness = .1f;
    paint.apply(0, finish);
    require(car.materials[0].lobes.coatRoughness == .1f && car.materials[0].lobes.coatNormalMap == 0 &&
                car.materials[0].lobes.coatNormalScale == .5f,
            "An undo brings the coat's maps back");
    rejects([&] { (void)Patch{.coatRoughness = 1.1f}.apply(); });
    rejects([&] { (void)Patch{.coatRoughness = -.5f}.apply(); });

    // Skin keeps its map in the same way, and cannot be glass too.
    auto face = studio();
    face.materials[0].lobes.scatter = 1;
    face.materials[0].lobes.scatterMap = 0;
    Policy flesh(face);
    auto skin = flesh.read(0);
    require(skin.scatter == 1 && skin.scatterDistance == glm::vec3(.001f), "Skin reads back");
    skin.scatterDistance = {.0037f, .0014f, .0007f};
    skin.thickness = .004f;
    flesh.apply(0, skin);
    require(face.materials[0].lobes.scatterMap == 0 && face.materials[0].lobes.scatterDistance == skin.scatterDistance &&
                face.materials[0].lobes.thickness == .004f && flesh.read(0) == skin,
            "An edit keeps the skin's map");
    auto stone = skin;
    stone.scatter = 0;
    rejects([&] { flesh.apply(0, stone, false); });
    require(face.materials[0].lobes.scatterMap == 0 && flesh.read(0) == skin, "A host with fixed maps keeps the skin");
    require(flesh.apply(0, stone), "A map that goes away is reported");
    require(face.materials[0].lobes.scatterMap == -1, "A surface that does not scatter has no scatter map");
    require(flesh.apply(0, skin) && !flesh.apply(0, skin), "So is one that comes back");
    require(face.materials[0].lobes.scatterMap == 0, "An undo brings the skin's map back");
    skin.transmission = .5f;
    rejects([&] { flesh.apply(0, skin); });
    rejects([&] { (void)Patch{.scatter = 1.1f}.apply(); });
    rejects([&] { (void)Patch{.scatterDistance = glm::vec3(0)}.apply(); });
}

void author() {
    auto scene = studio();
    Policy policy(scene);
    auto library = presets();
    library.validateAll();
    const auto paper = library.resolve("Paper");
    const auto cover = library.resolve("Cover");
    const auto pages = library.resolve("Pages");
    require(cover.base == paper.base && cover.coat == .65f && cover.roughness == .3f && cover.doubleSided &&
                paper.normal.empty() && pages.albedo.empty() && !pages.doubleSided,
            "Patch inheritance");
    const auto cleared = Patch{.coat = 0.f, .doubleSided = false, .normal = ""}.apply(cover);
    require(cleared.coat == 0.f && !cleared.doubleSided && cleared.normal.empty() &&
                cleared.roughness == cover.roughness && cleared.albedo == cover.albedo,
            "Explicit zero, false and empty replace inherited values while omitted fields survive");
    require(glm::distance(linearFromSrgb({0, .5f, 1}), glm::vec3(0, .214041f, 1)) < .00001f,
            "sRGB conversion");
    require(policy.apply(0, cover) && !policy.apply(1, pages), "Rebind detection");
    const auto material = policy.instantiate(
        1, "Sleeve", {.anisotropy = .6f, .rotation = 1.5707963f, .alpha = Alpha::blend, .unlit = true});
    require(material == 2 && scene.draws[0].material == 0 && scene.draws[1].material == 2 &&
                policy.read(2).normal == "Grain" && !policy.read(0).unlit,
            "Independent instance");
    rejects([&] { (void)resolveSlots(policy, library); });
    Library extra;
    extra.define("Sleeve", Patch::complete(policy.read(2)));
    library.include(extra);
    const auto resolved = resolveSlots(policy, library);
    require(!policy.apply(resolved) && resolveSlots(policy, capture(policy)) == resolved,
            "Compose and capture libraries without a parser");
    extra.define("New", {});
    rejects([&] { library.include(extra); });
    require(!library.definitions().contains("New"), "Duplicate library IDs cannot partially import");
    const render::ViewInput input{
        .camera = {{0, 0, 0}, {0, 0, -1}, 1.f, 1.f, .1f, 100.f}, .width = 64, .height = 64};
    render::Renderer<> renderer(scene);
    const auto& frame = renderer.prepare(input, {}, policy);
    const auto& a = frame.instances[1];
    require(frame.transparent == std::vector<unsigned>{1} && frame.opaque == std::vector<unsigned>{0} &&
                glm::distance(a.detail, glm::vec4(0, .6f, .65f, 1)) < .00001f && a.surface.x == .3f &&
                a.surface.z == 1,
            "Per-instance shader ABI");
    require(!policy.apply(2, Patch{.alpha = Alpha::mask, .cutoff = 0.f}.apply(policy.read(2))) &&
                policy.read(2).alpha == Alpha::mask && policy.read(2).cutoff == 0,
            "Zero threshold must round trip");
    require(!policy.apply(2, Patch{.cutoff = .17f}.apply(policy.read(2))), "Live mask");
    require(renderer.prepare(input, {}, policy).instances[1].surface.w == .17f && frame.transparent.empty(),
            "Mask ordering");
    const auto history = policy.read(0);
    rejects([&] { policy.apply(0, Patch{.normal = "Paper"}.apply(cover)); });
    rejects([&] { policy.apply(0, Patch{.albedo = "Grain"}.apply(cover)); });
    rejects([&] { policy.apply(0, Patch{.orm = "Missing"}.apply(cover)); });
    rejects([&] { policy.apply(0, pages, false); });
    rejects([&] { policy.apply(std::array{pages, cover, Patch{.albedo = "Missing"}.apply(cover)}); });
    require(policy.read(0) == history, "Failed batch changed an earlier slot");
    (void)render::bindMaterials(scene);
    require(policy.textures().size() == 2 && scene.textures.size() > 2, "Hide upload fallbacks");
    rejects([&] { policy.apply(0, Patch{.orm = "white"}.apply(cover)); });
    require(!policy.apply(0, cover), "Bindings survive texture storage growth");
    scene.textures.push_back(scene.textures[0]);
    rejects([&] { Policy duplicate(scene); });
    rejects([&] { (void)Patch{.roughness = std::numeric_limits<float>::quiet_NaN()}.apply(); });
    rejects([&] { (void)Patch{.rotation = std::numeric_limits<float>::infinity()}.apply(); });
    rejects([&] { (void)Patch{.coat = 1.01f}.apply(); });
    rejects([&] { (void)Patch{.base = glm::vec4(-1)}.apply(); });
    rejects([&] { (void)Patch{.emissive = glm::vec3(-1)}.apply(); });
    rejects([&] { (void)library.resolve("missing"); });
    rejects([&] { library.define("Paper", {}); });
    library.define("A", {}, "B");
    library.define("B", {}, "A");
    rejects([&] { library.validateAll(); });
}
#ifdef MATERIAL_IO_TESTS
using Json = nlohmann::json;
void snapshot() {
    const Scope scope{"designer", "edition"};
    const std::array<std::string, 2> keys{"back/page", "front/page"};
    auto source = studio();
    Policy author(source);
    author.apply(resolveSlots(author, presets()));
    const auto old = author.instantiate(
        1, "Tissue", {.alpha = Alpha::mask, .cutoff = .25f, .doubleSided = false, .albedo = ""});
    const auto current = author.instantiate(
        1, "Leaf",
        {.roughness = .2f, .coat = .7f, .anisotropy = .65f, .rotation = 1.f, .alpha = Alpha::blend});
    const auto expected = author.read(current);
    author.apply(old, Patch{.cutoff = 0.f, .normal = ""}.apply(author.read(old)));
    require(author.read(current) == expected && author.read(0).normal == "Grain",
            "A parent edit escaped into a clone");
    const auto saved = serializeSnapshot(author, scope, keys);
    rejects([&] { (void)parseLibrary(saved, scope); });
    rejects([&] { (void)author.instantiate(1, "Leaf", {}); });
    rejects([&] { (void)author.instantiate(1, "Invalid", {.normal = "Paper"}); });
    require(serializeSnapshot(author, scope, keys) == saved, "A rejected instance entered the split list");
    auto large = studio();
    large.textures[0].name.assign(4096, 'z');
    for (int i = 0; i < 256; ++i)
        large.materials.push_back({.name = std::to_string(i), .albedo = 0});
    Policy oversized(large);
    rejects([&] { (void)serializeSnapshot(oversized, scope, keys); });
    require(oversized.read(0).albedo.size() == 4096, "Oversized export changed a valid image ID");

    auto target = studio();
    Policy restored(target);
    const auto pristine = serializeSnapshot(restored, scope, keys);
    auto reject = [&](std::string_view text, const auto& names) {
        rejects([&] { restoreSnapshot(restored, text, scope, names); });
        require(serializeSnapshot(restored, scope, keys) == pristine, "Rejected snapshot changed the scene");
    };
    reject(saved.substr(0, saved.size() / 2), keys);
    reject(serializeLibrary(capture(author), scope), keys);
    reject(std::string(MAX_BYTES + 1, ' '), keys);
    reject("{\"draws\":{}," + saved.substr(1), keys);
    reject(saved, std::array<std::string, 2>{"front/page", "front/page"});
    reject(saved, std::array<std::string, 2>{"back/page", "unknown"});
    reject(saved, std::array<std::string, 2>{"back/page", std::string(4097, 'x')});
    reject(saved, std::array<std::string, 1>{"back/page"});
    for (auto mutate : std::initializer_list<void (*)(Json&)>{
             [](Json& j) { j["format"] = "other"; }, [](Json& j) { j["project"] = "other"; },
             [](Json& j) { j["scene"] = "other"; }, [](Json& j) { j["unknown"] = false; },
             [](Json& j) { j["draws"]["back/page"] = "Pages"; },
             [](Json& j) { j["instances"] = Json::array(); }, [](Json& j) { j["instances"][1] = "unknown"; },
             [](Json& j) { j["instances"][1][0] = "unknown"; },
             [](Json& j) { j["instances"][1][1] = "Tissue"; },
             [](Json& j) { j["instances"][1][1] = "Pages"; }, [](Json& j) { j["instances"][1][1] = 4; },
             [](Json& j) { j["materials"]["Leaf"].erase("base"); },
             [](Json& j) { j["materials"]["Leaf"]["albedo"] = "Grain"; },
             [](Json& j) { j["materials"]["Leaf"]["normal"] = "Paper"; },
             [](Json& j) { j["materials"]["Leaf"]["orm"] = "missing"; },
             [](Json& j) { j["materials"]["Leaf"]["rotation"] = false; },
             [](Json& j) { j["materials"]["Leaf"]["metallic"] = 1.01; },
             [](Json& j) { j["materials"]["Leaf"]["extends"] = "Cover"; },
             [](Json& j) { j["materials"]["Forgotten"] = j["materials"]["Leaf"]; }}) {
        auto wrong = Json::parse(saved);
        mutate(wrong);
        reject(wrong.dump(), keys);
    }
    restoreSnapshot(restored, saved, scope, keys);
    require(target.draws[0].material == 0 && target.draws[1].material == current &&
                restored.read(old) == author.read(old) && restored.read(current) == expected,
            "Instance chain or inactive values lost");
    rejects([&] { restoreSnapshot(restored, saved, scope, keys); });
    render::Renderer<> renderer(target);
    const render::ViewInput view{{{0, 0, 0}, {0, 0, -1}, 1.f, 1.f, .1f, 100.f}, 64, 64};
    const auto& packet = renderer.prepare(view, {}, restored);
    require(packet.opaque == std::vector<unsigned>{0} && packet.transparent == std::vector<unsigned>{1} &&
                glm::distance(packet.instances[1].detail,
                              glm::vec4(.65f * std::cos(1.f), .65f * std::sin(1.f), .7f, 0)) < 1.e-6f,
            "Restart changed coverage or brush orientation");
    const auto maps = render::bindMaterials(target);
    for (int i = 0; i < 16; ++i) {
        const auto unbound = Patch{.doubleSided = true, .normal = ""}.apply(expected);
        rejects([&] { restored.apply(current, unbound, false); });
        require(restored.apply(current, unbound) && restored.read(0) == author.read(0) &&
                    restored.read(old) == author.read(old),
                "Rebind changed a second slot");
        (void)render::bindMaterials(target);
        require(restored.apply(current, expected) && render::bindMaterials(target) == maps &&
                    target.textures.size() == 3 && restored.textures().size() == 2,
                "Fallback storage grew");
    }
    require(serializeSnapshot(restored, scope, keys) == saved, "Repeated binding lost original values");
#ifdef MATERIAL_EDITOR_TESTS
    Editor editor(restored, scope.project, scope.scene, true);
    auto command = [&](Json j, bool failure = false) {
        const auto reply = Json::parse(editor.dispatch(j.dump()));
        require(reply.contains("error") == failure, "Unexpected editor response");
        return reply;
    };
    command({{"op", "attach"}});
    command({{"op", "select"}, {"slot", current}});
    command({{"op", "set"}, {"patch", {{"normal", ""}, {"doubleSided", true}}}});
    command({{"op", "set"}, {"patch", {{"normal", "Paper"}}}}, true);
    require(editor.consumeRebind() && !editor.consumeRebind(), "Rejected edit swallowed pending rebind");
    command({{"op", "undo"}});
    require(editor.consumeRebind() && serializeSnapshot(restored, scope, keys) == saved,
            "Failed edit broke immediate undo after restart");
    command({{"op", "load"}, {"text", saved}}, true);
    require(!editor.consumeRebind(), "Rejected import requested a rebuild");
    command({{"op", "redo"}});
    require(editor.consumeRebind() && restored.read(current).normal.empty(), "Failed import lost redo");
    command({{"op", "undo"}});
    command({{"op", "detach"}});
    require(serializeSnapshot(restored, scope, keys) == saved, "Replayed state changed after detach");
#endif
}

// Lobe fields: stock surfaces write none, lobes round-trip in v2, a v1 document with lobes is
// refused while the same document without them parses, apply reaches Material::lobes.
void lobeFields(const Scope& scope) {
    Library plain;
    plain.define("Paint", {.roughness = .4f});
    const auto v1 = serializeLibrary(plain, scope);
    require(!v1.contains("transmission") && !v1.contains("sheen"), "Stock library writes no lobe fields");
    Library glass;
    Patch window{.roughness = .05f};
    window.transmission = 1;
    window.ior = 1.45f;
    window.thickness = .02f;
    window.attenuationColour = glm::vec3(.6f, .8f, 1);
    window.attenuationDistance = .5f;
    glass.define("Window", window);
    Patch cloth;
    cloth.sheenColour = glm::vec3(.8f, .2f, .2f);
    cloth.sheenRoughness = .5f;
    cloth.coatRoughness = .1f;
    glass.define("Velvet", cloth, "Window");
    glass.define("Eye", Patch{.ior = 1.336f, .iris = .2f, .irisCentre = glm::vec2(.4f, .55f), .irisDepth = .7f,
                              .corneaShape = glm::vec3(.3f, .02f, .01f), .pupilPainted = .3f, .pupil = .5f, .limbus = .2f});
    glass.define("Fringe", Patch{.ior = 1.55f, .hair = .004f, .hairAcross = .2f, .hairTilt = .05f, .hairRotation = 1.5f});
    glass.define("Skin", Patch{.scatter = .9f, .scatterDistance = glm::vec3(.0037f, .0014f, .0007f)});
    Patch reset; // A child returns attenuation to infinite with 0 in JSON.
    reset.attenuationDistance = std::numeric_limits<float>::infinity();
    glass.define("Clear", reset, "Window");
    const auto v2 = serializeLibrary(glass, scope);
    require(v2.contains("engine.materials.v2"), "Lobes write v2");
    const auto decoded = parseLibrary(v2, scope);
    require(serializeLibrary(decoded, scope) == v2, "Lobe round trip");
    const auto velvet = decoded.resolve("Velvet");
    require(velvet.transmission == 1 && velvet.ior == 1.45f && velvet.attenuationDistance == .5f &&
                velvet.sheenColour == glm::vec3(.8f, .2f, .2f) && velvet.sheenRoughness == .5f &&
                velvet.coatRoughness == .1f && decoded.resolve("Window").coatRoughness == -1,
            "Lobe inheritance");
    const auto skin = decoded.resolve("Skin");
    require(skin.scatter == .9f && skin.scatterDistance == glm::vec3(.0037f, .0014f, .0007f) && velvet.scatter == 0,
            "Skin in a library");
    const auto eye = decoded.resolve("Eye");
    require(eye.ior == 1.336f && eye.iris == .2f && eye.irisCentre == glm::vec2(.4f, .55f) && eye.irisDepth == .7f &&
                eye.corneaShape == glm::vec3(.3f, .02f, .01f) && eye.pupilPainted == .3f && eye.pupil == .5f && eye.limbus == .2f &&
                skin.iris == 0 && lobes(eye).active(),
            "An eye in a library");
    const auto fringe = decoded.resolve("Fringe");
    require(fringe.hair == .004f && fringe.hairAcross == .2f && fringe.hairTilt == .05f && fringe.hairRotation == 1.5f && eye.hair == 0 && lobes(fringe).active(),
            "Hair in a library");
    rejects([] { (void)Patch{.scatter = .5f, .hair = .004f}.apply(); });
    rejects([] { (void)Patch{.thickness = 1.f, .iris = .2f}.apply(); });
    require(std::isinf(decoded.resolve("Clear").attenuationDistance), "Infinite attenuation");
    const auto asV1 = [](std::string text) {
        auto doc = Json::parse(text);
        doc["format"] = "engine.materials.v1";
        doc.erase("version");
        doc.erase("requiredFeatures");
        doc.erase("toolRevision");
        return doc.dump();
    };
    (void)parseLibrary(asV1(v1), scope); // The control: a v1 document without lobes parses.
    rejects([&] { (void)parseLibrary(asV1(v2), scope); });
    auto newer = v2;
    newer.replace(newer.find("engine.materials.v2"), 19, "engine.materials.v3");
    rejects([&] { (void)parseLibrary(newer, scope); });
    rejects([&] { (void)Patch{.ior = .5f}.apply(); });
    rejects([&] {
        Patch p;
        p.sheenColour = glm::vec3(2, 0, 0);
        (void)p.apply();
    });
}

void sidecar() {
    auto scene = studio();
    Policy policy(scene);
    const Scope scope{"designer", "paper"};
    const auto json = serializeLibrary(presets(), scope);
    const auto decoded = parseLibrary(json, scope);
    require(serializeLibrary(decoded, scope) == json && decoded.resolve("Pages").albedo.empty(),
            "Round trip");
    require(policy.apply(resolveSlots(policy, decoded)), "Bulk application");
    const auto file = serializeLibrary(capture(policy), scope);
    std::swap(scene.materials[0], scene.materials[1]);
    std::swap(scene.textures[0], scene.textures[1]);
    Policy after(scene);
    after.apply(resolveSlots(after, parseLibrary(file, scope)));
    require(after.read(1) == decoded.resolve("Cover") && scene.materials[1].normal == 0 &&
                scene.materials[1].albedo == 1,
            "Stable names across order changes");
    rejects([&] { (void)parseLibrary(json, {"other", "paper"}); });
    rejects([&] { (void)parseLibrary("{" + std::string("\"format\":0,") + json.substr(1), scope); });
    rejects([&] { (void)parseLibrary(std::string(MAX_BYTES + 1, ' '), scope); });
    for (const auto& malformed :
         {Json{{"base", {1, 2, 3}}}, Json{{"coat", false}}, Json{{"mystery", true}}, Json{{"alpha", "bad"}},
          Json{{"roughness", 2}}, Json{{"extends", ""}}, Json{{"extends", "Cover"}}}) {
        auto bad = Json::parse(json);
        bad["materials"]["Cover"] = malformed;
        rejects([&] { (void)parseLibrary(bad.dump(), scope); });
    }
    lobeFields(scope);

    // Self-identification metadata, legacy v1 compatibility, additive extensions, and version/feature errors.
    MaterialDocInfo v2Info;
    (void)parseLibrary(json, scope, "look.materials.json", &v2Info);
    require(v2Info.format == "engine.materials.v2" && v2Info.version == 2 &&
                v2Info.requiredFeatures.empty() && v2Info.toolRevision == kMaterialToolRevision,
            "Unexpected v2 material library metadata");

    // Legacy v1 document still parses cleanly.
    auto v1Doc = Json::parse(json);
    v1Doc["format"] = "engine.materials.v1";
    v1Doc.erase("version");
    v1Doc.erase("requiredFeatures");
    v1Doc.erase("toolRevision");
    MaterialDocInfo v1Info;
    const auto v1Parsed = parseLibrary(v1Doc.dump(), scope, "legacy.materials.json", &v1Info);
    require(v1Info.version == 1 && v1Parsed.resolve("Cover") == decoded.resolve("Cover"),
            "Legacy v1 material library compatibility failed");

    // Additive optional material extensions are skipped cleanly by v2 reader.
    auto withOptExt = Json::parse(json);
    withOptExt["materials"]["Cover"]["extensions"] = {
        {"KHR_materials_sheen", {{"sheenRoughnessFactor", 0.4}}},
    };
    const auto optParsed = parseLibrary(withOptExt.dump(), scope, "sheen.materials.json");
    require(optParsed.resolve("Cover") == decoded.resolve("Cover"),
            "Optional additive material extensions broke v2 reader");

    // Non-canonical version numbers (v01, v0) are rejected, and errors in damaged JSON name the file.
    auto nonCanon = Json::parse(json);
    nonCanon["format"] = "engine.materials.v01";
    nonCanon.erase("version");
    nonCanon.erase("requiredFeatures");
    nonCanon.erase("toolRevision");
    rejects([&] { (void)parseLibrary(nonCanon.dump(), scope, "padded.materials.json"); });
    nonCanon["format"] = "engine.materials.v0";
    rejects([&] { (void)parseLibrary(nonCanon.dump(), scope, "zero.materials.json"); });
    {
        bool namedDamage = false;
        try {
            (void)parseLibrary("{not json", scope, "damaged.materials.json");
        } catch (const std::invalid_argument& e) {
            namedDamage = std::string_view(e.what()).find("damaged.materials.json: ") == 0;
        }
        require(namedDamage, "Damaged material JSON must name sourceName");
    }

    // Newer v3 format and unknown requiredFeatures must fail naming file, version, reader version and rebuild hint.
    auto expectNamedError = [&](const std::string& input, std::string_view file,
                                std::initializer_list<std::string_view> needles) {
        try {
            (void)parseLibrary(input, scope, file);
        } catch (const std::invalid_argument& e) {
            const std::string_view msg(e.what());
            for (const auto needle : needles)
                require(msg.find(needle) != std::string_view::npos, "Missing diagnostic token in material error");
            return;
        }
        throw std::runtime_error("Accepted incompatible material sidecar");
    };
    auto v3Doc = Json::parse(json);
    v3Doc["format"] = "engine.materials.v3";
    v3Doc["version"] = 3;
    expectNamedError(v3Doc.dump(), "future.materials.json",
                     {"future.materials.json", "v3", "v1..v2", "from-gltf.mjs"});

    auto reqFeat = Json::parse(json);
    reqFeat["requiredFeatures"] = Json::array({"transmission"});
    expectNamedError(reqFeat.dump(), "glass.materials.json",
                     {"glass.materials.json", "v2", "transmission", "v1..v2", "from-gltf.mjs"});

    // Fuzz truncations and random byte mutations without crash.
    for (size_t cut = 0; cut < json.size(); cut += std::max<size_t>(1, json.size() / 64))
        rejects([&] { (void)parseLibrary(std::string_view(json).substr(0, cut), scope); });
    uint64_t rng = 0x4d41545349444543ULL;
    auto next = [&]() {
        rng ^= rng << 13;
        rng ^= rng >> 7;
        rng ^= rng << 17;
        return rng;
    };
    for (int trial = 0; trial < 300; ++trial) {
        auto mutated = json;
        mutated[static_cast<size_t>(next() % mutated.size())] ^= static_cast<char>(1u << (next() % 8));
        try {
            (void)parseLibrary(mutated, scope);
        } catch (const std::invalid_argument&) {
        }
    }
}
#endif
#ifdef MATERIAL_EDITOR_TESTS
void editor() {
    auto scene = studio();
    Policy policy(scene);
    Editor edits(policy, "designer", "paper", true);
    auto send = [&](Json command) {
        const auto result = Json::parse(edits.dispatch(command.dump()));
        if (result.contains("error"))
            throw std::runtime_error(result.at("error").get<std::string>());
        return result;
    };
    auto action = [&](const char* op) { return send({{"op", op}}); };
    require(!edits.active() && action("attach").at("fields").size() >= 16 && edits.active(), "Attach");
    action("begin");
    send({{"op", "set"}, {"patch", {{"roughness", .5}}}});
    send({{"op", "set"}, {"patch", {{"roughness", .25}}}});
    action("end");
    require(!edits.consumeRebind() && policy.read(0).roughness == .25f, "Drag");
    require(!action("undo").at("undo").get<bool>() && policy.read(0).roughness == 1, "Grouped undo");
    action("redo");
    send({{"op", "set"}, {"patch", {{"normal", "Grain"}, {"unlit", true}}}});
    require(edits.consumeRebind() && !edits.consumeRebind() && policy.read(0).normal == "Grain",
            "Rebind once");
    const auto saved = action("export").at("text");
    action("compare");
    require(policy.read(0).normal.empty() &&
                Json::parse(edits.dispatch(R"({"op":"reset"})")).contains("error"),
            "Comparison lock");
    action("compare");
    require(policy.read(0).unlit && policy.read(0).roughness == .25f, "Return from comparison");
    action("reset");
    send({{"op", "load"}, {"text", saved}});
    require(policy.read(0).unlit, "Import");
    require(Json::parse(edits.dispatch(R"({"op":"load","text":"{}"})")).contains("error") &&
                policy.read(0).unlit,
            "Bad import is atomic");
    auto mismatched = Json::parse(saved.get<std::string>());
    mismatched["materials"]["Cover"]["coat"] = .9f;
    mismatched["materials"]["Pages"]["normal"] = "Paper";
    const auto failed = edits.dispatch(Json{{"op", "load"}, {"text", mismatched.dump()}}.dump());
    require(Json::parse(failed).contains("error") && policy.read(0).coat == 0 &&
                policy.read(1).normal.empty(),
            "Reject an incompatible map before updating any slot");
    action("undo");
    require(!policy.read(0).unlit, "Import history");
    send({{"op", "select"}, {"slot", 1}});
    send({{"op", "set"}, {"patch", {{"doubleSided", true}, {"roughness", .8f}}}});
    require(edits.consumeRebind() && !edits.consumeRebind(), "Sidedness rebind");
    action("compare");
    require(!policy.read(1).doubleSided && policy.read(1).roughness == 1, "Compare all slots");
    action("detach");
    require(policy.read(1).doubleSided && policy.read(1).roughness == .8f, "Detach ends comparison");
    require(!edits.active(), "Detach");
    Editor locked(policy, "designer", "paper");
    require(Json::parse(locked.dispatch(R"({"op":"set","patch":{"normal":"Grain"}})")).contains("error"),
            "Reject immutable binding");
    const auto schema = Json::parse(locked.dispatch(R"({"op":"attach"})"));
    size_t disabled = 0;
    for (const auto& descriptor : schema.at("fields"))
        if (descriptor.value("locked", false))
            ++disabled;
    require(disabled == 4 && !locked.consumeRebind(), "Locked map and sidedness descriptors");
    for (int i = 0; i < 80; ++i)
        send({{"op", "set"}, {"patch", {{"roughness", i / 100.f}}}});
    for (int i = 0; i < 64; ++i)
        action("undo");
    require(!action("state").at("undo").get<bool>() && policy.read(1).roughness == .15f,
            "History is bounded");
    send({{"op", "set"}, {"patch", {{"roughness", .4f}}}});
    require(!action("state").at("redo").get<bool>(), "Editing drops redo");
}
#endif
#ifdef MATERIAL_GLTF_TESTS
void verifyImport(const char* pack, const char* json) {
    auto scene = assets::loadScene(pack);
    Policy policy(scene);
    std::ifstream input(json);
    std::ostringstream contents;
    contents << input.rdbuf();
    const auto library = parseLibrary(contents.str(), {"designer", "paper"});
    require(!policy.apply(resolveSlots(policy, library)), "Imported maps must already match the pack");
    policy.checkBindings();
    const auto cover = policy.read(0);
    require(cover == library.resolve("Cover") && cover.coat == .5f && cover.anisotropy == .25f &&
                cover.rotation == .75f && cover.alpha == Alpha::mask && cover.cutoff == 0 &&
                cover.orm == "Weave" && cover.normal == "Grain" && cover.emissive.r == 2 &&
                policy.read(1).unlit,
            "glTF material import");

    // The second GLB shares a mesh through two transformed nodes and shares
    // an image across colour and data samplers. Resolve the actual named maps.
    const auto dir = std::filesystem::path(pack).parent_path();
    auto nested = assets::loadScene(dir / "layered.pack", {.validateSurface = true});
    require(nested.nodes.size() == 4 && nested.draws.size() == 3 && nested.vertices.size() == 6 &&
                nested.nodes[3].parent == 1 && nested.nodes[3].world[3] == glm::vec4(1, 2, 0, 1) &&
                nested.draws[1].firstIndex == nested.draws[2].firstIndex,
            "Lost nested shared mesh");
    Policy target(nested);
    std::ifstream sidecar(dir / "layered.json");
    std::ostringstream text;
    text << sidecar.rdbuf();
    const Scope scope{"designer", "paper"};
    const auto imported = resolveSlots(target, parseLibrary(text.str(), scope));
    require(!target.apply(imported, false) && target.read(0).normal == "Grain~2" &&
                target.read(0).albedo == "Grain" && target.read(0).orm == "Weave" &&
                target.read(0).roughness == 1 && target.read(0).coat == .5f && target.read(1).unlit,
            "Filtered material import changed bindings");
    target.checkBindings();
    const auto clone = target.instantiate(2, "Leaf", {.roughness = .4f, .coat = .7f});
    require(clone == 2 && nested.draws[1].material == 1 && nested.draws[2].material == 2 &&
                target.read(1) == imported.at(1) && target.read(2).roughness == .4f,
            "Editing one nested instance changed a shared mesh");
    const auto saved = serializeLibrary(capture(target), scope);
    auto edits = resolveSlots(target, parseLibrary(saved, scope));
    require(!target.apply(edits, false), "Edited material rebind");
    edits[0].coat = .8f;
    edits[2].normal = "Grain";
    rejects([&] { (void)target.apply(edits); });
    require(serializeLibrary(capture(target), scope) == saved, "A rejected edit changed valid bindings");
#ifdef MATERIAL_EDITOR_TESTS
    Editor editor(target, "designer", "paper", true);
    auto send = [&](const Json& command) {
        const auto result = Json::parse(editor.dispatch(command.dump()));
        require(!result.contains("error"), "Filtered editor operation");
        return result;
    };
    send({{"op", "attach"}});
    send({{"op", "set"}, {"patch", {{"metallic", .3f}, {"coat", .25f}}}});
    const auto changed = send({{"op", "export"}}).at("text");
    send({{"op", "undo"}});
    require(target.read(0) == imported.front(), "Filtered editor undo");
    send({{"op", "redo"}});
    require(target.read(0).metallic == .3f && target.read(0).coat == .25f, "Filtered editor redo");
    send({{"op", "reset"}});
    send({{"op", "load"}, {"text", changed}});
    require(send({{"op", "export"}}).at("text") == changed && !editor.consumeRebind(),
            "Filtered editor save and reload");
#endif
}
#endif
} // namespace

int main([[maybe_unused]] int argc, [[maybe_unused]] char** argv) try {
    if (argc == 2 && std::string_view(argv[1]) == "--io-only") {
#ifdef MATERIAL_IO_TESTS
        sidecar();
        snapshot();
        return 0;
#else
        throw std::runtime_error("raysynapse-material-tests built without MATERIAL_IO_TESTS");
#endif
    }
#ifdef MATERIAL_GLTF_TESTS
    if (argc == 3) {
        verifyImport(argv[1], argv[2]);
        return 0;
    }
#endif
    author();
    lobePolicy();
#ifdef MATERIAL_IO_TESTS
    sidecar();
    snapshot();
#endif
#ifdef MATERIAL_EDITOR_TESTS
    editor();
#endif
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
