// Noninteractive GPU skinning correctness probe. Two procedural actors are posed
// identically with animation::skinRange (CPU reference) and with Quality::skinning
// (GPU palettes). check.mjs compares the ordered captures.
#include <raysynapse/animation/skin-range.hpp>
#include <raysynapse/animation/skinning.hpp>
#include <raysynapse/device/pipeline.hpp>
#include <raysynapse/render/skinning.hpp>
#include <glm/ext/matrix_transform.hpp>
#include <glm/gtc/constants.hpp>
#include <glm/gtc/quaternion.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <limits>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>
#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
#endif

namespace {
namespace fs = std::filesystem;
using namespace raysynapse;

constexpr unsigned WIDTH = 640, HEIGHT = 360;
#ifdef __EMSCRIPTEN__
// Recorded from the active setup and pipeline before the first pose.
unsigned weightRows{}, restRows{}, skinBytes{};
#endif

// Clip seconds per actor: 0 rest, 1 moved, 2 opposite. Frame 3 holds frame 2
// without publishing, 4 changes only the first actor, 5 returns to rest and 6
// repeats frame 1 after more frames than a device keeps in flight.
// Keep in sync with check.mjs.
constexpr std::array<std::array<float, 2>, 7> SCHEDULE{
    {{0, 0}, {1, 1}, {2, 2}, {2, 2}, {1, 2}, {0, 0}, {1, 1}}};
// Motion mode only: this frame sets ViewInput::cut, so it must report no motion.
constexpr unsigned CUT = 5;

struct Shape {
    float height, bottom, top;     // length along +Y and end radii
    glm::vec2 section;             // elliptical cross-section scale
    float bump;                    // one-sided swelling on +X keeps the silhouette asymmetric
    unsigned rings, sides, bones;
    std::array<unsigned, 8> lanes; // influence slot per bone; the last bone uses slot 7
    glm::vec3 lower, upper;        // vertex colour gradient
    float sign;                    // direction of the moved pose
};

glm::vec4 key(glm::quat q) {
    return {q.x, q.y, q.z, q.w};
}
glm::vec4 turn(float degrees, glm::vec3 axis) {
    return key(glm::angleAxis(glm::radians(degrees), glm::normalize(axis)));
}

// A closed tapered column skinned to a bone chain along +Y, with a synthetic clip.
animation::Rig makeRig(const Shape& s) {
    if (s.bones < 2 || s.bones > s.lanes.size() || s.lanes[s.bones - 1] != 7 || s.rings < 2 || s.sides < 3)
        throw std::invalid_argument("Invalid probe shape");
    animation::Rig rig;
    const float step = s.height / float(s.bones);
    for (unsigned b = 0; b < s.bones; ++b) {
        rig.bones.push_back(
            {"joint" + std::to_string(b), int(b) - 1, {.translation = {0, b ? step : 0.f, 0}}});
        rig.bindings.push_back({b, glm::translate(glm::mat4(1), {0, -step * float(b), 0})});
    }
    const auto add = [&](glm::vec3 p, glm::vec3 n, glm::vec2 uv, glm::vec3 t) {
        const float h = std::clamp(p.y / s.height, 0.f, 1.f);
        rig.vertices.push_back({p, n, uv, glm::vec4(t, 1), glm::vec4(glm::mix(s.lower, s.upper, h), 1)});
        // The longer chain blends five to eight distinct joints per vertex.
        // The original chains still blend at most four in sparse slots.
        const float reach = s.bones == 8 ? 5.5f : 1.6f;
        std::array<float, 8> w{};
        float sum = 0;
        for (unsigned b = 0; b < s.bones; ++b) {
            const float d = std::max(0.f, 1 - std::abs(p.y / step - float(b)) / reach);
            sum += w[b] = d * d;
        }
        animation::Influence f{};
        for (unsigned b = 0; b < s.bones; ++b)
            if (w[b] > 0) {
                f.bindings[s.lanes[b]] = b;
                f.weights[s.lanes[b]] = w[b] / sum;
            }
        rig.influences.push_back(f);
    };
    const float pi = glm::pi<float>();
    for (unsigned r = 0; r < s.rings; ++r) {
        const float t = float(r) / float(s.rings - 1), y = t * s.height;
        const float g = std::exp(-std::pow((t - .62f) / .14f, 2.f));
        for (unsigned k = 0; k < s.sides; ++k) {
            const float a = 2 * pi * float(k) / float(s.sides), c = std::cos(a), sn = std::sin(a);
            const float radius = glm::mix(s.bottom, s.top, t) * (1 + s.bump * g * std::max(c, 0.f));
            add({s.section.x * radius * c, y, s.section.y * radius * sn},
                glm::normalize(glm::vec3(c / s.section.x, 0, sn / s.section.y)),
                {float(k) / float(s.sides), t},
                glm::normalize(glm::vec3(-sn * s.section.x, 0, c * s.section.y)));
        }
    }
    add({0, 0, 0}, {0, -1, 0}, {.5f, 0}, {1, 0, 0});
    add({0, s.height, 0}, {0, 1, 0}, {.5f, 1}, {1, 0, 0});

    using animation::Channel;
    animation::Clip clip{"probe", 2, {}};
    const auto track = [&](Channel channel, unsigned bone, std::array<glm::vec4, 3> values) {
        clip.tracks.push_back(
            {channel, bone, animation::Interpolation::linear, {0, 1, 2}, {values.begin(), values.end()}});
    };
    const float d = s.sign;
    const glm::vec4 identity(0, 0, 0, 1);
    const unsigned tip = s.bones - 1;
    track(Channel::rotation, 0, {identity, turn(40 * d, {0, 1, 0}), turn(-40 * d, {0, 1, 0})});
    track(Channel::translation, 0, {glm::vec4(0), {.12f * d, 0, .08f, 0}, {-.12f * d, 0, -.08f, 0}});
    track(Channel::rotation, 1, {identity, turn(28 * d, {0, 0, 1}), turn(-28 * d, {.3f, 0, 1})});
    track(Channel::scale, 1, {glm::vec4(1, 1, 1, 0), {1.35f, .8f, 1.1f, 0}, {.75f, 1.2f, .9f, 0}});
    if (s.bones == 8) {
        // Different transforms on both halves of each packed pair expose swapped joint indices.
        for (unsigned b = 2; b < tip; ++b) {
            const float angle = d * (b % 2 ? -1.f : 1.f) * (3.f + float(b));
            track(Channel::rotation, b, {identity, turn(angle, {1, .2f, .5f}), turn(-angle, {.3f, 1, .5f})});
        }
    }
    track(Channel::rotation, tip, {identity, turn(-30 * d, {1, 0, .4f}), turn(30 * d, {1, 0, -.4f})});
    track(Channel::translation, tip,
          {glm::vec4(0, step, 0, 0), {.1f * d, step * 1.15f, 0, 0}, {-.1f * d, step * .85f, 0, 0}});
    rig.clips.push_back(std::move(clip));
    std::string error;
    if (!rig.validate(error))
        throw std::runtime_error("Invalid probe rig: " + error);
    return rig;
}

void appendIndices(render::Scene& scene, const Shape& s, std::uint32_t base) {
    auto& out = scene.indices;
    for (unsigned r = 0; r + 1 < s.rings; ++r)
        for (unsigned k = 0; k < s.sides; ++k) {
            const auto a = base + r * s.sides + k, b = base + r * s.sides + (k + 1) % s.sides;
            out.insert(out.end(), {a, a + s.sides, b, b, a + s.sides, b + s.sides});
        }
    const auto bottom = base + s.rings * s.sides, top = bottom + 1, last = base + (s.rings - 1) * s.sides;
    for (unsigned k = 0; k < s.sides; ++k) {
        const auto next = (k + 1) % s.sides;
        out.insert(out.end(), {bottom, base + k, base + next, top, last + next, last + k});
    }
}

class Probe {
  public:
    static constexpr unsigned frames = static_cast<unsigned>(SCHEDULE.size());

