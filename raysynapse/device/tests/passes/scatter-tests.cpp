// SPDX-License-Identifier: MIT
#include "../../passes/scatter.hpp"
#include "recorded.hpp"
#include <iostream>

namespace {
using namespace raysynapse::gpu;
namespace sc = passes::scatter;
using sc::Kernel, sc::Texture;
using test::Recorded;
using Pass = sc::ScatterPass<Recorded>;

void require(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}
template<class Error, class Test>
void reject(std::string_view reason, Test test) {
    try {
        test();
    } catch (const Error& issue) {
        if (issue.what() == reason)
            return;
        throw;
    }
    throw std::runtime_error("Accepted: " + std::string(reason));
}

const std::array skin{glm::vec3(.075f, .018f, .005f)};
const glm::mat4 lens(1.2f);

struct Frame {
    Recorded& gpu;
    Pass& blur;
    unsigned samples;
    Recorded::Recorder recorder{gpu};

    // What the scene does first.
    void surfaces(unsigned slot, glm::uvec2 area) {
        recorder.scene(blur.lit(slot), {area.x, area.y});
        recorder.scene(blur.pigment(slot), {area.x, area.y});
    }
    void record(unsigned slot, glm::uvec2 area, Recorded::Source motion = {-2}) {
        motion.texel = rhi::Texel::exact, motion.samples = samples;
        blur.record(gpu, recorder, slot, skin, lens, area, {motion},
                    {.id = -1, .format = rhi::Format::rgba16f, .samples = samples});
    }
    void end() {
        recorder.done();
        gpu.next();
    }
};

void chain() {
    for (unsigned samples : {1u, 4u})
        for (auto size : {glm::uvec2(1), glm::uvec2(3, 1), glm::uvec2(7, 9), glm::uvec2(65, 33), glm::uvec2(257, 129)}) {
            Recorded gpu;
            Pass blur;
            blur.create(gpu, 1, samples);
            require(!blur.bytes(0) && !blur.fits(0, size.x, size.y), "A view without such a surface holds images");
            blur.reserve(gpu, 0, size);
            require(blur.bytes(0) == detail::scatterBytes(size.x, size.y, samples),
                    "The images take other memory than their budget");
            const auto levels = detail::scatterLevels(size);
            for (auto area : {size, glm::uvec2(1), size / 2u + glm::uvec2(1)}) {
                Frame frame{gpu, blur, samples};
                frame.surfaces(0, area);
                frame.record(0, area);
                const auto& work = frame.recorder.work;
                require(work.size() == sc::stepCount(levels), "Missing a smaller copy or the last step");
                const int lit = blur.lit(0).id, pigment = blur.pigment(0).id;
                const int light = work.front().writes[0], blurred = work[levels].writes[0];
                require(light != blurred && light != lit && blurred != lit, "Two steps share an image");
                const std::string suffix = samples > 1 ? "4-ps" : "-ps";
                for (unsigned n = 0; n < work.size(); ++n) {
                    const auto& done = work[n];
                    const bool last = n == 2 * levels;
                    const auto level = last ? 0 : n % levels;
                    const auto divisor = 1u << level;
                    require(done.area.width == (area.x + divisor - 1) / divisor && done.level == level &&
                                done.area.height == (area.y + divisor - 1) / divisor, "A step covers another part of its image");
                    // A program leaves out what does not scatter, and the next one looks a texel past the view.
                    require(done.cleared != last, "Zeros surround each image and never the picture");
                    const auto own = n < levels ? light : blurred;
                    const auto frameOf = [&] {
                        const auto held = done.block<detail::ScatterFrame>();
                        require(held.area.x == float(area.x) && glm::vec3(held.distance[0]) == skin[0],
                                "A step reads other constants");
                        return done.reads[0];
                    };
                    const auto is = [&](const std::string& kernel, const std::vector<int>& reads, int writes) {
                        return done.kernel == kernel && done.reads == reads && done.writes == std::vector{writes};
                    };
                    if (last)
                        require(is("scatter-along" + suffix, {frameOf(), lit, pigment, light, blurred}, -1),
                                "The last step adds both axes to the picture");
                    else if (level)
                        require(is("scatter-halve-ps", {frameOf(), own}, own) && done.from == level - 1,
                                "A copy does not read the one before it");
                    else if (n)
                        require(is("scatter-across" + suffix, {frameOf(), lit, pigment, light}, blurred),
                                "The first axis reads the gathered light");
                    else
                        require(is("scatter-gather" + suffix, {lit, -2}, light), "The light comes with its distance");
                }
                frame.end();
            }
            require(!gpu.waits, "Another area of the same view waits");
        }
}

void views() {
    Recorded gpu;
    Pass blur;
    blur.create(gpu, 3, 4);
    blur.reserve(gpu, 0, {64, 40});
    blur.reserve(gpu, 2, {32, 32});
    const auto draw = [&](unsigned slot, glm::uvec2 area, int motion) {
        Frame frame{gpu, blur, 4};
        frame.surfaces(slot, area);
        frame.record(slot, area, {motion});
        frame.end();
    };
    // Each frame in flight binds its tables once, and again when the camera has another motion image.
    for (unsigned n = 0; n < Recorded::flights; ++n)
        draw(0, {64, 40}, -2);
    const auto steady = gpu.fills;
    for (unsigned n = 0; n < 2 * Recorded::flights; ++n)
        draw(0, {64, 40}, -2), blur.reserve(gpu, 0, {64, 40});
    require(gpu.fills == steady && !gpu.waits, "A steady view binds again or waits");
    for (unsigned n = 0; n < 2 * Recorded::flights; ++n)
        draw(0, {64, 40}, -3);
    require(gpu.fills == steady + int(Recorded::flights),
            "Another motion image binds the first step again, and no other one");

    blur.reserve(gpu, 0, {80, 40});
    require(gpu.waits == 1 && blur.fits(0, 80, 40) && blur.fits(2, 32, 32),
            "Another size waits, and leaves the other views alone");
    draw(0, {80, 40}, -3);
    draw(2, {30, 20}, -4);
    // The window gets other samples, and no surface scatters any more.
    const auto lent = [&](Recorded::Source motion) {
        motion.id = -5;
        Frame frame{gpu, blur, 4};
        frame.surfaces(0, {80, 40});
        frame.record(0, {80, 40}, motion);
        frame.recorder.done();
    };
    require(!test::comesBack(gpu, lent, [] {}), "The test does not see who holds on to the motion");
    require(test::comesBack(gpu, lent, [&] { blur.unbind(0), blur.unbind(1); }), "The skin light keeps the motion of a window that is gone");
    gpu.idle();
    blur.release(0);
    require(!blur.bytes(0) && blur.bytes(2), "A view gave up the images of another one");
}

void refusals() {
    Recorded gpu;
    Pass blur;
    blur.create(gpu, 2, 4);
    blur.reserve(gpu, 0, {64, 40});
    Frame frame{gpu, blur, 4};
    const auto refuse = [&](unsigned slot, glm::uvec2 area) {
        reject<std::invalid_argument>("The skin light was not prepared for this picture", [&] { frame.record(slot, area); });
    };
    refuse(1, {8, 8});
    refuse(0, {65, 40});
    refuse(0, {64, 0});
    require(frame.recorder.work.empty(), "A refused blur recorded a part of its steps");
    frame.surfaces(0, {64, 40});
    frame.record(0, {64, 40});
    frame.end();

    // The stand-in sees a scene that did not draw, and a target of another camera.
    Recorded bare;
    Pass early;
    early.create(bare, 1, 4);
    early.reserve(bare, 0, {64, 40});
    Frame first{bare, early, 4};
    reject<std::logic_error>("A dispatch reads what nothing wrote", [&] { first.record(0, {64, 40}); });
    Recorded other;
    Pass wrong;
    wrong.create(other, 1, 1);
    wrong.reserve(other, 0, {64, 40});
    Frame second{other, wrong, 1};
    second.surfaces(0, {64, 40});
    reject<std::logic_error>("A program draws into another number of samples", [&] {
        wrong.record(other, second.recorder, 0, skin, lens, {64, 40}, {{.id = -2, .texel = rhi::Texel::exact}},
                     {.id = -1, .format = rhi::Format::rgba16f, .samples = 4});
    });
}
} // namespace

int main() try {
    chain();
    views();
    refusals();
    std::cout << "Skin light steps, images, bindings and refusals passed\n";
} catch (const std::exception& issue) {
    std::cerr << issue.what() << '\n';
    return 1;
}
