// Level files and levels on a stage, on the CPU. Pass one valid scene pack.
//   raysynapse-level-tests <studio.pack>            the contracts below
//   raysynapse-level-tests --dump <file.level>      print what a level holds, for the import tests
#include "level.hpp"

#include <array>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <random>
#include <sstream>

namespace {
using namespace raysynapse;
using stage::LevelLight;

void check(bool ok, const std::string& message) {
    if (!ok)
        throw std::runtime_error(message);
}

std::vector<std::byte> readFile(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary | std::ios::ate);
    check(input.good(), "Cannot open " + path.string());
    std::vector<std::byte> bytes(static_cast<std::size_t>(input.tellg()));
    input.seekg(0);
    input.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    return bytes;
}

// A minimal writer with the layout of raysynapse/animation/level.mjs, for synthetic fixtures.
struct Bytes {
    std::vector<std::byte> out;
    template <class T> Bytes& put(T value) {
        const auto at = out.size();
        out.resize(at + sizeof(T));
        std::memcpy(out.data() + at, &value, sizeof(T));
        return *this;
    }
    Bytes& text(std::string_view s) {
        put(std::uint32_t(s.size()));
        for (const char c : s)
            out.push_back(std::byte(c));
        return *this;
    }
    Bytes& raw(std::span<const std::byte> b) {
        out.insert(out.end(), b.begin(), b.end());
        return *this;
    }
    Bytes& matrix(const glm::mat4& m) {
        for (int c = 0; c < 4; ++c)
            for (int r = 0; r < 4; ++r)
                put(m[c][r]);
        return *this;
    }
};

struct Spec {
    std::string magic = "LEVEL001";
    std::uint32_t version = 1, features = 0, flags = 0;
    int placements = 3;
    bool mirrored = true;
    float inner = .3f, outer = .5f;
    int parentOfFirst = -1;
    std::uint32_t chunkFlags = 0;
    bool chunk = false, trailing = false;
};

glm::mat4 at(float x, float y = 0, float z = 0) {
    return glm::translate(glm::mat4(1), glm::vec3(x, y, z));
}

