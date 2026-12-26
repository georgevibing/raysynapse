// SPDX-License-Identifier: MIT
#pragma once
// Quality::virtualGeometry on both players: kit-check --clusters (docs/virtual-geometry.md). A bumpy ring and a
// crown of leaves (cluster-models.mjs) must look as they do with every triangle, standing still, in the wind and
// while the camera moves. Where it cannot draw, the state says why and the detail levels do. clusters.mjs compares.
#include "baked.hpp"

#include <engine/assets/pages.hpp>
#include <engine/stage/stage.hpp>
#include <fstream>

namespace clustercheck {
using namespace engine;
using bakedcheck::width, bakedcheck::height;

struct Check {
    struct Look {
        unsigned most = 256; // Quality::virtualGeometry.
        bool full = false, wind = false, moves = false, pages = true, far = false, opens = false, target = false;
        int near = 0;        // Frames in front of the models before it is far away.
        int streams = 0;     // 1 reads their detail from files, or in a browser from a server. 2 finds no file.
        int reloads = 0; // Every ten frames the models leave and come back.
        int things = 24;
        int board = 0; // A painted board before the models. 1 has whole images. 2 to 4 read them as `streams` 1 to 3 does.
        float error = 1;     // Stage::detail.
        bool reveal = false; // A wall in front of everything goes away in the last frame.
        bool smoke = false;  // Glass before smoke, which Pipeline::setVolumes draws in between with programs of its own.
        bool skin = false;   // Skin on the crowns and a clear coat on the rings, with the blur of skin.
        bool air = false;    // Probes, fog, ambient occlusion and a glossy ground that reflects.
        bool sheet = false;  // A solid host surface before the models that shows what is behind it.
        int lobes = 0;       // Glass rings and cloth crowns. 1 draws them as they are, 2 through a host shader that changes nothing.
        bool cuts = false;   // Objects of one material with a DrawStyle::cutoffScale each.
        int beside = 0;      // Pipeline::draw beside a target that looks from elsewhere. 1 keeps the window, 2 shows the target.
    };
    struct Shot {
        std::string name;
        Look look;
        std::function<void()> begin;
        int frames = 40;
        std::string state = "null";
    };
    std::vector<Shot> shots;
    std::filesystem::path shaders, models, pages;
    bool debug;
    std::string canvas;
    materials::Environment light = materials::bakeEnvironment(64, 32, std::vector<glm::vec3>(64 * 32, {.42f, .48f, .58f}), 32, 64);
    std::unique_ptr<gpu::Pipeline> pipeline;
    std::unique_ptr<stage::Stage> place;
    std::vector<stage::Model> models_;
    std::optional<stage::Object> wall;
    // Every second crown is solid and the others are cut away entirely, shadows too.
    struct Cuts : stage::Policy {
        explicit Cuts(const stage::Policy& of) : Policy(of) {}
        void configure(unsigned id, const render::Material& material, render::DrawStyle& style) const {
            Policy::configure(id, material, style);
            if (material.cutoff > 0)
                style.cutoffScale = id % 2 ? 4.f : 0.f;
        }
    };

    // The sheet leaves no shadow.
    struct Sheets : stage::Policy {
        explicit Sheets(const stage::Policy& of) : Policy(of) {}
        void configure(unsigned id, const render::Material& material, render::DrawStyle& style) const {
            Policy::configure(id, material, style);
            style.castsShadow &= material.shader < 0;
        }
    };

