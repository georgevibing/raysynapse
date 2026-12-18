// Generate particles-cpu.hpp under out/ as documented in docs/gpu-particles.md.
#include "../../../engine/device/particles.hpp"
#include <algorithm>
#include <bit>
#include <cstring>
#include <iostream>
#include <limits>
#include <vector>
#include "particles-cpu.hpp"

namespace {
namespace px = engine::device::particles;
using Cell = Vector<float, 4>;
using Key = Vector<std::uint32_t, 2>;
static_assert(sizeof(ParticleParams_0) == sizeof(px::Frame) && sizeof(Particle_0) == sizeof(px::Particle));

void require(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}

void reject(auto operation) {
    try {
        operation();
    } catch (const std::invalid_argument&) {
        return;
    }
    throw std::runtime_error("Invalid configuration accepted");
}

struct Test {
    unsigned n;
    px::Frame frame;
    std::vector<Particle_0> slots;
    std::vector<Key> keys;
    std::uint32_t args[4]{};
    std::vector<Cell> motion, gas;

    explicit Test(unsigned count)
        : n(count), slots(n), keys(px::layout(n, true).keyBytes / sizeof(Key)), motion(8), gas(8) {
        px::configure(frame, n, n, 0, 0);
        px::setSource(frame, {});
        frame.grid = {2, 2, 2, 1};
        frame.origin = {-1, -1, -1, 1.f / 60.f};
        frame.view = {0, 0, 1, -2};
    }

