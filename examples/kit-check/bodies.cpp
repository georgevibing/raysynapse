// SPDX-License-Identifier: MIT
// Posed bodies that Quality::virtualGeometry draws from clusters, on both players (docs/virtual-geometry.md). A trunk
// with cut-out leaves and a star (body-models.mjs) must look as they do with every triangle, at rest and while they
// move. Where clusters cannot draw a body its triangles do, and the state says why. bodies.mjs compares the frames.
//   kit-check-bodies <new folder> [--debug] [--rig <file>]
// --rig draws another model in the place of the trunk, to look at. Its frames have no limits.
#include <engine/device/pipeline.hpp>
#include <engine/materials/environment.hpp>
#include <engine/stage/stage.hpp>
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>
#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#endif

namespace {
using namespace engine;
namespace fs = std::filesystem;
constexpr unsigned width = 960, height = 540;

enum class Draws { clusters, levels, triangles };
enum class Trick { none, late, unposed, blended };
struct Look {
    const char* model = "trunk";
    const char* second = nullptr; // Another one beside it.
    float distance = 1.9f; // From the camera to the axis of the body.
    float error = .001f;   // Stage::detail, in pixels. So little asks for every triangle, and 0 would turn clusters off.
    bool gpu = true, moves = false, temporal = true, close = false, low = false;
    int bodies = 1;
    unsigned most = 256; // Quality::virtualGeometry.
    Trick trick = Trick::none;
};
struct Shot {
    std::string name;
    Look look;
    Draws draws;
    std::string state = "null";
};

struct Check {
    fs::path shaders, models;
    std::string canvas = "#view", rig;
    bool debug = false;
    materials::Environment light = materials::bakeEnvironment(64, 32, std::vector<glm::vec3>(64 * 32, {.42f, .48f, .58f}), 32, 64);
    std::unique_ptr<gpu::Pipeline> pipeline;
    std::unique_ptr<stage::Stage> place;
    std::vector<stage::Object> bodies;
    std::vector<Shot> shots;
    std::vector<std::vector<glm::mat4>> before; // The matrices of every draw a frame ago, for Trick::late.
    int drawn = 0;
    static constexpr int FRAMES = 24;

    struct Tricks : stage::Policy {
        const Check* check;
        Trick trick;
        Tricks(const stage::Policy& of, const Check& from, Trick kind) : Policy(of), check(&from), trick(kind) {}
        void configure(unsigned id, const render::Material& material, render::DrawStyle& style) const {
            Policy::configure(id, material, style);
            if (style.joints.empty())
                return;
            if (trick == Trick::late && id < check->before.size() && check->before[id].size() == style.joints.size())
                style.joints = check->before[id];
            if (trick == Trick::unposed)
                style.joints = {};
            if (trick == Trick::blended)
                style.blend = true;
        }
    };

    Check(fs::path programs, fs::path folder, bool debugLayer, std::string file = {})
        : shaders(std::move(programs)), models(std::move(folder)), rig(std::move(file)), debug(debugLayer) {
        const auto add = [&](const std::string& name, const Look& look, bool levels = false) {
            shots.push_back({name, look, Draws::clusters});
            if (levels)
                shots.push_back({name + "-levels", look, Draws::levels});
            shots.push_back({name + "-full", look, Draws::triangles});
        };
        // Every triangle, from clusters and as ever.
        add("rest", {});
        add("sharp", {.temporal = false});
        add("moving", {.moves = true});
        add("cpu", {.gpu = false, .moves = true});
        add("star", {.model = "star", .moves = true});
        add("star-cpu", {.model = "star", .gpu = false});
        // With detail that fits the distance.
        add("near", {.error = 1, .moves = true}, true);
        add("far", {.distance = 9, .error = 1, .moves = true}, true);
        add("many", {.distance = 5, .error = 1, .moves = true, .bodies = 12}, true);
        add("small", {.error = 1, .moves = true, .most = 1}, true);
        // The edge between a body and its shadow, which comes from the simpler versions.
        add("edge", {.distance = .7f, .error = 1, .temporal = false, .close = true, .low = true}, true);
        add("edge-moving", {.distance = .7f, .error = 1, .moves = true, .close = true, .low = true}, true);
        add("edge-star", {.model = "star", .distance = .8f, .error = 1, .temporal = false, .close = true, .low = true}, true);
        add("edge-star-moving", {.model = "star", .distance = .8f, .error = 1, .moves = true, .close = true, .low = true}, true);
        for (int i = 0; i < 12; ++i) // Away from the camera, so that both change their detail on the way.
            add("walk-" + std::to_string(i), {.model = i % 2 ? "star" : "trunk", .distance = 1.2f * std::pow(1.19f, float(i)), .error = 1, .temporal = false, .low = true}, true);
        // These draw triangles and say why.
        add("shapes", {.second = "stalk", .distance = 3});
        add("unposed", {.trick = Trick::unposed});
        add("blended", {.trick = Trick::blended});
        // A control: the joints of the frame before. It has to fail.
        shots.push_back({"late", {.moves = true, .trick = Trick::late}, Draws::clusters});
        if (!rig.empty())
            std::erase_if(shots, [](const Shot& s) { return !s.name.starts_with("near") && !s.name.starts_with("edge") && !s.name.starts_with("far") && !s.name.starts_with("moving"); });
    }

