#include "sound.hpp"
#include <iostream>
#include <stdexcept>
#include <string_view>

namespace {
void require(bool condition, const char* message) {
    if (!condition)
        throw std::runtime_error(message);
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
}
