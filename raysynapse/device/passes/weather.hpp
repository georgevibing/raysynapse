// SPDX-License-Identifier: MIT
#pragma once
#include "../cloud-work.hpp"
#include "../shelter.hpp"
#include "fog.hpp"
#include "submission.hpp"
#include <limits>
#include <tuple>

namespace raysynapse::gpu::passes::weather {

// The previous shutter belongs to the last picture, even after the queue
// accepts a prefix. A rejected view can retry the same tick without turning
// its motion into a stationary sample.
struct Exposure {
    detail::DropPlan drops;
    detail::WeatherEye next;

    Exposure(const detail::WeatherEye& previous, const render::Weather& weather, const render::WeatherNumbers& numbers,
             const WeatherLook& look, const render::Perspective& camera, glm::uvec2 size, bool cut, bool shown) {
        const double step = previous.known && !cut ? weather.seconds - previous.seconds : 0;
        const bool moving = step > 0 && step < .5;
        const bool held = previous.known && !cut && step == 0;
        if (shown)
            drops = detail::dropPlan(weather, numbers, look, camera, moving || held ? &previous.camera : nullptr,
                                     moving ? step : 0, size, &previous.veil);
        next = {camera, weather.seconds, true, drops.veil, previous.lastLean};
    }
};

// These caches are updated while recording. A submitted prefix owns its
// changes even when the surface is unavailable. On unwind, leave none of
// them pointing at work the device never received.
template <class... Caches>
class Recording {
  public:
    explicit Recording(Caches*... caches) : caches_(caches...) {}
    Recording(const Recording&) = delete;
    Recording& operator=(const Recording&) = delete;
    ~Recording() {
        if (!submitted_)
            std::apply([](auto... each) { passes::lost(each...); }, caches_);
    }
    void submitted() noexcept {
        submitted_ = true;
        const auto tell = [](auto* cache) {
            if constexpr (requires { cache->submitted(); })
                if (cache)
                    cache->submitted();
        };
        std::apply([&](auto... each) { (tell(each), ...); }, caches_);
    }

  private:
    std::tuple<Caches*...> caches_;
    bool submitted_ = false;
};

// The packed heights and coarse squares write disjoint intervals of one
// buffer. The mask consumes the squares. Lightning updates only its tail.
enum class Roof { pack, squares, mask };
struct Step {
    Roof pass;
    glm::uvec3 groups;
};
inline constexpr auto edge = detail::shelterAcross;
inline constexpr auto coarse = edge / detail::shelterSquare;
inline constexpr std::array shelter{
    Step{Roof::pack, {edge / 32, edge / 8, 1}},
    Step{Roof::squares, {coarse / 16, coarse / 8, 1}},
    Step{Roof::mask, {edge / 64, edge / 8, 1}},
};
inline constexpr unsigned shadeGroups = detail::shadeAcross / 64;

struct Transfer {
    std::uint64_t source = 0, target = 0, bytes = 0;
};
struct Uploads {
    Transfer heights;
    std::uint64_t ground = 0, medium = 0;
    bool tile = false;
};

// Offsets in the shader header count eight-byte values. Missing sections
// have offset zero. Bound each copy by the next section as well as the end.
inline std::uint64_t section(const detail::AirTable& table, detail::AirPart part, std::uint64_t bytes) {
    const auto i = unsigned(part);
    const auto offset = 8ull * table.at[i];
    if (!offset)
        return 0;
    if (offset < detail::fogSampleOffset || offset > table.bytes || bytes > table.bytes - offset)
        throw std::invalid_argument("Weather section exceeds the air volume");
    for (auto k = i + 1; k < table.at.size(); ++k)
        if (table.at[k] && offset + bytes > 8ull * table.at[k])
            throw std::invalid_argument("Overlapping weather sections");
    return offset;
}

inline std::uint64_t cloudsAt(const detail::AirTable& table) {
    const auto offset = section(table, detail::AirPart::clouds, detail::cloudShadowBytes);
    if (!offset)
        throw std::invalid_argument("The air volume has no room for the shadow of clouds");
    return offset;
}

// A view switch, changed map or relocated air volume needs the complete
// shelter. The owner publishes its generation when the copy is accepted.
inline Uploads uploads(const detail::AirTable& table, bool retile, bool replace, bool shade) {
    Uploads out;
    const auto map = section(table, detail::AirPart::shelter, detail::shelterBytes);
    if (map && (replace || shade)) {
        const auto start = replace ? 0 : detail::shadeAt;
        out.heights = {start, map + start, detail::shelterBytes - start};
    }
    out.ground = section(table, detail::AirPart::ground, detail::groundBytes);
    out.medium = section(table, detail::AirPart::weather, sizeof(detail::WeatherMediumFrame));
    out.tile = out.ground && retile;
    return out;
}

inline unsigned checkedDrops(unsigned count, unsigned drops) {
    if (count > detail::dropCapacity || count % 64 || drops > count)
        throw std::invalid_argument("Invalid precipitation dispatch or draw count");
    return count;
}

// One camera uses the same cloud-adjusted medium in fog, distant weather
// and precipitation. The shelter remains borrowed from the scene packet.
struct Inputs {
    const detail::WeatherWork* weather = nullptr;
    bool opened = false, froxels = false;
    bool lit = true; // passes::fog::lit of the view.
    glm::vec2 carried{0};
    glm::vec3 ambient{0}, environment{0}, lightning{0};
    float gain = 1, scale = 1, skyScale = 1;
};

// Ambient light scattered by air, fog and smoke. `environment`: mean radiance of the environment map or sky.
[[nodiscard]] inline glm::vec3 around(glm::vec3 ambient, glm::vec3 environment, float scale) {
    return ambient + environment * scale;
}

struct Camera {
    detail::WeatherWork work{};
    glm::vec3 ambient{0};
    bool fogged = false, clear = false;