// A level with one model placed `placements` times under a parent, a sun, a point, a spot and
// a camera, and properties of every kind.
std::vector<std::byte> level(std::span<const std::byte> pack, const Spec& spec = {}) {
    Bytes b;
    for (const char c : spec.magic)
        b.out.push_back(std::byte(c));
    b.put(spec.version).put(spec.features).put(spec.flags).text("raysynapse test").text("Yard");
    b.put(std::uint32_t(1)).text("Box").put(std::uint32_t(pack.size())).raw(pack);
    b.put(std::uint32_t(3));
    b.text("Sun").put(std::uint32_t(0)).put(1.f).put(.9f).put(.8f).put(3.f).put(0.f).put(0.f).put(0.f);
    b.text("Lamp").put(std::uint32_t(1)).put(1.f).put(.5f).put(.25f).put(40.f).put(12.f).put(0.f).put(0.f);
    b.text("Spot").put(std::uint32_t(2)).put(1.f).put(1.f).put(1.f).put(800.f).put(0.f).put(spec.inner).put(spec.outer);
    b.put(std::uint32_t(1)).text("Gate").put(std::uint32_t(0)).put(.8f).put(0.f).put(.1f).put(50.f).put(0.f).put(0.f);
    const auto parent = at(10, 0, 0) * glm::scale(glm::mat4(1), glm::vec3(2, 1, 1));
    const auto sunTurn = glm::rotate(glm::mat4(1), -1.f, glm::vec3(1, 0, 0));
    const auto down = at(0, 4, 0) * glm::rotate(glm::mat4(1), -glm::half_pi<float>(), glm::vec3(1, 0, 0));
    b.put(std::uint32_t(5 + spec.placements));
    const auto node = [&](std::string_view name, int parentIndex, const glm::mat4& local, const glm::mat4& world, int model,
                          int light, int camera) {
        b.text(name).put(std::int32_t(parentIndex)).matrix(local).matrix(world).put(std::int32_t(model));
        b.put(std::int32_t(light)).put(std::int32_t(camera));
    };
    node("Group", spec.parentOfFirst, parent, parent, -1, -1, -1);
    b.put(std::uint32_t(0));
    node("Sun", -1, sunTurn, sunTurn, -1, 0, -1);
    b.put(std::uint32_t(0));
    node("Lamp", -1, at(1, 3, 0), at(1, 3, 0), -1, 1, -1);
    b.put(std::uint32_t(0));
    node("Spot", -1, down, down, -1, 2, -1);
    b.put(std::uint32_t(0));
    node("Overview", -1, at(0, 2, 8), at(0, 2, 8), -1, -1, 0);
    b.put(std::uint32_t(4));
    b.text("spawn").put(std::uint32_t(2)).text("player");
    b.text("radius").put(std::uint32_t(1)).put(2.5);
    b.text("enabled").put(std::uint32_t(0)).put(std::uint32_t(1));
    b.text("tint").put(std::uint32_t(3)).put(std::uint32_t(3)).put(.2).put(.4).put(.6);
    for (int i = 0; i < spec.placements; ++i) {
        auto local = at(float(i) * 2, 0, 0);
        if (spec.mirrored && i == 1)
            local = local * glm::scale(glm::mat4(1), glm::vec3(-1, 1, 1));
        node("Box." + std::to_string(i), 0, local, parent * local, 0, -1, -1);
        b.put(std::uint32_t(0));
    }
    b.put(std::uint32_t(spec.chunk ? 1 : 0));
    if (spec.chunk) {
        for (const char c : std::string_view("NEXT"))
            b.out.push_back(std::byte(c));
        b.put(std::uint32_t(1)).put(spec.chunkFlags).put(std::uint32_t(4)).put(std::uint32_t(7));
    }
    if (spec.trailing)
        b.put(std::uint8_t(0));
    return b.out;
}

std::string refusal(std::span<const std::byte> bytes) {
    try {
        (void)stage::readLevel(bytes, "yard.level");
    } catch (const std::runtime_error& error) {
        return error.what();
    }
    return {};
}
void refused(std::span<const std::byte> bytes, std::string_view needle, const char* context) {
    const auto why = refusal(bytes);
    check(!why.empty(), std::string("Expected a refusal: ") + context);
    check(why.find(needle) != why.npos, std::string(context) + ": missing '" + std::string(needle) + "' in: " + why);
    check(why.find("yard.level") != why.npos && why.find("level.mjs") != why.npos,
          std::string(context) + ": the refusal must name the file and the rebuild command: " + why);
}

bool near(float a, float b, float relative = 1e-5f) {
    return std::abs(a - b) <= relative * std::max(1.f, std::abs(b));
}
bool near(glm::vec3 a, glm::vec3 b, float relative = 1e-5f) {
    return near(a.x, b.x, relative) && near(a.y, b.y, relative) && near(a.z, b.z, relative);
}

// What a spot gives at an angle from its axis, read back from the record the shader receives
// (lights.slang): the squared ramp between the outer and inner cosines.
float coneFactor(const render::lights::Light& light, float angle) {
    std::array<std::uint32_t, 16> record{};
    render::lights::detail::pack(record.data(), light);
    const auto f = std::bit_cast<std::array<float, 16>>(record);
    const float cosOuter = f[11], scale = f[12];
    const float t = std::clamp((std::cos(angle) - cosOuter) * scale, 0.f, 1.f);
    return t * t;
}