    stage::Model load(const std::string& name) {
        const auto path = name.starts_with("trunk") && !rig.empty() ? fs::path(rig) : models / name;
        std::ifstream file(path, std::ios::binary);
        const std::vector<char> bytes(std::istreambuf_iterator<char>(file), {});
        if (bytes.empty())
            throw std::runtime_error("No file " + path.string());
        return place->load(std::as_bytes(std::span(bytes)), name);
    }
    void begin(const Shot& shot) {
        const auto& look = shot.look;
        pipeline = nullptr;
        bodies.clear();
        before.clear();
        place = std::make_unique<stage::Stage>(stage::Budget{}, look.gpu ? stage::Skin::gpu : stage::Skin::cpu);
        (void)place->spawn(load("plate.pack"));
        const auto body = load(std::string(look.model) + ".rig");
        for (int i = 0; i < look.bodies; ++i) {
            const float side = look.bodies == 1 ? 0.f : 1.1f * float(i % 4) - 1.6f;
            bodies.push_back(place->spawn(body, glm::rotate(glm::translate(glm::mat4(1), {side, 0, -1.5f * float(i / 4)}), .9f * float(i), {0, 1, 0})));
            (void)place->play(bodies.back(), 0, true, 0);
        }
        if (look.second)
            (void)place->play(place->spawn(load(std::string(look.second) + ".rig"), glm::translate(glm::mat4(1), {1, 0, 0})), 0, true, 0);
        (void)place->update(.31f + (look.moves ? 0.f : float(FRAMES) / 60));
        gpu::Quality q{.shadowResolution = 128, .photometric = true, .environment = &light};
        if (look.temporal)
            q.temporalScale = gpu::TemporalScale::native;
        q.sunCascades = 3, q.pageSize = 512, q.sunDistance = 40;
        q.virtualGeometry = shot.draws == Draws::clusters ? look.most : 0;
        q.skinning = place->skinning();
        place->detail(shot.draws == Draws::triangles && look.trick == Trick::none ? 0.f : look.error);
        pipeline = std::make_unique<gpu::Pipeline>(
            place->scene(), gpu::Config{.width = width, .height = height, .shaderDirectory = shaders, .canvas = canvas.c_str(), .debug = debug, .repeatable = true}, q);
    }
    void remember() {
        before.assign(place->scene().draws.size(), {});
        for (unsigned id = 0; id < before.size(); ++id) {
            render::DrawStyle style{};
            place->policy().configure(id, place->scene().materials[place->scene().draws[id].material], style);
            before[id].assign(style.joints.begin(), style.joints.end());
        }
    }
    // Draws one frame, as a page must so that answers of the graphics card arrive. False when the shot is done.
    bool draw(std::size_t index) {
        auto& shot = shots.at(index);
        const auto& look = shot.look;
        if (!drawn)
            begin(shot);
        if (look.trick == Trick::late)
            remember();
        (void)place->update(look.moves ? 1 / 60.f : 0.f);
        (void)place->sync(*pipeline);
        gpu::Lighting l;
        l.direction = glm::normalize(look.low ? glm::vec3(.9f, .32f, .35f) : glm::vec3(.45f, .62f, .35f));
        l.radiance = {3.4f, 3.1f, 2.7f};
        l.ambient = glm::vec3(0);
        l.clear = {.42f, .48f, .58f, 1};
        gpu::Effects e;
        e.extent = 40;
        e.indirect = e.bounceRadius = e.reflections = 0;
        e.samples = 1;
        const glm::vec3 aim(0, look.close && std::string_view(look.model) == "trunk" ? 1.5f : 1.f, 0), eye = aim + glm::normalize(glm::vec3(.25f, look.close ? .1f : .22f, 1)) * look.distance;
        render::ViewInput view{.camera = {eye, glm::normalize(aim - eye), look.close ? .7f : 1.1f, float(width) / height, .05f, 200},
                               .width = width, .height = height, .time = 2,
                               .sampling = look.temporal ? render::Sampling::temporal : render::Sampling::single};
        view.cut = drawn == 0;
        if (look.trick == Trick::none)
            pipeline->draw(view, l, e, place->policy());
        else
            pipeline->draw(view, l, e, Tricks(place->policy(), *this, look.trick));
        const auto s = pipeline->virtualGeometry();
        std::ostringstream text;
        text << R"({"technique":")" << (s.technique == gpu::GeometryTechnique::clusters ? "clusters" : s.technique == gpu::GeometryTechnique::levels ? "levels" : "off")
             << R"(","reason":")" << s.reason << R"(","draws":)" << s.draws << R"(,"kept":)" << s.kept << R"(,"keeps":")" << s.keeps << R"(","triangles":)" << s.triangles
             << R"(,"missing":)" << s.missing << R"(,"waiting":)" << s.waiting << R"(,"coarser":)" << s.coarser << R"(,"full":)" << (s.full ? "true" : "false") << '}';
        shot.state = text.str();
        drawn = (drawn + 1) % FRAMES;
        return drawn != 0;
    }
    [[nodiscard]] std::string describe() const {
        std::ostringstream text;
        text << R"({"shots":[)";
        for (std::size_t i = 0; i < shots.size(); ++i)
            text << (i ? "," : "") << '"' << shots[i].name << '"';
        text << R"(],"states":{)";
        for (std::size_t i = 0; i < shots.size(); ++i)
            text << (i ? "," : "") << '"' << shots[i].name << "\":" << shots[i].state;
        text << "}}";
        return text.str();
    }
};
} // namespace