    void submit(bool advance, bool sorted) {
        constexpr ComputeFunc entries[]{particleStep, particleKeys, particleHistogram,
                                        particlePrefix, particleScatter, particleIndirect};
        px::schedule(n, advance, sorted, [&](px::Dispatch dispatch) {
            frame.stage[0] = float(dispatch.digit);
            auto params = std::bit_cast<ParticleParams_0>(frame);
            GlobalParams_0 map{&params, {motion.data(), motion.size()}, {gas.data(), gas.size()},
                               {slots.data(), n}, {keys.data(), keys.size()}, {args, 4}};
            ComputeVaryingInput groups{{0, 0, 0}, {dispatch.groups, 1, 1}};
            entries[unsigned(dispatch.pass)](&groups, nullptr, &map);
        });
    }
};

void sorting(unsigned n) {
    Test t(n);
    for (unsigned i = 0; i < n; ++i) {
        float z = float((i * 43) % 97) * .125f - 3.f;
        t.slots[i].positionAge_0 = {0, 0, z, i % 7 == 1 ? -1.f : .2f};
    }
    auto original = t.slots;
    t.frame.stage = {0, .1f, 9.5f, 0};
    for (float direction : {1.f, -1.f}) {
        t.frame.view[2] = direction;
        auto depth = [&](unsigned i) { return direction * t.slots[i].positionAge_0.z + 2.f; };
        std::vector<unsigned> reference;
        for (unsigned i = 0; i < n; ++i)
            if (t.slots[i].positionAge_0.w >= 0 && depth(i) > .1f && depth(i) <= 9.5f)
                reference.push_back(i);
        std::stable_sort(reference.begin(), reference.end(), [&](unsigned a, unsigned b) {
            return depth(a) > depth(b);
        });
        t.submit(false, true);
        require(t.args[0] == 6 && t.args[1] == reference.size() && t.args[2] == 0 && t.args[3] == 0, "Indirect count");
        for (unsigned i = 0; i < n; ++i) {
            if (i < reference.size())
                require(t.keys[i].y == reference[i], "Unstable depth order");
            else
                require(t.keys[i].x == 0xffffffffu, "Live key beyond draw range");
        }
    }
    require(n == 0 || !std::memcmp(original.data(), t.slots.data(), n * sizeof(Particle_0)), "Camera advanced state");
}

void movement() {
    Test t(1);
    auto& p = t.slots[0];
    t.frame.control = {1, 0, 1, 42};
    t.frame.physics = {-9.81f, -.01f, 0, 1};
    t.frame.setup[3] = px::floorContact;
    p.positionAge_0 = {0, .005f, 0, 0};
    p.velocityLife_0 = {0, -3, 0, 2};
    p.priorSize_0 = {0, 0, 0, .002f};
    t.submit(true, false);
    require(p.positionAge_0.y >= -.008f && p.velocityLife_0.y > 0 && p.priorSize_0.y == .005f, "Ground contact");
    t.frame.setup[3] = px::flow;
    t.frame.physics[0] = 0;
    t.frame.source[2][3] = 3.f;
    t.motion.assign(8, Cell{1, 0, 0, 0});
    t.submit(true, false);
    require(std::abs(p.velocityLife_0.x - (1.f - std::exp(-.05f))) < 1.e-6f, "Flow drag");
    t.frame.setup[3] = px::wind;
    t.frame.control[2] = -1;
    t.submit(true, false);
    require(p.velocityLife_0.x < 0, "Reversed wind");
    t.frame.setup[3] = px::wood;
    t.frame.source[0] = {-.2f, 0, 0, .05f};
    t.frame.source[1] = {.2f, 0, 0, .05f};
    p.positionAge_0 = {0, .06f, 0, 0};
    p.velocityLife_0 = {0, -1.f, 0, 2};
    t.submit(true, false);
    require(p.positionAge_0.y >= .052f && p.velocityLife_0.y > 0, "Wood contact");
}

void woodFire() {
    Test t(256);
    px::configure(t.frame, 256, 42, 11, px::flow | px::wood | px::wind | px::floorContact);
    t.frame.source = {{{-.21f, .307f, .107f, .047f}, {.228f, .307f, .071f, .047f},
                       {-.225f, .309f, -.119f, .049f}, {.189f, .309f, -.072f, .049f},
                       {-.145f, .393f, -.179f, .036f}, {.121f, .389f, .183f, .036f}}};
    t.motion.assign(8, Cell{0, .8f, 0, 0});
    t.gas.assign(8, Cell{0, .5f, 0, 0});
    double ash = 0, sparks = 0;
    std::vector<Particle_0> saved;
    for (unsigned run = 0; run < 2; ++run) {
        for (unsigned tick = 1; tick <= 420; ++tick) {
            t.frame.control = {tick / 60.f, tick <= 240 ? 1.f : 0.f, 0, 42};
            t.submit(true, tick == 420);
            for (unsigned i = 0; i < t.n; ++i) {
                auto& p = t.slots[i];
                if (p.positionAge_0.w < 0)
                    continue;
                require(i < 42 && p.positionAge_0.y >= p.priorSize_0.w && std::isfinite(p.style_0.x), "Bad slot");
                if (tick > 60 && tick <= 240)
                    (p.style_0.z > .5f ? ash : sparks) += 1.;
            }
            if (tick == 120) {
                if (run == 0)
                    saved = t.slots;
                else
                    require(!std::memcmp(saved.data(), t.slots.data(), t.n * sizeof(Particle_0)), "Restart mismatch");
            }
        }
        require(t.args[1] == 0, "Fuel cutoff did not drain");
    }
    ash /= 360.;
    sparks /= 360.;
    require(ash >= 8 && ash <= 11 && sparks >= 25 && sparks <= 31, "Unexpected occupancy");
    std::cout << "Mean live slots " << sparks << " sparks and " << ash << " flakes\n";
}
} // namespace

int main() try {
    px::Frame f;
    reject([] { px::layout(65537, true); });
    reject([&] { px::configure(f, 1, 2, 0, 0); });
    reject([&] { px::configure(f, 2, 1, 2, 0); });
    px::PointSource invalid;
    invalid.launchDrag[3] = std::numeric_limits<float>::quiet_NaN();
    reject([&] { px::setSource(f, invalid); });
    for (unsigned n : {0, 1, 127, 128, 129, 1024, 65536})
        sorting(n);
    movement();
    woodFire();
    std::cout << "Particle tests passed\n";
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
