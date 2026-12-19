#include "../engine/animation/import.hpp"
#include "../engine/assets/pack.hpp"
#include "../engine/materials/environment.hpp"
#include "../engine/render/renderer.hpp"
#include "../engine/stage/stage.hpp"
#ifdef GOLDEN_MATERIAL_IO
#include "../engine/materials/io.hpp"
#endif

#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using namespace engine;

void check(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}

bool close(glm::vec3 a, glm::vec3 b, float eps = 1e-4f) {
    return glm::length(a - b) < eps;
}

std::vector<std::byte> readFile(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    check(in.good(), "Cannot open golden fixture");
    const std::string raw(std::istreambuf_iterator<char>(in), {});
    std::vector<std::byte> out(raw.size());
    std::memcpy(out.data(), raw.data(), raw.size());
    return out;
}

void verifyStudioGolden(const std::filesystem::path& path, const char* label) {
    assets::PackInfo info;
    const auto scene = assets::loadScene(path, {.validateSurface = true, .info = &info});
    check(info.magic == "SCENE001" && info.version == 1 && info.requiredFeatures == 0, label);
    check(scene.nodes.size() == 2 && scene.draws.size() == 2 && scene.materials.size() == 2 &&
              scene.textures.size() == 1,
          "Golden studio counts mismatch");
    const auto& image = scene.textures.front();
    check(image.width == 4 && image.height == 4 && image.levels == 1 &&
              image.format == render::Format::srgb8 && image.bytes.size() == 64 &&
              image.bytes[0] == 128 && image.bytes[4] == 255,
          "Golden studio texture mismatch");
    for (unsigned i = 0; i < 2; ++i) {
        const auto& draw = scene.draws[i];
        const auto& mat = scene.materials[draw.material];
        check(draw.indexCount == 6 && mat.albedo == 0 && mat.normal == -1 && mat.orm == -1 &&
                  mat.doubleSided && !mat.blend && mat.base[2 * i] == 1.f && mat.base.g < .05f,
              "Golden studio material mismatch");
        check(std::abs(scene.nodes[draw.node].world[3].x - (i == 0 ? -.65f : .65f)) < 1e-4f,
              "Golden studio transform mismatch");
    }
    render::Renderer<> renderer(scene);
    const auto& frame =
        renderer.prepare({.camera = {{0, 0, 3}, {0, 0, -1}, 1.f, 1.f, .1f, 20}, .width = 512, .height = 512});
    check(frame.opaque.size() == 2 && frame.transparent.empty(), "Golden studio render failed");

    // Stage::load must accept v1 SCENE001 golden packs transparently.
    stage::Stage world;
    const auto model = world.load(readFile(path), path.filename().string());
    check(world.loaded(model), "Stage rejected golden SCENE001 pack");
}

void verifyUastcGolden(const std::filesystem::path& path) {
    assets::PackInfo info;
    const auto scene = assets::loadScene(path, {.validateSurface = true, .info = &info});
    check(info.magic == "SCENE001" && info.version == 1, "Expected v1 UASTC golden pack");
    check(scene.nodes.size() == 1 && scene.nodes[0].name == "Quad" && scene.draws.size() == 1 &&
              scene.materials.size() == 1 && scene.materials[0].name == "Painted" &&
              scene.textures.size() == 2,
          "Golden UASTC counts mismatch");
    const auto& albedo = scene.textures[0];
    const auto& normal = scene.textures[1];
    check(albedo.name == "Albedo" && albedo.width == 4 && albedo.height == 4 && albedo.levels == 3 &&
              albedo.format == render::Format::uastcsrgb && albedo.bytes.size() == 48,
          "Golden UASTC albedo mismatch");
    check(normal.name == "Normal" && normal.width == 4 && normal.height == 4 && normal.levels == 3 &&
              normal.format == render::Format::uastc && normal.bytes.size() == 48,
          "Golden UASTC normal mismatch");
    stage::Stage world;
    const auto model = world.load(readFile(path), path.filename().string());
    check(world.loaded(model), "Stage rejected golden UASTC SCENE001 pack");
}

void verifyRibbonGolden(const std::filesystem::path& path, const char* label) {
    render::Scene scene;
    animation::RigPackInfo info;
    const auto actor = animation::appendActor(scene, path, {.info = &info});
    check(info.rig.magic == "SKIN0001" && info.rig.version == 1 && info.mesh.magic == "SCENE001" &&
              info.mesh.version == 1,
          label);
    check(actor.rig.bones.size() == 2 && actor.rig.bindings.size() == 2 && actor.rig.vertices.size() == 6 &&
              actor.rig.morphs.size() == 1 && actor.rig.morphs[0].name == "stretch" &&
              actor.rig.clips.size() == 1 && actor.rig.clips[0].name == "bend",
          "Golden ribbon rig structure mismatch");
    animation::Player player;
    check(player.bind(actor.rig) && player.play(actor.rig.clip("bend"), false) && player.seek(1.0) &&
              actor.skin(scene, player),
          "Golden ribbon playback failed");
    check(close(scene.draws[0].minimum, {-.27f, -.65f, .3f}) &&
              close(scene.draws[0].maximum, {1.11f, .77f, .3f}),
          "Golden ribbon posed bounds mismatch");

    // Stage::load must accept v1 SKIN0001 golden rigs transparently.
    stage::Stage world;
    const auto model = world.load(readFile(path), path.filename().string());
    check(world.loaded(model) && world.clip(model, "bend") == 0, "Stage rejected golden SKIN0001 rig");
}