#ifdef __EMSCRIPTEN__
namespace {
std::unique_ptr<Check> check;
std::string text;
Check& open() {
    if (!check)
        check = std::make_unique<Check>("/shaders", "/bodies", false, fs::exists("/other.rig") ? "/other.rig" : "");
    return *check;
}
} // namespace
extern "C" EMSCRIPTEN_KEEPALIVE int drawBodies(int shot) try {
    return open().draw(std::size_t(shot)) ? 2 : 1;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 0;
}
extern "C" EMSCRIPTEN_KEEPALIVE const char* bodiesLog() {
    text = open().describe();
    return text.c_str();
}
#else
int main(int argc, char** argv) try {
    std::vector<std::string_view> args(argv + 1, argv + argc);
    const bool debug = std::erase(args, "--debug") > 0;
    std::string rig;
    if (const auto at = std::ranges::find(args, "--rig"); at != args.end() && at + 1 != args.end()) {
        rig = *(at + 1);
        args.erase(at, at + 2);
    }
    if (args.size() != 1 || args[0].starts_with("--"))
        throw std::runtime_error("Usage: kit-check-bodies <new folder> [--debug] [--rig <file>]");
    const fs::path out(args[0]), root = fs::absolute(argv[0]).parent_path();
    if (!fs::create_directories(out))
        throw std::runtime_error("Choose a fresh folder");
    Check check(root / "shaders", root / "bodies", debug, rig);
    for (std::size_t i = 0; i < check.shots.size(); ++i) {
        while (check.draw(i)) {
        }
        check.pipeline->capture(out / (check.shots[i].name + ".png"));
    }
    std::ofstream(out / "bodies.json") << check.describe();
    std::cout << "bodies " << check.shots.size() << " shots " << check.pipeline->adapter() << '\n';
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
#endif
