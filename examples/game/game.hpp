// SPDX-License-Identifier: MIT
// Night Shift. Take the luminous key, unlock the route lever and clear the
// line for the 23:07. Gameplay, cameras and HUD live here. The host owns the
// window, input devices and the engine::gpu::Device.
#pragma once

#include "scene.hpp"
#include "clerk.hpp"
#include "grade.hpp"
#include "probes.hpp"
#include <engine/device/pipeline.hpp>
#include <engine/device/debug.hpp>
#include <type_traits>

#include <engine/animation/attachments.hpp>
#include <engine/device/device.hpp>
#include <engine/device/pacing.hpp>
#include <engine/render/emitter.hpp>
#include <engine/render/gameplay.hpp>
#include <engine/render/renderer.hpp>

#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <format>
#include <functional>
#include <numbers>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace shift {
namespace game = engine::render::game;
namespace anim = engine::animation;

enum class Resolution { keep, low, native, high, startup };

// Axes in [-1, 1]. Look deltas in radians, positive right and up. Every
// button is true for one step on the press, except zoom, which is true while
// held.
struct Input {
    float forward{}, right{}, up{}, yaw{}, pitch{};
    bool interact{}, flashlight{}, spawn{}, remove{}, fly{}, reset{}, split{}, weather{}, zoom{}, portrait{};
    bool stats{};  // Toggle per-camera CPU command counts.
    bool freeze{}; // Pause the shift and fly from this view. Freeze or fly returns.
    bool keep{};   // Toggle Pipeline's spare camera layout, including during a pause.
    bool grade{};  // Compare the supplied grade with the authored look.
    bool layers{}; // Inspect coverage if the Pipeline was created with inspection enabled.
    Resolution resolution{}; // Host command. Session passes the selected scale to draw().
};

// Visibility and picking share these bits. The player's own body and the held
// key appear only in the views that should show them. E picks world objects,
// X picks parcels and ignores everything in front of them.
namespace layer {
inline constexpr std::uint32_t world = 1, held = 2, clerk = 4, parcel = 8, effect = 16;
inline constexpr std::uint32_t firstPerson = world | held | parcel | effect;
inline constexpr std::uint32_t outside = world | clerk | parcel | effect;
} // namespace layer

enum class Step : std::uint8_t { findKey, throwLever, routing, clear };
enum class Target : std::uint8_t { none, key, lever, robot, monitor, parcel };

struct Status {
    Step step = Step::findKey;
    Target target = Target::none; // What E would use right now.
    bool parcelAimed = false;     // What X would remove right now.
    bool holding = false, inspecting = false, flashlight = false, fly = false, split = false, weather = false;
    bool frozen = false; // fly is true. Interaction status still describes the paused shift.
    unsigned parcels = 0, sparks = 0;
    unsigned motes = 0; // Dust motes written by the last step. Zero while the built-in dust is off.
    std::uint64_t ticks = 0;
    std::string_view message; // Current toast, empty once it fades.
};

// The route signal has one centered sphere under its actor root. Keep the
// original mesh for picking and let each camera decide its own footprint.
struct SignalPolicy : Cutaway::Policy {
    unsigned lampDraw;
    mutable const render::FrameView* camera = nullptr;

    static unsigned findLamp(const Station& station) {
        const auto& scene = station.scene;
        for (unsigned id = 0; id < scene.draws.size(); ++id)
            if (std::cmp_equal(scene.nodes[scene.draws[id].node].parent, station.props.signalLamp))
                return id;
        return UINT32_MAX;
    }

    void begin(const render::FrameView& view, const render::Frustum& frustum) const {
        Cutaway::Policy::begin(view, frustum);
        camera = &view;
    }
    void configure(unsigned id, const render::Material& material, render::DrawStyle& style) const {
        Cutaway::Policy::configure(id, material, style); // Applies the current red or green emission.
        if (id == lampDraw && camera) {
            const auto& scene = world().scene();
            const auto center = glm::vec3(scene.nodes[scene.draws[id].node].world[3]);
            render::filterEmissiveSphere(style, *camera, center, props::lever::lampRadius);
        }
    }
};

class Game {
  public:
    explicit Game(const std::filesystem::path& stationPack, bool varnish = false)
        : Game(loadHall(stationPack), varnish) {}
    // Any hall works. The props keep their Night Line positions.
    explicit Game(render::Scene hall, bool varnish = false);
    Game(const Game&) = delete;
    Game& operator=(const Game&) = delete;

    [[nodiscard]] render::Scene& scene() { return station.scene; }
    [[nodiscard]] const render::Scene& scene() const { return station.scene; }
    // Nonfinite input becomes zero. dt is clamped to [0, 0.1] seconds.
    void step(const Input& input, float dt);
    // Draws every view and presents. Zero extents skip the frame. renderScale, above
    // 0 to 2, sizes the player and split images. The HUD keeps the extent given here.
    template<class Display>
    void draw(Display& device, unsigned width, unsigned height, float renderScale = 1);
    // Session uses Quality's default sample count. Each Pipeline target has
    // 20 bytes/sample (HDR, motion, depth) and 20 bytes/pixel (history pair,
    // display). Leave 48 MiB of the 768 MiB limit for D3D12 allocation padding.
    static constexpr auto bytesPerPixel = 20u * engine::gpu::Quality{}.sceneSamples + 20u;
    static constexpr auto hdrPixels = (std::uint64_t(720) << 20) / bytesPerPixel;
    // Size one nonempty viewport. Reserve the monitor before dividing the rest
    // between the two cameras. The HUD and camera lens use the original extent.
    template <class Display>
    [[nodiscard]] static engine::gpu::RenderTarget viewImage(unsigned width, unsigned height, float scale,
                                                             bool split) {
        constexpr auto total = std::is_same_v<Display, engine::gpu::Pipeline> ? hdrPixels
                                                                             : engine::gpu::maxTargetPixels;
        constexpr auto budget = total - std::uint64_t(feedWidth) * feedHeight;
        return engine::gpu::scaledTarget(width, height, scale, 8192, split ? budget / 2 : budget).value();
    }
    // Reserve the monitor and both layouts only if they fit at full requested quality.
    using SplitTargets = std::array<engine::gpu::RenderTarget, 4>;
    struct Scales {
        float full, split;

        [[nodiscard]] float forView(bool divided) const { return divided ? split : full; }
    };
    static std::optional<SplitTargets> splitTargets(unsigned width, unsigned height, Scales scales) {
        if (width < 64 || !height)
            return {};
        using engine::gpu::Pipeline;
        const SplitTargets views{{{feedWidth, feedHeight},
                                  viewImage<Pipeline>(width, height, scales.full, false),
                                  viewImage<Pipeline>(width - width / 2, height, scales.split, true),
                                  viewImage<Pipeline>(width / 2, height, scales.split, true)}};
        std::uint64_t total = 0;
        for (const auto& view : views)
            total += std::uint64_t(view.width) * view.height;
        if (total > hdrPixels || total > engine::gpu::maxTargetPixels)
            return {};
        return views;
    }
    void showVolumes(bool enabled) { volumes = enabled; }
    // One page each for the marquee, ticket grille and flashlight. Every view needs
    // the same pages, so cameras reuse them and redraw only where casters differ.
    static constexpr unsigned shadowPages = 3, shadowPageSize = 512;
    void configureLighting(bool room, bool lens, bool layerInspection = false,
                           bool spotShadows = false, bool filter = true) {
        localShadows = spotShadows;
        pipelineView = true; // Session selects Pipeline before the first input frame.
        lampDraw = filter ? SignalPolicy::findLamp(station) : UINT32_MAX;
        allowLayers = showLayers = layerInspection;
        effects.probes = room ? night_probe::volume() : engine::materials::Probes{};
        effects.center = {0, 1.15f, 2.4f};
        effects.extent = 6.6f;
        effects.feedback = .84f;
        effects.bias = .0011f;
        effects.penumbra = 1.3f;
        effects.samples = 4;
        effects.indirect = .16f;
        effects.continuousLighting = true;
        effects.environmentScale = room ? .55f : 1.f;
        effects.finish.bloom = .14f;
        applyGrade();
        effects.finish.shutter = lens ? .32f : 0;
        effects.finish.defocus = lens ? 3.f : 0;
        cut = true;
    }
    [[nodiscard]] bool won() const { return status_.step == Step::clear; }
    [[nodiscard]] bool layersEnabled() const { return pipelineView && showLayers; }
    [[nodiscard]] bool emitterFilter() const { return lampDraw != UINT32_MAX; }

    // Select all four values atomically, even while paused. R preserves this
    // session preference. J has no effect until a grade has been supplied.
    [[nodiscard]] bool setGrade(Grade value) {
        if (!pipelineView || !value.valid())
            return false;
        selectedGrade = value;
        useGrade = true;
        applyGrade();
        return true;
    }
    [[nodiscard]] bool gradeEnabled() const { return pipelineView && useGrade; }
    [[nodiscard]] Grade currentGrade() const { return gradeEnabled() ? *selectedGrade : Grade{}; }
    bool toggleGrade() {
        if (pipelineView && selectedGrade) {
            useGrade = !useGrade;
            applyGrade();
        }
        return gradeEnabled();
    }