    // gpuSkinning selects Quality::skinning. There is no fallback: an unsupported
    // device or rejected setup throws. packMotion enables packed previous positions
    // and shows screen velocity (Finish::debug 2) instead of shaded colour.
    Probe(const fs::path& shaders, bool gpuSkinning, bool packMotion, bool debug, bool direct, bool compact, bool pairs,
          bool sharedFull, bool fixedRest)
        : motion(packMotion) {
        if (int(compact) + int(pairs) + int(sharedFull) > 1 || (fixedRest && !sharedFull))
            throw std::invalid_argument("Invalid probe weight or rest mode");
        // Static prefix: a ground plane.
        scene.nodes = {{"Ground"}, {"Left column"}, {"Right column"}};
        scene.materials = {
            {.name = "Ground", .base = {.55f, .56f, .58f, 1}, .roughness = .85f, .doubleSided = true},
            {.name = "Warm", .base = {.95f, .55f, .25f, 1}, .roughness = .45f, .doubleSided = true},
            {.name = "Cool", .base = {.25f, .7f, .85f, 1}, .roughness = .35f, .doubleSided = true}};
        const glm::vec4 tangent(1, 0, 0, 1), white(1);
        for (const glm::vec2 c :
             {glm::vec2(-4, -3), glm::vec2(4, -3), glm::vec2(4, 2.5f), glm::vec2(-4, 2.5f)})
            scene.vertices.push_back({{c.x, 0, c.y}, {0, 1, 0}, (c + 4.f) / 8.f, tangent, white});
        scene.indices = {0, 2, 1, 0, 3, 2};
        scene.draws.push_back({0, 0, 0, 6, {-4, 0, -3}, {4, 0, 2.5f}});

        // Deformation tail: 158 + 92 vertices by default, 158 + 158 for repeated weights.
        std::array<Shape, 2> shapes{
            Shape{1.5f, .26f, .16f, {1, .8f}, .55f, 13, 12, 3, {0, 3, 7, 0}, {.6f, .6f, .6f}, {1, 1, 1}, 1},
            Shape{
                1.3f, .2f, .24f, {1.3f, .6f}, .7f, 9, 10, 4, {1, 2, 5, 7}, {1, 1, 1}, {.55f, .7f, .6f}, -1}};
        if (sharedFull) {
            shapes[0].bones = 8;
            shapes[0].lanes = {0, 4, 1, 5, 2, 6, 3, 7};
            shapes[1] = shapes[0];
            shapes[1].sign = -1; // Same rows, independent palette and clip.
            if (!fixedRest)
                shapes[1].section = {1.15f, .7f}; // Change the rest shape without changing heights or weights.
        } else if (pairs) {
            // Put dense weights on the actor with a nonzero palette offset. The first
            // actor still exercises sparse lanes in the same eight-slot dispatch.
            shapes[1].bones = 8;
            shapes[1].lanes = {0, 4, 1, 5, 2, 6, 3, 7};
        }
        scene.deform.firstDraw = static_cast<std::uint32_t>(scene.draws.size());
        scene.deform.firstVertex = static_cast<std::uint32_t>(scene.vertices.size());
        for (std::uint32_t k = 0; k < 2; ++k) {
            auto& actor = actors[k];
            actor.rig = makeRig(shapes[k]);
            actor.node = 1 + k;
            actor.firstVertex = static_cast<std::uint32_t>(scene.vertices.size());
            actor.firstDraw = static_cast<std::uint32_t>(scene.draws.size());
            actor.drawCount = 1;
            const auto first = static_cast<std::uint32_t>(scene.indices.size());
            appendIndices(scene, shapes[k], actor.firstVertex);
            glm::vec3 lo(std::numeric_limits<float>::max()), hi(-std::numeric_limits<float>::max());
            for (const auto& v : actor.rig.vertices) {
                lo = glm::min(lo, v.position);
                hi = glm::max(hi, v.position);
            }
            scene.vertices.insert(scene.vertices.end(), actor.rig.vertices.begin(), actor.rig.vertices.end());
            scene.draws.push_back(
                {actor.node, 1 + k, first, static_cast<std::uint32_t>(scene.indices.size()) - first, lo, hi});
            const bool bound = gpuSkinning ? players[k].bindPose(actor.rig) : players[k].bind(actor.rig);
            if (!bound || !players[k].play(0, false))
                throw std::runtime_error("Cannot bind the probe clip");
        }
        scene.nodes[1].local = glm::translate(glm::mat4(1), {-1.05f, 0, 0});
        scene.nodes[2].local =
            glm::rotate(glm::translate(glm::mat4(1), {1.05f, 0, -.2f}), glm::radians(-20.f), {0, 1, 0});
        scene.updateWorld();

        if (gpuSkinning) {
            const auto a = animation::skinWeights(actors[0].rig);
            const auto b = sharedFull ? std::vector<render::SkinWeights>{} : animation::skinWeights(actors[1].rig);
            const std::array setup{animation::skinActor(actors[0].rig, a, actors[0].firstVertex),
                                   animation::skinActor(actors[1].rig, sharedFull ? a : b, actors[1].firstVertex)};
            using Rest = render::Skinning::Rest;
            using Output = render::Skinning::Output;
            using Weights = render::Skinning::Weights;
            skinning.emplace(scene, setup, fixedRest ? Rest::fixedScene : Rest::scene,
                             direct ? Output::scene : Output::separate,
                             sharedFull ? Weights::shared : compact || pairs ? Weights::compact : Weights::full);
            const unsigned stride = pairs ? 48 : compact ? 32 : 64;
            if (skinning->compactWeights() != compact || skinning->weightStride() != stride)
                throw std::runtime_error("Probe did not select the requested skinning weight format");
            if (sharedFull && (!skinning->sharedWeights() || skinning->vertices() != 316 || skinning->weightRows() != 158 ||
                               skinning->fixedRest() != fixedRest || skinning->restRows() != (fixedRest ? 158u : 316u) ||
                               skinning->firstJoint(1) != 8 || skinning->joints() != 16))
                throw std::runtime_error("Unexpected repeated skin rows or palette offsets");
        }
        const gpu::Config config{
            .width = WIDTH, .height = HEIGHT, .shaderDirectory = shaders, .canvas = "#probe", .debug = debug};
        gpu::Quality quality{.shadowResolution = 1024};
        quality.skinning = skinning ? &*skinning : nullptr;
        pipe = std::make_unique<gpu::Pipeline>(scene, config, quality);
        if (pipe->directSkinning() != (gpuSkinning && direct))
            throw std::runtime_error("Probe did not select the requested skinning output");
#ifdef __EMSCRIPTEN__
        if (gpuSkinning && sharedFull) {
            // WebGPU expands both streams to one row per destination vertex.
            const auto bytes = pipe->edit({}).skinning;
            if (bytes != skinning->vertices() * (direct ? 128u : 192u))
                throw std::runtime_error("Unexpected WebGPU skin reservation");
            weightRows = unsigned(skinning->weightRows());
            restRows = unsigned(skinning->restRows());
            skinBytes = unsigned(bytes);
        }
#endif
    }
    Probe(const Probe&) = delete;
    Probe& operator=(const Probe&) = delete;

