// SPDX-License-Identifier: MIT
// Material lobes with GPU skinning in one pipeline (S6, GPU skinning round). The skinning
// shader writes the posed vertex stream that every program reads. The lobe factors travel in
// the free row and column of Instance::inverseTranspose. The colour, light and caster programs
// must see both.
//
// The starter robot walks on a Stage. Stage::Skin::gpu poses it with Quality::skinning, and
// Stage::Skin::cpu gives the reference. It stands on a stock ground beside a sheen sphere and an
// anisotropic sphere at the row positions, with a clear pane in front of half of it. Its own
// materials are stock, or "Shell" given transmission 1 and "Cream" given sheen (the lobed parts).
//   a. The character beside lobed objects: 1x and 4x, sun map and cascades.
//   b. The lobed parts at three poses, posed on the GPU and on the CPU (a static copy).
//   c. Their shadows on the ground from above, on the sun map, pages and cascades.
//   d. 30 frames of the clip with colour history, lobed and with lobes off.
// Mask frames draw the robot unlit: Shell red, Cream green, the rest blue. check.mjs --lobes
// compares them (lobes.mjs, skin). Included by main.cpp.
#pragma once
#include "lobes.hpp"

#include <engine/stage/stage.hpp>

#include <fstream>
#include <iterator>
#include <sstream>

