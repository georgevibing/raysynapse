// SPDX-License-Identifier: MIT
// Painted pictures without a graphics card: what a frame loads, what a lost frame leaves, and what goes out at once.
#include "../../passes/pictures.hpp"
#include "recorded.hpp"

#include <cstdio>
#include <stdexcept>
#include <vector>

namespace {
using namespace raysynapse;
using namespace raysynapse::gpu;
using test::Recorded;
using Work = std::vector<Recorded::Recorder::Work>;
using Texels = std::vector<std::uint8_t>;

void check(bool valid, const char* message) {
    if (!valid)
        throw std::runtime_error(message);
}
constexpr std::array<HostPicture, 2> SHAPES{{{8, 4}, {6, 6, Picture::r8}}};

// As a browser: texels go out at once, and nothing is left for a frame.
struct Queue {
    struct Image {
        int id = -1;
    };
    using Source = int;
    struct Sent {
        int image;
        rhi::Area where;
        std::uint64_t step;
        Texels bytes;
    };
    std::vector<Sent> sent;
    int images = 0;
    Image image(const rhi::ImageDesc&) { return {images++}; }
    [[nodiscard]] Source source(const Image& image) const { return image.id; }
    void load(const Image& to, std::span<const rhi::Stroke> strokes) {
        for (const auto& stroke : strokes) {
            const auto* const first = reinterpret_cast<const std::uint8_t*>(stroke.texels.data());
            sent.push_back({to.id, stroke.where, stroke.step(), {first, first + stroke.texels.size()}});
        }
    }
};
static_assert(rhi::LoadsAtOnce<Queue> && !rhi::LoadsAtOnce<Recorded>);

struct Painted {
    Recorded gpu;
    passes::Pictures<Recorded> pictures;
    std::array<unsigned, 2> ids{};
    Painted() {
        pictures.create(gpu, SHAPES);
        ids = {unsigned(pictures.source(gpu, 0).id), unsigned(pictures.source(gpu, 1).id)};
    }
    void paint(unsigned picture, const PictureRect& where, const Texels& pixels, unsigned stride = 0) {
        pictures.paint(gpu, picture, where, pixels, detail::checkPaint(SHAPES, picture, where, pixels.size(), stride));
    }
    // A view records what was painted, and its draws read both pictures.
    Work frame(bool lost = false) {
        Recorded::Recorder recorder(gpu);
        pictures.record(gpu, recorder);
        for (const auto id : ids)
            gpu.world->use(gpu.world->items.at(id));
        if (lost)
            gpu.abandon();
        else
            pictures.submitted(), gpu.next();
        return recorder.work;
    }
};
Texels row(const Recorded::Recorder::Work& work) {
    Texels all;
    for (const auto byte : work.constants)
        all.push_back(std::uint8_t(byte));
    return all;
}

void contents() {
    Painted p;
    check(p.gpu.alive() == 2 && p.gpu.bytes() == 8 * 4 * 4 + 6 * 6, "a picture takes its texels and no more");
    check(bool(p.pictures) && !passes::Pictures<Recorded>{}, "without a picture there is nothing");
    p.frame(); // The test device refuses to read a picture that holds nothing.
    check(p.frame().empty(), "a frame without paint records nothing");

    p.paint(1, {4, 5, 2, 1}, {7, 8});
    const auto one = p.frame();
    check(one.size() == 1 && one[0].writes == std::vector{int(p.ids[1])} && one[0].areas == std::vector{rhi::Area{4, 5, 2, 1}} && row(one[0]) == Texels{7, 8},
          "the last texels of a picture of one channel");
    check(p.frame().empty(), "paint goes once");

    // Two rows out of a larger array of the game, three texels a row.
    Texels larger(24);
    for (unsigned i = 0; i < larger.size(); ++i)
        larger[i] = std::uint8_t(i);
    larger.resize((3 + 2) * 4);
    p.paint(0, {6, 2, 2, 2}, larger, 3);
    const auto two = p.frame();
    check(two.size() == 1 && two[0].writes == std::vector{int(p.ids[0])} && row(two[0]) == Texels{0, 1, 2, 3, 4, 5, 6, 7, 12, 13, 14, 15, 16, 17, 18, 19},
          "rows keep the step of the game");
}

void together() {
    Painted p;
    p.frame();
    // Parts of one frame that lie over each other show what was painted last, whichever goes out first.
    p.paint(1, {0, 0, 2, 1}, {1, 1});
    p.paint(1, {1, 0, 2, 1}, {2, 2});
    p.paint(0, {0, 0, 1, 1}, {9, 9, 9, 9});
    const auto work = p.frame();
    check(work.size() == 2 && work[0].writes == std::vector{int(p.ids[0])} && work[1].areas.size() == 2 && row(work[1]) == Texels{1, 2, 2, 2},
          "both parts have the last texels");
    p.paint(1, {2, 2, 1, 1}, {3});
    p.paint(1, {0, 0, 6, 6}, Texels(36, 4));
    const auto whole = p.frame();
    check(whole.size() == 1 && whole[0].areas == std::vector{rhi::Area{0, 0, 6, 6}} && row(whole[0]) == Texels(36, 4), "a part under a later one is not sent");
}

void lostFrames() {
    Painted p;
    p.paint(1, {0, 0, 1, 1}, {1});
    check(!p.frame(true).empty(), "the first frame is lost");
    p.paint(1, {3, 3, 1, 1}, {2});
    // The test device took back the zeros with the list, so a picture that is not cleared again holds nothing.
    const auto again = p.frame();
    check(!again.empty() && again.back().areas.size() == 2 && row(again.back()) == Texels{1, 2}, "the next one repeats what was lost");
    check(p.frame().empty(), "and only that one");
}

void places() {
    Recorded gpu;
    passes::Pictures<Recorded> pictures;
    pictures.create(gpu, std::span(SHAPES).first(1));
    check(gpu.alive() == 1 && pictures.source(gpu, 1) == pictures.source(gpu, 0), "a place without a picture shows the first");
    gpu.refuseImage = 2;
    bool failed = false;
    try {
        pictures.create(gpu, SHAPES);
    } catch (const std::runtime_error&) {
        failed = true;
    }
    check(failed && gpu.alive() == 1 && pictures.source(gpu, 1) == pictures.source(gpu, 0), "a failure changes nothing");
}

void atOnce() {
    Queue gpu;
    passes::Pictures<Queue> pictures;
    pictures.create(gpu, SHAPES);
    const Texels pixels{0, 1, 2, 3, 4, 5};
    pictures.paint(gpu, 1, {4, 1, 2, 2}, pixels, 4);
    check(gpu.sent.size() == 1 && gpu.sent[0].image == pictures.source(gpu, 1) && gpu.sent[0].where == rhi::Area{4, 1, 2, 2} &&
              gpu.sent[0].step == 4 && gpu.sent[0].bytes == pixels, "the pixels of the game go out as they are");
    pictures.paint(gpu, 0, {0, 0, 1, 1}, Texels(4), 1);
    check(gpu.sent.size() == 2 && gpu.sent[1].step == 4, "a texel of four bytes");
}
} // namespace

int main() try {
    contents();
    together();
    lostFrames();
    places();
    atOnce();
    std::puts("Painted pictures passed");
} catch (const std::exception& e) {
    std::fprintf(stderr, "%s\n", e.what());
    return 1;
}
