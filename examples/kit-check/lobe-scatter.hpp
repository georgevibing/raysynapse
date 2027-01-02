// SPDX-License-Identifier: MIT
// Light under the surface of skin (MaterialLobes::scatter) on hardware. Flat panels whose light has
// an exact answer: even, or with one sharp step that a normal map draws, so that no shadow map takes
// part in it. scatterBeyond in raysynapse/render/lobes.hpp is the glow of such a step.
//   scatter, scatter-4x, scatter-pages, scatter-cascades   one sun, a constant ambient
//   scatter-lamp      the sun as a lamp far away, which takes the path of local lights
//   scatter-spot      the sun as a spotlight with a shadow page, at the precise position of narrow cones
//   scatter-late      panels without skin, or with hardly any, that get it after the first frame
//   scatter-resized   the pipeline grows from two thirds of the view
//   scatter-filtered  normal maps averaged over each pixel (Effects::filterNormals)
//   scatter-edited    64 materials join the scene after the first frame, so its tables move
//   scatter-target, scatter-target-4x   the same in a render target, shown in the window
//   scatter-full      no blur: render targets leave no memory for it. The mode says so
//   scatter-glass     behind a clear pane, which shows the finished skin
//   scatter-67        drawn at two thirds and upscaled
//   scatter-edge, scatter-unreserved, scatter-blended   no blur: the view, the pipeline and the
//                     material leave it out. Flat panels have no softer edge, so the step stays sharp
//   scatter-swapped   control: a map with red and green the wrong way round
//   scatter-fog, scatter-fog-edge   in volumetric fog, with and without the blur
//   strap-cloth, strap-skin   the shadow of a strap 8 mm above cloth and skin, in a coarse sun page
//   strap-plain       control: the same on a surface that is neither, where the edge keeps its steps
//   strap-body        that surface as a body that changes its shape, where the edge is as soft as on skin
//   strap-contact     the body with contact shadows too
// Included by main.cpp.
#pragma once
#include "lobes.hpp"

#include <raysynapse/render/lights.hpp>

namespace lobecheck {
enum ScatterFlag : unsigned {
    scatter4x = 1,
    scatterPages = 2,
    scatterCascades = 4,
    scatterLamp = 8,
    scatterLate = 16,
    scatterResized = 32,
    scatterGlass = 64,
    scatterSmall = 128,
    scatterEdge = 256,
    scatterUnreserved = 512,
    scatterBlended = 1024,
    scatterSwapped = 2048,
    scatterFog = 4096,
    scatterSpot = 8192,
    scatterEdited = 16384,
    scatterTarget = 32768,
    scatterFull = 65536,
    scatterFiltered = 131072,
    scatterStrap = 262144,
    scatterCloth = 524288,
    scatterSkin = 1048576,
    scatterContact = 2097152,
    scatterBody = 4194304,
};
struct ScatterStep {
    const char* name;
    unsigned flags;
};
constexpr std::array scatterSteps{
    ScatterStep{"scatter", 0},
    ScatterStep{"scatter-4x", scatter4x},
    ScatterStep{"scatter-pages", scatterPages},
    ScatterStep{"scatter-cascades", scatterCascades},
    ScatterStep{"scatter-lamp", scatterLamp},
    ScatterStep{"scatter-spot", scatterSpot},
    ScatterStep{"scatter-late", scatterLate},
    ScatterStep{"scatter-resized", scatterResized},
    ScatterStep{"scatter-filtered", scatterFiltered},
    ScatterStep{"scatter-edited", scatterEdited},
    ScatterStep{"scatter-target", scatterTarget | scatterEdited},
    ScatterStep{"scatter-target-4x", scatterTarget | scatterEdited | scatter4x},
    ScatterStep{"scatter-full", scatterTarget | scatterFull},
    ScatterStep{"scatter-glass", scatterGlass},
    ScatterStep{"scatter-67", scatterSmall},
    ScatterStep{"scatter-edge", scatterEdge},
    ScatterStep{"scatter-unreserved", scatterUnreserved},
    ScatterStep{"scatter-blended", scatterBlended},
    ScatterStep{"scatter-swapped", scatterSwapped},
    ScatterStep{"scatter-fog", scatterFog},
    ScatterStep{"scatter-fog-edge", scatterFog | scatterEdge},
    ScatterStep{"strap-cloth", scatterStrap | scatterCloth},
    ScatterStep{"strap-skin", scatterStrap | scatterSkin},
    ScatterStep{"strap-plain", scatterStrap},
    ScatterStep{"strap-body", scatterStrap | scatterBody},
    ScatterStep{"strap-contact", scatterStrap | scatterBody | scatterContact},
};

struct ScatterCheck {
    enum Step { even, across, down, dark };
    struct Panel {
        const char* name;
        glm::vec3 centre;
        glm::vec2 half;
        float turn = 0;  // Radians about the vertical axis.
        float thick = 0; // Metres of the box. Zero: a single sheet.
        float scale = 1; // The mesh is this much smaller and its node this much larger.
        glm::vec3 base{.8f, .55f, .42f};
        glm::vec3 distance{.01f, .005f, .0025f};
        Step step = even; // Half of the panel, or all of it, turns away from the sun.
        bool skin = true, thin = false, mapped = false, seen = true;
    };
    static constexpr glm::vec3 eye{0, 0, 4}, sun{-.75f, .25f, .6f};
    static constexpr float fov = .29f, ambient = .15f, irradiance = 5;
    // Red is the share that scatters and green the thickness. The other two must not matter.
    static constexpr std::array<std::uint8_t, 4> mapTexel{128, 64, 200, 30}, flat{128, 128, 255, 255}, away{243, 128, 182, 255};