// KHR_lights_punctual units against values worked out by hand.
void units() {
    const auto spot = [](float inner, float outer) {
        return LevelLight{.name = "Spot", .type = LevelLight::Type::spot, .colour = {1, .5f, .25f}, .intensity = 800,
                          .range = 0, .inner = inner, .outer = outer};
    };
    const float deg = std::numbers::pi_v<float> / 180;
    // A spot pointing down from 4 m: its axis is the -Z axis of its node, turned to -Y.
    const auto down = at(0, 4, 0) * glm::rotate(glm::mat4(1), -glm::half_pi<float>(), glm::vec3(1, 0, 0));
    const auto light = stage::localLight(spot(20 * deg, 30 * deg), down);
    check(near(light.position, {0, 4, 0}) && near(light.direction, {0, -1, 0}), "A spot shines along -Z of its node");
    check(near(light.intensity, {800, 400, 200}), "Candela times colour: 800 cd in (1, .5, .25) is (800, 400, 200)");
    check(light.inner == 20 * deg && light.outer == 30 * deg && light.range == 0, "The cone and range pass unchanged");
    // On the axis at 4 m: E = I / d^2 = 800 / 16 = 50 lux in the red channel.
    check(near(light.intensity.x / 16, 50.f), "50 lux on the axis at 4 m");
    // KHR: t = saturate((cos a - cos outer) / (cos inner - cos outer)), factor t^2.
    // cos 20 = 0.9396926, cos 30 = 0.8660254, cos 25 = 0.9063078:
    // t = 0.0402824 / 0.0736672 = 0.5468174, t^2 = 0.2990093.
    check(near(coneFactor(light, 25 * deg), .2990093f, 1e-3f), "The spot gives 0.299 of its light 25 degrees off its axis");
    check(near(coneFactor(light, 10 * deg), 1.f) && near(coneFactor(light, 20 * deg), 1.f, 1e-4f), "Full light inside the inner cone");
    check(coneFactor(light, 30.5f * deg) == 0 && coneFactor(light, 40 * deg) == 0, "No light outside the outer cone");
    // 25 degrees off the axis on the ground: d = 4 / cos 25 = 4.41351 m, so E = 800 * 0.2990093 / 19.4791 = 12.280 lux.
    const float d = 4 / std::cos(25 * deg);
    check(near(light.intensity.x * coneFactor(light, 25 * deg) / (d * d), 12.280f, 1e-3f), "12.28 lux on the ground 25 degrees off");
    // A narrow cone uses the chord form in the shader. Its cosine form still has to agree.
    const auto narrow = stage::localLight(spot(2 * deg, 4 * deg), down);
    // cos 2 = 0.99939083, cos 4 = 0.99756405, cos 3 = 0.99862953: t = 0.00106548 / 0.00182678 = 0.583256, t^2 = 0.340188.
    check(near(coneFactor(narrow, 3 * deg), .340188f, 2e-2f), "A narrow spot 3 degrees off its axis");
    // A point light keeps its candela and its range. Its node's scale does not change it.
    const auto lamp = stage::localLight({.name = "Lamp", .type = LevelLight::Type::point, .colour = {1, 1, 1}, .intensity = 7.957747f,
                                         .range = 12},
                                        at(1, 3, 0) * glm::scale(glm::mat4(1), glm::vec3(5)));
    check(near(lamp.intensity, glm::vec3(7.957747f)) && lamp.range == 12 && lamp.outer == 0 && near(lamp.position, {1, 3, 0}),
          "A point light is its candela at its node");
    // Blender's Unitless export of a 100 W point light writes 100 / (4 pi) = 7.957747 cd: 0.884 lux at 3 m.
    check(near(lamp.intensity.x / 9, .884194f, 1e-4f), "0.884 lux at 3 m");
    // The sun: lux times colour, toward +Z of its node.
    const auto sun = stage::levelSun({.name = "Sun", .type = LevelLight::Type::directional, .colour = {1, .9f, .8f}, .intensity = 3},
                                     glm::rotate(glm::mat4(1), -glm::half_pi<float>(), glm::vec3(1, 0, 0)));
    check(near(sun.light, {3, 2.7f, 2.4f}) && near(sun.toward, {0, 1, 0}), "A sun pointing down lights from above with 3 lux");
    // What the renderer refuses is refused with the light's name.
    try {
        (void)stage::localLight(spot(30 * deg, 20 * deg), down);
        check(false, "An inner cone wider than the outer one must be refused");
    } catch (const std::invalid_argument& error) {
        check(std::string(error.what()).find("Spot") != std::string::npos, "The refusal names the light");
    }
}