    // index.html answers these like a server that only sends whole files.
#ifdef __EMSCRIPTEN__
    static constexpr auto WHOLE = ".pages?whole";
#else
    static constexpr auto WHOLE = ".pages";
#endif
    struct Lost : render::clusters::Source {
        void ask(std::uint64_t, std::uint32_t) override {}
        State take(std::uint64_t, std::vector<std::uint32_t>&) override { return State::failed; }
        void drop(std::uint64_t) override {}
        std::string error() const override { return "No such file"; }
    };
    stage::Model load(const char* name, int streams = 0) {
        std::ifstream file(models / (std::string(name) + (streams ? "-s.pack" : ".pack")), std::ios::binary);
        const std::vector<char> bytes(std::istreambuf_iterator<char>(file), {});
        std::shared_ptr<render::clusters::Source> from;
        if (streams)
            from = streams == 2 ? std::make_shared<Lost>() : assets::openPages(pages / (std::string(name) + (streams == 3 ? WHOLE : ".pages")));
        return place->load(std::as_bytes(std::span(bytes)), name, std::move(from));
    }
    void ground(bool glossy = false) {
        pipeline = nullptr;
        turn = 0;
        place = std::make_unique<stage::Stage>();
        const auto plate = load("plate");
        if (glossy)
            place->materials(plate)[0].roughness = .1f;
        (void)place->spawn(plate);
    }
    void things(const Look& look) {
        // The other way round every second time, so that they get each other's places.
        const bool swap = turn++ % 2;
        const auto first = load(swap ? "crown" : "ring", look.streams), second = load(swap ? "ring" : "crown", look.streams);
        const auto ring = swap ? second : first, crown = swap ? first : second;
        models_ = {ring, crown};
        place->materials(ring)[0].base = {.5f, .3f, .2f, 1};
        auto& leaves = place->materials(crown)[0];
        leaves.base = {.16f, .35f, .08f, 1};
        leaves.doubleSided = true;
        if (look.smoke)
            place->materials(ring)[0].lobes.transmission = .8f, place->materials(ring)[0].roughness = .2f;
        if (look.skin) {
            auto& painted = place->materials(ring)[0];
            painted.roughness = .5f, painted.coat = 1, painted.lobes.coatRoughness = .05f;
            leaves.roughness = .4f, leaves.lobes.scatter = 1, leaves.lobes.scatterDistance = {.03f, .012f, .006f};
        }
        if (look.lobes) {
            auto& glass = place->materials(ring)[0];
            glass.lobes.transmission = .8f, glass.lobes.thickness = .1f, glass.roughness = .2f;
            leaves.lobes.sheenColour = {.5f, .6f, .3f}, leaves.lobes.sheenRoughness = .4f;
            if (look.lobes == 2)
                glass.shader = leaves.shader = 0, glass.parameters = leaves.parameters = {1, 1, 1, 0};
        }
        if (look.cuts)
            leaves.base.a = .5f, leaves.cutoff = .25f;
        if (look.wind)
            leaves.shader = 0, leaves.parameters = {.25f, 2.2f, .02f, 1.7f}, leaves.displacement = .29f;
        for (int i = 0; i < look.things; ++i) { // From two metres to forty and more.
            const float back = 1.6f * float(i), side = i & 1 ? 1.3f : -1.3f;
            const auto thing = place->spawn(i % 4 < 2 ? ring : crown,
                               glm::scale(glm::rotate(glm::translate(glm::mat4(1), {side + .35f * float(i % 5), i % 4 < 2 ? .5f : 0.f, -back}),
                                                      float(i), {0, 1, 0}),
                                          glm::vec3(.8f)));
            (void)place->cutaway(thing, look.opens);
        }
        if (look.board)
            (void)place->spawn(load("board", look.board - 1), glm::rotate(glm::translate(glm::mat4(1), {.2f, .3f, 1.8f}), .5f, {0, 1, 0}));
        if (look.sheet) {
            const auto sheet = load("plate");
            place->materials(sheet)[0].shader = 0, place->materials(sheet)[0].doubleSided = true;
            (void)place->spawn(sheet, glm::rotate(glm::translate(glm::mat4(1), {0, 1.5f, 3}), 1.5707963f, {1, 0, 0}));
        }
        if (look.reveal)
            wall = place->spawn(load("plate"), glm::rotate(glm::translate(glm::mat4(1), {0, 1.5f, 3}), 1.5707963f, {1, 0, 0}));
    }
    void make(const Look& look, bool repeatable = true) {
        gpu::Quality q{.shadowResolution = 128, .photometric = true, .environment = &light};
        q.temporalScale = gpu::TemporalScale::native;
        if (look.pages)
            q.sunCascades = 3, q.pageSize = 512, q.sunDistance = 40;
        q.virtualGeometry = look.most;
        if (look.wind)
            q.shaders = {"sway"};
        if (look.sheet)
            q.shaders = {"behind"};
        if (look.lobes)
            q.lobes = true, q.shaders = {"kept"};
        if (look.smoke)
            q.lobes = true, q.volumes = 1, q.volumeCells = 1u << 15;
        if (look.skin)
            q.lobes = q.scatterBlur = true;
        if (look.air)
            q.fogTile = 16, q.diffuseGrid = q.ambientOcclusion = q.screenReflections = true;
        place->detail(look.full ? 0.f : look.error);
        pipeline = std::make_unique<gpu::Pipeline>(
            place->scene(), gpu::Config{.width = width, .height = height, .shaderDirectory = shaders, .canvas = canvas.c_str(), .debug = debug, .repeatable = repeatable}, q);
    }
    void frame(const Look& look, int i) {
        gpu::Lighting l;
        l.direction = glm::normalize(glm::vec3(.45f, .62f, .35f));
        l.radiance = {3.4f, 3.1f, 2.7f};
        l.ambient = glm::vec3(0);
        l.clear = {.42f, .48f, .58f, 1};
        gpu::Effects e;
        e.extent = 40;
        e.indirect = e.bounceRadius = e.reflections = 0;
        e.samples = 1;
        if (look.opens) // Through the first ring and the first crown.
            e.cutaways = {{{.position = {-1.5f, .4f, -2.5f}, .radius = .55f}, {.position = {-.6f, .9f, -8}, .radius = .8f}}};
        if (look.air) {
            e.fog.extinction = .03f;
            e.diffuseLight = gpu::DiffuseLight::probes;
            e.ambientOcclusion.enabled = true;
            e.indirect = e.reflections = 1;
        }
        if (look.reveal && i == 39)
            (void)place->remove(*wall);
        place->update(1 / 60.f);
        (void)place->sync(*pipeline);
        const gpu::VolumeSource burner{.a = {.7f, .3f, -5}, .b = {1.2f, .3f, -5}, .radius = .12f, .soot = .5f};
        const gpu::Volume fire{.lower = {.2f, 0, -5.8f}, .upper = {1.8f, 2.4f, -4.2f}, .sources = std::span(&burner, 1)};
        if (look.smoke)
            pipeline->setVolumes(std::span(&fire, 1), 1. / 30);
        const float along = look.moves ? .02f * float(i - 40) : 0.f;
        const glm::vec3 eye = look.far && i >= look.near ? glm::vec3(3, 9, 26) : glm::vec3(along, 1.7f, 4.5f + along);
        render::ViewInput view{.camera = {eye, glm::normalize(glm::vec3(0, .6f, -6) - eye), .8f, float(width) / height, .05f, 200},
                               .width = width, .height = height, .time = 2.5f + (look.moves ? float(i) / 60 : 0.f),
                               .sampling = render::Sampling::temporal};
        view.cut = i == 0 || i == look.near;
        if (look.cuts)
            return pipeline->draw(view, l, e, Cuts(place->policy()));
        if (look.sheet)
            return pipeline->draw(view, l, e, Sheets(place->policy()));
        if (!look.target && !look.beside)
            return pipeline->draw(view, l, e, place->policy());
        const gpu::RenderTarget shape{.width = width, .height = height, .clearHint = {0, 0, 0, 1}};
        if (i == 0)
            pipeline->setTargets({&shape, 1});
        gpu::Hud hud;
        hud.target(0, {0, 0, float(width), float(height)});
        if (look.beside) {
            auto away = view;
            away.camera.eye = {3, 9, 26};
            away.camera.forward = glm::normalize(glm::vec3(0, .6f, -6) - away.camera.eye);
            if (look.beside == 2 && i == 0)
                pipeline->setHud(hud);
            pipeline->renderTo(0, look.beside == 2 ? view : away, l, e, place->policy());
            return pipeline->draw(look.beside == 2 ? away : view, l, e, place->policy());
        }
        pipeline->renderTo(0, view, l, e, place->policy());
        pipeline->present(hud);
    }
    void note(std::string& to, bool target = false) const {
        const auto s = target ? pipeline->virtualGeometry(0) : pipeline->virtualGeometry();
        std::ostringstream text;
        text << R"({"technique":")" << (s.technique == gpu::GeometryTechnique::clusters ? "clusters" : s.technique == gpu::GeometryTechnique::levels ? "levels" : "off")
             << R"(","reason":")" << s.reason << R"(","draws":)" << s.draws << R"(,"used":)" << s.used << R"(,"working":)" << s.working
             << R"(,"coarser":)" << s.coarser << R"(,"coarserShadows":)" << s.coarserShadows << R"(,"triangles":)" << s.triangles
             << R"(,"waiting":)" << s.waiting << R"(,"failed":)" << s.failed << R"(,"error":")" << s.error << '"' << R"(,"smoke":)" << pipeline->volumeState().drawn << R"(,"missing":)" << s.missing << R"(,"full":)" << (s.full ? "true" : "false") << '}';
        const auto& images = place->images();
        text.seekp(-1, std::ios::end); // Before the bracket.
        text << R"(,"images":{"images":)" << images.images << R"(,"waiting":)" << images.waiting << R"(,"failed":)" << images.failed << R"(,"used":)" << images.used
             << R"(,"wanted":)" << images.wanted << R"(,"error":")" << images.error << R"("}})";
        to = text.str();
    }

    Check(const std::filesystem::path& programs, const std::filesystem::path& folder, const std::filesystem::path& apart, bool debugLayer,
          std::string selector = "#view")
        : shaders(programs), models(folder), pages(apart), debug(debugLayer), canvas(std::move(selector)) {
        const auto shot = [this](std::string name, Look look) {
            shots.push_back({std::move(name), look, [this, look] {
                                 ground(look.air);
                                 things(look);
                                 make(look);
                             }});
        };
        for (const auto& [name, look] : {std::pair<std::string, Look>{"still", {}}, {"far", {.far = true}}, {"wind", {.wind = true}}, {"moving", {.wind = true, .moves = true}}, {"cutaway", {.opens = true}},
                                         {"smoke", {.smoke = true}}, {"skin", {.skin = true}}, {"air", {.air = true}}, {"cuts", {.cuts = true}}, {"reveal", {.things = 96, .error = .02f, .reveal = true}}}) {
            auto other = look;
            shot(name, look);
            other.most = 0;
            shot(name + "-levels", other);
            other.full = true;
            shot(name + "-full", other);
        }
        shot("no-pages", {.pages = false});
        shot("target", {.target = true});
        shot("beside", {.beside = 1});
        shot("shown", {.beside = 2});
        shot("sheet", {.sheet = true});
        shot("lobes", {.lobes = 1});
        shot("kept", {.lobes = 2});
        shot("reload", {.reloads = 5});
        shots.back().frames = 86; // With the two extra ones it ends at the same place of the jitter as the others.
        // The two models take 4.1 MiB. With less, the pieces that show come and go.
        for (const auto& [name, look] : {std::pair<std::string, Look>{"stream", {.most = 3, .far = true, .near = 40}}, {"tight", {.most = 1}},
                                         {"disk", {.most = 3, .far = true, .near = 40, .streams = 1}},
                                         {"host", {.most = 3, .far = true, .near = 40, .streams = 3}}, {"lost", {.streams = 2}}, {"light", {.most = 0, .streams = 1}}}) {
            shot(name, look);
            shots.back().frames = 120;
        }
        // Images that stream, from a file or a server, beside the same images in the pack. One file is not there.
        for (const auto& [name, board] : {std::pair<std::string, int>{"board", 1}, {"board-disk", 2}, {"board-lost", 3}, {"board-host", 4}}) {
            shot(name, {.board = board});
            shots.back().frames = 120;
        }
        // The scene has nothing with clusters when the Pipeline starts. A browser then compiles behind the levels.
        shots.push_back({"late-0", {}, [this] {
                             ground();
                             make({}, false);
                         }, 1});
        shots.push_back({"late-1", {}, [this] {
                             things({});
                             place->update(0);
                             (void)place->sync(*pipeline);
                             note(loaded); // Before any frame has drawn them.
                         }, 1});
        shots.push_back({"late-2", {}, [] {}}); // Its frames count from the first with clusters.
    }
    // Draws one frame, as a page must so that answers of the graphics card arrive. False when the shot is done.
    bool draw(std::size_t shot) {
        auto& s = shots.at(shot);
        if (!drawn)
            s.begin();
        if (drawn && drawn % 10 == 0 && drawn <= 10 * s.look.reloads) {
            for (const auto model : models_)
                (void)place->unload(model);
            if (drawn % 20 == 0)
                frame(s.look, drawn); // One frame without them, every second time.
            things(s.look);
        }
        frame(s.look, drawn++);
        note(s.state, s.look.target || s.look.beside == 2);
        if (s.name == "late-2" && drawn == 1 && pipeline->virtualGeometry().technique != gpu::GeometryTechnique::clusters)
            drawn = 0;
        if (drawn < s.frames || arrives(s))
            return true;
        drawn = 0;
        return false;
    }
    // Whether a shot that reads files goes on until all is there, which takes as long as the disk or the server needs. It
    // ends at the same place of the jitter as one that has everything from the start.
    [[nodiscard]] bool arrives(const Shot& s) const {
        static constexpr int MOST = 12000; // Frames. Reads of 4 ms each take about a thousand.
        const bool pieces = s.look.streams == 1 || s.look.streams == 3, images = s.look.board == 2 || s.look.board == 4;
        const unsigned waiting = (pieces ? pipeline->virtualGeometry().waiting : 0) + (images ? place->images().waiting : 0);
        if ((pieces || images) && waiting && drawn >= MOST)
            throw std::runtime_error(s.name + ": " + std::to_string(waiting) + " parts are still on their way after " + std::to_string(MOST) + " frames");
        return (pieces || images) && (waiting || (drawn - s.frames) % int(render::ViewInput{}.period));
    }
    int drawn = 0, turn = 0;
    std::string loaded = "null";
    std::string describe() const {
        std::ostringstream text;
        text << R"({"shots":[)";
        for (std::size_t i = 0; i < shots.size(); ++i)
            text << (i ? "," : "") << '"' << shots[i].name << '"';
        text << R"(],"states":{)";
        for (std::size_t i = 0; i < shots.size(); ++i)
            text << (i ? "," : "") << '"' << shots[i].name << "\":" << shots[i].state;
        text << R"(},"loaded":)" << loaded << '}';
        return text.str();
    }
};
} // namespace clustercheck