namespace lobecheck {
enum SkinFlag : unsigned {
    skinMsaa = 1,
    skinCascades = 2,
    skinPages = 4,
    skinPane = 8,
    skinLobesOff = 16,
    skinCpu = 32,
    skinLobed = 64, // Shell glass, Cream sheen.
    skinMask = 128,
    skinOverhead = 256,
    skinHideShell = 512, // Shell drawn blended at alpha 0: no colour and no shadow.
    skinHideCream = 1024,
    skinMotion = 2048, // Temporal sampling with jitter and colour history; the close view.
    skinObjects = 4096, // The sheen and anisotropic spheres.
    skinTinted = 8192,  // The pane tinted to 85%: the control for the pane comparison.
    skinEye = 16384,    // Shell and Cream are the iris of an eye, wherever their texture coordinates lie in it.
    skinHair = 32768,   // Shell and Cream are hair.
};
struct SkinStep {
    std::string name;
    unsigned flags;
    float time; // Seconds into Walk.
};
constexpr float skinPoseA = .4f, skinPoseOther = .9f;
constexpr std::array<float, 3> skinPoses{.25f, .6f, .95f};
constexpr unsigned motionFrames = 30;
constexpr float motionStart = .3f;

inline std::vector<SkinStep> skinSteps() {
    std::vector<SkinStep> out;
    for (const unsigned samples : {0u, unsigned(skinMsaa)})
        for (const unsigned sun : {0u, unsigned(skinCascades)}) {
            const std::string name = std::string("skin-a") + (samples ? "-4x" : "") + (sun ? "-cascades" : "");
            const unsigned base = samples | sun | skinObjects;
            out.push_back({name, base | skinPane, skinPoseA});
            out.push_back({name + "-bare", base, skinPoseA});
            out.push_back({name + "-off", base | skinLobesOff, skinPoseA});
            out.push_back({name + "-mask", (samples | sun) | skinMask, skinPoseA});
        }
    // Controls: the pane tinted, and the character at another moment of the clip.
    out.push_back({"skin-a-tinted", skinObjects | skinPane | skinTinted, skinPoseA});
    out.push_back({"skin-a-moved-off", skinObjects | skinLobesOff, skinPoseOther});
    for (std::size_t k = 0; k < skinPoses.size(); ++k) {
        const std::string name = "skin-b" + std::to_string(k);
        out.push_back({name, skinLobed, skinPoses[k]});
        out.push_back({name + "-mask", skinMask, skinPoses[k]});
        out.push_back({name + "-stock", 0, skinPoses[k]});
    }
    for (std::size_t k = 0; k < skinPoses.size(); ++k)
        out.push_back({"skin-b" + std::to_string(k) + "-cpu", skinCpu | skinLobed, skinPoses[k]});
    // The axis of an eye comes from the posed normal and tangent alone.
    out.push_back({"skin-e", skinEye, skinPoses[1]});
    out.push_back({"skin-e-cpu", skinCpu | skinEye, skinPoses[1]});
    // So does the direction of the strands, and how much they bend.
    out.push_back({"skin-h", skinHair, skinPoses[1]});
    out.push_back({"skin-h-cpu", skinCpu | skinHair, skinPoses[1]});
    out.push_back({"skin-b1-4x-cascades", skinMsaa | skinCascades | skinLobed, skinPoses[1]});
    out.push_back({"skin-b1-4x-cascades-mask", skinMsaa | skinCascades | skinMask, skinPoses[1]});
    out.push_back({"skin-b1-4x-cascades-cpu", skinCpu | skinMsaa | skinCascades | skinLobed, skinPoses[1]});
    for (const auto& [sun, flag] : {std::pair{"map", 0u}, std::pair{"pages", unsigned(skinPages)},
                                    std::pair{"cascades", unsigned(skinCascades)}}) {
        const std::string name = std::string("skin-c-") + sun;
        const unsigned base = flag | skinOverhead;
        out.push_back({name, base | skinLobed, skinPoses[1]});
        out.push_back({name + "-stock", base, skinPoses[1]});
        out.push_back({name + "-no-shell", base | skinHideShell, skinPoses[1]});
        out.push_back({name + "-no-cream", base | skinHideCream, skinPoses[1]});
        out.push_back({name + "-moved", base | skinLobed, skinPoseOther});
        out.push_back({name + "-mask", base | skinMask, skinPoses[1]});
        out.push_back({name + "-cpu", base | skinCpu | skinLobed, skinPoses[1]});
    }
    for (const unsigned off : {0u, unsigned(skinLobesOff)})
        for (unsigned i = 0; i < motionFrames; ++i)
            out.push_back({std::string("skin-d") + (off ? "-off-" : "-") + std::to_string(i),
                           skinMotion | skinLobed | off, motionStart + float(i) / 30});
    for (unsigned i = 0; i < motionFrames; ++i)
        out.push_back({"skin-d-mask-" + std::to_string(i), skinMotion | skinMask, motionStart + float(i) / 30});
    return out;
}

// One Stage and its static models. A Stage poses on the CPU or the GPU for its whole life.
struct SkinWorld {
    stage::Stage world;
    stage::Model robotModel;
    stage::Object robot, ground, sheenBall, brushedBall, pane, tinted;
    std::vector<render::Material> original;
    SkinWorld(std::span<const std::byte> rig, stage::Skin skin, const glm::mat4& place)
        : world({.vertexBytes = 16u << 20, .indexBytes = 8u << 20, .textureBytes = 8u << 20, .draws = 256,
                 .materials = 64},
                skin) {
        if ((skin == stage::Skin::gpu) != (world.skinning() != nullptr))
            throw std::logic_error("The Stage does not pose where the step asks");
        robotModel = world.load(rig, "Robot");
        for (const char* name : {"Shell", "Cream"})
            if (!world.material(robotModel, name))
                throw std::runtime_error(std::string("The robot has no material ") + name);
        const auto mats = world.materials(robotModel);
        original.assign(mats.begin(), mats.end());
        glm::vec3 lo, hi;
        if (!world.bounds(robotModel, world.clip(robotModel, "Idle"), 0, lo, hi))
            throw std::runtime_error("The robot has no Idle pose");
        const glm::vec3 foot((lo.x + hi.x) / 2, lo.y, (lo.z + hi.z) / 2);
        const auto fit = glm::translate(glm::scale(glm::mat4(1), glm::vec3(1.48f / (hi.y - lo.y))), -foot);
        robot = world.spawn(robotModel, place * fit);
        if (!world.play(robot, "Walk", true, 0))
            throw std::runtime_error("The robot has no Walk clip");
        const auto add = [&](render::Geometry geometry, const render::Material& m, const glm::mat4& at) {
            render::MeshBuilder b;
            (void)b.mesh(b.geometry(std::move(geometry)), b.material(m), at);
            return world.spawn(world.load(b.finish(), m.name));
        };
        const auto rows = balls(false);
        const auto ball = [&](std::size_t i) {
            render::Material m{.name = rows[i].name, .base = {rows[i].base, 1}, .roughness = rows[i].roughness,
                               .metallic = rows[i].metal};
            m.lobes = rows[i].lobes;
            return add(render::sphere(radius, 192, 96), m, glm::translate(glm::mat4(1), centre(i)));
        };
        ground = add(render::plane(16, 12), {.name = "Ground", .base = {.45f, .45f, .42f, 1}, .roughness = .9f},
                     glm::translate(glm::mat4(1), glm::vec3(0, -radius, -1)) *
                         glm::rotate(glm::mat4(1), -glm::half_pi<float>(), glm::vec3(1, 0, 0)));
        sheenBall = ball(1);
        brushedBall = ball(2);
        render::Material clear{.name = "Clear pane", .base = {1, 1, 1, 1}, .roughness = 0};
        clear.lobes.transmission = 1;
        clear.lobes.specular = 0; // No reflection: the pane passes the scene behind it unchanged.
        const auto at = glm::translate(glm::mat4(1), paneCentre);
        pane = add(render::plane(paneWidth, paneHeight), clear, at);
        clear.name = "Tinted pane";
        clear.base = {.85f, .85f, .85f, 1};
        tinted = add(render::plane(paneWidth, paneHeight), clear, at);
    }
    static constexpr glm::vec3 paneCentre{1.75f, .05f, .9f};
    static constexpr float paneWidth = .8f, paneHeight = 1;