    [[nodiscard]] bool sharing() const { return work.ground || work.misty || work.shelter; }

    [[nodiscard]] detail::AirTable layout(std::uint64_t froxelBytes, bool shadow) const {
        constexpr auto maxBytes = 8ull * std::numeric_limits<std::uint32_t>::max();
        if (fogged != (froxelBytes != 0) || froxelBytes % 8 || froxelBytes > maxBytes)
            throw std::invalid_argument("Invalid froxel range for camera air volume");
        const auto table = detail::airTable(
            froxelBytes, {clear ? detail::airFarBytes : 0, shadow ? detail::cloudShadowBytes : 0,
                          work.shelter ? detail::shelterBytes : 0, work.ground ? detail::groundBytes : 0,
                          work.misty ? sizeof(detail::WeatherMediumFrame) : 0});
        if (table.bytes > maxBytes)
            throw std::invalid_argument("Camera air volume exceeds shader addressing");
        return table;
    }
};

inline Camera prepare(const render::OpenSky& sky, const Fog& fog, const Inputs& in,
                      const std::array<glm::vec3, 4>& around) {
    Camera out;
    auto& work = out.work;
    if (in.weather) {
        work = in.weather->beside(sky, in.opened ? in.carried : glm::vec2(0));
        checkedDrops(work.drops.count, work.drops.drops);
    }
    out.clear = in.opened && in.lit;
    out.fogged = in.froxels && passes::fog::active(fog, in.lit, work.misty);
    out.ambient = passes::weather::around(in.ambient, in.environment, in.scale);
    work.medium.air.more.w = out.fogged ? fog.distance : 0.f;
    work.medium.ambient += glm::vec4(out.ambient, 0);
    if (work.drops.count) {
        auto& frame = work.drops.frame;
        const auto flash = in.opened ? in.lightning : glm::vec3(0);
        frame.ambient = {(in.ambient + flash) * in.gain, in.gain * (in.opened ? in.skyScale : in.scale)};
        for (unsigned i = 0; i < around.size(); ++i)
            frame.around[i] = {around[i], 0};
    }
    return out;
}

// airPath in fog.slang combines the far atmosphere with froxels and
// weather. A cloud shadow or wet ground alone does not dim a volume.
inline bool affectsSmoke(bool fogged, std::uint32_t bits) {
    constexpr auto air = (2u << unsigned(detail::AirPart::clear)) | (2u << unsigned(detail::AirPart::weather));
    return fogged || (bits & air);
}

// Sample the resolved picture before drawing over it. The near drops and
// distant shells both read the first dispatch's lighting. The overlay uses a
// full-screen triangle followed by one four-corner instance per padded drop.
template <class Behind, class Near, class Veil>
void move(unsigned count, Behind behind, Near nearDrops, Veil veil) {
    if (!count)
        return;
    behind(glm::uvec3(detail::behindAcross, detail::behindDown, 1));
    nearDrops(glm::uvec3(count / 64, 1, 1));
    veil(glm::uvec3((detail::veilAcross + 7) / 8, (detail::veilDown + 7) / 8, detail::veilShells));
}

template <class Veil, class Paint>
void overlay(unsigned count, Veil veil, Paint paint) {
    if (count) {
        veil();
        paint(count);
    }
}
} // namespace raysynapse::gpu::passes::weather