void file(std::span<const std::byte> pack) {
    const auto bytes = level(pack);
    const auto read = stage::readLevel(bytes, "yard.level");
    check(read.info.magic == "LEVEL001" && read.info.version == 1 && read.info.toolRevision == "raysynapse test" &&
              read.name == "Yard",
          "Header");
    check(read.models.size() == 1 && read.models[0].pack.size() == pack.size() && read.lights.size() == 3 &&
              read.cameras.size() == 1 && read.nodes.size() == 8,
          "Counts");
    const auto* overview = read.node("Overview");
    check(overview && overview->is("spawn", "player") && overview->property("radius")->number == 2.5 &&
              overview->property("enabled")->flag && overview->property("tint")->numbers.size() == 3 &&
              !overview->property("missing"),
          "Typed properties");
    check(read.nodes[6].mirrored() && !read.nodes[5].mirrored(), "Mirrored placements are known");
    check(read.lights[2].inner == .3f && read.lights[2].outer == .5f, "Spot cone");

    // Refusals by name, never a crash.
    refused(level(pack, {.magic = "LEVEL002"}), "v2 is newer than this reader (reader supports v1..v1)", "newer file");
    refused(level(pack, {.version = 2}), "does not match", "header version");
    refused(level(pack, {.features = 4}), "unsupported feature bits 0x00000004", "feature bit");
    refused(level(pack, {.flags = 1}), "headerFlags 0x00000001", "header flags");
    refused(level(pack, {.chunkFlags = 1, .chunk = true}), "requires unsupported extension 'NEXT' v1", "required chunk");
    refused(level(pack, {.chunkFlags = 2, .chunk = true}), "unsupported extension flags", "chunk flags");
    refused(level(pack, {.parentOfFirst = 3}), "parent that does not come before it", "parent order");
    refused(level(pack, {.inner = .5f, .outer = .3f}), "the light Spot has an invalid colour, intensity, range or cone", "spot cone");
    refused(level(pack, {.trailing = true}), "bytes after its last section", "trailing bytes");
    auto notLevel = bytes;
    notLevel[0] = std::byte('X');
    refused(notLevel, "not a level file", "magic");
    const auto optional = stage::readLevel(level(pack, {.chunk = true}), "yard.level");
    check(optional.info.skippedOptionalExtensions == 1 && optional.nodes.size() == 8, "An optional chunk is skipped");
    // A world transform that does not follow its parent is damage.
    auto bent = bytes;
    {
        // The last world translation in the file is that of the last node. Find it by value.
        const float wanted = read.nodes.back().world[3][0];
        for (std::size_t i = bent.size() - 4; i-- > 0;) {
            float v;
            std::memcpy(&v, bent.data() + i, 4);
            if (v == wanted) {
                const float moved = v + 5;
                std::memcpy(bent.data() + i, &moved, 4);
                break;
            }
        }
    }
    refused(bent, "does not follow its parent", "inconsistent world transform");
    // Every truncation is refused cleanly.
    for (std::size_t n = 0; n < bytes.size(); ++n)
        check(!refusal(std::span(bytes).first(n)).empty(), "A truncated level must be refused at " + std::to_string(n));
    // Random damage is read or refused, never anything else.
    std::mt19937 random(7);
    for (int trial = 0; trial < 3000; ++trial) {
        auto damaged = bytes;
        for (int k = 0, flips = 1 + int(random() % 4); k < flips; ++k)
            damaged[random() % damaged.size()] ^= std::byte(1u << (random() % 8));
        try {
            (void)stage::readLevel(damaged, "yard.level");
        } catch (const std::runtime_error&) {
        }
    }
}