    [[nodiscard]] const Status& status() const { return status_; }
    [[nodiscard]] bool counting() const { return showCounts; }
    // Main view, monitor and split camera, in that order. Only the current frame.
    [[nodiscard]] const engine::gpu::FrameStats::Totals* counters(unsigned view) const {
        return showCounts && view < counts.size() && counts[view].views ? &counts[view] : nullptr;
    }
    [[nodiscard]] glm::vec3 eye() const { return pose.eye; }
    // The rack focus follows the clerk's face in free flight. Blend back to
    // counter distance as the subject leaves the centre of the frame.
    [[nodiscard]] float focusDistance() const {
        if (status_.inspecting)
            return .45f;
        constexpr float counter = 1.85f;
        if (!status_.fly)
            return counter;
        const auto head = clerkMotion.anchor + glm::vec3(0, 1.45f, 0) - pose.eye;
        const float distance = glm::length(head);
        if (distance < .2f)
            return counter;
        const float depth = glm::dot(head, direction(pose.yaw, pose.pitch));
        const float alignment = glm::smoothstep(.80f, .94f, depth / distance);
        return glm::mix(counter, std::max(.1f, depth - .105f), alignment);
    }
    [[nodiscard]] unsigned layoutChanges() const { return changedLayouts; }
    // The preference survives a restart. An oversized layout can leave it on
    // while only the active views fit. Inspect the result after draw().
    // A user choice supersedes automatic sizing, including after a resize.
    void setKeepSplit(bool enabled) {
        autoKeep = false;
        keepRequested = enabled;
    }
    // Only the Windows example opts in. Never reduce resolution to fit a spare.
    void prepareSmallViews() { autoKeep = true; }
    static bool smallViews(unsigned width, unsigned height, float scale) {
        if (width < 64 || !height || std::uint64_t(width) * height > 1920u * 1080u)
            return false;
        const auto image = viewImage<engine::gpu::Pipeline>(width, height, scale, false);
        return std::uint64_t(image.width) * image.height <= 1920u * 1080u;
    }
    [[nodiscard]] bool keepSplit() const { return keepRequested; }
    [[nodiscard]] bool splitReady() const { return keptScales.has_value(); }
    // Active (including the monitor), idle, total. Forward has no charge report.
    [[nodiscard]] double targetBytes(unsigned index) const {
        return index < charges.size() && charges[0] ? double(charges[index]) : -1.;
    }
    // In a retained split the left half moves to slot 3. Slot 1 is then idle.
    [[nodiscard]] static std::array<std::uint64_t, 3> targetCharges(
        const std::array<std::uint64_t, 4>& bytes, bool split, bool retained) {
        if (!bytes[feedTarget] || !bytes[mainTarget] || ((split || retained) && !bytes[sideTarget]) ||
            (retained && !bytes[splitPlayerTarget]))
            return {};
        const auto player = split && retained ? splitPlayerTarget : mainTarget;
        const auto active = bytes[feedTarget] + bytes[player] + (split ? bytes[sideTarget] : 0);
        const auto idle = !retained ? 0 : split ? bytes[mainTarget] : bytes[sideTarget] + bytes[splitPlayerTarget];
        return {active, idle, active + idle};
    }
    [[nodiscard]] unsigned viewWidth() const { return renderedWidth; }
    [[nodiscard]] unsigned viewHeight() const { return renderedHeight; }
    // Current magnification of the player view, 1 to 2. Other views never zoom.
    [[nodiscard]] float zoom() const { return 1 + glm::smoothstep(0.f, 1.f, zoomed); }
    // Fallbacks taken while loading, e.g. a hall without a clock hand.
    [[nodiscard]] std::span<const std::string> notes() const { return station.notes; }
    // Deterministic input that finishes the shift from any reachable state.
    [[nodiscard]] Input autopilot() const;
    // T switches the built-in evening dust. A hook replaces it and draws its own
    // effect. Return false to refuse a switch. An empty hook restores the dust.
    // Either change leaves weather off, so switch your own effect off first.
    void onWeather(std::function<bool(bool)> hook) {
        weatherHook = std::move(hook);
        status_.weather = false;
    }

  private:
    struct Pose {
        glm::vec3 eye = layout::start;
        float yaw = 0, pitch = 0;
    };
    struct Parcel {
        std::optional<game::Actor> actor;
        glm::vec3 position{0}, tint{1};
        float yaw = 0, speed = 0;
        std::uint64_t serial = 0;
        bool resting = false;
    };
    struct Spark {
        std::optional<game::Actor> actor;
        glm::vec3 position{0}, velocity{0};
        float age = 0, life = 1;
    };
    struct Clips {
        int idle = -1, wave = -1, shake = -1, cheer = -1;
    };

    // Lever sequence in seconds after the key enters the frame.
    static constexpr float turnStart = .35f, turnEnd = .6f, throwStart = .6f, impact = 1.2f,
                           signalStart = .75f, signalEnd = 1.35f, lampTime = 1.05f, finish = 1.7f,
                           emblemEnd = 2.4f;
    static constexpr float fov = 1.2f, nearClip = .03f, farClip = 48.f;
    static constexpr float zoomTime = .18f; // Seconds from 1x to 2x.
    static constexpr unsigned feedWidth = 320, feedHeight = 240;
    // Split view. sideOffset points from the target back to the lens, sideHeight
    // and sideWidth bound the parallel image in metres.
    static constexpr glm::vec3 sideOffset = Cutaway::sideOffset;
    static constexpr float sideDistance = 3.2f, sideHeight = 4.4f, sideWidth = 5.8f;
    enum View : unsigned { feedTarget, mainTarget, sideTarget, splitPlayerTarget };

    Station station;
    game::World actors;
    game::Picker picker;
    render::Renderer<> feedView, mainView, sideView;
    game::Pool parcelPool, sparkPool;
    game::Actor key, leverFrame, leverArm, signalArm, signalLamp, monitor, camera, lantern, train, emblem;
    game::Actor leftShade, rightShade, bodyShade;
    std::array<game::Actor, props::clerk::count> uniform;
    props::clerk::Motion clerkMotion;
    float attention = 0, greetingCooldown = 0;
    std::array<game::Actor, props::robot::count> tallyParts;
    std::vector<std::pair<std::uint32_t, Target>> targets; // Slot root to meaning.
    anim::Rig rig = props::robotRig();
    anim::Player tally;
    Clips clips;

    Status status_;
    bool showCounts = false, reportKeep = false;
    std::array<engine::gpu::FrameStats::Totals, 3> counts{};
    Pose pose, walkPose;
    // Keep the walk bookmark independent. A freeze can interrupt ordinary flight.
    struct ReturnView {
        Pose pose;
        glm::vec3 velocity{0};
        float zoomed = 0, aspect = 1;
        bool fly = false, adjustZoom = false;
    } resume;
    bool liveZoomHeld = false; // Last gameplay input, before a possible simultaneous P + Z.
    glm::vec3 velocity{0};
    float time = 0, routing = 0, stride = 0, recoil = 0, inspectYaw = 0, inspectPitch = 0, toastLeft = 0;
    float zoomed = 0; // Linear zoom progress in [0, 1]. zoom() eases it.
    glm::mat4 insertFrom{1};
    float insertScale = 1; // Size of the held key when it left the hand.
    bool sparked = false, cut = true;
    std::array<Parcel, parcelSlots> parcels;
    std::array<Spark, sparkSlots> sparks;
    std::uint64_t parcelSerial = 0;
    std::optional<std::size_t> aimedParcel;
    std::array<char, 96> toast{};
    std::function<bool(bool)> weatherHook;

    engine::gpu::Hud hud;
    bool volumes = false, localShadows = false;
    render::DebugLines outlines;
    engine::gpu::Effects effects;
    std::optional<Grade> selectedGrade;
    bool useGrade = false;
    bool allowLayers = false, showLayers = false;
    unsigned lampDraw = UINT32_MAX;
    float pipelineExposure = Grade{}.exposure();
    void applyGrade() {
        // All three cameras consume the same settings. Pipeline detects an
        // exposure change and resets linear history. Finish-only edits keep it.
        const auto value = currentGrade();
        value.apply(effects.finish);
        pipelineExposure = value.exposure();
    }
    const void* display = nullptr;
    glm::vec3 lanternAnchor{};
    void lightRoom(engine::gpu::Pipeline&, engine::gpu::Lighting&) const;
    unsigned shownWidth = 0, shownHeight = 0;
    unsigned renderedWidth = 0, renderedHeight = 0;
    float shownScale = 0;
    bool shownSplit = false;
#ifdef SHIFT_KEEP_SPLIT_TARGETS
    bool keepRequested = true;
#else
    bool keepRequested = false;
#endif
    bool pipelineView = false, shownKeep = false, autoKeep = false;
    std::array<std::uint64_t, 4> storage{};
    std::array<std::uint64_t, 3> charges{};
    std::optional<Scales> keptScales;
    unsigned changedLayouts = 0;
    float viewAspect = 16.f / 9; // First-person view. Keeps the key in frame.

    void restart();
    void freezeStep(const Input& in, float dt);
    void toggleFly();
    void frameClerk();
    void toggleWeather();
    void look(const Input& in);
    void walk(const Input& in, float dt);
    void aim();
    void interact();
    void spawnParcel();
    void removeParcel();
    void burst();
    void simulate(float dt);
    void place();
    void publishScene();
    void say(std::string_view text);
    void play(int clip, bool loop, float fade = .2f);
    void overlay(const render::Perspective& lens, float width, float height);
    void label(std::string_view text, float x, float y, float scale, glm::vec4 color);
    void centred(std::string_view text, float x, float y, float scale, glm::vec4 color);

    [[nodiscard]] Target classify(std::size_t draw) const;
    [[nodiscard]] Target assist(const render::Perspective& lens) const;
    [[nodiscard]] glm::vec3 leverHandle() const;
    [[nodiscard]] glm::vec3 objective() const;
    [[nodiscard]] glm::mat4 heldKey() const;
    [[nodiscard]] glm::mat4 inspectedKey() const;
    [[nodiscard]] float leverAngle() const;
    [[nodiscard]] render::Perspective playerCamera(unsigned width, unsigned height) const;
    [[nodiscard]] render::Perspective tallyCamera(unsigned width, unsigned height) const;
    [[nodiscard]] static render::Perspective feedCamera();
    [[nodiscard]] engine::gpu::Lighting lighting() const;
    [[nodiscard]] bool dusty() const { return status_.weather && !weatherHook; }

    [[nodiscard]] static glm::vec3 direction(float yaw, float pitch) {
        return {std::sin(yaw) * std::cos(pitch), std::sin(pitch), -std::cos(yaw) * std::cos(pitch)};
    }
    [[nodiscard]] glm::vec3 rightward() const { return {std::cos(pose.yaw), 0, std::sin(pose.yaw)}; }
    [[nodiscard]] static glm::mat4 leverWorld() {
        return props::at(layout::lever) * props::turnY(layout::leverYaw);
    }
    [[nodiscard]] static glm::mat4 tallyWorld() {
        return props::at(layout::robot) * props::turnY(layout::robotYaw) *
               props::scaled(glm::vec3(props::robot::scale));
    }
    [[nodiscard]] static glm::mat4 keyholeWorld(float turn) {
        return leverWorld() * props::at(props::lever::keyhole + glm::vec3(0, 0, .075f)) *
               props::turnY(props::pi / 2) * props::turnX(turn);
    }
    [[nodiscard]] static glm::mat4 cameraWorld() {
        const auto z = glm::normalize(layout::cameraTarget - layout::camera);
        const auto x = glm::normalize(glm::cross(glm::vec3(0, 1, 0), z));
        return {glm::vec4(x, 0), glm::vec4(glm::cross(z, x), 0), glm::vec4(z, 0),
                glm::vec4(layout::camera, 1)};
    }
    [[nodiscard]] static game::Style paint(std::uint32_t layers, glm::vec3 flash = glm::vec3(0),
                                           float opacity = 1) {
        return {.flash = flash, .opacity = opacity, .layers = layers};
    }
    [[nodiscard]] static float noise(std::uint32_t n) {
        n = (n ^ 61u) ^ (n >> 16);
        n *= 9u;
        n ^= n >> 4;
        n *= 0x27d4eb2du;
        n ^= n >> 15;
        return float(n & 0xffffffu) / 16777216.f;
    }
};

