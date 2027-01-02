#pragma once

// Derives an open sky from a weather and reports inconsistencies between the two. See docs/rain-and-snow.md.

#include "open-sky.hpp"
#include "weather-state.hpp"

namespace raysynapse::render {

// Fills in the sky that matches a weather: an overcast layer for rain and snow, a low cloud base in humid air, a storm
// for lightning and bright ground under snow. Only fields that `sky` leaves at their defaults change. Keep the original
// sky and pass the result to Effects::openSky each frame:
//   effects.openSky = weatherSky(mySky, weather, ground);
// With SkyClouds::cover set, the caller's clouds stay and carry the precipitation, for example a shower with the sun
// out at a cover of .5.
// `place` is the position of this weather in world X and Z. The storm covers it while precipitation falls there, and
// stands some kilometres upwind otherwise.
[[nodiscard]] inline OpenSky weatherSky(OpenSky sky, const Weather& w, const GroundWater& ground = {}, glm::dvec2 place = glm::dvec2(0)) {
    const auto n = weather::derive(w);
    weather::validate(ground);
    const SkyClouds plain;
    auto& c = sky.clouds;
    const auto fill = [](auto& value, const auto& standard, const auto& now) {
        if (value == standard)
            value = now;
    };
    const bool open = !c.any(), falls = w.precipitation > 0;
    if (c.wind == plain.wind && n.windAloft != glm::vec2(0))
        c.wind = n.windAloft;
    if (falls && c.cover > 0) {
        fill(c.rain, plain.rain, w.precipitation);
        fill(c.snow, plain.snow, n.snowFraction);
    } else if (falls && open) {
        // Precipitation falls from a closed layer with an even base and visible rain below it.
        c.cover = n.clouds.cover;
        fill(c.heaps, plain.heaps, 0.f);
        fill(c.height, plain.height, sky.air.seaLevel + std::max(300.f, n.clouds.base));
        fill(c.thickness, plain.thickness, n.clouds.thickness);
        fill(c.rain, plain.rain, w.precipitation);
        fill(c.snow, plain.snow, n.snowFraction);
        fill(c.ragged, plain.ragged, .3f);
    }
    if (w.flashRate > 0 && std::ranges::none_of(c.storms, [](const SkyStorm& s) { return s.radius > 0; })) {
        const double away = falls ? 1500 : 14000, speed = glm::length(glm::dvec2(n.windAloft));
        const glm::dvec2 toward = speed > .1 ? glm::dvec2(n.windAloft) / speed : glm::dvec2(1, 0);
        const auto at = place - toward * away; // Upwind, so the storm approaches.
        c.storms[0] = {.x = at.x, .z = at.y, .radius = 6000, .age = .5f, .rain = std::max(30.f, w.precipitation), .flashes = w.flashRate};
    }
    if (ground.snowWater > 0 && sky.air.ground == SkyAir{}.ground)
        sky.air.ground = glm::mix(sky.air.ground, glm::vec3(.82f, .825f, .83f), float(1 - std::exp(-ground.snowWater / 4)));
    // Haze droplets grow in humid air, which flattens the wavelength dependence of their scattering.
    fill(sky.air.hazeSlope, SkyAir{}.hazeSlope, float(weather::detail::mixed(SkyAir{}.hazeSlope, .5, weather::detail::ease(.7, .95, w.humidity))));
    if (sky.time == 0)
        sky.time = w.seconds;
    if (sky.driftX == 0 && sky.driftZ == 0 && w.carried)
        sky.driftX = w.driftAloft.x, sky.driftZ = w.driftAloft.y;
    return sky;
}

namespace weather {

// Exposure compensation in stops for snow cover. Average metering renders snow as middle grey, so bright ground needs a
// positive offset. Add it to Exposure::compensation for outdoor views.
[[nodiscard]] inline float snowExposure(const GroundWater& g) {
    validate(g);
    return 1.3f * (1 - std::exp(-g.snowWater / 4));
}

// inspect(w), plus inconsistencies with the sky.
[[nodiscard]] inline std::vector<std::string> inspect(const Weather& w, const OpenSky& sky) {
    if (!sky.enabled() || std::ranges::any_of(sky.clouds.storms, [](const SkyStorm& s) { return s.radius > 0; }))
        return inspect(w);
    WeatherClouds clouds{sky.clouds.cover, sky.clouds.height - sky.air.seaLevel, sky.clouds.thickness};
    const bool shower = sky.clouds.cover > 0 && sky.clouds.rain > 0; // Intended: broken cloud with its own rain.
    if (shower)
        clouds.cover = std::max(.5f, clouds.cover);
    auto notes = inspect(w, &clouds);
    if (w.precipitation > 0 && clouds.cover < .5f)
        notes.push_back("The sun shines through that rain or snow and casts hard shadows. Give Effects::openSky the result of weatherSky");
    return notes;
}
// The same for manual lighting: `sun` is Lighting::radiance and `ambient` Lighting::ambient.
[[nodiscard]] inline std::vector<std::string> inspect(const Weather& w, glm::vec3 sun, glm::vec3 ambient) {
    auto notes = inspect(w);
    const auto most = [](glm::vec3 v) { return std::max({v.x, v.y, v.z}); };
    if (w.precipitation > .5f && most(sun) > .5f * most(ambient))
        notes.push_back("It rains or snows while the sun casts hard shadows. Thick cloud leaves almost none of it: lower Lighting::radiance "
                        "and raise Lighting::ambient, or let Effects::openSky light the scene and give it the result of weatherSky");
    return notes;
}

} // namespace weather
} // namespace raysynapse::render