// A level with every kind of record, and the offset of each count and length in it.
struct Counted {
    std::vector<std::byte> bytes;
    std::vector<std::size_t> at;
};
struct Sizes {
    std::uint32_t name = 1, text = 1, cameras = 1, properties = 2, numbers = 1, shots = 1, chunks = 1;
};
Counted counted(const Sizes& of) {
    Bytes b;
    std::vector<std::size_t> places;
    const auto count = [&](std::uint32_t n) {
        places.push_back(b.out.size());
        b.put(n);
    };
    const auto text = [&](const std::string& s) {
        places.push_back(b.out.size());
        b.text(s);
    };
    const std::string name(of.name, 'n');
    for (const char c : std::string_view("LEVEL001"))
        b.out.push_back(std::byte(c));
    b.put(std::uint32_t(1)).put(stage::LevelFeature::sharedTextures).put(std::uint32_t(0));
    text("raysynapse test");
    text(name);
    count(1), text(name), count(4), b.put(std::uint32_t(7));                                          // A model of four bytes.
    count(1), text(name);                                                                              // A texture of one texel.
    b.put(std::uint32_t(1)).put(std::uint32_t(1)).put(std::uint32_t(1)).put(std::uint32_t(render::Format::rgba8));
    count(4), b.put(std::uint32_t(0));
    count(1), b.put(std::uint32_t(0));                                                                 // The model uses it.
    count(1), text(name), b.put(std::uint32_t(0)).put(1.f).put(1.f).put(1.f).put(3.f).put(0.f).put(0.f).put(0.f);
    count(of.cameras);
    for (std::uint32_t i = 0; i < of.cameras; ++i)
        text(name), b.put(std::uint32_t(0)).put(.8f).put(0.f).put(.1f).put(50.f).put(0.f).put(0.f);
    count(1), text(name), b.put(std::int32_t(-1)).matrix(at(0)).matrix(at(0)).put(std::int32_t(-1)).put(std::int32_t(-1)).put(std::int32_t(0));
    count(of.properties);
    text(name), b.put(std::uint32_t(2)), text(std::string(of.text, 't'));
    for (std::uint32_t i = 1; i < of.properties; ++i) {
        text(name), b.put(std::uint32_t(3)), count(of.numbers);
        for (std::uint32_t k = 0; k < of.numbers; ++k)
            b.put(double(k));
    }
    count(of.chunks);
    for (std::uint32_t i = 0; i < of.chunks; ++i) {
        for (const char c : std::string_view(i ? "NEXT" : "SHOT"))
            b.out.push_back(std::byte(c));
        b.put(std::uint32_t(1)).put(std::uint32_t(0));
        count(0);
        const auto start = b.out.size();
        if (!i) {
            count(of.shots);
            for (std::uint32_t k = 0; k < of.shots; ++k) {
                text(name), b.put(std::uint32_t(0)).put(1.f).put(0.f).put(0.f), count(1);
                for (const float x : {0.f, 0.f, 0.f, 0.f, 0.f, 0.f, -1.f, 0.f, 1.f, 0.f})
                    b.put(x);
            }
            const auto length = std::uint32_t(b.out.size() - start);
            std::memcpy(b.out.data() + start - 4, &length, 4);
        }
    }
    return {std::move(b.out), std::move(places)};
}

void counts() {
    // No record has a fixed limit.
    const auto large = stage::readLevel(
        counted({.name = 300, .text = 5000, .cameras = 4097, .properties = 300, .numbers = 20, .shots = 4097, .chunks = 65}).bytes, "yard.level");
    check(large.name.size() == 300 && large.cameras.size() == 4097 && large.shots.size() == 4097 && large.info.skippedOptionalExtensions == 64,
          "Many cameras, film shots and chunks");
    const auto& properties = large.nodes.at(0).properties;
    check(properties.size() == 300 && properties[0].text.size() == 5000 && properties[299].numbers.size() == 20, "Many and long properties");
    // The bytes that are left bound every count and every length.
    const auto small = counted({});
    check(stage::readLevel(small.bytes, "yard.level").shots.size() == 1, "The small level is valid");
    for (const auto place : small.at)
        for (const std::uint32_t value : {0xffffffffu, 0x7fffffffu, std::uint32_t(small.bytes.size())}) {
            auto damaged = small.bytes;
            std::memcpy(damaged.data() + place, &value, 4);
            refused(damaged, "truncated", ("the count at " + std::to_string(place)).c_str());
        }
}