inline Game::Game(render::Scene hall, bool varnish)
    : station(assemble(std::move(hall), varnish)), actors(station.scene, layer::world), picker(actors),
      feedView(station.scene), mainView(station.scene), sideView(station.scene) {
    std::string error;
    if (!rig.validate(error) || !tally.bind(rig))
        throw std::logic_error("Tally's rig is invalid. " + error);
    clips = {rig.clip("idle"), rig.clip("wave"), rig.clip("shake"), rig.clip("cheer")};
    if (clips.idle < 0 || clips.wave < 0 || clips.shake < 0 || clips.cheer < 0)
        throw std::logic_error("Tally is missing a clip");
    if (!station.secondHand)
        station.notes.push_back("No Seconds node in the hall. The clock hand stays still");

    // One pool per unique prop, then shared pools for parcels and sparks.
    const auto& p = station.props;
    const auto unique = [&](std::uint32_t node, std::uint32_t layers,
                            const glm::mat4& placement = glm::mat4(1)) {
        const std::array roots{node};
        return actors.spawn(actors.pool(roots), placement, paint(layers));
    };
    key = unique(p.key, layer::world);
    leverFrame = unique(p.lever, layer::world, leverWorld());
    leverArm = unique(p.leverArm, layer::world);
    signalArm = unique(p.signalArm, layer::world);
    signalLamp =
        unique(p.signalLamp, layer::world,
               leverWorld() * props::at(props::lever::signalPivot + glm::vec3(-.02f, -.035f, -.008f)));
    monitor = unique(p.monitor, layer::world, props::at(layout::monitor) * props::turnY(layout::monitorYaw));
    camera = unique(p.camera, layer::world, cameraWorld());
    lantern = unique(p.lantern, layer::world);
    for (std::size_t i = 0; i < uniform.size(); ++i)
        uniform[i] = unique(p.uniform[i], layer::clerk);
    train = unique(p.train, layer::effect);
    leftShade = unique(p.contact.left, layer::clerk);
    rightShade = unique(p.contact.right, layer::clerk);
    bodyShade = unique(p.contact.body, layer::clerk);
    (void)unique(p.contact.scenery, layer::effect);
    emblem = unique(p.emblem, layer::effect);
    if (station.dust.ready()) // Its own slot on the effect layer, so no gameplay ray can hit a mote.
        (void)unique(p.dust, layer::effect);
    for (std::size_t i = 0; i < tallyParts.size(); ++i)
        tallyParts[i] = unique(p.robot[i], layer::world);
    parcelPool = actors.pool(p.parcels);
    sparkPool = actors.pool(p.sparks);

    targets = {{p.key, Target::key},         {p.lever, Target::lever},      {p.leverArm, Target::lever},
               {p.signalArm, Target::lever}, {p.signalLamp, Target::lever}, {p.monitor, Target::monitor},
               {p.lantern, Target::robot}};
    for (auto node : p.robot)
        targets.emplace_back(node, Target::robot);
    for (auto node : p.parcels)
        targets.emplace_back(node, Target::parcel);
    restart();
}

// Back to the start of the shift. Split view and weather stay as chosen.
inline void Game::restart() {
    for (auto& p : parcels) {
        if (p.actor)
            actors.destroy(*p.actor);
        p = {};
    }
    for (auto& s : sparks) {
        if (s.actor)
            actors.destroy(*s.actor);
        s = {};
    }
    const bool split = status_.split, weather = status_.weather;
    status_ = {};
    status_.split = split;
    status_.weather = weather;
    pose = {};
    const auto to = layout::key - pose.eye; // Start with the key under the crosshair.
    pose.yaw = std::atan2(to.x, -to.z);
    pose.pitch = std::atan2(to.y, std::hypot(to.x, to.z));
    walkPose = pose;
    clerkMotion = {};
    clerkMotion.anchor = {pose.eye.x, 0, pose.eye.z};
    clerkMotion.facing = props::pi - pose.yaw;
    attention = greetingCooldown = 0;
    velocity = glm::vec3(0);
    time = routing = stride = recoil = inspectYaw = inspectPitch = toastLeft = zoomed = 0;
    liveZoomHeld = false;
    sparked = false;
    parcelSerial = 0;
    aimedParcel.reset();
    play(clips.idle, true, 0);
    cut = true;
    place();
    aim();
}

inline void Game::play(int clip, bool loop, float fade) {
    if (!tally.play(clip, loop, fade))
        throw std::logic_error("Tally cannot play a validated clip");
}

inline void Game::say(std::string_view text) {
    const auto n = std::min(text.size(), toast.size());
    std::copy_n(text.begin(), n, toast.begin());
    status_.message = {toast.data(), n};
    toastLeft = 2.8f;
}

inline void Game::step(const Input& raw, float dt) {
    const auto axis = [](float v, float limit) {
        return std::isfinite(v) ? std::clamp(v, -limit, limit) : 0.f;
    };
    Input in = raw;
    for (float* v : {&in.forward, &in.right, &in.up})
        *v = axis(*v, 1);
    for (float* v : {&in.yaw, &in.pitch})
        *v = axis(*v, props::pi);
    dt = std::isfinite(dt) ? std::clamp(dt, 0.f, .1f) : 0.f;

    if (in.reset) {
        showCounts = reportKeep = false;
        restart();
        say("NEW SHIFT");
        return;
    }
    if (in.stats) {
        showCounts = !showCounts;
        counts = {};
    }
    if (in.keep && pipelineView) {
        setKeepSplit(!keepSplit());
        reportKeep = !showCounts && !status_.frozen && !in.freeze;
    }
    if (in.grade)
        toggleGrade();
    if (in.layers && pipelineView && allowLayers) {
        showLayers = !showLayers;
        cut = true;
    }
    if (in.freeze || status_.frozen) {
        freezeStep(in, dt);
        return;
    }
    liveZoomHeld = in.zoom;
    ++status_.ticks;
    time += dt;
    if (in.flashlight) {
        status_.flashlight = !status_.flashlight;
        say(status_.flashlight ? "FLASHLIGHT ON" : "FLASHLIGHT OFF");
    }
    if (in.split) {
        status_.split = !status_.split;
        say(status_.split ? "SPLIT WITH COUNTER CAM" : "SPLIT CLOSED");
    }
    if (in.weather)
        toggleWeather();
    if (in.fly || in.portrait) {
        toggleFly();
        if (in.portrait && status_.fly)
            frameClerk();
        in.interact = false; // The switch wins, so E cannot reopen the key it just stowed.
    }
    look(in);
    walk(in, dt);
    // E and X act on the lens the player saw. Without a pick, wait for
    // the new lens and do just one raycast pass for the next prompt.
    const bool pick = in.interact || in.remove;
    if (pick)
        aim();
    if (in.interact)
        interact();
    if (in.spawn)
        spawnParcel();
    if (in.remove)
        removeParcel();
    // Inspection eases back to 1x even while the button stays down.
    const float previousZoom = zoomed;
    zoomed = std::clamp(zoomed + (in.zoom && !status_.inspecting ? dt : -dt) / zoomTime, 0.f, 1.f);
    if (!pick || zoomed != previousZoom)
        aim();
    const bool clear = won();
    simulate(dt);
    const auto& owner = status_.fly ? walkPose : pose;
    const bool portrait = in.portrait && status_.fly;
    const bool openingSplit = in.split && status_.split && status_.step != Step::routing;
    clerkMotion.advance(
        {owner.eye.x, 0, owner.eye.z}, status_.fly ? clerkMotion.facing : props::pi - owner.yaw, dt, pose.eye,
        direction(pose.yaw, pose.pitch), status_.fly, portrait || openingSplit || (!clear && won()));
    place();
    if (in.interact || in.spawn || in.remove)
        aim(); // A picked-up or removed prop cannot remain an active prompt.
}

// Neither transition spends simulation time or consumes a gameplay action.
// In between, use the same bounded flight controls on a temporary camera.
inline void Game::freezeStep(const Input& in, float dt) {
    if (!status_.frozen) {
        resume = {pose, velocity, zoomed, viewAspect, status_.fly, in.zoom != liveZoomHeld};
        pose.eye = playerCamera(16, 9).eye; // Carry the current walking bob into the lens.
        velocity = glm::vec3(0);
        status_.frozen = status_.fly = true;
        cut = true;
    } else if (in.freeze || in.fly) {
        pose = resume.pose;
        velocity = resume.velocity;
        zoomed = resume.zoomed;
        viewAspect = resume.aspect; // Refit on return if the viewport changed during flight.
        status_.fly = resume.fly;
        status_.frozen = false;
        cut = true;
        if (dusty())
            publishScene();
    } else {
        const auto previous = pose;
        look(in);
        walk(in, dt);
        // A paused half-zoom stays still until the player changes the button.
        if (in.zoom != liveZoomHeld)
            resume.adjustZoom = true;
        if (resume.adjustZoom)
            zoomed = std::clamp(zoomed + (in.zoom ? dt : -dt) / zoomTime, 0.f, 1.f);
        // The dust field is deterministic at a fixed time. Rebuild only its
        // camera-facing vertices, depth order and near fade as the lens moves.
        if (dusty() && (pose.eye != previous.eye || pose.yaw != previous.yaw || pose.pitch != previous.pitch))
            publishScene();
    }
}

inline void Game::toggleFly() {
    status_.fly = !status_.fly;
    status_.inspecting = false; // Still held. Inspection would lock the camera being entered.
    if (status_.fly) {
        walkPose = pose;
        say("FREE FLIGHT. BACKTICK RETURNS");
    } else {
        pose = walkPose;
        say("BACK ON FOOT");
    }
    velocity = glm::vec3(0);
    cut = true;
}

// Start free flight at eye level opposite the clerk. Try a three-quarter
// view first, then look for a clear arc around columns and the counter.
// Turn the clerk to meet the visitor if a wall blocks the preferred angle.
inline void Game::frameClerk() {
    constexpr float distance = .84f;
    const glm::vec2 feet{walkPose.eye.x, walkPose.eye.z};
    const auto clear = [&](glm::vec2 delta) {
        const auto eye = feet + delta;
        if (eye.y < 1.f || eye.y > layout::flyMax.z || std::abs(eye.x) > layout::flyMax.x)
            return false;
        for (const auto& c : layout::columns) {
            const auto v = c.centre - feet;
            const auto t = std::clamp(glm::dot(v, delta) / glm::dot(delta, delta), 0.f, 1.f);
            if (glm::length(v - t * delta) < c.radius + .12f)
                return false;
        }
        for (const auto& r : layout::furniture)
            if (glm::length(eye - glm::clamp(eye, r.minimum, r.maximum)) < .1f)
                return false;
        return true;
    };
    for (int i = 0; i < 16; ++i) {
        const float arc = (float(i / 2) + 1) * props::pi / 8 * (i % 2 ? -1.f : 1.f) - .12f;
        const float angle = props::pi - walkPose.yaw + arc;
        const glm::vec2 delta = distance * glm::vec2(std::sin(angle), std::cos(angle));
        if (!clear(delta))
            continue;
        pose.eye = {feet.x + delta.x, 1.215f, feet.y + delta.y};
        pose.yaw = std::atan2(-delta.x, delta.y);
        pose.pitch = .035f;
        clerkMotion.facing = angle - std::clamp(arc, -.4f, .4f);
        // Keep this heading until we return to the walking camera.
        toastLeft = 0;
        status_.message = {};
        return;
    }
}

inline void Game::toggleWeather() {
    const bool next = !status_.weather;
    if (!weatherHook) {
        if (!station.dust.ready()) {
            say("DUST UNAVAILABLE"); // notes() holds the reason.
            return;
        }
        status_.weather = next;
        say(next ? "EVENING DUST ON" : "EVENING DUST OFF");
    } else if (weatherHook(next)) {
        status_.weather = next;
        say(next ? "WEATHER ON" : "WEATHER OFF");
    } else
        say("WEATHER UNAVAILABLE");
}