    void dress(unsigned flags) {
        auto mats = world.materials(robotModel);
        std::ranges::copy(original, mats.begin());
        for (auto& m : mats) {
            const bool shell = m.name == "Shell", cream = m.name == "Cream";
            if (flags & skinMask) {
                m = {.name = m.name, .base = {shell ? 1.f : 0.f, cream ? 1.f : 0.f, shell || cream ? 0.f : 1.f, 1},
                     .unlit = true};
                continue;
            }
            if (flags & skinLobed) {
                if (shell)
                    m.lobes.transmission = 1;
                if (cream) {
                    m.lobes.sheenColour = {.9f, .7f, .8f};
                    m.lobes.sheenRoughness = .5f;
                }
            }
            if ((flags & skinEye) && (shell || cream)) {
                m.lobes.ior = 1.336f;
                m.lobes.iris = .5f;
            }
            if ((flags & skinHair) && (shell || cream)) {
                m.lobes.ior = 1.55f;
                m.lobes.hair = .02f;
            }
            if ((shell && (flags & skinHideShell)) || (cream && (flags & skinHideCream))) {
                m.blend = true;
                m.base.a = 0;
            }
        }
        const bool mask = flags & skinMask, objects = (flags & skinObjects) && !mask;
        (void)world.show(ground, !mask);
        (void)world.show(sheenBall, objects);
        (void)world.show(brushedBall, objects);
        (void)world.show(pane, objects && (flags & skinPane) && !(flags & skinTinted));
        (void)world.show(tinted, objects && (flags & skinPane) && (flags & skinTinted));
    }
    void pose(float seconds) {
        auto* player = world.player(robot);
        if (!player || !player->seek(seconds))
            throw std::runtime_error("The robot cannot seek to " + std::to_string(seconds) + " s");
        (void)world.update(0);
    }
};

struct SkinCheck {
    static constexpr glm::vec3 robotAt{1.5f, -radius, -.2f};
    static glm::mat4 place() {
        return glm::translate(glm::mat4(1), robotAt) * glm::rotate(glm::mat4(1), -.5f, glm::vec3(0, 1, 0));
    }
    static render::ViewInput overheadView() {
        // From behind and above: the sun casts the robot's shadow towards -x and -z.
        const glm::vec3 eye = robotAt + glm::vec3(-.3f, 4, -4.2f), target = robotAt + glm::vec3(-.4f, 0, -.9f);
        return {.camera = {eye, glm::normalize(target - eye), .7f, float(W) / H, .1f, 60},
                .width = W, .height = H, .sampling = render::Sampling::single, .jitter = false};
    }
    static render::ViewInput motionView() {
        const glm::vec3 eye = robotAt + glm::vec3(0, 1.2f, 3.2f), target = robotAt + glm::vec3(0, .75f, 0);
        return {.camera = {eye, glm::normalize(target - eye), .6f, float(W) / H, .1f, 40},
                .width = W, .height = H, .sampling = render::Sampling::temporal, .jitter = true};
    }
    static render::ViewInput viewFor(unsigned flags) {
        if (flags & skinOverhead)
            return overheadView();
        if (flags & skinMotion) {
            auto v = motionView();
            if (flags & skinMask)
                v.sampling = render::Sampling::single, v.jitter = false;
            return v;
        }
        return Check::rowView();
    }