void onStage(std::span<const std::byte> pack) {
    stage::Stage world;
    const auto other = world.load(pack, "other");
    const auto kept = world.spawn(other, at(-5));
    stage::Level yard(stage::readLevel(level(pack, {.placements = 12}), "yard.level"));
    check(yard.lights().size() == 2 && yard.sun() && yard.cameras() == 1, "Lights, sun and camera");
    check(yard.lightNode(1).name == "Spot" && yard.cameraNode(0).name == "Overview", "Lights and cameras keep their nodes");
    const auto view = yard.camera(0, 16.f / 9);
    check(view.valid() && near(view.eye, {0, 2, 8}) && near(view.forward, {0, 0, -1}) && view.farClip == 50, "Camera");
    // Several frames: one model a call.
    check(!yard.built() && yard.build(world, 1) && yard.built(), "One model, so one call builds it");
    check(world.stats().models == 2 && world.stats().objects == 13 && yard.placements() == 12, "One load for twelve placements");
    const auto spawn = yard.having("spawn");
    check(spawn.size() == 1 && yard.nodes()[spawn[0]].is("spawn", "player") && yard.find("Overview") == spawn[0], "Find by property and name");
    const auto box = yard.find("Box.3");
    check(box && world.alive(yard.object(*box)) && yard.nodeOf(yard.object(*box)) == box, "Objects by node");
    check(world.where(yard.object(*box)) == yard.nodes()[*box].world, "Placed at the node's world transform");
    check(!world.alive(yard.object(*yard.find("Lamp"))), "A light has no object");
    // Reload: a second copy of the level arrives beside the first, then the first goes.
    stage::Level next(stage::readLevel(level(pack, {.placements = 4}), "yard.level"));
    check(next.build(world), "The new level");
    check(world.stats().models == 3 && world.stats().objects == 17, "Both levels on the stage");
    check(yard.clear(world) == 1 && world.stats().models == 2 && world.stats().objects == 5 && world.alive(kept),
          "Clearing a level leaves the rest of the stage");
    // A budget refuses the level and takes back what it added.
    stage::Stage small({.draws = 8});
    const auto mine = small.spawn(small.load(pack, "mine"));
    const auto before = small.stats();
    stage::Level big(stage::readLevel(level(pack, {.placements = 12}), "yard.level"));
    try {
        (void)big.build(small);
        check(false, "A level past the draw budget must be refused");
    } catch (const stage::Full& full) {
        check(full.budget == "draws", "The refusal names the budget");
    }
    check(small.stats().models == before.models && small.stats().objects == before.objects && small.alive(mine) &&
              !big.built() && big.models().empty(),
          "A refused level leaves the stage as it was");
    try {
        (void)next.build(small);
        check(false, "A level cannot be on two stages");
    } catch (const std::logic_error&) {
    }
}

