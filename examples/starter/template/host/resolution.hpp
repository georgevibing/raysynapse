// SPDX-License-Identifier: MIT
#pragma once
// Size of the picture for each quality preset, and the automatic quality. The browser page reads the same table.

#include "game.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iterator>
#include <numeric>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

namespace host {
struct Step {
    Preset preset;
    Scale scene;   // Size of the scene in the picture. percent67 and percent50 rebuild the full detail over time.
    float picture; // Size of the picture as a share of each side of the window. A smaller one is stretched.
    float rate;    // Frames a second to reach, or those of the display where that is less.
    float work;    // Estimated time to draw a frame, relative to the first step.
};
// Best first. A preset that the player chooses draws its first row. Auto starts at a row that suits the device. During play
// it moves between the rows of one preset and may go on to a lower preset, but not back to a higher one. At most one row is
// given up for more than 60 frames a second.
inline constexpr Step steps[]{
    {Preset::high, Scale::native, 1, 120, 1},
    {Preset::high, Scale::percent67, 1, 60, .6f},
    {Preset::medium, Scale::percent67, 1, 60, .47f},
    {Preset::medium, Scale::percent50, 1, 60, .35f},
    {Preset::low, Scale::percent50, 1, 60, .25f},
    {Preset::low, Scale::percent50, .67f, 60, .11f}};

inline constexpr unsigned firstStep(Preset choice) {
    unsigned at = 0;
    while (at + 1 < std::size(steps) && steps[at].preset != choice)
        ++at;
    return at;
}
// A scale to create the renderer with, so that the programs of every step are ready.
inline constexpr Scale preparedScale() {
    for (const auto& step : steps)
        if (step.scene != Scale::off)
            return step.scene;
    return Scale::off;
}
inline constexpr unsigned percent(Scale scale) {
    return scale == Scale::percent67 ? 67 : scale == Scale::percent50 ? 50 : 100;
}

// An empty selection means Auto.
inline constexpr std::optional<Preset> parseQuality(std::wstring_view name) {
    if (name == L"auto")
        return std::nullopt;
    if (name == L"low")
        return Preset::low;
    if (name == L"medium" || name == L"balanced")
        return Preset::medium;
    if (name == L"high" || name == L"full")
        return Preset::high;
    throw std::invalid_argument("Use --quality auto, low, medium or high");
}

// The preset that suits the free graphics memory, in bytes. The name of the graphics card does not matter.
inline constexpr auto chooseResolution(std::optional<std::uint64_t> headroom) {
    constexpr std::uint64_t GiB = 1ull << 30;
    if (!headroom)
        return Preset::medium;
    return *headroom < GiB ? Preset::low : *headroom < 4 * GiB ? Preset::medium : Preset::high;
}
// Most pixels of a picture that the memory for views has room for. The images of a view take 54 bytes a pixel with its
// reflections, whatever the size of the scene, and 8 MiB are for small render targets beside it. headroom is the free
// graphics memory. All views together have 768 MiB where it is less or unknown, as in a browser. That is enough for every
// pixel of a 5K display.
inline double mostPixels(std::optional<std::uint64_t> headroom) {
    constexpr std::uint64_t MiB = 1ull << 20;
    return double(std::max(headroom.value_or(0), 768 * MiB) - 8 * MiB) / 54;
}
// Share of each side of the window that the picture of a step takes. A renderer without a temporal scale has no smaller
// scene, so its picture gets smaller instead.
inline float pictureShare(const Step& step, const raysynapse::gpu::Pipeline& renderer) {
    return step.picture * (renderer.viewProfile().temporalScale == Scale::off ? float(percent(step.scene)) / 100 : 1.f);
}
// True while an upscaler draws. It sets the size of the scene itself, so another one from here would change nothing. A
// renderer without a temporal scale still gets a smaller picture.
inline bool upscales(const raysynapse::gpu::Pipeline& renderer) {
    return renderer.viewProfile().temporalScale != Scale::off &&
           renderer.upscaleState().active != raysynapse::gpu::UpscaleActive::off;
}
// Pixels of the picture in a window. share is pictureShare() and most is mostPixels().
inline auto renderSize(unsigned width, unsigned height, float share = 1, double most = 1e9) {
    const auto scale = std::min({double(share), double(maximumSize) / std::max({width, height, 1u}),
                                 std::sqrt(most / std::max(1., double(width) * height))});
    const auto side = [scale](unsigned n) { return std::clamp(unsigned(std::lround(scale * n)), minimumSize, maximumSize); };
    return std::pair{side(width), side(height)};
}

// Changes the step between frames. Only another preset reaches Game::choose(), because the size of the scene needs no
// new programs. A game that refuses the preset keeps the scene size it had.
inline void apply(Game& game, const Step& next) {
    if (preset == next.preset && sceneScale == next.scene)
        return;
    const auto oldPreset = std::exchange(preset, next.preset);
    const auto oldScale = std::exchange(sceneScale, next.scene);
    if (oldPreset != next.preset)
        game.choose();
    const bool refused = preset != next.preset;
    if (refused)
        sceneScale = oldScale;
    if (refused || oldPreset == next.preset)
        resizeScene(game.renderer());
}

// The steps of Auto. `at` is the row of `steps`. While an upscaler draws, rows that differ only in the size of the scene
// are one step with the lowest of their rates, and that size does not count in the work.
struct AutoStep {
    unsigned at;
    float work, rate;
};
inline std::vector<AutoStep> autoSteps(bool upscaling = false) {
    std::vector<AutoStep> list;
    for (unsigned at = 0; at < std::size(steps); ++at) {
        const auto& row = steps[at];
        const auto* before = at ? &steps[at - 1] : nullptr;
        if (!upscaling || !before)
            list.push_back({at, row.work, row.rate});
        else if (row.preset == before->preset && row.picture == before->picture)
            list.back().rate = std::min(list.back().rate, row.rate);
        else
            list.push_back({at, list.back().work * row.work / before->work, row.rate});
    }
    return list;
}

// Automatic quality on Windows, chosen from measured frame times. pacer() in web/support.js has the same rules and
// explains them. It also knows the GPU time. Change both together. ../../review/pace.txt has frame times for a test of both.
class Pace {
  public:
    // first is the row of `steps` to start with. display is the refresh rate in Hz.
    Pace(unsigned first, float display) : current(first), row(first), refresh(1000 / display) { listen(warm); }
    // The row of `steps` to draw.
    [[nodiscard]] unsigned step() const { return row; }
    // Takes the milliseconds since the last frame. True when the step changed.
    bool frame(float ms) {
        gaps = ms > 250 ? gaps + 1 : 0;
        if (gaps && gaps < 3)
            return listen(settle);
        ms = std::min(ms, 250.f);
        recent.push_back(ms);
        if (recent.size() > group)
            recent.erase(recent.begin());
        if (limit > target() && (limited += ms) > 15000 * float(doubt)) {
            limit = 0;
            return listen(settle);
        }
        if (missed(ms))
            return lower();
        calm += ms;
        ++frames;
        late += ms > slow() ? 1 : 0;
        if (limit > target() && recent.size() == group && std::ranges::all_of(recent, [&](float time) { return time < target(); })) {
            limit = 0;
            return listen(settle);
        }
        if (calm < 6000)
            return false;
        const bool steady = float(late) <= float(frames) * .02f;
        if (trial && current > trial->from && mean() > trial->ms * helps &&
            (period(current) > period(trial->from) || (highest(current) > trial->from && !steady)))
            return restore();
        trial.reset();
        if (steady && current > std::max(best, highest(current))) {
            raised = current - 1;
            return go(current - 1, true);
        }
        if (proving) {
            proving = false;
            return listen(0);
        }
        if (!steady)
            calm = 0, frames = late = 0;
        return false;
    }
    // The next frames do not count, after a minimized window or while programs compile.
    void pause() { listen(settle); }
    // Another window size or display. Steps that failed may be tried again.
    void resize(float display) {
        refresh = 1000 / display;
        restart(warm / 2);
    }
    // Call before frame(), with the result of upscales(). Only a change has an effect, and it keeps the preset.
    void upscaling(bool on) {
        if (on == merged)
            return;
        merged = on;
        list = autoSteps(on);
        current = unsigned(std::ranges::count_if(list, [this](const AutoStep& other) { return other.at <= row; })) - 1;
        limit = 0;
        restart(warm);
    }