inline void Game::look(const Input& in) {
    if (status_.inspecting && !status_.frozen) {
        inspectYaw = std::remainder(inspectYaw + 1.5f * in.yaw, 2 * props::pi);
        inspectPitch = std::clamp(inspectPitch - 1.5f * in.pitch, -1.5f, 1.5f);
        return;
    }
    pose.yaw = std::remainder(pose.yaw + in.yaw, 2 * props::pi);
    pose.pitch = std::clamp(pose.pitch + in.pitch, -1.45f, 1.45f);
}

inline void Game::walk(const Input& in, float dt) {
    glm::vec3 wish{0};
    if (!status_.inspecting || status_.frozen) {
        const auto ahead = status_.fly ? direction(pose.yaw, pose.pitch) : direction(pose.yaw, 0);
        wish = ahead * in.forward + rightward() * in.right;
        if (status_.fly)
            wish.y += in.up;
        const float length = glm::length(wish);
        if (length > 1)
            wish /= length;
        wish *= status_.fly ? 3.2f : 2.3f;
    }
    velocity += (wish - velocity) * (1 - std::exp(-12 * dt));
    pose.eye += velocity * dt;
    if (status_.fly) {
        pose.eye = glm::clamp(pose.eye, layout::flyMin, layout::flyMax);
        return;
    }
    pose.eye.y = layout::eyeHeight;
    stride = std::fmod(stride + glm::length(velocity) * dt * 5.5f, 2 * props::pi);

    glm::vec2 p{pose.eye.x, pose.eye.z};
    const auto push = [&](glm::vec2 nearest, float radius) {
        const auto d = p - nearest;
        const float length = glm::length(d);
        if (length < radius)
            p = length > 1e-5f ? nearest + d * (radius / length) : nearest + glm::vec2(0, radius);
    };
    for (int pass = 0; pass < 2; ++pass) {
        for (const auto& c : layout::columns)
            push(c.centre, c.radius + layout::bodyRadius);
        for (const auto& r : layout::furniture) {
            const auto nearest = glm::clamp(p, r.minimum, r.maximum);
            if (nearest == p) // Inside the box. Leave through the hall side.
                p.y = r.maximum.y + layout::bodyRadius;
            else
                push(nearest, layout::bodyRadius);
        }
        p = glm::clamp(p, layout::walkMin, layout::walkMax);
    }
    pose.eye.x = p.x;
    pose.eye.z = p.y;
}

inline Target Game::classify(std::size_t draw) const {
    const auto actor = actors.actor(draw);
    if (!actor)
        return Target::none;
    const auto node = actors.node(*actor);
    for (const auto& [root, target] : targets)
        if (root == node)
            return target;
    return Target::none;
}

// A near miss still counts. Project each usable object and accept the closest
// one near the crosshair when a direct ray reaches it without a blocker.
inline Target Game::assist(const render::Perspective& lens) const {
    struct Candidate {
        Target target = Target::none;
        glm::vec3 point{0};
    };
    std::array<Candidate, 4> list;
    std::size_t count = 0;
    if (status_.step == Step::findKey)
        list[count++] = {Target::key, layout::key};
    if (status_.step != Step::routing)
        list[count++] = {Target::lever, leverHandle()};
    list[count++] = {Target::robot,
                     glm::vec3(anim::attachment(tallyWorld(), tally.joints(), int(props::robot::head),
                                                props::at({0, .055f, 0}))[3])};
    list[count++] = {Target::monitor, glm::vec3(props::at(layout::monitor) * glm::vec4(0, .2f, 0, 1))};
    Target best = Target::none;
    float nearest = .06f; // Fraction of the view height.
    for (std::size_t i = 0; i < count; ++i) {
        const auto& c = list[i];
        const auto p = lens.project(c.point);
        if (!p || !p->inside)
            continue;
        const float miss = glm::length((p->uv - glm::vec2(.5f)) * glm::vec2(lens.aspect, 1));
        const auto to = c.point - lens.eye;
        const float length = glm::length(to);
        if (miss >= nearest || length > layout::reach || length < .05f)
            continue;
        const auto hit = picker.raycast(render::Ray{lens.eye, to / length, length + .05f}, layer::world);
        if (hit && classify(hit->draw) == c.target) {
            best = c.target;
            nearest = miss;
        }
    }
    return best;
}

inline void Game::aim() {
    status_.target = Target::none;
    status_.parcelAimed = false;
    aimedParcel.reset();
    if (status_.inspecting)
        return;
    const auto lens = playerCamera(16, 9);
    auto ray = lens.ray(.5f, .5f);
    if (!ray)
        return;
    ray->distance = std::min(ray->distance, layout::reach);
    if (const auto hit = picker.raycast(*ray, layer::world))
        status_.target = classify(hit->draw);
    if (status_.target == Target::none)
        status_.target = assist(lens);
    if (const auto hit = picker.raycast(*ray, layer::parcel)) {
        const auto actor = actors.actor(hit->draw);
        for (std::size_t i = 0; i < parcels.size(); ++i)
            if (actor && parcels[i].actor == actor)
                aimedParcel = i;
    }
    status_.parcelAimed = aimedParcel.has_value();
}

inline void Game::interact() {
    if (status_.inspecting) {
        status_.inspecting = false;
        say("KEY STOWED");
        return;
    }
    switch (status_.target) {
    case Target::key:
        status_.holding = true;
        status_.step = Step::throwLever;
        play(clips.wave, false);
        say("SIGNAL KEY 7. NOW THE ROUTE LEVER");
        return;
    case Target::lever:
        if (status_.step == Step::findKey) {
            play(clips.shake, false);
            say("LOCKED. THE BRASS KEY IS ON THE COUNTER");
        } else if (status_.step == Step::throwLever) {
            insertScale = 1 / zoom();
            insertFrom =
                heldKey() * props::scaled(glm::vec3(zoom())); // Rigid, so it converts to a quaternion.
            status_.holding = false;
            status_.step = Step::routing;
            routing = 0;
            sparked = false;
            say("THE LEVER UNLOCKS");
        } else if (status_.step == Step::clear)
            say("ROUTE 7 IS SET");
        return;
    case Target::robot:
        play(clips.wave, false);
        say(status_.step == Step::findKey      ? "TALLY SAYS THE KEY IS ON THE COUNTER"
            : status_.step == Step::throwLever ? "TALLY SAYS TRY THE KEY IN THE LEVER"
                                               : "TALLY SAYS THE 23:07 THANKS YOU");
        return;
    case Target::monitor:
        say("LIVE HALL FEED. V TOGGLES THE COUNTER CAM");
        return;
    case Target::none:
    case Target::parcel:
        break;
    }
    if (status_.holding) {
        status_.inspecting = true;
        inspectYaw = inspectPitch = 0;
        velocity = glm::vec3(0);
    }
}

inline void Game::spawnParcel() {
    const auto slot = std::ranges::find_if(parcels, [](const Parcel& p) { return !p.actor; });
    const auto ahead = direction(pose.yaw, 0);
    Parcel next;
    next.position = pose.eye + .9f * ahead - glm::vec3(0, .3f, 0);
    next.position.x = std::clamp(next.position.x, layout::walkMin.x + .2f, layout::walkMax.x - .2f);
    next.position.z = std::clamp(next.position.z, layout::walkMin.y + .2f, layout::walkMax.y - .2f);
    next.position.y = std::max(next.position.y, props::parcelHalfHeight);
    next.yaw = -pose.yaw + .35f * (noise(std::uint32_t(parcelSerial)) - .5f);
    constexpr std::array tints{glm::vec3(1), glm::vec3(.85f, .72f, .6f), glm::vec3(.7f, .82f, .9f),
                               glm::vec3(.95f, .6f, .5f)};
    next.tint = tints[parcelSerial % tints.size()];
    next.serial = ++parcelSerial;
    // The pool enforces the limit as well. An empty result is a normal refusal.
    if (slot != parcels.end())
        next.actor = actors.trySpawn(parcelPool, props::at(next.position) * props::turnY(next.yaw),
                                     {.tint = next.tint, .layers = layer::parcel});
    if (!next.actor) {
        --parcelSerial;
        say("ALL 8 PARCELS ARE OUT. X REMOVES ONE");
        return;
    }
    *slot = next;
    ++status_.parcels;
    say("PARCEL DROPPED");
}

// X takes the parcel under the crosshair, otherwise the newest one.
inline void Game::removeParcel() {
    std::size_t chosen = parcels.size();
    if (aimedParcel)
        chosen = *aimedParcel;
    else
        for (std::size_t i = 0; i < parcels.size(); ++i)
            if (parcels[i].actor && (chosen == parcels.size() || parcels[i].serial > parcels[chosen].serial))
                chosen = i;
    if (chosen == parcels.size()) {
        say("NO PARCELS TO REMOVE. N DROPS ONE");
        return;
    }
    actors.destroy(*parcels[chosen].actor);
    parcels[chosen] = {};
    for (auto& p : parcels)
        p.resting = false; // Anything stacked on it falls.
    --status_.parcels;
    aimedParcel.reset();
    say("PARCEL REMOVED");
}

// Gold sparks from the pivot when the lever reaches its stop.
inline void Game::burst() {
    const auto origin =
        glm::vec3(leverWorld() * glm::vec4(props::lever::pivot + glm::vec3(0, .03f, .05f), 1));
    for (std::uint32_t i = 0; i < sparks.size(); ++i) {
        auto& s = sparks[i];
        if (s.actor)
            actors.destroy(*s.actor);
        s = {};
        s.position = origin;
        s.velocity = {1.8f * (noise(4 * i) - .5f), 1.1f + 1.9f * noise(4 * i + 1),
                      .25f + 1.4f * noise(4 * i + 2)};
        s.life = .6f + .8f * noise(4 * i + 3);
        s.actor = actors.trySpawn(sparkPool, props::at(s.position), paint(layer::effect, {3.f, 1.6f, .4f}));
    }
}

