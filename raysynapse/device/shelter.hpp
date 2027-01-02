#pragma once
// Occlusion of precipitation around a camera: selects the draws of the top-down height map and decides when it must
// be drawn again. GPU-free. The map itself is drawn by passes/falling.hpp.
#include "../render/error-scale.hpp"
#include "../render/renderer.hpp"
#include "../render/shadow-pages.hpp"
#include "weather.hpp"
#include <bit>
#include <cstring>
#include <optional>
#include <span>
#include <vector>

namespace raysynapse::gpu::detail {

// Tracks every draw of the scene for all views. A moving draw is excluded until it has been static for a while. So
// an opening door redraws the map twice, and a passing vehicle never does.
class ShelterPlan {
  public:
    struct View {
        ShelterView place;
        std::vector<unsigned> draws;       // In the map, by draw ID.
        std::vector<render::Draw> ranges;  // Their triangles, by draw ID.
        unsigned generation = 0;           // Incremented when the map must be drawn. 0 before the first time.
        unsigned seen = 0;                 // Generation of `objects` that it was built from.
    };
    // Views between two scans of the scene, and the scans for which a draw must be static.
    static constexpr unsigned every = 8, settle = 6;

    void reset() { *this = {}; }
    // One call for each view that is about to draw. `edits` are revisions of the meshes, by draw ID, or empty.
    const View& update(unsigned slot, const render::Scene& scene, std::span<const render::Instance> instances,
                       std::span<const render::shadows::State> states, std::span<const std::uint64_t> edits, glm::vec3 eye, glm::vec2 lean) {
        if (views.size() <= slot)
            views.resize(slot + 1), stampOf.resize(slot + 1);
        const bool first = objects.size() != scene.draws.size() || owner != &scene;
        if (first || ++calls % every == 0)
            look(scene, instances, states, edits, first);
        auto& view = views[slot];
        const auto place = shelterView(view.generation ? &view.place : nullptr, eye, lean);
        if (view.generation && place == view.place && view.seen == revision)
            return view;
        std::vector<unsigned> next;
        const render::Frustum box(shelterMatrix(place));
        for (unsigned i = 0; i < objects.size(); ++i)
            if (objects[i].rests() && box.intersects(objects[i].bounds))
                next.push_back(i);
        // Changes outside the range of the map are ignored.
        std::uint64_t stamp = 1469598103934665603ull;
        for (const auto id : next)
            stamp = mix(mix(stamp, id), objects[id].stamp);
        view.seen = revision;
        if (view.generation && place == view.place && stamp == stampOf[slot])
            return view;
        stampOf[slot] = stamp;
        view.place = place;
        view.draws = std::move(next);
        view.ranges.assign(scene.draws.begin(), scene.draws.end());
        for (const auto id : view.draws)
            simplest(view.ranges[id], states[id], instances[id].world);
        ++view.generation;
        return view;
    }

  private:
    struct Object {
        std::uint64_t stamp = 0;
        render::Bounds bounds{};
        unsigned rested = 0; // Scans since it last changed.
        bool casts = false;
        [[nodiscard]] bool rests() const { return casts && rested >= settle; }
    };
    static std::uint64_t mix(std::uint64_t h, std::uint64_t v) {
        h = (h ^ v) * 0x9e3779b97f4a7c15ull;
        return h ^ (h >> 29);
    }
    void look(const render::Scene& scene, std::span<const render::Instance> instances, std::span<const render::shadows::State> states,
              std::span<const std::uint64_t> edits, bool first) {
        if (first) {
            objects.assign(scene.draws.size(), {});
            owner = &scene;
            ++revision;
        }
        for (std::size_t i = 0; i < objects.size(); ++i) {
            const auto& draw = scene.draws[i];
            const auto& state = states[i];
            auto& object = objects[i];
            const bool casts = state.visible && state.castsShadow && !state.moves && !state.dynamic && i < scene.deform.firstDraw;
            std::array<std::uint64_t, 8> words{};
            static_assert(sizeof(instances[i].world) == sizeof(words));
            std::memcpy(words.data(), &instances[i].world, sizeof(words));
            std::uint64_t stamp = mix(std::uint64_t(draw.firstIndex) << 32 | draw.indexCount, std::uint64_t(state.firstIndex) << 32 | state.indexCount);
            for (const auto word : words)
                stamp = mix(stamp, word);
            if (i < edits.size())
                stamp = mix(stamp, edits[i]);
            const bool was = object.rests(), changed = stamp != object.stamp;
            if (changed) {
                object.stamp = stamp;
                object.bounds = render::worldBounds(draw.minimum, draw.maximum, instances[i].world);
                object.bounds.half += state.padding;
                object.rested = first ? settle : 0;
            } else if (object.rested < settle)
                ++object.rested;
            object.casts = casts;
            revision += (changed && was) || object.rests() != was;
        }
    }
    // A texel is 12.5 cm wide, so any detail level with an error below half of that is sufficient.
    static void simplest(render::Draw& draw, const render::shadows::State& state, const glm::mat4& world) {
        if (state.levels.empty()) {
            if (state.indexCount)
                draw.firstIndex = state.firstIndex, draw.indexCount = state.indexCount;
            return;
        }
        const double stretch = render::ErrorScale::stretch(world);
        for (const auto& level : state.levels) {
            if (level.error > 0 && !(level.error * stretch <= .5 * shelterWidth / shelterAcross))
                break;
            draw.firstIndex = level.firstIndex + state.levelShift;
            draw.indexCount = level.indexCount;
        }
    }
    std::vector<Object> objects;
    std::vector<View> views;
    std::vector<std::uint64_t> stampOf;
    const render::Scene* owner = nullptr;
    unsigned calls = 0, revision = 0;
};

// Camera of a view in the last frame.
struct WeatherEye {
    render::Perspective camera{};
    double seconds = 0;
    bool known = false;
    VeilTrack veil{};
    std::optional<glm::vec2> lastLean; // Last accepted direction of rain or snow in this view.
};
// Weather inputs of one view.
struct WeatherWork {
    WeatherMediumFrame medium{}; // Airborne media. The ambient light is set later.
    bool misty = false;          // `medium` is not empty.
    DropPlan drops{};
    const ShelterPlan::View* shelter = nullptr; // Null without precipitation on dry ground.
    bool ground = false;                        // Surfaces are wet, dusty or covered with snow.
    std::array<std::uint32_t, 16> header{};     // Of AIR_GROUND.
    glm::vec3 ambient{0};

    // The same for a view that draws the clouds of `sky` itself. See rainOfClouds. shown.y: fraction of the clouds that
    // comes from the whole-sky image instead. That image has their rain on the far plane only, so the medium in front
    // of surfaces keeps it.
    [[nodiscard]] WeatherWork beside(const render::OpenSky& sky, glm::vec2 shown) const {
        auto work = *this;
        auto& air = work.medium.air;
        const glm::dvec2 place(medium.eye.x, medium.eye.z);
        rainOfClouds(air, sky, place, shown.x);
        if (const float falls = air.fall.x + air.fall.y; shown.y > 0 && falls > 0) {
            auto behind = air;
            rainOfClouds(behind, sky, place, shown.y);
            work.medium.forward.w = 1 - (behind.fall.x + behind.fall.y) / falls;
        }
        work.misty = misty && weatherInAir(work.medium.air);
        return work;
    }
};

} // namespace raysynapse::gpu::detail