  private:
    struct Trial {
        unsigned from;
        float ms;
    };
    static constexpr std::size_t group = 20;
    static constexpr float warm = 1000, settle = 160; // ms of frames that do not count, at the start and after a change.
    static constexpr float helps = .85f;              // A step that helps makes the frames shorter than this share.
    std::vector<AutoStep> list = autoSteps();
    unsigned current, best = 0, gaps = 0, misses = 0, frames = 0, late = 0; // The steps are places in `list`.
    unsigned row;       // Of `steps`. Turning an upscaler on or off keeps it.
    unsigned doubt = 1; // Factor of the late groups that lead down. It grows with each try that did not help.
    float refresh, skip = 0, limit = 0, calm = 0;
    float limited = 0; // ms since `limit` was found.
    float lasted = 0;  // ms of the late groups in a row.
    bool proving = false, held = false, merged = false;
    std::optional<unsigned> raised;
    std::optional<Trial> trial;
    std::vector<float> recent, judged;

    // The highest step that play may return to from this one.
    [[nodiscard]] unsigned highest(unsigned at) const {
        const auto first = firstStep(steps[list[at].at].preset);
        return unsigned(std::ranges::find(list, first, &AutoStep::at) - list.begin());
    }
    [[nodiscard]] float period(unsigned at) const { return std::max(refresh, 1000 / list[at].rate); }
    [[nodiscard]] float target() const { return period(current) + refresh / 3; }
    [[nodiscard]] float slow() const { return std::max(target(), limit); }
    [[nodiscard]] float mean() const { return std::accumulate(recent.begin(), recent.end(), 0.f) / float(recent.size()); }
    void restart(float ignored) {
        best = 0;
        doubt = 1;
        raised.reset();
        proving = false;
        trial.reset();
        listen(ignored);
    }
    bool listen(float ignored) {
        skip = ignored;
        recent.clear();
        judged.clear();
        held = false;
        misses = frames = late = 0;
        calm = lasted = 0;
        return false;
    }
    bool go(unsigned to, bool up = false) {
        current = to;
        row = list[to].at;
        proving = up;
        listen(settle);
        return true;
    }
    [[nodiscard]] unsigned fitting() const {
        const float ms = (mean() - refresh / 2) / list[current].work;
        const auto returns = [this](unsigned at) { return highest(at) <= current; };
        unsigned at = current + 1;
        while (at + 1 < list.size() && ms * list[at].work > period(at) * .9f && returns(at + 1) == returns(current + 1))
            ++at;
        return at;
    }
    // The only step of its preset, and not the last one.
    [[nodiscard]] bool single() const { return current + 1 < list.size() && highest(current) == current && highest(current + 1) > current; }
    bool missed(float ms) {
        if (skip > 0)
            return skip -= ms, false;
        judged.push_back(ms);
        if (judged.size() < group)
            return false;
        std::ranges::sort(judged);
        const bool middle = judged[group / 2] > slow();
        const auto share = float(std::ranges::count_if(judged, [&](float time) { return time > slow(); })) / float(group);
        const float sum = std::accumulate(judged.begin(), judged.end(), 0.f);
        judged.clear();
        if (share <= (proving ? .05f : .2f)) {
            misses = 0;
            lasted = 0;
            held = true;
            return false;
        }
        lasted += sum;
        return ++misses >= (held ? 3u : middle ? 1u : 2u) * (trial || proving ? 1u : std::max(doubt, single() && lasted < 5000 ? 3u : 1u));
    }
    bool restore() {
        const auto from = trial->from;
        auto times = recent;
        std::ranges::sort(times);
        limit = times[times.size() * 9 / 10] * 1.3f;
        limited = 0;
        doubt = std::min(doubt * 4, 64u);
        trial.reset();
        return go(from);
    }
    bool lower() {
        if (raised == current)
            best = current + 1;
        raised.reset();
        if (!trial)
            trial = Trial{current, mean()};
        const bool last = current + 1 == list.size(),
                   leaves = !last && highest(current + 1) > current && highest(current) < current,
                   less = list[current].work <= list[trial->from].work * .45f;
        if ((last || leaves || less) && current > trial->from && mean() > trial->ms * helps)
            return restore();
        if (last)
            return listen(settle);
        if (leaves)
            trial.reset();
        return go(fitting());
    }
};
} // namespace host