inline void Game::simulate(float dt) {
    if (status_.step == Step::routing || status_.step == Step::clear) {
        routing = std::min(routing + dt, 3600.f);
        if (!sparked && routing >= impact) {
            sparked = true;
            recoil = 1;
            burst();
            play(clips.cheer, true);
        }
        if (status_.step == Step::routing && routing >= finish) {
            status_.step = Step::clear;
            say("TURN AROUND   TRAIN DEPARTING");
        }
        if (tally.clip() == clips.cheer && routing > 7)
            play(clips.idle, true, .4f);
    }

    // Give Tally time to notice a visitor. Avoid interrupting an interaction.
    greetingCooldown = std::max(0.f, greetingCooldown - dt);
    attention = status_.target == Target::robot ? attention + dt : 0.f;
    if (attention >= .35f && greetingCooldown == 0 && tally.clip() == clips.idle) {
        play(clips.wave, false);
        greetingCooldown = 6.f;
    }
    if (!tally.advance(dt))
        throw std::logic_error("Tally's animation step failed");
    if (tally.finished())
        play(clips.idle, true, .3f);
    // Tally watches the player, except where a clip owns the head.
    const auto gaze = glm::vec3(glm::inverse(tallyWorld()) * glm::vec4(pose.eye, 1));
    tally.aim(int(props::robot::head), {0, 0, 1}, gaze, .9f, tally.clip() == clips.idle ? .85f : .3f);

    for (auto& p : parcels) {
        if (!p.actor || p.resting)
            continue;
        p.speed -= 9.81f * dt;
        p.position.y += p.speed * dt;
        // Rise past every settled parcel it overlaps, so quick drops stack.
        constexpr float height = 2 * props::parcelHalfHeight;
        float support = std::max(p.position.y, props::parcelHalfHeight);
        for (bool moved = true; moved;) {
            moved = false;
            for (const auto& q : parcels)
                if (q.actor && q.resting && &q != &p && std::abs(q.position.x - p.position.x) < .3f &&
                    std::abs(q.position.z - p.position.z) < .23f &&
                    std::abs(q.position.y - support) < height - 1e-4f) {
                    support = q.position.y + height;
                    moved = true;
                }
        }
        if (support > p.position.y) {
            p.position.y = support;
            p.resting = p.speed > -.8f;
            p.speed = p.resting ? 0 : -.25f * p.speed;
        }
    }

    status_.sparks = 0;
    for (auto& s : sparks) {
        if (!s.actor)
            continue;
        s.age += dt;
        if (s.age >= s.life) {
            actors.destroy(*s.actor);
            s = {};
            continue;
        }
        s.velocity.y -= 9.81f * dt;
        s.position += s.velocity * dt;
        const bool counter = std::abs(s.position.x) < layout::counterHalfWidth && s.position.z > 0 &&
                             s.position.z < layout::counterDepth && s.position.y > layout::counterTop - .15f;
        const float surface = (counter ? layout::counterTop : 0.f) + .011f;
        if (s.position.y < surface && s.velocity.y < 0) {
            s.position.y = surface;
            s.velocity = {.6f * s.velocity.x, -.35f * s.velocity.y, .6f * s.velocity.z};
        }
        ++status_.sparks;
    }

    recoil *= std::exp(-7 * dt);
    if (toastLeft > 0 && (toastLeft -= dt) <= 0) {
        toastLeft = 0;
        status_.message = {};
    }
}

inline float Game::leverAngle() const {
    const float t = std::clamp((routing - throwStart) / (impact - throwStart), 0.f, 1.f);
    const float swing = glm::mix(props::lever::rest, props::lever::thrown, std::pow(t, 2.2f));
    const float after = std::max(routing - impact, 0.f);
    return swing - .07f * std::exp(-8 * after) * std::abs(std::sin(22 * after)); // Settles against the stop.
}

inline glm::vec3 Game::leverHandle() const {
    return glm::vec3(leverWorld() * props::at(props::lever::pivot) * props::turnX(leverAngle()) *
                     glm::vec4(0, .3f, 0, 1));
}

inline glm::vec3 Game::objective() const {
    return status_.step == Step::findKey ? layout::key : leverHandle();
}

inline glm::mat4 Game::heldKey() const {
    const auto f = direction(pose.yaw, pose.pitch), r = rightward(), u = glm::cross(r, f);
    const auto x = glm::normalize(.45f * f - .75f * r + .35f * u);
    const auto y = glm::normalize(u - x * glm::dot(u, x));
    const float sway = .004f * std::sin(1.7f * time) + .006f * std::sin(stride);
    // Half the view is tan(fov / 2) * aspect wide per metre of depth. Pull the
    // key inward on narrow views and push it away once its length cannot fit.
    const float away = std::clamp(.4f / viewAspect, 1.f, 2.f), depth = .36f * away;
    const float side = std::min(.19f, .92f * depth * std::tan(.5f * fov) * viewAspect - .034f);
    // Shrink the key and its offset by the zoom. It keeps its place and size on
    // screen without moving deeper into the counter.
    const float shrink = 1 / zoom();
    const auto p = pose.eye + depth * f + side * shrink * r - (.14f * away + sway) * shrink * u;
    return glm::mat4{glm::vec4(x, 0), glm::vec4(y, 0), glm::vec4(glm::cross(x, y), 0), glm::vec4(p, 1)} *
           props::scaled(glm::vec3(shrink));
}

inline glm::mat4 Game::inspectedKey() const {
    const auto f = direction(pose.yaw, pose.pitch), r = rightward(), u = glm::cross(r, f);
    // The key reaches .08 m from its centre. Keep it and a margin in the width.
    const float depth = std::clamp(.1f / (std::tan(.5f * fov) * viewAspect), .26f, .8f);
    const glm::mat4 view{glm::vec4(r, 0), glm::vec4(u, 0), glm::vec4(-f, 0),
                         glm::vec4(pose.eye + depth * f, 1)};
    // The scale holds its size on screen while an active zoom eases out.
    return view * props::turnY(inspectYaw) * props::turnX(inspectPitch + props::pi / 2) *
           props::scaled(glm::vec3(1 / zoom())) * props::at({-props::keyCentre, 0, 0});
}

// Write every moving object, commit once, then refresh picking for the next
// step. The picker therefore sees exactly what the next frame shows.
inline void Game::place() {
    // A cut or resize can request a refit even when step() didn't run.
    // Keep the key and all other actors at their paused transforms.
    if (status_.frozen)
        return;
    const auto glow = [&](Target t) {
        return status_.target == t && !status_.inspecting ? glm::vec3(.14f, .09f, .03f) : glm::vec3(0);
    };
    const float pulse = .5f + .5f * std::sin(3.2f * time);
    const bool routed = status_.step == Step::routing || status_.step == Step::clear;

    if (status_.step == Step::findKey) {
        actors.move(key, props::at(layout::key) * props::turnY(layout::keyYaw));
        actors.style(key,
                     paint(layer::world, glm::vec3(.8f, .48f, .12f) * (.25f + pulse) + glow(Target::key)));
    } else if (!routed) {
        actors.move(key, status_.inspecting ? inspectedKey() : heldKey());
        actors.style(key, paint(layer::held));
    } else {
        const float t = glm::smoothstep(0.f, turnStart, routing);
        const float turn = glm::smoothstep(turnStart, turnEnd, routing) * props::pi / 2;
        auto world = keyholeWorld(turn);
        if (t < 1) {
            const auto q =
                glm::slerp(glm::quat_cast(glm::mat3(insertFrom)), glm::quat_cast(glm::mat3(world)), t);
            const auto p = glm::mix(glm::vec3(insertFrom[3]), glm::vec3(world[3]), t);
            world = props::at(p) * glm::mat4_cast(glm::normalize(q)) *
                    props::scaled(glm::vec3(1 + (insertScale - 1) * (1 - t)));
        }
        actors.move(key, world);
        actors.style(key, paint(layer::effect)); // Visible everywhere. Picks reach the lever behind it.
    }

    const auto lever = leverWorld();
    const float signal = props::lever::signalClear * glm::smoothstep(signalStart, signalEnd, routing);
    actors.move(leverArm, lever * props::at(props::lever::pivot) * props::turnX(leverAngle()));
    actors.move(signalArm, lever * props::at(props::lever::signalPivot) * props::turnZ(signal));
    const auto leverGlow = glow(Target::lever);
    for (const auto& part : {leverFrame, leverArm, signalArm})
        actors.style(part, paint(layer::world, leverGlow));
    const glm::vec3 lamp = routing >= lampTime ? glm::vec3(.08f, 2.4f, .7f) : glm::vec3(2.4f, .14f, .05f);
    actors.style(signalLamp, paint(layer::world, lamp));
    actors.style(monitor, paint(layer::world, glow(Target::monitor)));

    const auto robot = tallyWorld();
    const auto robotGlow = glow(Target::robot);
    for (std::size_t i = 0; i < tallyParts.size(); ++i) {
        actors.move(tallyParts[i], anim::attachment(robot, tally.joints(), i));
        actors.style(tallyParts[i], paint(layer::world, robotGlow));
    }
    const auto hand = anim::attachment(robot, tally.joints(), int(props::robot::handR), props::lanternGrip);
    actors.move(lantern, hand);
    lanternAnchor = glm::vec3(hand[3]);
    actors.style(lantern, paint(layer::world, lamp));

    const auto skin = clerkMotion.matrices(time);
    for (std::size_t i = 0; i < uniform.size(); ++i)
        actors.move(uniform[i], skin[i]);
    const auto shadow = [&](game::Actor shade, glm::vec3 centre, float lift) {
        centre.y = contacts::actorHeight;
        actors.move(shade, props::at(centre) * props::turnY(clerkMotion.facing));
        actors.style(shade, paint(layer::clerk, glm::vec3(0), 1 - glm::smoothstep(.01f, .14f, lift)));
    };
    shadow(bodyShade, clerkMotion.anchor, 0);
    const auto boot = [&](game::Actor shade, unsigned part) {
        const auto centre =
            glm::vec3(skin[part] * glm::vec4(props::clerk::pivots[part].x, 0, contacts::bootAhead, 1));
        shadow(shade, centre, centre.y);
    };
    boot(leftShade, props::clerk::bootL);
    boot(rightShade, props::clerk::bootR);

    // Accelerate out of the platform once the signal has cleared.
    const float departure = std::clamp(routing - 2.6f, 0.f, 11.f);
    actors.move(train, props::at({.34f * departure * departure, 0, skyline::trackCentre}));
    actors.style(emblem, paint(layer::effect, glm::vec3(0), glm::smoothstep(impact, emblemEnd, routing)));

    for (std::size_t i = 0; i < parcels.size(); ++i) {
        const auto& p = parcels[i];
        if (!p.actor)
            continue;
        actors.move(*p.actor, props::at(p.position) * props::turnY(p.yaw));
        actors.style(*p.actor, {.tint = p.tint,
                                .flash = aimedParcel == i ? glm::vec3(.16f, .04f, .02f) : glm::vec3(0),
                                .layers = layer::parcel});
    }
    for (const auto& s : sparks)
        if (s.actor)
            actors.move(*s.actor,
                        props::at(s.position) * props::scaled(glm::vec3(std::max(.05f, 1 - s.age / s.life))));

    // The hall keeps its own clock hand. It is not an actor.
    if (station.secondHand)
        station.scene.nodes[*station.secondHand].local =
            station.secondHandRest * props::turnZ(-glm::radians(6 * std::fmod(time, 60.f)));

    publishScene();
}

inline void Game::publishScene() {
    // One write serves every view. update() then commits its revision.
    const auto side = shownSplit ? tallyCamera(shownWidth - shownWidth / 2, shownHeight) : tallyCamera(8, 9);
    const std::array lenses{feedCamera().eye, side.eye};
    status_.motes = station.dust.update(station.scene, dusty(), time, playerCamera(16, 9), lenses);

    actors.update();
    if (picker.stale())
        picker.refit();
}