    [[nodiscard]] std::string adapter() const { return pipe->adapter(); }

    // Frames are stateful: draw 0..frames-1 in order. Only changed actors publish,
    // except that CPU motion republishes every actor so its previous position
    // advances. GPU palettes keep their own history and reset on the cut.
    void draw(unsigned index) {
        if (index != next || index >= frames)
            throw std::logic_error("Draw probe frames in order from 0, expected " + std::to_string(next));
        const bool cut = motion && index == CUT;
        for (std::size_t k = 0; k < actors.size(); ++k) {
            const float seconds = SCHEDULE[index][k];
            const bool changed = seconds != posed[k];
            if (!changed && !(motion && !skinning))
                continue;
            if (changed && !players[k].seek(seconds))
                throw std::runtime_error("Cannot sample the probe clip");
            if (motion && !skinning) {
                // Publishing the same pose twice sets previous = current, matching
                // the GPU prior reset on the first frame and on the cut.
                for (unsigned pass = index == 0 || cut ? 2 : 1; pass > 0; --pass)
                    if (!animation::skinRange(scene, actors[k], players[k], true))
                        throw std::runtime_error("CPU skinning rejected the pose");
                posed[k] = seconds;
                continue;
            }
            if (skinning) {
                if (animation::writePose(actors[k].rig, players[k], *skinning, k) !=
                    animation::GpuPose::posed)
                    throw std::runtime_error("GPU skinning rejected the palette");
                const auto box = skinning->bounds(k);
                auto& draw = scene.draws[actors[k].firstDraw];
                draw.minimum = box.minimum;
                draw.maximum = box.maximum;
            } else if (!animation::skinRange(scene, actors[k], players[k])) {
                throw std::runtime_error("CPU skinning rejected the pose");
            }
            posed[k] = seconds;
        }
        const render::ViewInput input{.camera = {{0, 1.35f, 4.4f},
                                                 glm::normalize(glm::vec3(0, -.2f, -1)),
                                                 glm::radians(38.f),
                                                 float(WIDTH) / float(HEIGHT),
                                                 .1f,
                                                 30},
                                      .width = WIDTH,
                                      .height = HEIGHT,
                                      .sampling = render::Sampling::single,
                                      .jitter = false,
                                      .cut = cut};
        const gpu::Lighting light{.ambient = glm::vec3(.1f), .direction = {.45f, 1, .55f}};
        gpu::Effects effects{.center = {0, .8f, 0},
                             .extent = 3,
                             .indirect = 0,
                             .feedback = 0,
                             .reflections = 0,
                             .shadows = true,
                             .samples = 16};
        if (motion) {
            effects.packedMotion = true;
            effects.finish.debug = 2; // RG signed velocity, B = |velocity| / 16 px
        }
        pipe->draw(input, light, effects);
        ++next;
    }
#ifndef __EMSCRIPTEN__
    void capture(const fs::path& path) const { pipe->capture(path); }
#endif