    fs::path root;
    bool debug = false;
    render::Scene scene, straps;
    std::vector<Panel> panels;
    std::size_t first = 0, pane = 0, authored = 0; // The first panel, the pane, and how many materials.
    std::array<int, 3> normals{-1, -1, -1};
    int map = -1, swapped = -1;
    std::unique_ptr<gpu::Pipeline> pipeline;
    std::string modes; // What Pipeline::scatterMode says, by step.

    static std::vector<Panel> row() {
        const glm::vec3 brown{.28f, .14f, .09f}, wide{.008f, .012f, .004f};
        std::vector<Panel> out;
        out.push_back({.name = "even", .centre = {-.84f, .28f, 0}, .half = {.15f, .15f}});
        out.push_back({.name = "across", .centre = {-.48f, .28f, 0}, .half = {.15f, .15f}, .step = across});
        out.push_back({.name = "down", .centre = {-.12f, .28f, 0}, .half = {.15f, .15f}, .base = brown, .distance = wide, .step = down});
        out.push_back({.name = "mapped", .centre = {.24f, .28f, 0}, .half = {.15f, .15f}, .step = across, .mapped = true});
        // Touches the lit half of the last one and has no skin.
        out.push_back({.name = "stock", .centre = {.54f, .28f, 0}, .half = {.15f, .15f}, .step = across, .skin = false});
        // A lit strip of skin far in front of a dark one. No light may cross.
        out.push_back({.name = "behind", .centre = {.88f, .28f, 0}, .half = {.15f, .15f}, .step = dark});
        out.push_back({.name = "strip", .centre = {.83f, .265f, .25f}, .half = {.02f, .14f}});
        // Lit from behind, through 20 mm and 5 mm.
        out.push_back({.name = "back", .centre = {-.86f, -.28f, 0}, .half = {.19f, .15f}, .turn = 1.13f, .thick = .02f, .thin = true});
        out.push_back({.name = "back-scaled", .centre = {-.46f, -.28f, 0}, .half = {.19f, .15f}, .turn = 1.13f, .thick = .02f, .scale = 4, .thin = true});
        out.push_back({.name = "back-mapped", .centre = {-.06f, -.28f, 0}, .half = {.19f, .15f}, .turn = 1.13f, .thick = .02f, .thin = true, .mapped = true});
        out.push_back({.name = "front", .centre = {.3f, -.28f, 0}, .half = {.11f, .15f}, .thick = .02f, .thin = true});
        // The same as the first, in the shade of a board.
        out.push_back({.name = "blocked", .centre = {.86f, -.28f, 0}, .half = {.19f, .15f}, .turn = 1.13f, .thick = .02f, .thin = true});
        out.push_back({.name = "board", .centre = {.56f, -.18f, .24f}, .half = {.2f, .3f}, .turn = -.9f, .skin = false, .seen = false});
        return out;
    }

