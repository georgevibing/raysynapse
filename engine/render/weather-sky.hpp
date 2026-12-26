#pragma once

// The sky that a weather needs, and what a weather and its sky say against each other. See docs/rain-and-snow.md.

#include "open-sky.hpp"
#include "weather-state.hpp"

namespace engine::render {

// The sky with the clouds that this weather needs: closed and thick over rain and snow, low when the air is damp, a storm
// when lightning is asked for, white land when snow lies. It fills in only what `sky` leaves at its default, so what a
// game states itself stays. Keep your own sky and give the result to Effects::openSky each frame:
//   effects.openSky = weatherSky(mySky, weather, ground);
// A game that sets SkyClouds::cover keeps its clouds as they are and they carry the rain. With a cover of .5 that is a
// shower with the sun out.
// `place` is where on the map, in world X and Z, this weather is. A storm stands over it, or some kilometres away when it
// does not rain there.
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
        // Rain comes from a closed layer. Its base is even, and its water shows below it.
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
        const auto at = place - toward * away; // Up the wind: it comes nearer.
        c.storms[0] = {.x = at.x, .z = at.y, .radius = 6000, .age = .5f, .rain = std::max(30.f, w.precipitation), .flashes = std::min(30.f, w.flashRate)};
    }
    if (ground.snowWater > 0 && sky.air.ground == SkyAir{}.ground)
        sky.air.ground = glm::mix(sky.air.ground, glm::vec3(.82f, .825f, .83f), float(1 - std::exp(-ground.snowWater / 4)));
    // The droplets of haze swell in damp air. Larger ones take red as well as blue, so the distance turns from blue to white.
    fill(sky.air.hazeSlope, SkyAir{}.hazeSlope, float(weather::detail::mixed(SkyAir{}.hazeSlope, .5, weather::detail::ease(.7, .95, w.humidity))));
    if (sky.time == 0)
        sky.time = w.seconds;
    if (sky.driftX == 0 && sky.driftZ == 0 && w.carried)
        sky.driftX = w.driftAloft.x, sky.driftZ = w.driftAloft.y;
    return sky;
}

namespace weather {

// Stops to add to an automatic exposure where snow lies. A meter takes any picture for a grey one and snow comes out
// grey, so photographers open up by more than a stop. Add it to Exposure::compensation while the camera is outdoors.
[[nodiscard]] inline float snowExposure(const GroundWater& g) {
    validate(g);
    return 1.3f * (1 - std::exp(-g.snowWater / 4));
}

// The same as inspect(w) with what does not fit the sky.
[[nodiscard]] inline std::vector<std::string> inspect(const Weather& w, const OpenSky& sky) {
    if (!sky.enabled() || std::ranges::any_of(sky.clouds.storms, [](const SkyStorm& s) { return s.radius > 0; }))
        return inspect(w);
    WeatherClouds clouds{sky.clouds.cover, sky.clouds.height - sky.air.seaLevel, sky.clouds.thickness};
    const bool shower = sky.clouds.cover > 0 && sky.clouds.rain > 0; // The gaps are wanted: these clouds carry the rain.
    if (shower)
        clouds.cover = std::max(.5f, clouds.cover);
    auto notes = inspect(w, &clouds);
    if (w.precipitation > 0 && clouds.cover < .5f)
        notes.push_back("The sun shines through that rain or snow and casts hard shadows. Give Effects::openSky the result of weatherSky");
    return notes;
}
// The same for a game that lights its scene by hand: `sun` is Lighting::radiance and `ambient` Lighting::ambient.
[[nodiscard]] inline std::vector<std::string> inspect(const Weather& w, glm::vec3 sun, glm::vec3 ambient) {
    auto notes = inspect(w);
    const auto most = [](glm::vec3 v) { return std::max({v.x, v.y, v.z}); };
    if (w.precipitation > .5f && most(sun) > .5f * most(ambient))
        notes.push_back("It rains or snows while the sun casts hard shadows. Thick cloud leaves almost none of it: lower Lighting::radiance "
                        "and raise Lighting::ambient, or let Effects::openSky light the scene and give it the result of weatherSky");
    return notes;
}

} // namespace weather
} // namespace engine::render
