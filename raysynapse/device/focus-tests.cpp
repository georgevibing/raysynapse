// CPU checks of the layered focus blur: the sizes of its images and the radius of a blur.
#include "focus.hpp"
#include <raysynapse/render/camera-rig.hpp>
#include <cmath>
#include <cstdio>
#include <string>

namespace {
int failures = 0;
void expect(bool ok, const std::string& what) {
    if (!ok) {
        std::fprintf(stderr, "focus: %s\n", what.c_str());
        ++failures;
    }
}
bool near(float a, float b, float most = 1e-4f) { return std::abs(a - b) <= most; }
} // namespace

int main() {
    using namespace raysynapse;
    using namespace raysynapse::gpu;

    // Every pixel of an image with odd size belongs to a texel of each level and to a tile.
    for (const glm::uvec2 view : {glm::uvec2(1, 1), glm::uvec2(16, 16), glm::uvec2(961, 541), glm::uvec2(1920, 1080), glm::uvec2(8192, 16)}) {
        const auto s = detail::focusSizes(view.x, view.y);
        expect(s.layer * 2u == view + view % 2u, "A layer covers the whole picture");
        for (unsigned i = 1; i < detail::focusLevels; ++i)
            expect(s.levels[i] * 2u == s.levels[i - 1] + s.levels[i - 1] % 2u, "A level covers the whole level before it");
        const auto all = s.tiles * detail::focusTile;
        expect(all.x >= s.layer.x && all.y >= s.layer.y && all.x < s.layer.x + detail::focusTile && all.y < s.layer.y + detail::focusTile,
               "The tiles cover the layer once");
    }
    const double each = double(detail::focusBytes(1920, 1080)) / (1920 * 1080);
    expect(each > 8 && each < 9, "The images take about 9 bytes a pixel, not " + std::to_string(each));

    // The radius of docs/game-optics.md, below zero in front of the sharp distance.
    const auto frame = detail::focusFrame(1920, 1080, 4, 20, 50);
    expect(near(detail::focusRadius(frame, 4), 0), "The sharp distance is sharp");
    expect(near(detail::focusRadius(frame, 8), 10), "Twice as far blurs by half of the endless radius");
    expect(near(detail::focusRadius(frame, 2), -20), "Half as far blurs by the endless radius, in front");
    expect(near(detail::focusRadius(frame, 0), 20), "The sky blurs by the endless radius");
    expect(near(detail::focusRadius(frame, .1f), -50), "The limit holds close to the camera");
    expect(near(frame.lens.w, 4), "50 pixels reach over two tiles of 32, and two more");
    expect(near(detail::focusFrame(64, 64, 1, 0, 128).lens.w, 2), "Without a blur nothing reaches further than the filtering");
    expect(detail::focusFrame(64, 64, 1, 128, 128).lens.w <= 10, "The widest blur stays inside the search of the shader");

    // The lens of the game camera gives the same radius here.
    auto camera = camera::look({0, 0, 3}, {0, 0, 0}, {.focal = 50, .stop = 2});
    const auto blur = camera.blur(1080, 16.f / 9, 1.f / 60);
    const auto lens = detail::focusFrame(1920, 1080, blur.focusDistance, blur.defocus, blur.maxBlurPixels);
    expect(near(lens.lens.x, 3) && near(detail::focusRadius(lens, 0), blur.defocus) && blur.defocus > 9 && blur.defocus < 10,
           "50 mm at f/2, sharp at 3 m, blurs the sky by 9.5 pixels at 1080 lines");
    if (failures)
        return 1;
    std::puts("focus: sizes, memory, radius, limit and lens passed");
    return 0;
}