    ScatterCheck(const fs::path& directory, bool debugLayer) : root(directory), debug(debugLayer), panels(row()) {
        render::MeshBuilder b;
        for (std::size_t i = 0; i < panels.size(); ++i) {
            const auto& p = panels[i];
            const auto size = 2.f * p.half / p.scale;
            const auto mesh = b.geometry(p.thick > 0 ? faces(size, p.thick / p.scale) : render::plane(size.x, size.y));
            const auto node = b.mesh(mesh, b.material({.name = p.name}),
                                     glm::scale(place(p), glm::vec3(p.scale))).index();
            if (i == 0)
                first = node;
        }
        render::Material clear{.name = "Pane", .base = {1, 1, 1, 1}, .roughness = 0};
        clear.lobes.transmission = 1;
        clear.lobes.ior = 1;
        clear.lobes.specular = 0;
        pane = b.mesh(b.geometry(render::plane(.8f, .4f)), b.material(clear), glm::translate(glm::mat4(1), glm::vec3(-.27f, .25f, .5f))).index();
        scene = b.finish();
        authored = scene.materials.size();
        const auto add = [&](unsigned width, unsigned height, auto&& texel) {
            render::Texture t{"Skin map", width, height, 1, render::Format::rgba8, {}};
            for (unsigned y = 0; y < height; ++y)
                for (unsigned x = 0; x < width; ++x)
                    for (const auto c : texel(x, y))
                        t.bytes.push_back(c);
            scene.textures.push_back(std::move(t));
            return int(scene.textures.size() - 1);
        };
        normals = {add(256, 1, [](unsigned x, unsigned) { return x < 128 ? away : flat; }),
                   add(1, 256, [](unsigned, unsigned y) { return y < 128 ? away : flat; }), add(1, 1, [](unsigned, unsigned) { return away; })};
        map = add(1, 1, [](unsigned, unsigned) { return mapTexel; });
        swapped = add(1, 1, [](unsigned, unsigned) { return std::array{mapTexel[1], mapTexel[0], mapTexel[2], mapTexel[3]}; });
    }
    // The two large faces of a box. A lit rim would shine into the dark one.
    static render::Geometry faces(glm::vec2 size, float thick) {
        auto g = render::box(size.x, size.y, thick);
        std::vector<std::uint32_t> kept;
        for (std::size_t i = 0; i < g.indices.size(); i += 3)
            if (std::abs(g.vertices[g.indices[i]].normal.z) > .5f)
                kept.insert(kept.end(), g.indices.begin() + std::ptrdiff_t(i), g.indices.begin() + std::ptrdiff_t(i) + 3);
        g.indices = std::move(kept);
        return g;
    }
    static glm::mat4 place(const Panel& p) {
        return glm::rotate(glm::translate(glm::mat4(1), p.centre), p.turn, glm::vec3(0, 1, 0));
    }
    static render::ViewInput view() {
        return {.camera = {eye, {0, 0, -1}, fov, float(W) / H, .1f, 20}, .width = W, .height = H,
                .sampling = render::Sampling::single, .jitter = false};
    }
    static render::MaterialLobes lobes(const Panel& p) {
        render::MaterialLobes l;
        l.specular = 0; // The diffuse light alone.
        l.scatter = 1;
        l.scatterDistance = p.distance;
        l.thickness = p.thin ? p.thick / p.scale : 0;
        return l;
    }