  private:
    render::Scene scene;
    std::array<animation::Actor, 2> actors;
    std::array<animation::Player, 2> players;
    std::array<float, 2> posed{-1, -1};
    bool motion = false;
    std::optional<render::Skinning> skinning; // borrowed by the pipeline, declared before it
    std::unique_ptr<gpu::Pipeline> pipe;
    unsigned next = 0;
};
} // namespace

#ifdef __EMSCRIPTEN__
extern "C" EMSCRIPTEN_KEEPALIVE unsigned probeFrames() {
    return Probe::frames;
}
extern "C" EMSCRIPTEN_KEEPALIVE unsigned probeWeightRows() { return weightRows; }
extern "C" EMSCRIPTEN_KEEPALIVE unsigned probeRestRows() { return restRows; }
extern "C" EMSCRIPTEN_KEEPALIVE unsigned probeSkinBytes() { return skinBytes; }

namespace {
// One mode per page load. Returns 0 and prints the reason on any failure.
int drawFrame(int flags, bool motion, unsigned index) try {
    static std::optional<Probe> probe;
    static int mode = 0;
    static bool velocity = false;
    if (!probe) {
        const bool gpuSkinning = (flags & 3) != 0, direct = (flags & 2) != 0;
        const bool compact = (flags & 4) != 0, pairs = (flags & 8) != 0;
        const bool sharedFull = (flags & 16) != 0, fixedRest = (flags & 32) != 0;
        probe.emplace("/shaders", gpuSkinning, motion, false, direct, compact, pairs, sharedFull, fixedRest);
        mode = flags;
        velocity = motion;
        std::cout << (gpuSkinning ? "gpu" : "cpu") << (direct ? " direct" : "") << (compact ? " compact" : "")
                  << (pairs ? " pairs" : "") << (sharedFull ? " shared-full" : "") << (fixedRest ? " fixed-rest" : "")
                  << (velocity ? " motion" : "") << " adapter: " << probe->adapter() << '\n';
    } else if (mode != flags || velocity != motion) {
        throw std::logic_error("Reload the page to change skinning mode");
    }
    probe->draw(index);
    return 1;
} catch (const std::exception& e) {
    std::cerr << "skin-probe: " << e.what() << '\n';
    return 0;
}
} // namespace