inline render::Perspective Game::playerCamera(unsigned width, unsigned height) const {
    const float bob =
        status_.fly ? 0 : .012f * std::sin(stride) * std::min(glm::length(velocity) / 2.3f, 1.f);
    const float shake = .006f * recoil * std::sin(70 * time);
    const float scale = zoom(); // Optical zoom divides the half-angle tangent. 1x
                                // keeps fov exactly.
    return {pose.eye + glm::vec3(0, bob, 0),
            direction(pose.yaw, pose.pitch + shake),
            scale > 1 ? 2 * std::atan(std::tan(.5f * fov) / scale) : fov,
            float(width) / float(height),
            nearClip,
            farClip};
}

// Keep the clerk in the lower half of the frame with the counter above.
// On a narrow screen, bring the clerk towards the centre to keep both arms.
inline render::Perspective Game::tallyCamera(unsigned width, unsigned height) const {
    const auto back = glm::normalize(sideOffset);
    const float aspect = float(width) / float(height);
    const float extent = std::clamp(sideWidth / aspect, 2.8f, sideHeight);
    const float lead = std::min({1.22f, .5f * extent * aspect, .7f * (extent - 2.f)});
    const auto centre = clerkMotion.anchor + glm::vec3(0, 1.08f, -lead);
    return {.eye = centre + sideDistance * back,
            .forward = -back,
            .fovY = fov,
            .aspect = aspect,
            .nearClip = .05f,
            .farClip = farClip,
            .orthoHeight = extent};
}

// The monitor feed. The camera is fixed to the front left column, clear of the
// counter canopy, and starts just beyond its own lens. Perspective and the
// opposite side keep it distinct from the split view.
inline render::Perspective Game::feedCamera() {
    const auto f = glm::normalize(layout::cameraTarget - layout::camera);
    return {layout::camera + .17f * f, f, .64f, float(feedWidth) / float(feedHeight), .05f, farClip};
}

inline engine::gpu::Lighting Game::lighting() const {
    engine::gpu::Lighting l;
    l.clear = {.055f, .114f, .212f, 1};
    l.ambient = {.18f, .20f, .26f};
    l.exposure = 1.15f;
    l.direction = glm::normalize(glm::vec3(.25f, .85f, .55f));
    l.radiance = glm::vec3(1.6f, 1.34f, 1.f) * (won() ? 1.2f : 1.f);
    if (status_.flashlight) {
        const auto& owner = status_.frozen ? resume.pose : pose;
        const auto beam = direction(owner.yaw, owner.pitch);
        l.pointPosition = owner.eye + .15f * beam - glm::vec3(0, .08f, 0);
        l.pointIntensity = {30, 28, 23};
        l.spotDirection = beam;
        l.spotInnerCos = std::cos(glm::radians(13.f));
        l.spotOuterCos = std::cos(glm::radians(25.f));
    } else { // The single local light fills the counter like a pendant.
        l.pointPosition = {-.68f, 2.68f, .48f};
        l.pointIntensity = {12.2f, 9.2f, 6.5f};
    }
    if (dusty()) {
        l.fogColor = air::hazeColor;
        l.fogDensity = air::hazeDensity;
    }
    return l;
}

// Keep the room lit while the flashlight is on. The emissive lenses and
// their light sources use the same poses and the same route signal clock.
inline void Game::lightRoom(engine::gpu::Pipeline& pipeline, engine::gpu::Lighting& light) const {
    using render::lights::Light;
    std::array<Light, 16> bulbs;
    size_t count = 0;
    const auto point = [&](glm::vec3 p, glm::vec3 cd, float range, float radius) {
        bulbs.at(count++) = Light{p, range, cd, radius};
    };
    for (float x : {-4.8f, -1.64f, 1.64f, 4.8f})
        point({x, 3.78f, 1.08f}, {10.5f, 6.65f, 3.2f}, 5.6f, .27f);
    for (float x : {-3.63f, 3.63f}) {
        point({x, 4.1f, 3.5f}, {6.5f, 4.4f, 2.6f}, 5.4f, .32f);
        point({x, 2.65f, 5.18f}, {2.4f, 6.6f, 11.6f}, 5.6f, .32f);
    }
    // Pendants sit inside their opaque globes, so only free-standing spots cast.
    render::shadows::Options casting{.divisions = 1};
    const auto cast = [&] { casting.lights.push_back(static_cast<std::uint32_t>(count)); };
    // A downward wash from the marquee picks out the clerk and the key.
    // A cone past 60 degrees needs six cube faces, so trim its faint rim when casting.
    cast();
    const float wash = glm::radians(localShadows ? 59.5f : 61.f);
    bulbs.at(count++) = {{-.85f, 2.9f, .64f}, 4.2f, {10.5f, 7.3f, 4.4f}, .16f,
                         {.36f, -.86f, .62f}, wash, glm::radians(26.f)};
    // Cool spill from the ticket grille crosses the amber pendant wash.
    cast();
    bulbs.at(count++) = {{1.02f, 2.24f, .42f}, 3.6f, {.86f, 2.7f, 5.2f}, .27f,
                         {-.52f, -.34f, 1.f}, glm::radians(41.f), glm::radians(19.f)};
    point({1.9f, 2.18f, 3.85f}, {.62f, 2.3f, 4.35f}, 3.7f, .28f);
    point(layout::monitor + glm::vec3(0, .28f, .18f), {.009f, .08f, .094f}, .78f, .17f);
    const auto signal = routing >= lampTime ? glm::vec3(.04f, 1, .34f) : glm::vec3(1, .07f, .022f);
    point(lanternAnchor + glm::vec3(0, -.046f, .03f), .015f * signal, .43f, .055f);
    point(layout::lever + glm::vec3(.03f, .21f, .07f), .026f * signal, .54f, .065f);
    const float t = std::clamp(routing - 2.6f, 0.f, 11.f);
    point({.34f * t * t, 1.9f, skyline::trackCentre - .9f}, {6, 3.1f, 1.4f}, 5.f, .52f);
    if (status_.flashlight) {
        cast();
        bulbs.at(count++) = {light.pointPosition, 13.f, light.pointIntensity, .08f, light.spotDirection,
                             glm::radians(25.f), glm::radians(13.f)};
    }
    light.pointIntensity = glm::vec3(0);
    light.spotOuterCos = -1;
    light.spotInnerCos = -1;
    light.radiance = glm::vec3(1.34f, 2.12f, 3.74f);
    light.exposure = pipelineExposure;
    pipeline.setLights(std::span(bulbs).first(count));
    if (localShadows)
        pipeline.setShadowPages(casting);
}

template<class Display>
inline void Game::draw(Display& device, unsigned width, unsigned height, float renderScale) {
    if (!width || !height) {
        display = nullptr;
        keptScales.reset();
        charges = {};
        counts = {};
        return;
    }
    constexpr bool physical = std::is_same_v<Display, engine::gpu::Pipeline>;
    if (physical && autoKeep)
        keepRequested = smallViews(width, height, renderScale);
    const bool retain = physical && keepRequested;
    const bool split = status_.split && width >= 64;
    const unsigned mainWidth = split ? width / 2 : width;
    const auto mainImage = viewImage<Display>(mainWidth, height, renderScale, split);
    const auto sideImage = split ? viewImage<Display>(width - mainWidth, height, renderScale, true)
                                 : engine::gpu::RenderTarget{};
    const bool resize = display != &device || pipelineView != physical || shownWidth != width || shownHeight != height;
    const bool viewChanged = resize || shownScale != renderScale || shownSplit != split;
    if (viewChanged || shownKeep != retain) {
        const auto clear = lighting().clear;
        const auto previous = changedLayouts;
        std::optional<Scales> next;
        if (retain) {
            if (!resize && keptScales && keptScales->forView(split) == renderScale) {
                next = keptScales;
            } else {
                // A simultaneous camera and resolution change is a request for
                // two distinct sizes. Keep the outgoing one for the return cut.
                const bool pair = !resize && shownSplit != split &&
                                  (!autoKeep || smallViews(width, height, shownScale));
                const Scales scales{pair && split ? shownScale : renderScale,
                                    pair && !split ? shownScale : renderScale};
                if (auto views = splitTargets(width, height, scales)) {
                    (*views)[feedTarget].material = station.props.feedMaterial;
                    for (auto& target : *views)
                        target.clearHint = clear;
                    try {
                        device.setTargets(*views);
                        next = scales;
                        ++changedLayouts;
                    } catch (const std::length_error&) {
                        // Adapter padding exceeded the estimate. Retry only the active views.
                    }
                }
            }
        }
        // A rejected K request leaves a matching active-only set intact.
        // Do not retry every frame, reset its history or reallocate on K off.
        if (!next && (viewChanged || keptScales)) {
            const std::array views{
                engine::gpu::RenderTarget{feedWidth, feedHeight, station.props.feedMaterial, clear},
                engine::gpu::RenderTarget{mainImage.width, mainImage.height, UINT32_MAX, clear},
                engine::gpu::RenderTarget{sideImage.width, sideImage.height, UINT32_MAX, clear}};
            device.setTargets(std::span(views).first(split ? 3u : 2u));
            ++changedLayouts;
        }
        if constexpr (physical) {
            if (previous != changedLayouts) {
                storage = {};
                const unsigned views = next ? 4u : split ? 3u : 2u;
                for (unsigned i = 0; i < views; ++i)
                    storage[i] = device.targetStorage(i);
            }
            charges = targetCharges(storage, split, next.has_value());
        } else {
            storage = {};
            charges = {};
        }
        keptScales = next;
        pipelineView = physical;
        shownKeep = retain;
        display = &device;
        shownWidth = width;
        shownHeight = height;
        shownSplit = split;
        shownScale = renderScale;
        renderedWidth = mainImage.width;
        renderedHeight = mainImage.height;
        cut = cut || viewChanged || previous != changedLayouts;
    }
    if (reportKeep) {
        say(!retain ? "SPARE VIEWS OFF" : keptScales ? "BOTH VIEWS READY" : "ACTIVE VIEWS ONLY");
        reportKeep = false;
    }
    const View playerTarget = keptScales && split ? splitPlayerTarget : mainTarget;
    // Match the carried key and dust exclusion to the new lenses.
    const float aspect = float(mainWidth) / float(height);
    const bool refit = status_.holding && aspect != viewAspect;
    viewAspect = aspect;
    if (refit || (cut && dusty()))
        place();

    auto light = lighting();
    if constexpr (physical)
        lightRoom(device, light);
    if (showCounts)
        counts = {};
    const auto drawView = [&](View target, [[maybe_unused]] render::Renderer<>& renderer, const render::Perspective& lens,
                              unsigned viewWidth, unsigned viewHeight, std::uint32_t mask) {
        render::ViewInput view{
            .camera = lens, .width = viewWidth, .height = viewHeight, .time = time, .cut = cut};
        auto visible = station.cutaway.policy(actors.policy(mask), clerkMotion.anchor, target == sideTarget);
        const auto index = target == playerTarget ? 0u : target == feedTarget ? 1u : 2u;
        auto* report = showCounts ? &counts[index] : nullptr;
        if constexpr (physical) {
            const bool inspect = showLayers && target != feedTarget;
            const SignalPolicy signal{visible, target != feedTarget && !inspect ? lampDraw : UINT32_MAX};
            const auto policy = render::weather::Policy(station.scene, signal, nullptr, &station.dust.quads());
            view.sampling = target == feedTarget || inspect ? render::Sampling::single : render::Sampling::temporal;
            auto grading = effects;
            if (inspect)
                grading.finish.debug = engine::gpu::Finish::layers;
            if (target != playerTarget || inspect)
                grading.finish.shutter = grading.finish.defocus = 0;
            if (grading.finish.defocus > 0)
                grading.finish.focusDistance = focusDistance();
            device.renderTo(target, view, light, grading, policy, report);
        } else {
            const auto policy = render::weather::Policy(station.scene, visible, nullptr, &station.dust.quads());
            const auto& packet = renderer.prepare(view, {}, policy);
            device.renderTo(target, packet, light);
            if (report) {
                engine::gpu::FrameStats stats;
                if (stats.record(station.scene, packet) == engine::gpu::FrameStats::Status::accepted)
                    *report = stats.totals();
            }
        }
    };
    // The monitor shows this frame's feed because the feed draws first.
    drawView(feedTarget, feedView, feedCamera(), feedWidth, feedHeight, layer::outside);
    const auto lens = playerCamera(mainWidth, height);
    // Hide the body while the free camera crosses the brim on takeoff and return.
    const auto relative = pose.eye - clerkMotion.anchor;
    const bool outside = status_.fly && (std::hypot(relative.x, relative.z) > .38f || relative.y > 2.05f);
    drawView(playerTarget, mainView, lens, mainImage.width, mainImage.height,
             layer::firstPerson | (outside ? layer::clerk : 0));
    if (split)
        drawView(sideTarget, sideView, tallyCamera(width - mainWidth, height), sideImage.width,
                 sideImage.height, layer::outside);
    cut = false;

    const float w = float(mainWidth), h = float(height);
    hud.clear();
    hud.target(playerTarget, {0, 0, w, h});
    if (split) {
        const float scale =
            std::max(1.f, std::min(std::floor(h / 300), std::floor(w / 65) / 2)); // As in overlay.
        hud.target(sideTarget, {w, 0, float(width) - w, h});
        hud.rect({w - 1, 0, 2, h}, {0, 0, 0, 1});
        hud.rect({w + 3 * scale, 5 * scale, font::width("COUNTER CAM", scale) + 10 * scale, 13 * scale},
                 {.02f, .03f, .045f, .75f});
        label("COUNTER CAM", w + 8 * scale, 8 * scale, scale, {.6f, .95f, .85f, 1});
    }
    if (volumes) {
        outlines.clear();
        outlines.sphere(lanternAnchor, .055f, {1, .71f, .22f, .8f}, 16);
        outlines.box({-layout::counterHalfWidth, 0, 0},
                     {layout::counterHalfWidth, layout::counterTop, layout::counterDepth},
                     glm::mat4(1), {.1f, 1, .8f, .68f});
        outlines.axes(leverWorld(), .26f, 2);
        engine::gpu::drawDebug(hud, outlines, lens, {0, 0, w, h}, {.maxQuads = 1500});
    }
    overlay(lens, w, h);
    device.present(hud, {0, 0, 0, 1});
}