    void release() { pipeline.reset(); }
    // The sheet has no blue and the strap has nothing else, so that a picture tells them apart. One pixel is
    // 0.74 mm and one texel of the page about 6 mm.
    void drawStrap(const ScatterStep& step) {
        constexpr float rise = .008f;
        render::MeshBuilder b;
        render::Material sheet{.name = "Sheet", .base = {.6f, .6f, 0, 1}, .roughness = 1};
        sheet.lobes.specular = 0;
        sheet.lobes.ior = 1.45f; // Keeps the control in the same program.
        if (step.flags & scatterCloth)
            sheet.lobes.sheenColour = {.1f, .1f, 0}, sheet.lobes.sheenRoughness = .5f;
        if (step.flags & scatterSkin)
            sheet.lobes.scatter = 1, sheet.lobes.scatterDistance = {.0011f, .0004f, .0002f};
        render::Material strap{.name = "Strap", .base = {0, 0, 0, 1}, .emissive = {0, 0, 1}};
        strap.unlit = true;
        // The sheet comes last, so that it can be the part of the scene that changes its shape.
        b.mesh(b.geometry(render::box(.05f, 1, rise)), b.material(strap),
               glm::rotate(glm::translate(glm::mat4(1), {.1f, 0, .5f * rise}), .105f, glm::vec3(0, 0, 1)));
        b.mesh(b.geometry(render::plane(1.2f, .8f)), b.material(sheet), glm::mat4(1));
        straps = b.finish();
        if (step.flags & scatterBody) {
            const auto& last = straps.draws.back();
            const auto used = std::span(straps.indices).subspan(last.firstIndex, last.indexCount);
            straps.deform = {.firstDraw = unsigned(straps.draws.size() - 1), .firstVertex = std::ranges::min(used)};
        }
        gpu::Config config{.width = W, .height = H, .shaderDirectory = root / "shaders", .canvas = "#view", .repeatable = true};
        config.debug = debug;
        gpu::Quality quality{.photometric = true, .shadowPages = 1, .pageSize = 256};
        quality.lobes = true;
        quality.contactShadows = step.flags & scatterContact;
        pipeline = std::make_unique<gpu::Pipeline>(straps, config, quality);
        pipeline->setSunCascades(1, 1.2f);
        gpu::Lighting light;
        light.direction = glm::normalize(glm::vec3(1, .3f, 1));
        light.radiance = glm::vec3(irradiance);
        light.ambient = glm::vec3(0);
        light.clear = {0, 0, 0, 1};
        auto input = view();
        input.camera = {{0, 0, 1}, {0, 0, -1}, fov, float(W) / H, .1f, 1.2f};
        input.camera.orthoHeight = .4f;
        input.cut = true;
        gpu::Effects effects{.extent = 1.4f, .indirect = 0, .feedback = 0, .reflections = 0, .samples = 1};
        effects.contactShadows.enabled = quality.contactShadows;
        pipeline->draw(input, light, effects);
        modes += std::string(modes.empty() ? "" : ",") + '"' + step.name + "\":\"none\"";
    }
    void draw(const ScatterStep& step) {
        pipeline.reset();
        if (step.flags & scatterStrap)
            return drawStrap(step);
        scene.materials.resize(authored); // Without what an edit added.
        const auto flags = step.flags;
        for (std::size_t i = 0; i < panels.size(); ++i) {
            const auto& p = panels[i];
            auto& m = scene.materials[scene.draws[first + i].material];
            m = {.name = p.name, .base = {p.base, 1}, .roughness = 1};
            m.normal = p.step == even ? -1 : normals[p.step - across];
            m.lobes.specular = 0;
            if (p.skin) {
                m.lobes = lobes(p);
                m.lobes.scatterMap = !p.mapped ? -1 : flags & scatterSwapped ? swapped : map;
                m.blend = flags & scatterBlended;
            }
        }
        scene.nodes[pane].visible = flags & scatterGlass;
        scene.updateWorld();

        gpu::Config config{.width = W, .height = H, .shaderDirectory = root / "shaders", .canvas = "#view", .repeatable = true};
        if (flags & scatterResized)
            config.width = smallW, config.height = smallH;
        if (flags & scatterFull)
            config.reservedMiB = 1u << 20; // Nothing is free on a device that reports its memory. In a browser the targets below fill the budget.
        config.debug = debug;
        gpu::Quality quality{.shadowResolution = 2048, .photometric = true};
        quality.lobes = true;
        quality.scatterBlur = !(flags & scatterUnreserved);
        quality.sceneSamples = flags & scatter4x ? 4 : 1;
        quality.shadowPages = flags & scatterPages ? 24 : flags & (scatterCascades | scatterSpot) ? 4 : 0;
        if (flags & scatterSpot)
            quality.pageSize = 1024;
        if (flags & scatterSmall)
            quality.temporalScale = gpu::TemporalScale::percent67;
        if (flags & scatterFog)
            quality.fogTile = 8;
        const auto finished = scene.materials;
        if (flags & scatterLate)
            for (std::size_t i = 0; i < panels.size(); ++i) {
                auto& l = scene.materials[scene.draws[first + i].material].lobes;
                l.scatter = 0;
                if (l.scatterMap >= 0) // A map has to be there from the start.
                    l.scatter = .01f;
                l.thickness = 0;
            }
        pipeline = std::make_unique<gpu::Pipeline>(scene, config, quality);
        if (flags & scatterPages) {
            render::shadows::Options options;
            options.directional = true;
            options.bias = .002f;
            pipeline->setShadowPages(options);
        }
        if (flags & scatterCascades)
            pipeline->setSunCascades(3, 8);
        gpu::Lighting light;
        light.direction = glm::normalize(sun);
        light.radiance = glm::vec3(irradiance);
        light.ambient = glm::vec3(ambient);
        light.clear = {0, 0, 0, 1};
        if (flags & scatterLamp) {
            constexpr float distance = 4000;
            const std::array lamps{render::lights::Light{.position = glm::normalize(sun) * distance,
                                                         .intensity = glm::vec3(irradiance * distance * distance)}};
            pipeline->setLights(lamps);
            light.radiance = glm::vec3(0);
        }
        if (flags & scatterSpot) {
            constexpr float distance = 200;
            const auto way = glm::normalize(sun);
            const std::array lamps{render::lights::Light{.position = way * distance, .intensity = glm::vec3(irradiance * distance * distance),
                                                         .direction = -way, .outer = .0075f, .inner = .007f}};
            pipeline->setLights(lamps, {.reconstructSpots = true});
            render::shadows::Options options;
            options.lights = {0};
            options.divisions = 1;
            options.bias = .002f;
            pipeline->setShadowPages(options);
            light.radiance = glm::vec3(0);
        }
        gpu::Effects effects{.extent = 1.4f, .indirect = 0, .feedback = 0, .reflections = 0, .samples = 1};
        effects.bias = .001f;
        effects.penumbra = 0;
        effects.scatterBlur = !(flags & scatterEdge);
        effects.filterNormals = bool(flags & scatterFiltered);
        if (flags & scatterFog)
            effects.fog.extinction = .1f;
        auto input = view();
        if (flags & scatterLate) {
            pipeline->draw(input, light, effects);
            std::ranges::copy(finished, scene.materials.begin());
        }
        if (flags & scatterResized) {
            input.width = smallW, input.height = smallH;
            pipeline->draw(input, light, effects);
            pipeline->resize(W, H);
            input = view();
        }
        if (flags & scatterSmall)
            input.sampling = render::Sampling::temporal, input.jitter = true;
        if (flags & scatterTarget) {
            // Together the three leave 6 of the 768 MiB. The blur of the first needs 17.
            constexpr std::array shapes{gpu::RenderTarget{W, H}, gpu::RenderTarget{4096, 4096}, gpu::RenderTarget{1920, 1400}};
            pipeline->setTargets(std::span(shapes).first(flags & scatterFull ? 3 : 1));
            gpu::Hud hud;
            hud.target(0, {0, 0, float(W), float(H)});
            const auto before = pipeline->targetStorage(0);
            for (int i = 0; i < (flags & scatterEdited ? 2 : 1); ++i) {
                if (i)
                    append();
                pipeline->renderTo(0, input, light, effects);
                pipeline->present(hud);
            }
            if ((pipeline->targetStorage(0) > before) == bool(flags & scatterFull))
                throw std::runtime_error(std::string(step.name) + ": targetStorage does not count the blur");
        } else if (flags & scatterEdited) {
            pipeline->draw(input, light, effects);
            append();
        }
        for (int i = 0; !(flags & scatterTarget) && i < (flags & scatterSmall ? 48 : flags & scatterFog ? 8 : 1); ++i) {
            input.time = float(i) / 60;
            input.cut = i == 0;
            pipeline->draw(input, light, effects);
        }
        constexpr std::array words{"none", "edge", "blur"};
        modes += std::string(modes.empty() ? "" : ",") + '"' + step.name + "\":\"" + words[std::size_t(pipeline->scatterMode())] + '"';
    }
    void append() {
        for (int i = 0; i < 64; ++i)
            scene.materials.push_back({.name = "Later"});
        (void)pipeline->edit({});
    }
    std::string describe() const { return "{" + modes + "}"; }

