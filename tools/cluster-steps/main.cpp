// Runs the steps of raysynapse/device/shaders/clusters.slang between the walks down the trees on the CPU: with how much more
// error a round begins again when its lists are too short, and what the state then says.
#include <bit>
#include <cstdio>
#include <cstring>
#include <vector>
#include "clusters.hpp"
#include "cluster-steps-cpu.hpp"

using namespace raysynapse::gpu::clusters;

namespace {
int failures = 0;
void expect(bool ok, const char* what) {
    if (!ok)
        ++failures, std::printf("cluster-steps: FAILED: %s\n", what);
}

// The picture of a scene of one material. A walk down its trees asks for as many triangles as `needs` says.
struct Picture {
    enum Step : unsigned { AGAIN, RETRY, BINS_OF_ROUND };
    Room room{3 * 1920 * 1080};
    Constants all;
    Frame_0 frame{};
    std::vector<Plain_0> counters = std::vector<Plain_0>(BINS + 2);
    std::vector<std::uint32_t> args = std::vector<std::uint32_t>(DRAW_ARGS + 10);

    explicit Picture(float error, Sure sure = {}) {
        all.sizes = {1, room.triangles, room.drawn, 1};
        all.lists = {room.queue, room.queue + room.groups, room.queue + room.groups + room.laterRecords, room.items()};
        all.tree.w = room.triangles;
        all.asks.z = std::bit_cast<unsigned>(sure.first), all.asks.w = std::bit_cast<unsigned>(sure.second);
        all.screen = {1920, 1080, 1, 1};
        static_assert(sizeof(frame) == sizeof(all));
        std::memcpy(&frame, &all, sizeof(all));
        counters[COARSER].n_0 = std::bit_cast<unsigned>(error);
        counters[QUEUE_BASE].n_0 = counters[QUEUE_TAIL].n_0 = 90; // Its objects. A round that begins again starts from them.
    }
    void run(Step step) {
        GlobalParams_0 buffers{&frame, {counters.data(), counters.size()}, {args.data(), args.size()}};
        ComputeVaryingInput groups{{step, 0, 0}, {step + 1u, 1, 1}};
        clusterSteps(&groups, nullptr, &buffers);
    }
    [[nodiscard]] float error() const { return std::bit_cast<float>(counters[COARSER].n_0); }
    // One round, as a device records it.
    template <class Needs>
    void round(bool second, unsigned tries, Needs&& needs) {
        for (unsigned t = 0; t <= tries; ++t) {
            if (t || second)
                run(t ? RETRY : AGAIN);
            if (t && !args[RECORD_ARGS] && second) // Nothing to do.
                break;
            auto& count = counters[BINS + second].n_0;
            if (!count) // The round restarted.
                count = needs(error());
        }
        run(BINS_OF_ROUND);
    }
};

// The first round exceeds its lists and takes all of them. Both rounds have to end at exactly the error that is sure to
// fit.
void apart() {
    const auto crowd = [](float) { return 20'000'000u; };
    const auto rest = [](float) { return 13'000u; };
    const Sure sure{9, 21};
    Picture picture(6.8f, sure);
    picture.round(false, RETRIES + 1, crowd);
    expect(picture.error() == sure.first, "the last try of the first round takes what is sure to fit");
    picture.round(true, RETRIES + 1, rest);
    expect(picture.error() == sure.second, "and that of the second round what fits what is left");
    // With sufficient lists no try increases the error more than necessary.
    Picture calm(1, sure);
    calm.round(false, RETRIES + 1, [](float error) { return unsigned(9e6f / error); });
    expect(calm.error() > 1.9f && calm.error() < 3 && !calm.counters[FULL].n_0, "a try that fits ends the round");
    const float before = calm.error();
    calm.round(true, RETRIES + 1, [](float) { return 1000u; });
    expect(calm.error() == before && calm.counters[TRIANGLES].n_0 < calm.room.triangles, "and the second round goes on with its error");
}

// Something hid everything and is gone. The first round drew next to nothing, so the second one has nearly all of the lists.
void uncovered() {
    const auto crowd = [](float) { return 20'000'000u; };
    // What the first round took of the lists that both share.
    const auto after = [&](unsigned triangles, unsigned clusters) {
        Picture picture(1, {9, 21});
        picture.counters[DRAWN_TAIL].n_0 = clusters;
        picture.round(false, 0, [&](float) { return triangles; });
        picture.round(true, RETRIES + 1, crowd);
        return picture.error();
    };
    const Room all{3 * 1920 * 1080};
    const unsigned triangles = all.triangles / 4, clusters = all.drawn / 4;
    expect(after(1000, 10) == 9 && after(triangles, clusters) == 9, "then it takes the error that fits three quarters of them");
    expect(after(triangles + 1, 10) == 21 && after(1000, clusters + 1) == 21, "but not where either of them has less room");
}

// When nothing is guaranteed to fit, the last try takes the coarsest level of everything, and reports the demand of the
// try before it.
void last() {
    Picture picture(2, {LAST, LAST});
    picture.round(false, RETRIES + 1, [](float error) { return error < LAST ? 20'000'000u : 1000u; });
    const float tried = std::bit_cast<float>(picture.counters[TRIED].n_0);
    expect(picture.error() == LAST && tried > 2 && tried < 1e4f && !picture.counters[FULL].n_0, "the simplest of everything is the last resort");
    std::vector<unsigned> counts(BINS);
    for (unsigned i = 0; i < BINS; ++i)
        counts[i] = picture.counters[i].n_0;
    counts[SEEDS] = 10;
    expect(coarser(counts, picture.room, 10) == 2 * tried, "and the next frame goes on from there");
}

// The state reports a missing piece in either round.
void full() {
    Picture picture(2, {9, 21});
    picture.counters[FULL].n_0 = 2; // The groups of the first round had no room.
    picture.counters[BINS].n_0 = 1000;
    picture.run(Picture::BINS_OF_ROUND);
    picture.run(Picture::AGAIN);
    expect(picture.counters[FULL].n_0 != 0, "the second round keeps what the first one lost");
    picture.counters[FULL].n_0 |= 4;
    picture.counters[BINS + 1].n_0 = 20'000'000;
    picture.run(Picture::RETRY);
    expect(picture.counters[FULL].n_0 == 2 << 8, "also when it begins again, without its own");
    Picture whole(2, {9, 21});
    whole.run(Picture::AGAIN);
    whole.counters[FULL].n_0 |= 4;
    whole.counters[BINS + 1].n_0 = 20'000'000;
    whole.run(Picture::RETRY);
    expect(!whole.counters[FULL].n_0, "a try that is given up lost nothing");
}
} // namespace

int main() {
    apart();
    uncovered();
    last();
    full();
    if (!failures)
        std::puts("cluster-steps: passed");
    return failures != 0;
}
