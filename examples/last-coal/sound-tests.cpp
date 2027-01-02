#include "playback.hpp"
#include <chrono>
#include <raysynapse/sound/backend.hpp>
#include <iostream>
#include <stdexcept>
#include <string_view>
#include <thread>

namespace {
void require(bool condition, const char* message) {
    if (!condition)
        throw std::runtime_error(message);
}

// The players use this class with speakers. Here it mixes into a buffer.
void playback(coal::Shot& shot) {
    using namespace coal::sound;
    using Mode = Playback::Mode;
    using Status = Playback::Status;
    const auto speakers = raysynapse::sound::offline();
    Playback sounds(COAL_AUDIO, {.output = speakers});
    require(sounds.update(shot.frame, 1 / 60.f, false) == Status::off && sounds.json() == "{}", "nothing before M");
    // Mixes and returns the mean square of each channel.
    std::vector<float> out;
    auto play = [&](int frames, bool muted = false) {
        glm::dvec2 sum{0};
        for (int i = 0; i < frames; ++i) {
            const auto status = sounds.update(shot.frame, 1 / 60.f, muted);
            require(status != Status::failed, "the four files play");
            out.assign(1600, 0.f);
            speakers->mix(out);
            for (std::size_t k = 0; k < out.size(); k += 2)
                sum += glm::dvec2(out[k] * out[k], out[k + 1] * out[k + 1]);
        }
        return glm::dvec2(std::sqrt(sum.x / (frames * 800)), std::sqrt(sum.y / (frames * 800)));
    };
    sounds.cycle();
    for (int i = 0; i < 1000 && sounds.update(shot.frame, 1 / 60.f, false) == Status::loading; ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    play(30);
    const auto both = play(120);
    require(both.x > .01 && both.y > .01, "fire and music");
    sounds.cycle();
    play(60);
    const auto fire = play(120);
    require(sounds.playing() == Mode::fire && fire.x > .005 && fire.x < both.x, "fire alone is quieter");
    const auto eye = shot.frame.eye;
    shot.frame.eye = coal::vec4(coal::sound::bowl + coal::vec3(shot.frame.right), eye.w); // The bowl is on the left.
    play(60);
    const auto left = play(120);
    require(left.x > 1.5 * left.y, "the fire is where the bowl is");
    shot.frame.eye = eye;
    play(30, true);
    require(play(30, true) == glm::dvec2(0), "paused");
    sounds.restart();
    require(play(120).x > .005, "again from the start");
    sounds.cycle();
    play(30);
    require(play(30) == glm::dvec2(0) && sounds.playing() == Mode::off, "off");

    Playback missing(COAL_AUDIO "/nowhere", {.output = raysynapse::sound::offline()});
    missing.cycle();
    auto status = Status::loading;
    for (int i = 0; i < 1000 && status == Status::loading; ++i) {
        status = missing.update(shot.frame, 1 / 60.f, false);
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    require(status == Status::failed && missing.json().find("fire") != std::string::npos, "a missing file has a name");
    missing.cycle();
    require(missing.playing() == Mode::music, "M tries again");
}
} // namespace

int main(int argc, char** argv) {
    using namespace coal;
    Shot shot;
    if (argc == 2 && std::string_view(argv[1]) == "--cues") {
        for (unsigned tick = 1; tick <= 720; ++tick) {
            shot.take(tick);
            shot.update(1672, 941, true);
            auto g = sound::mix(shot.frame);
            std::cout << g.fire << ',' << g.embers << ',' << g.wind << ',' << g.score << ',' << g.pan
                      << ',' << g.cutoff << '\n';
        }
        return 0;
    }
    auto tick = [&](int count) {
        while (count-- > 0)
            shot.update(1672, 941, true);
        return sound::mix(shot.frame);
    };
    auto cold = tick(1);
    auto lit = tick(60);
    require(cold.fire == 0 && lit.fire > .4f && lit.embers > 0, "ignition");
    require(std::abs(lit.pan) < .02f, "centred orbit");
    shot.radius = 3.8f;
    auto farView = tick(1);
    require(farView.fire < lit.fire && farView.embers < lit.embers && farView.cutoff < lit.cutoff,
            "distance");
    shot.wind = -1.55f;
    auto gust = tick(1);
    require(gust.wind > 3 * lit.wind && gust.score < farView.score, "crosswind");
    shot.wind = 1.55f;
    require(gust.wind == tick(1).wind, "reversed wind");
    shot.wind = 0;
    shot.orbit = shot.elevation = shot.radius = 0;
    shot.target = {2, .39f, 0};
    require(tick(1).pan < -.9f, "source left");
    shot.target.x = -2;
    require(tick(1).pan > .9f, "source right");
    shot.target.x = 0;
    require(std::isfinite(tick(1).cutoff) && tick(1).pan == 0, "at listener");
    shot.entrance();
    shot.fuel = false;
    auto dying = tick(106);
    require(dying.fire == 0 && dying.embers > 0 && dying.embers < lit.embers, "coals outlast flame");
    auto spent = tick(61);
    require(spent.fire == 0 && spent.embers == 0 && spent.wind > 0 && spent.score > 0, "cold fuel");
    shot.fuel = true;
    require(tick(167).fire == lit.fire, "relight");
    for (unsigned mode : {1u, 4u}) {
        shot.mode = mode;
        auto hidden = tick(1);
        require(hidden.fire == 0 && hidden.embers == 0, "effect disabled");
    }
    shot.mode = 0;
    shot.entrance();
    tick(180);
    playback(shot);
}