    // ---- CPU reference -----------------------------------------------------------------
    static glm::dvec3 normal(const std::array<std::uint8_t, 4>& t) {
        return glm::normalize(glm::dvec3(t[0], t[1], t[2]) / 255. * 2. - 1.);
    }
    struct Reference {
        bool blur = true, shade = true;
        double wider = 1;
    };
    // Red of the mask is the panel, counted from one.
    void reference(const fs::path& out, Reference how) const {
        using namespace render::lobes;
        Image colour, mask;
        const auto input = view();
        const glm::dvec3 l = glm::normalize(glm::dvec3(sun));
        struct Hit {
            std::size_t panel;
            glm::dvec2 at;
        };
        const auto hit = [&](double x, double y) {
            std::optional<Hit> best;
            double nearest = 1e9;
            const auto ray = input.camera.ray(float(x / W), float(y / H));
            for (std::size_t i = 0; i < panels.size(); ++i) {
                const auto& p = panels[i];
                const glm::dvec3 side(std::cos(p.turn), 0, -std::sin(p.turn)), n(std::sin(p.turn), 0, std::cos(p.turn));
                const glm::dvec3 o = glm::dvec3(ray->origin) - glm::dvec3(p.centre) - n * (.5 * p.thick), d(ray->direction);
                const double t = -glm::dot(o, n) / glm::dot(d, n);
                const glm::dvec2 at(glm::dot(o + t * d, side), (o + t * d).y);
                if (t > 0 && t < nearest && std::abs(at.x) < p.half.x && std::abs(at.y) < p.half.y)
                    nearest = t, best = Hit{i, at};
            }
            return best;
        };
        for (unsigned y = 0; y < H; ++y)
            for (unsigned x = 0; x < W; ++x) {
                const auto here = hit(x + .5, y + .5);
                if (!here)
                    continue;
                const auto& p = panels[here->panel];
                const glm::dvec3 base(p.base), n(std::sin(p.turn), 0, std::cos(p.turn));
                const glm::dvec3 distance = glm::dvec3(p.distance) * how.wider;
                const double share = p.mapped ? mapTexel[0] / 255. : 1, facing = glm::dot(n, l);
                // Diffuse light without its colour, before it spreads.
                const auto lit = [&](bool turned) {
                    const auto bent = p.step == even ? n : normal(turned ? away : flat); // Those panels face the camera.
                    return irradiance * std::max(glm::dot(bent, l), 0.) / pi + ambient;
                };
                // Metres from the step to the lit side.
                const double s = p.step == across ? here->at.x : p.step == down ? -here->at.y : p.step == dark ? -1 : 1;
                glm::dvec3 light(lit(s < 0));
                if (p.skin && how.blur && (p.step == across || p.step == down))
                    for (int c = 0; c < 3; ++c) {
                        const double beyond = scatterBeyond(std::abs(s) / distance[c]);
                        const double spread = glm::mix(lit(true), lit(false), s > 0 ? 1 - beyond : beyond);
                        light[c] = glm::mix(light[c], spread, share);
                    }
                if (p.thin) {
                    const double metres = p.thick * (p.mapped ? mapTexel[1] / 255. : 1);
                    if (facing > 0)
                        light = irradiance * facing / pi * glm::mix(glm::dvec3(1), scatterKept(distance, metres, base), share) + double(ambient);
                    else
                        light = glm::dvec3(ambient);
                }
                glm::dvec3 hdr = base * light;
                if (p.thin && facing < 0 && !(how.shade && std::string_view(p.name) == "blocked"))
                    hdr += scatterThrough(distance, p.thick * (p.mapped ? mapTexel[1] / 255. : 1)) * (irradiance * -facing / pi * share);
                colour.set(x, y, display(hdr));
                // Four pixels in from every outline.
                bool inside = p.seen;
                for (const auto& [u, v] : {std::pair{-4, 0}, {4, 0}, {0, -4}, {0, 4}, {-4, -4}, {4, 4}, {-4, 4}, {4, -4}}) {
                    const auto next = hit(x + .5 + u, y + .5 + v);
                    inside = inside && next && next->panel == here->panel;
                }
                if (inside)
                    mask.set(x, y, {float(here->panel + 1) / 255.f, 0, 0});
            }
        colour.write(out);
        auto maskPath = out;
        mask.write(maskPath.replace_extension(".mask.ppm"));
    }
    void references(const fs::path& out) const {
        reference(out / "scatter.ppm", {});
        reference(out / "scatter-lamp.ppm", {.shade = false}); // A lamp here casts no shadow.
        reference(out / "scatter-edge.ppm", {.blur = false});
        reference(out / "scatter-wider.ppm", {.wider = 1.5});
        std::ofstream names(out / "scatter-panels.json");
        names << '[';
        for (std::size_t i = 0; i < panels.size(); ++i)
            names << (i ? "," : "") << '"' << panels[i].name << '"';
        names << ']';
    }
};
} // namespace lobecheck
