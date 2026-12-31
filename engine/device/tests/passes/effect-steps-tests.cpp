// SPDX-License-Identifier: MIT
#include "../../passes/effect-steps.hpp"
#include "../../passes/light-buffer.hpp"
#include "recorded.hpp"
#include <algorithm>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <vector>

namespace {
using namespace engine::gpu;
using test::Recorded;
using Image = passes::scene::Image;
namespace steps = passes::scene;

void require(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}
Recorded::Source source(Image image) { return {.id = -1 - int(image)}; }
bool is(const Recorded::Source& from, Image image) { return from == source(image); }

// Each image is a source with a number of its own. A test takes away those that a frame does not have.
struct TestView {
    using Gpu = Recorded;
    Recorded device;
    std::vector<Image> absent;
    unsigned recorders = 0; // One for each effect.
    Recorded::Source constants{.id = -100};
    // An open sky has a real buffer, so that a step can take a part of it.
    Recorded::Buffer shares = device.buffer({.bytes = 96, .label = "Test"});

    [[nodiscard]] Recorded& gpu() { return device; }
    [[nodiscard]] Recorded::Recorder recorder() { return ++recorders, Recorded::Recorder(device); }
    [[nodiscard]] Recorded::Lent lent(Image image, bool written = false) const {
        if (std::ranges::contains(absent, image))
            return {};
        return {image == Image::sky ? device.source(shares) : source(image), written};
    }
    [[nodiscard]] const Recorded::Source& frame() const { return constants; }
    [[nodiscard]] unsigned slot() const { return 2; }
    [[nodiscard]] unsigned samples() const { return 4; }
    [[nodiscard]] passes::mixed::Inputs inputs() const { return {}; }
    [[nodiscard]] passes::mixed::Binding binding() const { return {}; }
};
static_assert(passes::scene::RunsEffects<TestView>);

void lights() {
    struct Lights {
        using Extras = passes::lighting::LightBuffer<Recorded>::Extras;
        int sky = 0;
        bool clouds = false;
        std::uint64_t pages = 0;
        void record(Recorded&, Recorded::Recorder&, int packet, std::uint64_t room, const Extras& with) {
            require(packet == 7 && room == 640 && with.skyScale == .5f, "The lights of another view");
            sky = with.sky ? with.sky->id : 0, clouds = with.clouds, pages = with.pages.length();
        }
    };
    const std::array words{std::byte(1), std::byte(2), std::byte(3), std::byte(4)};
    const auto record = [&](std::vector<Image> absent, bool sky, bool clouds) {
        TestView view;
        view.absent = std::move(absent);
        Lights buffer;
        steps::lights(view, buffer, 7, 640, .5f, {.at = 64, .bytes = words});
        require(view.recorders == 1 && buffer.pages == 4, "The table of the pages is not there");
        require(buffer.sky == (sky ? view.shares.id : 0) && buffer.clouds == clouds, "The lights count on something that this frame does not have");
    };
    record({}, true, true);
    record({Image::sky, Image::clouds}, false, false);
    record({Image::clouds}, true, false);
    record({Image::clearSky}, true, false); // The programs do not know clouds.
}
} // namespace

int main() try {
    lights();
    std::cout << "Effect step tests passed\n";
    return 0;
} catch (const std::exception& issue) {
    std::cerr << issue.what() << '\n';
    return 1;
}