void verifyLegacyEnvironmentV1() {
    // Construct exact v0.1.0-alpha.3 RSE1 16-byte header + valid 128x96 uniform half-float payload.
    constexpr uint32_t tile = 32, width = 4 * tile, height = 3 * tile;
    const materials::Environment expected{width, height, std::vector<uint16_t>(4 * width * height, 0x3c00)};
    materials::validateEnvironment(expected);
    std::vector<std::byte> rse1(16 + 2 * expected.rgba16f.size());
    auto word = [&](size_t o, uint32_t v) {
        for (uint32_t i = 0; i < 4; ++i)
            rse1[o + i] = std::byte((v >> (i * 8)) & 255u);
    };
    word(0, 0x31455352u); // "RSE1"
    word(4, width);
    word(8, height);
    for (size_t i = 0; i < expected.rgba16f.size(); ++i) {
        rse1[16 + 2 * i] = std::byte(expected.rgba16f[i] & 255u);
        rse1[17 + 2 * i] = std::byte(expected.rgba16f[i] >> 8);
    }
    word(12, materials::ibl::checksum(std::span(rse1).subspan(16)));
    materials::EnvironmentInfo info;
    const auto decoded = materials::decodeEnvironment(rse1, "alpha3.rse1", &info);
    check(info.magic == "RSE1" && info.version == 1 && decoded.width == width && decoded.height == height &&
              decoded.rgba16f == expected.rgba16f,
          "Golden RSE1 environment decode mismatch");
}

void verifyMaterialGolden(const std::filesystem::path& dir) {
    const auto libPath = dir / "alpha3-materials.json";
    const auto snapPath = dir / "alpha3-snapshot.json";
    const auto libRaw = readFile(libPath);
    const auto snapRaw = readFile(snapPath);
    check(!libRaw.empty() && !snapRaw.empty(), "Missing golden material JSON fixtures");
#ifdef GOLDEN_MATERIAL_IO
    const std::string libText(reinterpret_cast<const char*>(libRaw.data()), libRaw.size());
    const std::string snapText(reinterpret_cast<const char*>(snapRaw.data()), snapRaw.size());
    materials::MaterialDocInfo libInfo;
    const auto lib =
        materials::parseLibrary(libText, {"golden", "cards"}, "alpha3-materials.json", &libInfo);
    check(libInfo.format == "engine.materials.v1" && libInfo.version == 1, "Golden library version mismatch");
    const auto p0 = lib.resolve("Pigment0");
    check(std::abs(p0.coat - 0.3f) < 1e-5f && p0.albedo == "Ink" && p0.doubleSided,
          "Golden library resolved values mismatch");

    auto scene = assets::loadScene(dir / "alpha3-studio.pack");
    materials::Policy policy(scene);
    const std::array<std::string, 2> drawIds{"card/left", "card/right"};
    materials::MaterialDocInfo snapInfo;
    materials::restoreSnapshot(policy, snapText, {"golden", "cards"}, drawIds, "alpha3-snapshot.json",
                               &snapInfo);
    check(snapInfo.format == "engine.material-snapshot.v1" && snapInfo.version == 1 &&
              scene.materials.size() == 3 && std::abs(policy.read(2).coat - 0.75f) < 1e-5f &&
              policy.read(2).alpha == materials::Alpha::mask,
          "Golden snapshot restore mismatch");
#endif
}
} // namespace

int main(int argc, char** argv) try {
    check(argc == 2, "Usage: golden-assets-tests <tests/fixtures/golden>");
    const std::filesystem::path dir(argv[1]);
    verifyStudioGolden(dir / "alpha3-studio.pack", "v0.1.0-alpha.3 SCENE001");
    verifyStudioGolden(dir / "baseline-studio.pack", "stock-baseline SCENE001");
    verifyUastcGolden(dir / "baseline-uastc.pack");
    verifyRibbonGolden(dir / "alpha3-ribbon.rig", "v0.1.0-alpha.3 SKIN0001");
    verifyRibbonGolden(dir / "baseline-ribbon.rig", "stock-baseline SKIN0001");
    verifyLegacyEnvironmentV1();
    verifyMaterialGolden(dir);
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
