// SPDX-License-Identifier: MIT
// Night Shift. Take the luminous key, unlock the route lever and clear the
// line for the 23:07. Gameplay, cameras and HUD live here. The host owns the
// window, input devices and the raysynapse::gpu::Device.
#pragma once

#include "scene.hpp"
#include "clerk.hpp"
#include "grade.hpp"
#include "probes.hpp"
#include <raysynapse/device/pipeline.hpp>
#include <raysynapse/device/debug.hpp>
#include <type_traits>

#include <raysynapse/animation/attachments.hpp>
#include <raysynapse/animation/skin-range.hpp>
#include <raysynapse/device/device.hpp>
#include <raysynapse/device/pacing.hpp>
#include <raysynapse/render/emitter.hpp>
#include <raysynapse/render/gameplay.hpp>
#include <raysynapse/render/renderer.hpp>
#include <raysynapse/text/fonts.hpp>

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
namespace game = raysynapse::render::game;
namespace anim = raysynapse::animation;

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
    bool help{};   // Show or hide the list of keys.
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
    // models holds night-shift.pack and clerk.rig.
    Game(const std::filesystem::path& stationPack, const std::filesystem::path& models, bool varnish = false)
        : Game(loadHall(stationPack), loadCrew(models), varnish) {}
    // Any hall works. The props keep their Night Line positions.
    Game(render::Scene hall, const Crew& crew, bool varnish = false);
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
    // The Pipeline draws the scene at two thirds of an image and rebuilds the rest from earlier
    // frames. An image of 1.5 times the window gives the scene the window's own size. All views
    // together stay below imagePixels, where the floor's mirror fits the 128 MiB that a browser
    // gives it. A larger window or scale therefore costs no more, and the image is stretched to it.
    static constexpr std::uint64_t imagePixels = 5'600'000;
    // The same bound for the forward renderer, which has no history and no mirror.
    static constexpr std::uint64_t forwardPixels = std::uint64_t(1) << 25;
    static constexpr unsigned feedWidth = 320, feedHeight = 240;
    static constexpr std::uint64_t feedPixels = std::uint64_t(feedWidth) * feedHeight;
    // The lighter look stops at an image of 1920 x 1080, with a scene of 1280 x 720 behind it.
    static constexpr std::uint64_t simplePixels = 1920 * 1080 + feedPixels;
    // The monitor is a security camera. It takes a new picture every third frame.
    static constexpr unsigned feedInterval = 3;
    [[nodiscard]] static constexpr std::uint64_t imageBudget(bool simple) {
        return (simple ? simplePixels : imagePixels) - feedPixels;
    }
    [[nodiscard]] static float detail(unsigned width, unsigned height, bool simple = false) {
        const double window = double(width) * height;
        return window ? float(std::min(1.5, std::sqrt(double(imageBudget(simple)) / window))) : 1.f;
    }
    // HDR, motion, depth, colour history and display take 40 bytes per pixel, screen reflections
    // 14 and the mirrored floor 24. Keep both camera layouts only if that fits the 768 MiB that every
    // device allows for render targets. The renderer adds the finer smoothing history, or draws the
    // split view's floor from the screen instead of the mirror, as far as memory allows. The adapter
    // decides the last MiB.
    static constexpr std::uint64_t bytesPerPixel = 78, targetLimit = std::uint64_t(768) << 20;
    // Size one nonempty viewport. Reserve the monitor before dividing the rest
    // between the two cameras. The HUD and camera lens use the original extent.
    template <class Display>
    [[nodiscard]] static raysynapse::gpu::RenderTarget viewImage(unsigned width, unsigned height, float scale,
                                                             bool split, bool simple = false) {
        constexpr bool rebuilt = std::is_same_v<Display, raysynapse::gpu::Pipeline>;
        const auto budget = rebuilt ? imageBudget(simple) : forwardPixels - feedPixels;
        const auto share = split ? budget / 2 : budget;
        if (rebuilt)
            scale *= detail(split ? 2 * width : width, height, simple);
        return raysynapse::gpu::scaledTarget(width, height, scale, 8192, share).value();
    }
    // Reserve the monitor and both layouts only if they fit at full requested quality.
    using SplitTargets = std::array<raysynapse::gpu::RenderTarget, 4>;
    struct Scales {
        float full, split;

        [[nodiscard]] float forView(bool divided) const { return divided ? split : full; }
    };
    static std::optional<SplitTargets> splitTargets(unsigned width, unsigned height, Scales scales,
                                                    bool simple = false) {
        if (width < 64 || !height)
            return {};
        using raysynapse::gpu::Pipeline;
        const SplitTargets views{{{feedWidth, feedHeight},
                                  viewImage<Pipeline>(width, height, scales.full, false, simple),
                                  viewImage<Pipeline>(width - width / 2, height, scales.split, true, simple),
                                  viewImage<Pipeline>(width / 2, height, scales.split, true, simple)}};
        std::uint64_t total = 0;
        for (const auto& view : views)
            total += std::uint64_t(view.width) * view.height;
        if (total * bytesPerPixel > targetLimit)
            return {};
        return views;
    }
    void showVolumes(bool enabled) { volumes = enabled; }
    // One page each for the marquee, ticket grille and flashlight. Every view needs
    // the same pages, so cameras reuse them and redraw only where casters differ.
    static constexpr unsigned shadowPages = 3, shadowPageSize = 512;
    // The hall floor. A device without the mirrored view traces the picture instead.
    static constexpr std::array mirrors{raysynapse::gpu::ReflectionPlane{
        .center = {0, 0, 3.4f}, .halfExtent = {7.6f, 4.4f}, .maxRoughness = .42f}};
    void configureLighting(bool room, bool lens, bool layerInspection = false,
                           bool spotShadows = false, bool filter = true, bool mirror = false,
                           bool occlusion = false) {
        localShadows = spotShadows;
        pipelineView = true; // Session selects Pipeline before the first input frame.
        lampDraw = filter ? SignalPolicy::findLamp(station) : UINT32_MAX;
        allowLayers = showLayers = layerInspection;
        effects.probes = room ? night_probe::volume() : raysynapse::materials::Probes{};
        effects.center = {0, 1.15f, 2.4f};
        effects.extent = 6.6f;
        effects.feedback = .9f;
        effects.bias = .0011f;
        effects.penumbra = 1.3f;
        effects.samples = 4;
        effects.indirect = .16f;
        effects.continuousLighting = true;
        effects.environmentScale = room ? .55f : 1.f;
        effects.finish.bloom = .14f;
        hasMirror = mirror;
        effects.reflections = mirror ? 1.f : 0.f;
        if (mirror) // Reserved by Quality::screenReflections. Without it these stay at their defaults.
            effects.screenReflections = {.maxRoughness = .34f, .maxDistance = 14, .maxThickness = .25f,
                                         .quality = raysynapse::gpu::ReflectionQuality::high};
        hasShade = occlusion;
        effects.ambientOcclusion = {.enabled = occlusion, .radius = .45f, .quality = raysynapse::gpu::OcclusionQuality::high};
        simplify(simpler);
        applyGrade();
        // The dust comes first in the moving tail. Only the clerk's cloth carries packed motion.
        effects.packedMotion = true;
        effects.firstPackedDraw = station.clerk.firstDraw;
        effects.finish.shutter = lens ? .32f : 0;
        effects.finish.defocus = lens ? 3.f : 0;
        cut = true;
    }
    // A lighter look for a device that needs the time. The floor and the polished props reflect
    // the room bake instead of the live hall, contact shade is off and the image stops at
    // simplePixels. The painted patches under boots and furniture stay. Pass views() to
    // Pipeline::selectViews with it. All images are created again, as after a new window size.
    void simplify(bool enabled) {
        simpler = enabled;
        effects.ambientOcclusion.enabled = hasShade && !enabled;
        if (enabled)
            effects.reflections = 0;
    }
    [[nodiscard]] bool simple() const { return simpler; }
    // What the views keep between frames. The lighter look needs no images for reflections. It
    // keeps the finer smoothing history, because the plain one shows steps on round outlines.
    [[nodiscard]] raysynapse::gpu::ViewProfile views() const {
        return {.temporalScale = raysynapse::gpu::TemporalScale::percent67, .screenReflections = hasMirror && !simpler};
    }
    [[nodiscard]] const char* shade() const { return pipelineView && effects.ambientOcclusion.enabled ? "high" : "off"; }
    // What the floor showed in the last frame of the main view.
    [[nodiscard]] const char* floorTechnique() const { return shownFloor; }
    // How the last main view of the Pipeline smoothed its edges.
    [[nodiscard]] const raysynapse::gpu::TemporalState& smoothing() const { return shownSmoothing; }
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
    // Main view, monitor and split camera, in that order. Only the current frame, or for the
    // monitor the frame of the picture that it still shows.
    [[nodiscard]] const raysynapse::gpu::FrameStats::Totals* counters(unsigned view) const {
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
        return double(width) * height * scale * scale <= 1920. * 1080;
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
    // What the player's view shows. A camera that has left the body sees the clerk, but not the
    // key in the visitor's hand, which would float in front of it. The body stays hidden while
    // the camera crosses the brim on takeoff and return.
    [[nodiscard]] std::uint32_t playerLayers() const {
        const auto relative = pose.eye - clerkMotion.anchor;
        const bool outside = status_.fly && (std::hypot(relative.x, relative.z) > .38f || relative.y > 2.05f);
        return outside ? layer::outside : layer::firstPerson;
    }
    [[nodiscard]] unsigned viewWidth() const { return renderedWidth; }
    [[nodiscard]] unsigned viewHeight() const { return renderedHeight; }
    // Current magnification of the player view, 1 to 2. Other views never zoom.
    [[nodiscard]] float zoom() const { return 1 + glm::smoothstep(0.f, 1.f, zoomed); }
    // Fallbacks taken while loading, e.g. a hall without a clock hand.
    [[nodiscard]] std::span<const std::string> notes() const { return station.notes; }
    // Deterministic input that finishes the shift from any reachable state.
    [[nodiscard]] Input autopilot() const;
    // Input that walks to a spot on the floor (x, z) and turns towards a point.
    [[nodiscard]] Input steer(glm::vec2 feet, glm::vec3 look) const;
    // T switches the built-in evening dust. A hook replaces it and draws its own
    // effect. Return false to refuse a switch. An empty hook restores the dust.
    // Either change leaves weather off, so switch a custom effect off first.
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
        float yaw = 0, speed = 0, age = 0;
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

    // Lever sequence in seconds after the key leaves the hand.
    static constexpr float insertStart = .22f, turnStart = .36f, turnEnd = .56f, throwStart = .70f, impact = 1.2f,
                           signalStart = .92f, signalEnd = 1.45f, lampTime = 1.05f, finish = 1.7f,
                           emblemEnd = 2.4f;
    static constexpr float takeTime = .42f, inspectTime = .26f, leaveTime = .34f; // Seconds.
    static constexpr float fov = 1.2f, nearClip = .03f, farClip = 48.f;
    static constexpr float zoomTime = .18f; // Seconds from 1x to 2x.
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
    game::Actor key, fob, leverFrame, leverArm, leverCatch, signalLamp, signal, signalLens, ticket, monitor, camera,
        lantern, lanternGlass, eyes, smile, leaving, train, emblem;
    game::Actor leftShade, rightShade, bodyShade;
    game::Actor clerkHead, clerkChest;
    std::array<game::Actor, 2> clerkEye, upperLid, lowerLid;
    game::Actor winder, clerkCloth;
    props::clerk::Motion clerkMotion;
    props::clerk::Skin clerkJoints;
    anim::Player clerkPose;
    float attention = 0, greetingCooldown = 0;
    std::array<game::Actor, props::robot::count> tallyParts;
    std::vector<std::pair<std::uint32_t, Target>> targets; // Slot root to meaning.
    anim::Rig rig = props::robotRig();
    anim::Player tally;
    Clips clips;

    Status status_;
    bool showCounts = false, reportKeep = false;
    std::array<raysynapse::gpu::FrameStats::Totals, 3> counts{};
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
    float taken = 0, inspected = 0; // Progress from the counter to the hand and to the eye, 0 to 1.
    glm::vec3 fobEnd{0}, fobVelocity{0}; // The tag swings from its link on the key.
    bool fobRests = false;               // It lies on the counter and slides to a stop.
    float torch = 0;                     // Eased flashlight.
    float hintTime = 0, hintArm = 0;     // Tally holds his lantern towards the next step.
    glm::mat4 leavingFrom{1};
    glm::vec3 leavingTint{1};
    float leavingAge = leaveTime;
    bool sparked = false, cut = true;
    std::array<Parcel, parcelSlots> parcels;
    std::array<Spark, sparkSlots> sparks;
    std::uint64_t parcelSerial = 0;
    std::optional<std::size_t> aimedParcel;
    std::array<char, 96> toast{};
    bool quiet = false;
    std::function<bool(bool)> weatherHook;

    raysynapse::gpu::Hud hud;
    raysynapse::text::Fonts fonts;
    raysynapse::text::Fonts::Id face = 0;
    Step cardStep = Step::findKey; // The task on the card and when it appeared.
    float cardTime = 0;
    bool showKeys = false;
    bool volumes = false, localShadows = false;
    render::DebugLines outlines;
    raysynapse::gpu::Effects effects;
    bool hasMirror = false, hasShade = false, simpler = false, shownSimple = false;
    unsigned feedWait = 0; // Frames until the monitor's next picture.
    const char* shownFloor = "off";
    raysynapse::gpu::TemporalState shownSmoothing;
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
    void lightRoom(raysynapse::gpu::Pipeline&, raysynapse::gpu::Lighting&) const;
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
    void swing(float dt);
    void guide(float dt);
    void place();
    void publishScene();
    void say(std::string_view text, float seconds = 2.8f);
    void note(std::string_view text);
    void play(int clip, bool loop, float fade = .2f);
    void overlay(const render::Perspective& lens, float width, float height);
    void loadFont();
    [[nodiscard]] float textWidth(std::string_view text, float scale, float spacing = 0);
    void label(std::string_view text, float x, float y, float scale, glm::vec4 color, float spacing = 0);
    void centred(std::string_view text, float x, float y, float scale, glm::vec4 color, float spacing = 0);
    void icon(unsigned index, float x, float y, float size, glm::vec4 color);

    [[nodiscard]] Target classify(std::size_t draw) const;
    [[nodiscard]] Target assist(const render::Perspective& lens) const;
    [[nodiscard]] glm::vec3 leverHandle() const;
    [[nodiscard]] glm::vec3 objective() const;
    [[nodiscard]] glm::mat4 heldKey() const;
    [[nodiscard]] glm::mat4 inspectedKey() const;
    [[nodiscard]] glm::mat4 keyWorld() const;
    [[nodiscard]] glm::mat4 lanternWorld() const;
    [[nodiscard]] float leverAngle() const;
    [[nodiscard]] float catchLift() const;
    [[nodiscard]] glm::vec3 signalColor() const;
    [[nodiscard]] render::Perspective playerCamera(unsigned width, unsigned height) const;
    [[nodiscard]] render::Perspective tallyCamera(unsigned width, unsigned height) const;
    [[nodiscard]] static render::Perspective feedCamera();
    [[nodiscard]] raysynapse::gpu::Lighting lighting() const;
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
    [[nodiscard]] static glm::mat4 signalWorld() {
        return props::at(layout::signal) * props::turnY(layout::signalYaw);
    }
    // The key enters with its bit down and turns clockwise. out is the distance still to go.
    [[nodiscard]] static glm::mat4 keyholeWorld(float turn, float out = 0) {
        return leverWorld() * props::at(props::lever::pivot + glm::vec3(0, 0, props::lever::keyDepth + out)) *
               props::turnY(props::pi / 2) * props::turnX(turn - props::pi / 2);
    }
    // Between two placements with uniform scale.
    [[nodiscard]] static glm::mat4 blend(const glm::mat4& a, const glm::mat4& b, float t) {
        const float from = glm::length(glm::vec3(a[0])), to = glm::length(glm::vec3(b[0]));
        const auto q = glm::slerp(glm::quat_cast(glm::mat3(a) / from), glm::quat_cast(glm::mat3(b) / to), t);
        return props::at(glm::mix(glm::vec3(a[3]), glm::vec3(b[3]), t)) * glm::mat4_cast(glm::normalize(q)) *
               props::scaled(glm::vec3(glm::mix(from, to, t)));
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

inline Game::Game(render::Scene hall, const Crew& crew, bool varnish)
    : station(assemble(std::move(hall), crew, varnish)), actors(station.scene, layer::world), picker(actors),
      feedView(station.scene), mainView(station.scene), sideView(station.scene) {
    std::string error;
    if (!rig.validate(error) || !tally.bind(rig))
        throw std::logic_error("Tally's rig is invalid. " + error);
    clips = {rig.clip("idle"), rig.clip("wave"), rig.clip("shake"), rig.clip("cheer")};
    if (clips.idle < 0 || clips.wave < 0 || clips.shake < 0 || clips.cheer < 0)
        throw std::logic_error("Tally is missing a clip");
    if (!clerkPose.bind(station.clerk.rig))
        throw std::logic_error("The clerk's rig cannot be posed");
    clerkJoints = props::clerk::Skin(station.clerk.rig);
    loadFont();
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
    fob = unique(p.fob, layer::world);
    leverFrame = unique(p.lever, layer::world, leverWorld());
    leverArm = unique(p.leverArm, layer::world);
    leverCatch = unique(p.leverCatch, layer::world);
    signalLamp = unique(p.signalLamp, layer::world, leverWorld() * props::at(props::lever::pilot));
    signal = unique(p.signal, layer::world, signalWorld());
    signalLens = unique(p.signalLens, layer::world, signalWorld());
    ticket = unique(p.ticket, layer::world, props::at(layout::ticket) * props::turnY(layout::ticketYaw));
    monitor = unique(p.monitor, layer::world, props::at(layout::monitor) * props::turnY(layout::monitorYaw));
    camera = unique(p.camera, layer::world, cameraWorld());
    lantern = unique(p.lantern, layer::world);
    lanternGlass = unique(p.lanternGlass, layer::world);
    eyes = unique(p.eyes, layer::world);
    smile = unique(p.smile, 0);
    leaving = unique(p.leaving, 0);
    clerkHead = unique(p.uniform[props::clerk::head], layer::clerk);
    clerkChest = unique(p.uniform[props::clerk::chest], layer::clerk);
    for (std::size_t i = 0; i < clerkEye.size(); ++i) {
        clerkEye[i] = unique(p.eye[i], layer::clerk);
        upperLid[i] = unique(p.upperLid[i], layer::clerk);
        lowerLid[i] = unique(p.lowerLid[i], layer::clerk);
    }
    winder = unique(p.winder, layer::clerk);
    clerkCloth = unique(station.clerk.node, layer::clerk);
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

    targets = {{p.key, Target::key},          {p.fob, Target::key},          {p.lever, Target::lever},
               {p.leverArm, Target::lever},   {p.leverCatch, Target::lever}, {p.signalLamp, Target::lever},
               {p.monitor, Target::monitor},  {p.lantern, Target::robot},    {p.lanternGlass, Target::robot},
               {p.eyes, Target::robot},       {p.smile, Target::robot}};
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
    taken = inspected = torch = hintTime = hintArm = 0;
    leavingAge = leaveTime;
    fobVelocity = glm::vec3(0);
    fobEnd = glm::vec3(props::at(layout::key) * props::turnY(layout::keyYaw) * glm::vec4(props::fobPivot, 1));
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

// A setting changed. It stands small at the edge, away from what the shift has to say.
inline void Game::note(std::string_view text) {
    say(text);
    quiet = true;
}

inline void Game::say(std::string_view text, float seconds) {
    quiet = false;
    const auto n = std::min(text.size(), toast.size());
    std::copy_n(text.begin(), n, toast.begin());
    status_.message = {toast.data(), n};
    toastLeft = seconds;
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
    if (hasMirror && !simpler) // Back from the lighter look the floor fades in.
        effects.reflections = std::min(effects.reflections + (dt > 0 ? dt / .12f : 1), 1.f);

    if (in.reset) {
        showCounts = reportKeep = false;
        restart();
        note("NEW SHIFT");
        return;
    }
    if (in.help)
        showKeys = !showKeys;
    if (in.stats) {
        showCounts = !showCounts;
        counts = {};
        feedWait = 0; // Count the monitor in this frame.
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
    }
    if (in.split) {
        status_.split = !status_.split;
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
    swing(dt);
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
        note("FREE FLIGHT. BACKTICK RETURNS");
    } else {
        pose = walkPose;
        note("BACK ON FOOT");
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
    // Best is from the counter, with the great window behind his cap. He turns to face the visitor.
    const auto axis = feet - glm::vec2(0, layout::hallDepth);
    const float centred = std::atan2(axis.x, axis.y);
    for (int i = -1; i < 16; ++i) {
        const float arc = i < 0 ? 0.f : (float(i / 2) + 1) * props::pi / 8 * (i % 2 ? -1.f : 1.f) - .12f;
        const float angle = i < 0 ? centred : props::pi - walkPose.yaw + arc;
        const glm::vec2 delta = distance * glm::vec2(std::sin(angle), std::cos(angle));
        if (!clear(delta))
            continue;
        pose.eye = {feet.x + delta.x, 1.215f, feet.y + delta.y};
        pose.yaw = std::atan2(-delta.x, delta.y);
        pose.pitch = .035f;
        clerkMotion.facing = angle - std::clamp(arc, -.4f, .4f);
        // Keep this heading until the walking camera is active again.
        toastLeft = 0;
        status_.message = {};
        return;
    }
}

inline void Game::toggleWeather() {
    const bool next = !status_.weather;
    if (!weatherHook) {
        if (!station.dust.ready()) {
            note("DUST UNAVAILABLE"); // notes() holds the reason.
            return;
        }
        status_.weather = next;
        note(next ? "EVENING DUST ON" : "EVENING DUST OFF");
    } else if (weatherHook(next)) {
        status_.weather = next;
        note(next ? "WEATHER ON" : "WEATHER OFF");
    } else
        note("WEATHER UNAVAILABLE");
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
        return;
    }
    switch (status_.target) {
    case Target::key:
        status_.holding = true;
        taken = 0;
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
            insertFrom = keyWorld() * props::scaled(glm::vec3(zoom()));
            status_.holding = false;
            status_.step = Step::routing;
            routing = 0;
            sparked = false;
            say("UNLOCKED", 1.f); // The lever shows the rest.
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
    // A copy of it flies to the player's hands, so its slot is free at once.
    leavingFrom = props::at(parcels[chosen].position) * props::turnY(parcels[chosen].yaw);
    leavingTint = parcels[chosen].tint;
    leavingAge = 0;
    actors.destroy(*parcels[chosen].actor);
    parcels[chosen] = {};
    for (auto& p : parcels)
        p.resting = false; // Anything stacked on it falls.
    --status_.parcels;
    aimedParcel.reset();
}

// Gold sparks from the pivot when the lever reaches its stop.
inline void Game::burst() {
    const auto origin =
        glm::vec3(leverWorld() * props::at(props::lever::pivot) * props::turnZ(props::lever::thrown) *
                  glm::vec4(0, .12f, .03f, 1)); // Where the arm meets its buffer.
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
            fobVelocity += glm::vec3(.5f, .2f, .15f); // The blow runs through the lock into the tag.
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
    guide(dt);
    taken = std::min(1.f, taken + (status_.holding ? dt / takeTime : 0.f));
    // A step without time cannot ease. It shows the end of the move.
    inspected = dt > 0 ? std::clamp(inspected + (status_.inspecting ? dt : -dt) / inspectTime, 0.f, 1.f) : status_.inspecting;
    torch = std::clamp(torch + (status_.flashlight ? dt / .07f : -dt / .11f), 0.f, 1.f);
    leavingAge = std::min(leaveTime, leavingAge + dt);

    for (auto& p : parcels) {
        if (!p.actor)
            continue;
        p.age += dt;
        if (p.resting)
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

// The tag is a weight on a short link. It lies on the counter until the key is lifted.
inline void Game::swing(float dt) {
    if (dt <= 0)
        return;
    const auto world = keyWorld();
    const auto pivot = glm::vec3(world * glm::vec4(props::fobPivot, 1));
    const float length = .06f * props::keySize * glm::length(glm::vec3(world[0]));
    if (status_.step == Step::findKey) {
        fobEnd = glm::vec3(world * glm::vec4(props::fobPivot - glm::vec3(.06f * props::keySize, 0, 0), 1));
        fobVelocity = glm::vec3(0);
        return;
    }
    const int steps = 4;
    const float h = dt / steps;
    for (int i = 0; i < steps; ++i) {
        if (!fobRests)
            fobVelocity.y -= 9.81f * h;
        fobVelocity *= std::exp(-4.f * h);
        const auto next = fobEnd + fobVelocity * h;
        bool resting = false;
        auto arm = next - pivot;
        const float reach = glm::length(arm);
        arm = reach > 1e-5f ? arm * (length / reach) : glm::vec3(0, -length, 0);
        // It cannot sink into the counter. The end rests on the wood and slides out from the link.
        const auto end = pivot + arm;
        const float wood = layout::counterTop + .008f - pivot.y;
        if (arm.y < wood + 2e-4f && wood < 0 && end.z < layout::counterDepth + .05f && std::abs(end.x) < layout::counterHalfWidth) {
            const float drop = std::max(wood, -.98f * length), flat = std::sqrt(length * length - drop * drop);
            const glm::vec2 out{arm.x, std::max(arm.z, .8f * std::abs(arm.x) + .01f)}; // Towards the visitor.
            const auto way = out / std::max(glm::length(out), 1e-4f);
            arm = {way.x * flat, drop, way.y * flat};
            resting = true;
        }
        const auto held = pivot + arm;
        fobVelocity = glm::clamp((held - fobEnd) / h, glm::vec3(-3.f), glm::vec3(3.f)) * (resting ? .55f : 1.f);
        fobEnd = held;
        fobRests = resting;
    }
}

// Tally breathes, looks at the visitor and, while there is something to do,
// holds his lantern towards it every few seconds and looks there first.
inline void Game::guide(float dt) {
    using namespace props;
    const bool waiting = status_.step == Step::findKey || status_.step == Step::throwLever;
    hintTime = waiting ? hintTime + dt : 0;
    const float beat = std::fmod(hintTime, 5.2f);
    const bool pointing = waiting && tally.clip() == clips.idle && beat > 1.9f && beat < 4.1f;
    hintArm += ((pointing ? 1.f : 0.f) - hintArm) * (1 - std::exp(-(pointing ? 7.f : 5.f) * dt));
    const auto local = glm::inverse(tallyWorld());
    const auto gaze = glm::vec3(local * glm::vec4(pose.eye, 1));
    const auto goal = glm::vec3(local * glm::vec4(objective(), 1));
    if (hintArm > .001f) {
        // A small beckoning motion on top of the reach.
        const float nod = .014f * std::sin(9 * hintTime);
        tally.aim(int(robot::armR), {0, -1, 0}, goal + glm::vec3(0, .10f + nod, .05f), 2.6f, .92f * hintArm);
        tally.aim(int(robot::foreR), {0, -1, 0}, goal + glm::vec3(0, .06f + nod, .03f), 2.6f, .85f * hintArm);
    }
    const bool glance = pointing && beat < 3.1f;
    tally.aim(int(robot::head), {0, 0, 1}, glance ? goal : gaze, .9f, tally.clip() == clips.idle ? .85f : .3f);
}

inline float Game::leverAngle() const {
    // Wind up against the stop, fall through the detents, then settle on the far buffer.
    const float back = .045f * glm::smoothstep(turnEnd, throwStart, routing);
    const float t = std::clamp((routing - throwStart) / (impact - throwStart), 0.f, 1.f);
    const float detents = .010f * std::sin(9 * props::pi * t) * (1 - t);
    const float swing = glm::mix(props::lever::rest + back, props::lever::thrown, std::pow(t, 2.2f)) + detents;
    const float after = std::max(routing - impact, 0.f);
    return swing + .075f * std::exp(-8 * after) * std::abs(std::sin(19 * after));
}

inline float Game::catchLift() const {
    const float lifted = glm::smoothstep(turnEnd - .06f, throwStart - .04f, routing);
    const float dropped = glm::smoothstep(impact, impact + .05f, routing);
    return props::lever::catchLift * (lifted - dropped);
}

// Ruby until the shutter starts to turn, dark for a moment, then green.
inline glm::vec3 Game::signalColor() const {
    const float red = 1 - glm::smoothstep(signalStart, lampTime, routing);
    const float green = glm::smoothstep(lampTime, lampTime + .16f, routing);
    return glm::vec3(1, .058f, .02f) * std::max(red, routing < lampTime ? .04f : 0.f) + glm::vec3(.034f, 1, .29f) * green;
}

inline glm::vec3 Game::leverHandle() const {
    return glm::vec3(leverWorld() * props::at(props::lever::pivot) * props::turnZ(leverAngle()) *
                     glm::vec4(0, .262f, .02f, 1));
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
           props::scaled(glm::vec3(shrink / props::keySize));
}

inline glm::mat4 Game::inspectedKey() const {
    const auto f = direction(pose.yaw, pose.pitch), r = rightward(), u = glm::cross(r, f);
    // The key reaches .08 m from its centre. Keep it and a margin in the width.
    const float depth = std::clamp(.1f / (std::tan(.5f * fov) * viewAspect), .26f, .8f);
    const glm::mat4 view{glm::vec4(r, 0), glm::vec4(u, 0), glm::vec4(-f, 0),
                         glm::vec4(pose.eye + depth * f, 1)};
    // The scale holds its size on screen while an active zoom eases out.
    return view * props::turnY(inspectYaw) * props::turnX(inspectPitch + props::pi / 2) *
           props::scaled(glm::vec3(1 / (zoom() * props::keySize))) * props::at({-props::keyCentre, 0, 0});
}

// From the counter to the hand, up to the eye, then into the lock.
inline glm::mat4 Game::keyWorld() const {
    const auto counter = props::at(layout::key) * props::turnY(layout::keyYaw);
    if (status_.step == Step::findKey)
        return counter;
    if (status_.step == Step::throwLever) {
        const float up = glm::smoothstep(0.f, 1.f, inspected), t = glm::smoothstep(0.f, 1.f, taken);
        const auto hand = up <= 0 ? heldKey() : up >= 1 ? inspectedKey() : blend(heldKey(), inspectedKey(), up);
        if (t >= 1)
            return hand;
        // Lift it off the wood before it travels.
        return props::at({0, .05f * std::sin(props::pi * t), 0}) * blend(counter, hand, t);
    }
    const float reach = glm::smoothstep(0.f, insertStart, routing);
    const float push = glm::smoothstep(insertStart, turnStart, routing);
    const float turn = glm::smoothstep(turnStart, turnEnd, routing) * props::pi / 2;
    const auto lock = keyholeWorld(turn, .075f * (1 - push));
    if (reach >= 1)
        return lock;
    return blend(insertFrom * props::scaled(glm::vec3(insertScale)), lock, reach);
}

// The lantern hangs upright from his glove and follows it with a little sway.
inline glm::mat4 Game::lanternWorld() const {
    const auto hand = anim::attachment(tallyWorld(), tally.joints(), int(props::robot::handR), props::at(props::lanternGrip));
    const float sway = .05f * std::sin(1.9f * time) + .10f * hintArm * std::sin(9 * hintTime + .8f);
    return props::at(glm::vec3(hand[3])) * props::turnY(layout::robotYaw) * props::turnZ(sway) *
           props::scaled(glm::vec3(props::robot::scale));
}

// Write every moving object, commit once, then refresh picking for the next
// step. The picker therefore sees exactly what the next frame shows.
inline void Game::place() {
    // A cut or resize can request a refit even when step() didn't run.
    // Keep the key and all other actors at their paused transforms.
    if (status_.frozen)
        return;
    const auto glow = [&](Target t) {
        return status_.target == t && !status_.inspecting ? glm::vec3(.020f, .013f, .005f) : glm::vec3(0);
    };
    const float pulse = .5f + .5f * std::sin(3.2f * time);
    const bool routed = status_.step == Step::routing || status_.step == Step::clear;

    const auto keyPlace = keyWorld();
    const auto link = glm::vec3(keyPlace * glm::vec4(props::fobPivot, 1));
    actors.move(key, keyPlace);
    if (status_.step == Step::findKey) {
        const auto light = glm::vec3(.8f, .48f, .12f) * .035f * pulse + glow(Target::key);
        actors.move(fob, keyPlace * props::at(props::fobPivot));
        for (auto part : {key, fob})
            actors.style(part, paint(layer::world, part == key ? light : .25f * light));
    } else {
        // Hang the tag from its link with the brass plate to the front.
        const auto down = glm::normalize(fobEnd - link);
        const auto facing = routed ? glm::vec3(leverWorld()[2]) + glm::vec3(0, 1.2f, 0) : -direction(pose.yaw, pose.pitch);
        const auto z = glm::normalize(glm::cross(-down, facing)), y = glm::cross(z, -down);
        const float size = glm::length(glm::vec3(keyPlace[0]));
        const float lift = routed ? 1 : glm::smoothstep(.15f, .7f, taken);
        auto hanging = glm::mat4{glm::vec4(-down, 0), glm::vec4(y, 0), glm::vec4(z, 0), glm::vec4(link, 1)} *
                       props::scaled(glm::vec3(size));
        if (lift < 1)
            hanging = blend(keyPlace * props::at(props::fobPivot), hanging, lift);
        actors.move(fob, hanging);
        // In the lock it is visible everywhere. Picks reach the lever behind it.
        for (auto part : {key, fob})
            actors.style(part, paint(routed ? layer::effect : layer::held));
    }

    const auto lever = leverWorld(), arm = lever * props::at(props::lever::pivot) * props::turnZ(leverAngle());
    actors.move(leverArm, arm);
    actors.move(leverCatch, arm * props::at({0, catchLift(), 0}));
    const auto leverGlow = glow(Target::lever) + (status_.step == Step::throwLever ? glm::vec3(.020f, .012f, .004f) * pulse : glm::vec3(0));
    for (const auto& part : {leverFrame, leverArm, leverCatch})
        actors.style(part, paint(layer::world, part == leverFrame ? .35f * leverGlow : leverGlow));
    const auto lamp = 1.5f * signalColor();
    actors.style(signalLamp, paint(layer::world, lamp));
    const float swivel = glm::smoothstep(signalStart, signalEnd, routing);
    const float over = std::max(routing - signalEnd, 0.f);
    actors.move(signalLens, signalWorld() * props::turnY(props::pi * swivel + .10f * std::exp(-7 * over) * std::sin(17 * over)));
    actors.style(monitor, paint(layer::world, glow(Target::monitor)));

    const auto robot = tallyWorld();
    const auto robotGlow = glow(Target::robot);
    for (std::size_t i = 0; i < tallyParts.size(); ++i) {
        actors.move(tallyParts[i], anim::attachment(robot, tally.joints(), i));
        actors.style(tallyParts[i], paint(layer::world, robotGlow));
    }
    const auto held = lanternWorld();
    actors.move(lantern, held);
    lanternAnchor = glm::vec3(held[3]);
    actors.move(lanternGlass, held);
    actors.style(lanternGlass, paint(layer::world, .8f * lamp));
    // Two soft lights for eyes. They blink, and curve into a smile when the line is clear.
    const bool happy = tally.clip() == clips.cheer;
    const float beat = std::fmod(time + .4f, 3.7f);
    const float open = 1 - .93f * glm::smoothstep(0.f, .05f, beat) * (1 - glm::smoothstep(.08f, .17f, beat));
    const auto visor = anim::attachment(robot, tally.joints(), int(props::robot::head));
    constexpr glm::vec3 gaze{0, .034f, 0};
    actors.move(eyes, visor * props::at(gaze) * props::scaled({1, open, 1}) * props::at(-gaze));
    actors.move(smile, visor);
    actors.style(eyes, paint(happy ? 0 : layer::world, robotGlow));
    actors.style(smile, paint(happy ? layer::world : 0, robotGlow));

    const auto frame = clerkMotion.frame(time);
    const auto& skin = frame.parts;
    // The other joints only mark where the cloth is. Tools and tests read them.
    for (std::size_t i = 0; i < skin.size(); ++i)
        if (i != props::clerk::head && i != props::clerk::chest)
            station.scene.nodes[station.props.uniform[i]].local = skin[i];
    const auto& headWorld = skin[props::clerk::head];
    actors.move(clerkHead, headWorld);
    actors.move(clerkChest, skin[props::clerk::chest]);
    const float shut = clerkMotion.blink(time);
    for (std::size_t i = 0; i < clerkEye.size(); ++i) {
        const float side = i ? -1.f : 1.f;
        const auto centre = props::clerk::eyeCentre * glm::vec3(side, 1, 1);
        const auto look = clerkMotion.pupil(headWorld, side);
        const auto about = [&](const glm::mat4& turn) { return headWorld * props::at(centre) * turn * props::at(-centre); };
        actors.move(clerkEye[i], about(props::turnY(look.x) * props::turnX(-look.y)));
        // The lids follow the gaze a little, as skin does.
        const auto socket = props::turnY(side * props::clerk::eyeOut);
        const auto lid = [&](float angle) { return about(socket * props::turnX(angle) * glm::inverse(socket)); };
        actors.move(upperLid[i], lid(-props::clerk::lidOpen * (1 - shut) - .35f * look.y * (1 - shut)));
        actors.move(lowerLid[i], lid(props::clerk::lidLow * (1 - shut)));
    }
    const float tick = std::floor(4 * time) + glm::smoothstep(0.f, .45f, glm::fract(4 * time));
    actors.move(winder, skin[props::clerk::chest] * props::at({0, 1.06f, 0}) * props::turnZ(.16f * tick) *
                            props::at({0, -1.06f, 0}));
    actors.move(clerkCloth, frame.root);
    if (!clerkPose.drive(clerkJoints.pose(station.clerk.rig, frame), clerkJoints.folds(frame)) ||
        !anim::skinRange(station.scene, station.clerk, clerkPose, pipelineView))
        throw std::logic_error("The clerk's uniform cannot be skinned");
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
        // It leaves the hands a little tilted and has levelled out when it lands.
        const float tilt = std::max(0.f, 1 - p.age / .38f);
        actors.move(*p.actor, props::at(p.position) * props::turnY(p.yaw) * props::turnX(-.30f * tilt * tilt) *
                                  props::turnZ(.16f * tilt * tilt));
        actors.style(*p.actor, {.tint = p.tint,
                                .flash = aimedParcel == i ? glm::vec3(.16f, .04f, .02f) : glm::vec3(0),
                                .layers = layer::parcel});
    }
    if (leavingAge < leaveTime) {
        const float t = leavingAge / leaveTime, pull = t * t * (3 - 2 * t);
        const auto hands = props::at(pose.eye + .34f * direction(pose.yaw, 0) - glm::vec3(0, .55f, 0)) *
                           props::turnY(-pose.yaw) * props::scaled(glm::vec3(.35f));
        actors.move(leaving, props::at({0, .10f * std::sin(props::pi * t), 0}) * blend(leavingFrom, hands, pull));
        actors.style(leaving, {.tint = leavingTint, .layers = layer::parcel});
    } else
        actors.style(leaving, paint(0));
    for (const auto& s : sparks)
        if (s.actor) { // A streak along its flight that cools from gold to ember.
            const float left = std::max(.05f, 1 - s.age / s.life), speed = glm::length(s.velocity);
            const auto x = speed > 1e-3f ? s.velocity / speed : glm::vec3(1, 0, 0);
            const auto z = glm::normalize(glm::cross(x, std::abs(x.y) < .9f ? glm::vec3(0, 1, 0) : glm::vec3(1, 0, 0)));
            actors.move(*s.actor, glm::mat4{glm::vec4(x, 0), glm::vec4(glm::cross(z, x), 0), glm::vec4(z, 0), glm::vec4(s.position, 1)} *
                                      props::scaled({left * std::min(.5f + .7f * speed, 2.6f), .30f * left, .30f * left}));
            actors.style(*s.actor, paint(layer::effect, glm::mix(glm::vec3(.5f, .03f, 0), glm::vec3(5.f, 2.1f, .35f), left)));
        }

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

inline raysynapse::gpu::Lighting Game::lighting() const {
    raysynapse::gpu::Lighting l;
    l.clear = {.022f, .055f, .150f, 1};
    l.ambient = {.18f, .20f, .26f};
    l.exposure = 1.15f;
    l.direction = glm::normalize(glm::vec3(.25f, .85f, .55f));
    l.radiance = glm::vec3(1.6f, 1.34f, 1.f) * (won() ? 1.2f : 1.f);
    if (torch > 0) {
        const auto& owner = status_.frozen ? resume.pose : pose;
        const auto beam = direction(owner.yaw, owner.pitch);
        l.pointPosition = owner.eye + .15f * beam - glm::vec3(0, .08f, 0);
        l.pointIntensity = torch * glm::vec3(30, 28, 23);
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
inline void Game::lightRoom(raysynapse::gpu::Pipeline& pipeline, raysynapse::gpu::Lighting& light) const {
    using render::lights::Light;
    std::array<Light, 24> bulbs;
    size_t count = 0;
    const auto point = [&](glm::vec3 p, glm::vec3 cd, float range, float radius) {
        bulbs.at(count++) = Light{p, range, cd, radius};
    };
    for (float x : {-4.8f, -1.64f, 1.64f, 4.8f})
        point({x, 3.78f, 1.08f}, {9.f, 5.8f, 3.f}, 5.f, .20f);
    for (float x : {-3.63f, 3.63f}) {
        point({x, 4.1f, 3.5f}, {17.f, 11.2f, 6.f}, 5.8f, .24f);
        point({x, 2.75f, 7.05f}, {7.2f, 4.5f, 2.2f}, 4.2f, .16f); // Tubes on the piers.
        point({x * .689f, 3.95f, 6.40f}, {15.f, 9.9f, 5.2f}, 5.6f, .30f); // Opal saucers by the platform.
    }
    // Pendants sit inside their opaque globes, so only free-standing spots cast.
    render::shadows::Options casting{.divisions = 1};
    const auto cast = [&] { casting.lights.push_back(static_cast<std::uint32_t>(count)); };
    // The key light. It comes over the visitor's left shoulder and models the clerk's face.
    cast();
    bulbs.at(count++) = {{1.95f, 2.50f, .92f}, 4.8f, {44.f, 32.f, 20.5f}, .09f,
                         glm::normalize(glm::vec3(-1.62f, -1.02f, .92f)), glm::radians(38.f), glm::radians(20.f)};
    // Moonlight through the great window draws a cool rim down his other side.
    cast();
    bulbs.at(count++) = {{-1.9f, 2.9f, 4.2f}, 5.f, {5.f, 11.f, 25.f}, .20f,
                         glm::normalize(glm::vec3(2.1f, -1.45f, -2.2f)), glm::radians(34.f), glm::radians(16.f)};
    // Bulbs under the marquee light the grille, the counter and what stands on it.
    for (float x : {-.55f, .45f, 1.45f})
        point({x, 2.30f, 1.02f}, {4.6f, 3.2f, 1.8f}, 2.6f, .10f);
    point({-.30f, 1.60f, .02f}, {.62f, .42f, .20f}, 1.5f, .08f); // The clerk's reading lamp behind the bars.
    point(layout::monitor + glm::vec3(0, .28f, .18f), {.009f, .08f, .094f}, .78f, .17f);
    const auto lamp = signalColor();
    point(lanternAnchor + glm::vec3(0, -.052f, .03f), .018f * lamp, .5f, .05f);
    point(layout::signal + glm::vec3(0, .095f, .09f), .10f * lamp, .9f, .05f);
    // A narrow lamp above the counter shows what to use next. It glides from the key to the lock.
    if (status_.step != Step::clear) {
        const float slide = glm::smoothstep(0.f, 1.f, status_.step == Step::findKey ? 0.f : taken);
        const auto aim = glm::mix(layout::key + glm::vec3(.03f, 0, 0), glm::vec3(leverWorld()[3]) + glm::vec3(0, .09f, .05f), slide);
        const glm::vec3 from{aim.x + .10f, 2.46f, aim.z + .16f};
        const float dim = status_.step == Step::routing ? 1 - glm::smoothstep(1.f, finish, routing) : 1.f;
        bulbs.at(count++) = {from, 2.2f, dim * glm::vec3(13.f, 9.4f, 5.6f), .05f, glm::normalize(aim - from),
                             glm::radians(9.5f), glm::radians(3.5f)};
    }
    const float t = std::clamp(routing - 2.6f, 0.f, 11.f);
    point({.34f * t * t, 1.9f, skyline::trackCentre - .9f}, {6, 3.1f, 1.4f}, 5.f, .52f);
    if (torch > 0) {
        cast();
        bulbs.at(count++) = {light.pointPosition, 13.f, light.pointIntensity, .08f, light.spotDirection,
                             glm::radians(25.f), glm::radians(13.f)};
    }
    light.pointIntensity = glm::vec3(0);
    light.spotOuterCos = -1;
    light.spotInnerCos = -1;
    light.radiance = glm::vec3(.62f, 1.05f, 2.3f);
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
    constexpr bool physical = std::is_same_v<Display, raysynapse::gpu::Pipeline>;
    if (physical && autoKeep)
        keepRequested = smallViews(width, height, renderScale);
    const bool retain = physical && keepRequested;
    const bool split = status_.split && width >= 64;
    const unsigned mainWidth = split ? width / 2 : width;
    const auto mainImage = viewImage<Display>(mainWidth, height, renderScale, split, simpler);
    const auto sideImage = split ? viewImage<Display>(width - mainWidth, height, renderScale, true, simpler)
                                 : raysynapse::gpu::RenderTarget{};
    const bool resize = display != &device || pipelineView != physical || shownWidth != width ||
                        shownHeight != height || (physical && shownSimple != simpler);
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
                if (auto views = splitTargets(width, height, scales, simpler)) {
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
                raysynapse::gpu::RenderTarget{feedWidth, feedHeight, station.props.feedMaterial, clear},
                raysynapse::gpu::RenderTarget{mainImage.width, mainImage.height, UINT32_MAX, clear},
                raysynapse::gpu::RenderTarget{sideImage.width, sideImage.height, UINT32_MAX, clear}};
            device.setTargets(std::span(views).first(split ? 3u : 2u));
            ++changedLayouts;
        }
        if constexpr (physical) {
            if (previous != changedLayouts)
                storage = {};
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
        shownSimple = simpler;
        // The size of the scene as requested. smoothing() has the size that was drawn.
        const float larger = physical ? detail(width, height, simpler) : 1.f;
        renderedWidth = unsigned(std::lround(mainImage.width / larger));
        renderedHeight = unsigned(std::lround(mainImage.height / larger));
        cut = cut || viewChanged || previous != changedLayouts;
    }
    if constexpr (physical) {
        if (!storage[0]) { // A browser has the images of another set some frames later.
            const unsigned views = keptScales ? 4u : split ? 3u : 2u;
            for (unsigned i = 0; i < views; ++i)
                storage[i] = device.targetStorage(i);
            charges = targetCharges(storage, split, keptScales.has_value());
        }
    }
    if (reportKeep) {
        note(!retain ? "SPARE VIEWS OFF" : keptScales ? "BOTH VIEWS READY" : "ACTIVE VIEWS ONLY");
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
    // New images and camera cuts start with a new picture on the monitor too. A browser has new images some frames later.
    const bool feed = cut || !feedWait || (physical && !storage[0]);
    feedWait = feed ? feedInterval - 1 : feedWait - 1;
    if (showCounts) {
        counts[0] = counts[2] = {};
        if (feed)
            counts[1] = {};
    }
    (void)fonts.beginFrame();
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
                grading.finish.debug = raysynapse::gpu::Finish::layers;
            if (target != playerTarget || inspect)
                grading.finish.shutter = grading.finish.defocus = 0;
            if (target == feedTarget) // Too small on the monitor to see either.
                grading.reflections = 0, grading.ambientOcclusion.enabled = false;
            if (grading.finish.defocus > 0)
                grading.finish.focusDistance = focusDistance();
            device.renderTo(target, view, light, grading, policy, report);
            if (target == playerTarget) {
                shownFloor = raysynapse::gpu::reflectionName(device.reflectionState().technique);
                shownSmoothing = device.temporalState();
            }
        } else {
            const auto policy = render::weather::Policy(station.scene, visible, nullptr, &station.dust.quads());
            const auto& packet = renderer.prepare(view, {}, policy);
            device.renderTo(target, packet, light);
            if (report) {
                raysynapse::gpu::FrameStats stats;
                if (stats.record(station.scene, packet) == raysynapse::gpu::FrameStats::Status::accepted)
                    *report = stats.totals();
            }
        }
    };
    // The feed draws first, so the monitor shows it in the same frame. It keeps it until the next.
    if (feed)
        drawView(feedTarget, feedView, feedCamera(), feedWidth, feedHeight, layer::outside);
    const auto lens = playerCamera(mainWidth, height);
    drawView(playerTarget, mainView, lens, mainImage.width, mainImage.height, playerLayers());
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
        label("COUNTER CAMERA", w + 8 * scale, 8 * scale, .8f * scale, {.96f, .93f, .86f, .9f}, .14f);
    }
    if (volumes) {
        outlines.clear();
        outlines.sphere(lanternAnchor, .055f, {1, .71f, .22f, .8f}, 16);
        outlines.box({-layout::counterHalfWidth, 0, 0},
                     {layout::counterHalfWidth, layout::counterTop, layout::counterDepth},
                     glm::mat4(1), {.1f, 1, .8f, .68f});
        outlines.axes(leverWorld(), .26f, 2);
        raysynapse::gpu::drawDebug(hud, outlines, lens, {0, 0, w, h}, {.maxQuads = 1500});
    }
    overlay(lens, w, h);
    device.present(hud, {0, 0, 0, 1});
}

inline Input Game::steer(glm::vec2 feet, glm::vec3 look) const {
    Input in;
    const auto to = look - pose.eye;
    in.yaw = std::clamp(.16f * std::remainder(std::atan2(to.x, -to.z) - pose.yaw, 2 * props::pi), -.05f, .05f);
    in.pitch = std::clamp(.16f * (std::atan2(to.y, std::hypot(to.x, to.z)) - pose.pitch), -.05f, .05f);
    const glm::vec3 way{feet.x - pose.eye.x, 0, feet.y - pose.eye.z};
    const auto wish = 5.f * way / std::max(1.f, 5 * glm::length(way));
    in.forward = glm::dot(wish, direction(pose.yaw, 0));
    in.right = glm::dot(wish, rightward());
    return in;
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

#include "overlay.hpp"