    fs::path root;
    bool debug = false;
    std::vector<std::byte> rig;
    std::unique_ptr<SkinWorld> gpuWorld, cpuWorld;
    std::unique_ptr<gpu::Pipeline> pipeline;
    std::optional<unsigned> current;

    static std::vector<std::byte> read(const fs::path& path) {
        std::ifstream in(path, std::ios::binary);
        if (!in)
            throw std::runtime_error("Cannot read " + path.string());
        std::vector<char> bytes((std::istreambuf_iterator<char>(in)), {});
        std::vector<std::byte> out(bytes.size());
        std::memcpy(out.data(), bytes.data(), bytes.size());
        return out;
    }
    SkinCheck(const fs::path& directory, const fs::path& rigPath, bool debugLayer)
        : root(directory), debug(debugLayer), rig(read(rigPath)) {}

    void release() {
        pipeline.reset();
        current.reset();
    }
    SkinWorld& worldFor(unsigned flags) {
        auto& slot = flags & skinCpu ? cpuWorld : gpuWorld;
        if (!slot)
            slot = std::make_unique<SkinWorld>(rig, flags & skinCpu ? stage::Skin::cpu : stage::Skin::gpu, place());
        return *slot;
    }
    // The CPU reference: a copy of the scene of the Stage that poses on the CPU, drawn as static
    // geometry. A Stage that poses on the CPU writes each vertex's previous position into its
    // colour for packed motion, so the copy gives the robot's vertices their rest colour back
    // and says that no draw in it is packed. Its own pipeline, built per step.
    std::unique_ptr<render::Scene> frozen;
    struct FrozenPolicy { // The Stage's places and looks, for the copy of its scene.
        stage::Policy stage;
        void begin(const render::FrameView& v, const render::Frustum& f) const { stage.begin(v, f); }
        const glm::mat4& world(const render::Scene& s, unsigned id) const { return stage.world(s, id); }
        void configure(unsigned id, const render::Material& m, render::DrawStyle& style) const {
            stage.configure(id, m, style);
        }
    };
    void freeze(SkinWorld& w) {
        const auto* rest = w.world.rig(w.robotModel);
        if (!rest || std::ranges::any_of(rest->vertices, [](const render::Vertex& v) {
                return glm::vec3(v.color) != glm::vec3(1);
            }))
            throw std::runtime_error("The CPU reference expects a robot without vertex colours");
        frozen = std::make_unique<render::Scene>(w.world.scene());
        const auto first = frozen->deform.firstVertex;
        if (first == UINT32_MAX)
            throw std::runtime_error("The CPU Stage has no posed vertices");
        for (auto v = frozen->vertices.begin() + first; v != frozen->vertices.end(); ++v)
            v->color = glm::vec4(1, 1, 1, v->color.w);
        // The tail stays marked, because a posed body has softer shadow edges than a model that stands still.
        frozen->deform = {.firstDraw = frozen->deform.firstDraw, .firstVertex = first};
        frozen->packedMotion = false;
        frozen->poser = nullptr;
    }
    void use(unsigned flags, render::Scene& scene, const render::Skinning* skinning) {
        const unsigned key = flags & (skinMsaa | skinCascades | skinPages | skinLobesOff | skinCpu | skinMotion);
        if (current == key && pipeline && !(flags & skinCpu))
            return;
        pipeline.reset();
        gpu::Config config{.width = W, .height = H, .shaderDirectory = root / "shaders", .canvas = "#view", .repeatable = true};
        config.debug = debug;
        gpu::Quality quality{.photometric = true};
        quality.lobes = !(flags & skinLobesOff);
        quality.skinning = skinning;
        if (flags & skinMsaa)
            quality.sceneSamples = 4;
        if (flags & skinPages)
            quality.shadowPages = 24;
        if (flags & skinCascades)
            quality.shadowPages = 4;
        pipeline = std::make_unique<gpu::Pipeline>(scene, config, quality);
        if (flags & skinPages) {
            render::shadows::Options options;
            options.directional = true;
            options.bias = .01f;
            pipeline->setShadowPages(options);
        }
        if (flags & skinCascades)
            pipeline->setSunCascades(3, 40);
        current = key;
    }