extern "C" EMSCRIPTEN_KEEPALIVE int drawProbe(int gpuSkinning, unsigned index) {
    return drawFrame(gpuSkinning, false, index);
}
extern "C" EMSCRIPTEN_KEEPALIVE int drawMotionProbe(int gpuSkinning, unsigned index) {
    return drawFrame(gpuSkinning, true, index);
}
#else
int main(int argc, char** argv) try {
    constexpr auto usage = "Usage: skin-probe --out <new directory> [--motion] [--debug] [--direct] "
                           "[--compact|--pairs|--shared-full [--fixed-rest]]";
    std::optional<fs::path> out;
    bool debug = false, motion = false, direct = false, compact = false, pairs = false;
    bool sharedFull = false, fixedRest = false;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if (arg == "--out" && i + 1 < argc && !out)
            out = argv[++i];
        else if (arg == "--debug")
            debug = true;
        else if (arg == "--motion")
            motion = true;
        else if (arg == "--direct")
            direct = true;
        else if (arg == "--compact")
            compact = true;
        else if (arg == "--pairs")
            pairs = true;
        else if (arg == "--shared-full")
            sharedFull = true;
        else if (arg == "--fixed-rest")
            fixedRest = true;
        else
            throw std::invalid_argument(usage);
    }
    if (!out || int(compact) + int(pairs) + int(sharedFull) > 1 || (fixedRest && !sharedFull))
        throw std::invalid_argument(usage);
    // Never mix with earlier captures.
    if (fs::exists(*out) && (!fs::is_directory(*out) || !fs::is_empty(*out)))
        throw std::runtime_error("--out must name a new or empty directory: " + out->string());
    fs::create_directories(*out);
    const auto shaders = fs::absolute(argv[0]).parent_path() / "shaders";
    for (const bool gpuSkinning : {false, true}) {
        const std::string mode = gpuSkinning ? "gpu" : "cpu";
        Probe probe(shaders, gpuSkinning, motion, debug, direct, compact, pairs, sharedFull, fixedRest);
        std::cout << mode << (gpuSkinning && direct ? " direct" : "") << (gpuSkinning && compact ? " compact" : "")
                  << (pairs ? " pairs" : "") << (sharedFull ? " shared-full" : "") << (fixedRest ? " fixed-rest" : "")
                  << (motion ? " motion" : "") << " adapter: " << probe.adapter() << '\n';
        for (unsigned i = 0; i < Probe::frames; ++i) {
            probe.draw(i);
            probe.capture(*out / (mode + "-" + std::to_string(i) + ".png"));
        }
    }
    std::cout << "Wrote " << 2 * Probe::frames << " captures to " << out->string() << '\n';
    return 0;
} catch (const std::exception& e) {
    std::cerr << "skin-probe: " << e.what() << '\n';
    return 1;
}
#endif