inline void Game::label(std::string_view text, float x, float y, float scale, glm::vec4 color) {
    const glm::vec2 cell{font::cellWidth * scale, font::cellHeight * scale};
    hud.text(station.props.font, text, {x + scale, y + scale}, cell, {0, 0, 0, .75f * color.a});
    hud.text(station.props.font, text, {x, y}, cell, color);
}

inline void Game::centred(std::string_view text, float x, float y, float scale, glm::vec4 color) {
    label(text, x - .5f * font::width(text, scale), y, scale, color);
}

inline void Game::overlay(const render::Perspective& lens, float width, float height) {
    using namespace std::string_view_literals;
    // Height sets the HUD unit. Narrow views lower it in half steps so the cards fit.
    const float s = std::max(1.f, std::min(std::floor(height / 300), std::floor(width / 65) / 2));
    const float pad = 8 * s, row = 10 * s;
    const float cx = .5f * width, cy = .5f * height;
    const glm::vec4 gold{.98f, .78f, .36f, 1}, ivory{.96f, .93f, .86f, 1}, dim{.82f, .82f, .8f, .85f};
    const auto fit = [&](std::string_view text, float scale,
                         float inset = 0) { // Inset is the plate padding per side.
        const float most = (width - 2 * (pad + inset)) /
                           (float(font::cellWidth) * float(std::max<std::size_t>(text.size(), 1)));
        return std::max(.5f, std::min(scale, most));
    };
    const auto cramped = [&](std::string_view text) {
        return fit(text, s, pad) < .7f * s;
    }; // Use shorter words.
    const auto plate = [&](float x, float y, float w, float h, float alpha) {
        const float edge = std::max(1.f, std::floor(.5f * s));
        hud.rect({x, y, w, h}, {.018f, .079f, .084f, .74f * alpha});
        hud.rect({x + edge, y + h, w - edge, edge}, {.015f, .025f, .025f, .65f * alpha});
        hud.rect({x, y, w, edge}, {.86f, .69f, .39f, .58f * alpha});
    };

    // The inspection key replaces the temporary tutorial, even during frozen flight.
    // Swatches are display values. Label each count so the key also works in grayscale.
    if (layersEnabled() && height >= 180 && width >= 80) {
        constexpr std::array names{"0"sv, "1"sv, "2"sv, "3"sv, "4"sv, "8"sv, "16"sv, "32"sv, "64+"sv};
        constexpr std::array colors{0x000000, 0x2a3252, 0x365090, 0x26689e, 0x0e82a0,
                                    0x2eac9c, 0xf0b24e, 0xffda8c, 0xfffaf2};
        const float k = std::min(s, (width - 2 * pad) / 276);
        const float y = height - pad - 15 * s;
        if (k >= .75f) {
            hud.rect({pad, y, 276 * k, 15 * k}, {.02f, .04f, .06f, .97f});
            label("I LAYERS", pad + 5 * k, y + 4 * k, k, ivory);
            for (std::size_t i = 0; i < names.size(); ++i) {
                const float x = pad + (58 + 23 * float(i)) * k;
                const auto rgb = colors[i];
                hud.rect({x - k, y + 3 * k, 9 * k, 9 * k}, {.45f, .46f, .48f, 1});
                hud.rect({x, y + 4 * k, 7 * k, 7 * k},
                         {float(rgb >> 16) / 255, float((rgb >> 8) & 255) / 255, float(rgb & 255) / 255, 1});
                label(names[i], x + 10 * k, y + 4 * k, k, ivory);
            }
        } else {
            label("I LAYERS", pad, y + 4 * s, 1, ivory);
        }
    }

    // The inspection card replaces the objective. Keep the centre clear in flight.
    float headerBottom = pad + 2 * row + 10 * s;
    if (showCounts || status_.frozen) {
        const auto title = status_.frozen ? "FROZEN   P RESUME"sv : "CAMERAS   G HIDE"sv;
        const unsigned n = showCounts ? (counts[2].views ? 3u : 2u) : 0u;
        const float room = width - 2 * pad - 11 * s;
        const bool compact = n && room < font::width("123.4 ACTIVE 123.4 IDLE 123.4 TOTAL", 1);
        const auto widest = compact ? "SPLIT 123 DRAWS 123456 PX"sv
                          : n ? "123.4 ACTIVE 123.4 IDLE 123.4 TOTAL"sv : title;
        const unsigned rows = 1 + n + (n ? (charges[0] ? 2 : 1) : 0);
        const auto mode = !pipelineView ? "K N/A"sv : !keepRequested ? "K OFF"sv :
                          splitReady() ? "K ON"sv : "K ACTIVE ONLY"sv;
        // Avoid crossing the split or the bottom edge in a tiny window.
        const float k = std::min({s, room / font::width(widest, 1), (height - 2 * pad - 7 * s) / (10 * rows)});
        if (k < .5f) {
            const auto shortText = status_.frozen ? "P RESUME"sv : mode;
            if (width > 10 && height >= 14)
                label(shortText, 3, 2, std::min(1.f, (width - 7) / font::width(shortText, 1)), gold);
            return;
        }
        const float span = font::width(widest, k);
        headerBottom = pad + rows * 10 * k + 6 * s;
        plate(pad, pad, span + 10 * s, headerBottom - pad, 1.15f);
        label(title, pad + 5 * s, pad + 4 * s, k, gold);
        constexpr std::array names{"MAIN"sv, "MONITOR"sv, "SPLIT"sv};
        for (unsigned i = 0; i < n; ++i) {
            const auto& t = counts[i];
            std::array<char, 80> line{};
            const auto written = t.views && compact
                ? std::format_to_n(line.begin(), line.size(), "{} {} DRAWS {} PX", i == 1 ? "FEED"sv : names[i],
                                   t.opaque.calls + t.transparent.calls, t.pixels).out
                : t.views
                ? std::format_to_n(line.begin(), line.size(), "{:7}  {:5} DRAWS  {:8} PX", names[i],
                                   t.opaque.calls + t.transparent.calls, t.pixels).out
                : std::format_to_n(line.begin(), line.size(), "{}  UNAVAILABLE", names[i]).out;
            const std::string_view text(line.data(), std::size_t(written - line.begin()));
            const float size = std::min(k, span / font::width(text, 1));
            label(text, pad + 5 * s, pad + 4 * s + (i + 1) * 10 * k, size, ivory);
        }
        if (n) {
            const float x = pad + 5 * s, y = pad + 4 * s + (n + 1) * 10 * k;
            if (charges[0]) {
#ifdef __EMSCRIPTEN__
                const auto unit = compact ? "WEB MIB"sv : "WEB PAYLOAD MIB"sv;
#else
                const auto unit = compact ? "D3D MIB"sv : "D3D12 ALLOC MIB"sv;
#endif
                label(mode, x, y, k, gold);
                label(unit, x + span - font::width(unit, k), y, k, dim);
                constexpr double mib = 1024. * 1024.;
                std::array<char, 64> line{};
                const auto end = compact
                    ? std::format_to_n(line.begin(), line.size(), "{:.1f} ACTIVE {:.1f} IDLE",
                                       targetBytes(0) / mib, targetBytes(1) / mib).out
                    : std::format_to_n(line.begin(), line.size(), "{:.1f} ACTIVE {:.1f} IDLE {:.1f} TOTAL",
                                                  targetBytes(0) / mib, targetBytes(1) / mib, targetBytes(2) / mib).out;
                label({line.data(), std::size_t(end - line.begin())}, x, y + 10 * k, k, ivory);
            } else {
                label(pipelineView ? "TARGET BYTES UNAVAILABLE"sv : "FORWARD   K UNAVAILABLE"sv, x, y, k, dim);
            }
        }
        if (status_.frozen || height < 180)
            return;
    }

    // Objective card.
    auto goal = status_.step == Step::findKey      ? "\x01 TAKE THE BRASS KEY FROM THE COUNTER"sv
                : status_.step == Step::throwLever ? "\x01 UNLOCK THE ROUTE LEVER"sv
                : status_.step == Step::routing    ? "\x09 SETTING THE ROUTE"sv
                                                   : "\x09 LINE CLEAR"sv;
    if (cramped(goal))
        goal = status_.step == Step::findKey      ? "\x01 TAKE THE KEY"sv
               : status_.step == Step::throwLever ? "\x01 USE THE LEVER"sv
               : status_.step == Step::routing    ? "\x09 SETTING ROUTE"sv
                                                  : goal;
    const auto part = status_.step == Step::findKey ? "NIGHT SHIFT  1/2"sv
                      : won()                       ? "NIGHT SHIFT  DONE"sv
                                                    : "NIGHT SHIFT  2/2"sv;
    const float goalScale = fit(goal, s, pad), partScale = fit(part, s, pad);
    const float card = std::max(font::width(goal, goalScale), font::width(part, partScale)) + 2 * pad;
    if (!showCounts) {
        plate(pad, pad, card, 2 * row + 10 * s, 1);
        hud.rect({pad, pad, 2 * s, 2 * row + 10 * s}, gold);
        const auto signal = won() ? glm::vec4(.34f, .96f, .76f, 1) : gold;
        for (int stop = 0; stop < 2; ++stop) {
            const auto lit = stop == 0 ? status_.step != Step::findKey : won();
            const float span = (card - 3 * s) / 2;
            hud.rect({pad + 2 * s + stop * (span + s), headerBottom - s, span, s},
                     lit ? signal : glm::vec4(.5f, .63f, .62f, .48f));
        }
        label(part, 2 * pad, pad + 5 * s, partScale, signal);
        label(goal, 2 * pad, pad + 6 * s + row, goalScale, ivory);
    }

    // Active modes, right aligned. They move below the card when both do not fit.
    std::array<char, 64> modes{};
    auto end = modes.begin();
    const auto add = [&](std::string_view text) {
        const auto room = std::size_t(modes.end() - end);
        end = std::copy_n(text.begin(), std::min(text.size(), room), end);
    };
    if (status_.flashlight)
        add("\x02 ");
    if (status_.fly)
        add("FLY  C RETURN ");
    if (status_.weather)
        add(dusty() ? "DUST " : "WEATHER ");
    if (status_.parcels)
        end = std::format_to_n(end, modes.end() - end, "\x03{}/{} ", status_.parcels, parcelSlots).out;
    if (std::string_view line(modes.data(), std::size_t(end - modes.begin())); !line.empty()) {
        line.remove_suffix(1); // Every entry ends with a space.
        const float scale = fit(line, s, 5 * s), w = font::width(line, scale) + 10 * s, x = width - pad - w;
        float y = pad + 2 * s;
        if (x < 2 * pad + (showCounts ? 215 * s : card)) {
            y = headerBottom + 4 * s;
            headerBottom = y + row + 3 * s;
        }
        plate(x, y, w, row + 3 * s, 1.25f); // Denser than the cards. Signs behind it are bright.
        label(line, x + 5 * s, y + 3 * s, scale, dim);
    }

    // Crosshair. It opens and turns gold over something usable.
    const bool hot = status_.target != Target::none;
    if (!status_.inspecting && (hot || clerkMotion.notice == 0)) {
        const float gap = (hot ? 5 : 3) * s, arm = 4 * s, thick = std::max(1.f, std::floor(.8f * s));
        const auto color = hot ? gold : ivory;
        const auto bar = [&](float x, float y, float w, float h) {
            hud.rect({x - 1, y - 1, w + 2, h + 2}, {0, 0, 0, .6f});
            hud.rect({x, y, w, h}, color);
        };
        const float o = .5f * thick;
        bar(cx - gap - arm, cy - o, arm, thick);
        bar(cx + gap, cy - o, arm, thick);
        bar(cx - o, cy - gap - arm, thick, arm);
        bar(cx - o, cy + gap, thick, arm);
        bar(cx - o, cy - o, thick, thick);
    }

    // Reserve the centre of the frame for the character and the key.
    auto prompt = ""sv;
    if (status_.inspecting)
        prompt = "LOOK TURNS THE KEY  E STOWS IT"sv;
    else if (status_.target == Target::key)
        prompt = "E  TAKE THE KEY"sv;
    else if (status_.target == Target::lever && status_.step == Step::throwLever)
        prompt = "E  UNLOCK AND THROW"sv;
    else if (status_.target == Target::lever && status_.step == Step::findKey)
        prompt = "E  TRY THE ROUTE LEVER"sv;
    else if (status_.target == Target::robot)
        prompt = "E  GREET TALLY"sv;
    else if (status_.target == Target::monitor)
        prompt = "E  SECURITY FEED"sv;
    else if (status_.holding && !hot)
        prompt = "E  INSPECT THE KEY"sv;
    // Stack both interaction rows above the toast, leaving 2 * s between plates.
    const float toastY = .8f * height;
    float promptY = toastY - 16 * s - (status_.parcelAimed && !prompt.empty() ? row + 5 * s : 0);
    const auto hint = [&](std::string_view text, glm::vec4 color) {
        const float scale = fit(text, s), w = font::width(text, scale) + 10 * s;
        plate(cx - .5f * w, promptY - 3 * s, w, row + 3 * s, 1);
        for (auto sign : {-1.f, 1.f})
            hud.rect({cx + sign * (.5f * w - 1.5f * s) - .5f * s, promptY + s, s, 5 * s}, color);
        centred(text, cx, promptY, scale, color);
        promptY += row + 5 * s;
    };
    if (!prompt.empty())
        hint(prompt, hot ? gold : ivory);
    if (status_.parcelAimed)
        hint("X  REMOVE PARCEL"sv, ivory);

    // Point toward the objective, on screen or from the edge.
    const auto wanted = status_.step == Step::findKey ? Target::key : Target::lever;
    if (!status_.inspecting && (status_.step == Step::findKey || status_.step == Step::throwLever) &&
        status_.target != wanted) {
        const auto point = objective() + glm::vec3(0, .09f, 0);
        const auto p = lens.project(point);
        if (p && p->inside) {
            const float lift = 10 * s + 2 * s * std::sin(5 * time);
            centred(std::string_view(&font::iconDown, 1), p->uv.x * width, p->uv.y * height - lift, 1.5f * s,
                    gold);
        } else {
            const auto to = point - lens.eye;
            const auto r = glm::normalize(glm::cross(lens.forward, lens.up)), u = glm::cross(r, lens.forward);
            glm::vec2 d{glm::dot(to, r), -glm::dot(to, u)};
            if (glm::dot(to, lens.forward) < 0 && std::abs(d.x) < .2f)
                d.x = d.x < 0 ? -1.f : 1.f;
            d = glm::normalize(glm::length(d) > 1e-4f ? d : glm::vec2(1, 0));
            const char* icon = std::abs(d.x) > std::abs(d.y) ? (d.x > 0 ? &font::iconRight : &font::iconLeft)
                                                             : (d.y > 0 ? &font::iconDown : &font::iconUp);
            const float ring = .36f * std::min(width, height);
            centred(std::string_view(icon, 1), cx + ring * d.x, cy + ring * d.y - 6 * s, 1.5f * s, gold);
        }
    }

    if (won() && !status_.fly && routing < finish + 3.f) {
        const float a = std::clamp((routing - finish) / .35f, 0.f, 1.f) *
                        (1 - glm::smoothstep(finish + 2.5f, finish + 3.f, routing));
        auto title = "LINE CLEAR"sv, news = "THE 23:07 TO NORTH END LEAVES FROM PLATFORM 7"sv,
             again = "R  STARTS ANOTHER SHIFT"sv;
        if (cramped(news)) {
            news = "23:07 FROM PLATFORM 7"sv;
            again = "R  NEW SHIFT"sv;
        }
        const float big = fit(title, 2 * s, pad), small = fit(news, s, pad);
        const float w =
            std::max({font::width(title, big), font::width(news, small), font::width(again, small)}) +
            4 * pad;
        const float top = std::max(.16f * height, headerBottom + 2 * s), tall = 8 * big + 2 * row + 5 * pad;
        plate(cx - .5f * w, top, w, tall, a);
        hud.rect({cx - .5f * w, top, w, 2 * s}, {gold.x, gold.y, gold.z, a});
        centred(title, cx, top + pad + 2 * s, big, {gold.x, gold.y, gold.z, a});
        centred(news, cx, top + 2 * pad + 8 * big, small, {ivory.x, ivory.y, ivory.z, a});
        centred(again, cx, top + 3 * pad + 8 * big + row, small, {dim.x, dim.y, dim.z, .85f * a});
    }

    if (!status_.message.empty()) {
        const float a = std::clamp(toastLeft / .4f, 0.f, 1.f), scale = fit(status_.message, s);
        const float w = font::width(status_.message, scale) + 12 * s;
        plate(cx - .5f * w, toastY - 4 * s, w, row + 6 * s, a);
        centred(status_.message, cx, toastY, scale, {ivory.x, ivory.y, ivory.z, a});
    }

    // Controls for the first moments of a shift.
    const auto brief = showCounts && width < 345;
    const auto first = brief ? "WASD MOVE E USE F LIGHT"sv : "WASD MOVE  MOUSE LOOK  E USE  F LIGHT  ` FLY  C CLERK"sv;
    const auto second = brief ? "K KEEP V SPLIT P FREEZE"sv : weatherHook ? "N PARCEL  X REMOVE  V SPLIT  T WEATHER  R RESET"sv
                                    : "N PARCEL  X REMOVE  V SPLIT  T DUST  R RESET"sv;
    const float fade = std::clamp((14 - time) / 2, 0.f, 1.f);
    if (fade > 0 && !layersEnabled()) {
        const float scale = std::min(fit(first, s), fit(second, s));
        const auto span = std::max(font::width(first, scale), font::width(second, scale));
        plate(pad - 3 * s, height - pad - 2 * row - 3 * s, span + 6 * s, 2 * row + 4 * s, .83f * fade);
        label(first, pad, height - pad - 2 * row, scale, {dim.x, dim.y, dim.z, dim.a * fade});
        label(second, pad, height - pad - row, scale, {dim.x, dim.y, dim.z, dim.a * fade});
    }
}

// Turn toward the objective at a fixed rate and press E once it is targeted.
// The host can feed this to play the shift without a person.
inline Input Game::autopilot() const {
    Input in;
    if (status_.frozen) {
        in.freeze = true;
        return in;
    }
    if (status_.inspecting) {
        in.interact = true;
        return in;
    }
    if (status_.step == Step::routing || won())
        return in;
    const auto to = objective() - pose.eye;
    const float yaw = std::remainder(std::atan2(to.x, -to.z) - pose.yaw, 2 * props::pi);
    const float pitch = std::atan2(to.y, std::hypot(to.x, to.z)) - pose.pitch;
    in.yaw = std::clamp(yaw, -.07f, .07f);
    in.pitch = std::clamp(pitch, -.07f, .07f);
    in.forward = glm::length(to) > .9f * layout::reach && std::abs(yaw) < .5f ? 1.f : 0.f;
    const auto wanted = status_.step == Step::findKey ? Target::key : Target::lever;
    in.interact = status_.target == wanted && std::abs(yaw) < .01f && std::abs(pitch) < .01f;
    return in;
}
} // namespace shift