    void draw(const SkinStep& step) {
        auto& w = worldFor(step.flags);
        const bool cpu = step.flags & skinCpu;
        // A pipeline borrows its scene: the previous one goes first.
        if (cpu || (current && (*current & skinCpu)))
            release();
        w.dress(step.flags);
        w.pose(step.time);
        if (cpu) {
            freeze(w);
            use(step.flags, *frozen, nullptr);
        } else {
            use(step.flags, w.world.scene(), w.world.skinning());
            (void)w.world.sync(*pipeline);
        }
        gpu::Lighting light;
        light.direction = Check::sunDirection;
        light.radiance = Check::sunRadiance;
        light.ambient = Check::ambient;
        light.clear = {step.flags & skinMask ? glm::vec3(0) : Check::clear, 1};
        gpu::Effects effects{.extent = 8, .indirect = 0, .feedback = 0, .reflections = 0, .samples = 1};
        // Posed on the GPU, as the starter and the games draw: posed models report how they moved
        // (packed motion in the vertex colour). The static CPU reference has no packed draws, so
        // lobe factors lost on the packed path show against it. The first CPU reference drew the
        // CPU Stage itself, packed too, and a colour program that dropped the lobes of packed
        // draws passed: both lost them alike.
        // Infer packed motion from the live skin. Keep the frozen control explicitly unpacked.
        if (cpu)
            effects.packedMotion = false;
        if ((step.flags & skinMotion) && !(step.flags & skinMask))
            effects.feedback = .9f;
        if (cpu)
            pipeline->draw(viewFor(step.flags), light, effects, FrozenPolicy{w.world.policy()});
        else
            pipeline->draw(viewFor(step.flags), light, effects, w.world.policy());
    }

    // The pane in the row view. Red 50: 4 px inside its edges. Blue 1: within 6 px of it.
    static Image paneMask() {
        const auto view = Check::rowView();
        std::vector<std::uint8_t> on(W * H);
        const glm::dvec3 c(SkinWorld::paneCentre);
        for (unsigned y = 0; y < H; ++y)
            for (unsigned x = 0; x < W; ++x) {
                const auto ray = view.camera.ray((x + .5f) / W, (y + .5f) / H);
                if (!ray || std::abs(ray->direction.z) < 1e-9)
                    continue;
                const glm::dvec3 o(ray->origin), d(ray->direction);
                const double t = (c.z - o.z) / d.z;
                const glm::dvec3 p = o + t * d;
                on[y * W + x] = t > 0 && std::abs(p.x - c.x) <= SkinWorld::paneWidth / 2 &&
                                std::abs(p.y - c.y) <= SkinWorld::paneHeight / 2;
            }
        const auto all = [&](int x, int y, int r, bool want) {
            for (int dy = -r; dy <= r; ++dy)
                for (int dx = -r; dx <= r; ++dx) {
                    const int u = std::clamp(x + dx, 0, int(W) - 1), v = std::clamp(y + dy, 0, int(H) - 1);
                    if (bool(on[std::size_t(v) * W + std::size_t(u)]) != want)
                        return false;
                }
            return true;
        };
        Image out;
        for (unsigned y = 0; y < H; ++y)
            for (unsigned x = 0; x < W; ++x)
                out.set(x, y, {all(int(x), int(y), 4, true) ? 50 / 255.f : 0, 0,
                               all(int(x), int(y), 6, false) ? 0 : 1 / 255.f});
        return out;
    }
    std::string describe() const {
        std::ostringstream s;
        s << "{\"poseA\":" << skinPoseA << ",\"poseOther\":" << skinPoseOther << ",\"poses\":[" << skinPoses[0]
          << ',' << skinPoses[1] << ',' << skinPoses[2] << "],\"motionFrames\":" << motionFrames << "}";
        return s.str();
    }
};
} // namespace lobecheck