// What a level holds, one fact a line, for raysynapse/animation/level-tests.mjs.
int dump(const std::filesystem::path& path) {
    const auto bytes = readFile(path);
    stage::Level level(stage::readLevel(bytes, path.filename().string()));
    stage::Stage world;
    (void)level.build(world, 1);
    while (!level.built())
        (void)level.build(world, 1);
    std::ostringstream out;
    out.precision(9);
    const auto stats = world.stats();
    out << "models " << stats.models << "\nobjects " << stats.objects << "\ntextureBytes " << stats.textureBytes << '\n';
    for (std::size_t i = 0; i < level.nodes().size(); ++i) {
        const auto& node = level.nodes()[i];
        out << "node\t" << node.name << '\t' << node.parent << '\t' << node.model << '\t' << node.light << '\t' << node.camera << '\t';
        const auto placed = level.object(i);
        const auto world4 = world.alive(placed) ? world.where(placed) : node.world;
        for (int c = 0; c < 4; ++c)
            for (int r = 0; r < 4; ++r)
                out << world4[c][r] << ' ';
        out << '\n';
        for (const auto& p : node.properties) {
            out << "property\t" << node.name << '\t' << p.key << '\t';
            switch (p.type) {
            case stage::LevelProperty::Type::flag: out << "flag\t" << (p.flag ? "true" : "false"); break;
            case stage::LevelProperty::Type::number: out << "number\t" << p.number; break;
            case stage::LevelProperty::Type::text: out << "text\t" << p.text; break;
            case stage::LevelProperty::Type::numbers:
                out << "numbers\t";
                for (const auto x : p.numbers)
                    out << x << ' ';
                break;
            }
            out << '\n';
        }
    }
    for (std::size_t i = 0; i < level.lights().size(); ++i) {
        const auto& l = level.lights()[i];
        out << "light\t" << level.lightNode(i).name << '\t' << l.intensity.x << ' ' << l.intensity.y << ' ' << l.intensity.z << '\t'
            << l.position.x << ' ' << l.position.y << ' ' << l.position.z << '\t' << l.direction.x << ' ' << l.direction.y << ' '
            << l.direction.z << '\t' << l.range << '\t' << l.inner << '\t' << l.outer << '\n';
    }
    if (const auto& sun = level.sun())
        out << "sun\t" << sun->light.x << ' ' << sun->light.y << ' ' << sun->light.z << '\t' << sun->toward.x << ' ' << sun->toward.y
            << ' ' << sun->toward.z << '\n';
    for (std::size_t i = 0; i < level.cameras(); ++i) {
        const auto& node = level.cameraNode(i);
        const auto& c = level.file().cameras[std::size_t(node.camera)];
        const auto view = level.camera(i, 1.5f);
        out << "camera\t" << node.name << '\t' << c.name << '\t' << (c.type == stage::LevelCamera::Type::perspective ? "perspective" : "orthographic")
            << '\t' << c.yfov << '\t' << c.aspect << '\t' << c.znear << '\t' << c.zfar << '\t' << c.xmag << '\t' << c.ymag << '\t'
            << (view.valid() ? "valid" : "invalid") << '\n';
    }
    for (const auto& shot : level.shots()) {
        out << "shot\t" << shot.name << '\t' << level.nodes()[shot.node].name << '\t' << shot.seconds << '\t' << shot.handheld << '\t'
            << shot.frame << '\t' << shot.keys.size() << '\n';
        auto film = level.film({shot.name});
        for (int i = 0; i <= 200; ++i) { // What the film shows, also between the keys.
            const float time = film.length() * float(i) / 200;
            film.play(time);
            const auto s = film.state();
            const auto axes = s.axes();
            out << "moment\t" << shot.name << '\t' << time;
            for (const auto v : {s.eye, -axes[2], axes[1]})
                out << '\t' << v.x << ' ' << v.y << ' ' << v.z;
            out << '\t' << s.lens.fov() << '\t' << s.focusing() << '\t' << s.lens.stop << '\n';
        }
    }
    std::cout << out.str();
    return 0;
}
} // namespace

int main(int argc, char** argv) {
    try {
        if (argc == 3 && std::string_view(argv[1]) == "--dump")
            return dump(argv[2]);
        check(argc == 2, "Pass a scene pack");
        const auto pack = readFile(argv[1]);
        units();
        file(pack);
        counts();
        onStage(pack);
    } catch (const std::exception& error) {
        std::cerr << "level tests failed: " << error.what() << '\n';
        return 1;
    }
    std::puts("level tests passed");
    return 0;
}
