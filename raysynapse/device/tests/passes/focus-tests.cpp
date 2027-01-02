// SPDX-License-Identifier: MIT
#include "../../passes/focus.hpp"
#include "recorded.hpp"
#include <iostream>
#include <string_view>

namespace {
using namespace raysynapse::gpu;
namespace fx = passes::focus;
using test::Recorded;
using T = fx::Texture;
using K = fx::Kernel;

void require(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}

void recipe() {
    static_assert(fx::select(false, false) == FocusTechnique::none);
    static_assert(fx::select(false, true) == FocusTechnique::none);
    static_assert(fx::select(true, false) == FocusTechnique::compact);
    static_assert(fx::select(true, true) == FocusTechnique::layered);
    static_assert(fx::steps.size() == 8);
    using enum T;
    // The numbers are those of shaders/focus.slang. A frame has 0, reads start at 1, writes at 6, and a sampler has 8.
    auto check = [](unsigned i, K kernel, unsigned occurrence, std::string_view stem, std::string_view entry,
                    std::initializer_list<T> reads, std::initializer_list<T> writes,
                    std::initializer_list<unsigned> numbers) {
        const auto& step = fx::steps[i];
        require(step.index == i && step.kernel == kernel && step.occurrence == occurrence, "Pass identity");
        require(step.program().stem == stem && step.program().entry == entry, "Shader selection");
        require(std::ranges::equal(step.reads, reads) && std::ranges::equal(step.writes, writes), "Shader slots");
        require(step.usesFeedback() == (i == 0 || i == 7), "History routing");
        const std::span<const rhi::Slot> slots = fx::slots[i];
        require(std::ranges::equal(slots, numbers, {}, &rhi::Slot::number), "Shader bindings");
        for (const auto& slot : slots) {
            const auto first = slot.access == rhi::BindingAccess::sample  ? 1u
                               : slot.access == rhi::BindingAccess::store ? 6u
                                                                          : slot.number;
            require(slot.place == slot.number - first, "Shader registers");
        }
    };
    check(0, K::half, 0, "focus-half", "focusHalf", {picture, feedback}, {level0, shares}, {0, 1, 2, 6, 7});
    check(1, K::level, 0, "focus-level", "focusLevel", {level0}, {level1}, {1, 6});
    check(2, K::level, 1, "focus-level", "focusLevel", {level1}, {level2}, {1, 6});
    check(3, K::level, 2, "focus-level", "focusLevel", {level2}, {level3}, {1, 6});
    check(4, K::tiles, 0, "focus-tiles", "focusTiles", {level0}, {ranges}, {0, 1, 6});
    check(5, K::spread, 0, "focus-spread", "focusSpread", {ranges}, {reach}, {0, 1, 6});
    check(6, K::gather, 0, "focus-gather", "focusGather", {level0, level1, level2, level3, reach}, {behind, front},
          {0, 1, 2, 3, 4, 5, 6, 7, 8});
    check(7, K::composite, 0, "focus-ps", "psFocus", {behind, front, reach, feedback, shares, level0}, {},
          {0, 1, 2, 3, 4, 5, 6, 8});
    for (unsigned i = 0; i < fx::textureCount; ++i)
        require(fx::integer(T(i)) == (T(i) == shares), "Only silhouettes use unsigned integers");
}

// A view whose picture has the number -1 and whose histories have -2 and -3.
struct Blur {
    Recorded gpu;
    fx::FocusPass<Recorded> pass;
    std::optional<Recorded::Recorder> recorder;

    explicit Blur(unsigned views) { pass.create(gpu, views); }
    const auto& draw(glm::uvec2 size, unsigned turn = 0, float defocus = 8, int history = 0) {
        pass.prepare(gpu, 0, size);
        recorder.emplace(gpu);
        const Recorded::Lent picture{{-1}}, feedback{{history ? history : -2 - int(turn)}};
        pass.record(gpu, *recorder, 0, turn, detail::focusFrame(size.x, size.y, 3, defocus, 64), picture, feedback,
                    {-1, rhi::Format::rgba16f});
        recorder->done();
        gpu.next();
        return recorder->work;
    }
};

void effect() {
    using Groups = std::array<glm::uvec2, 7>;
    Blur blur(2);
    auto& gpu = blur.gpu;
    require(blur.pass.ready() && gpu.kernels == 6 && !gpu.alive(), "A closed lens costs memory");
    const auto counts = [&](glm::uvec2 size, const Groups& expected) {
        const auto& work = blur.draw(size);
        require(work.size() == 8 && blur.recorder->labels == std::vector<std::string>{"Focus blur"}, "Missing steps");
        for (unsigned i = 0; i < 8; ++i) {
            const auto& step = fx::steps[i];
            require(work[i].kernel == step.program().stem, "Another order of the steps");
            require(work[i].reads.size() == step.reads.size() + step.framed(), "A step lost an image");
            if (step.framed())
                require(work[i].block<detail::FocusFrame>().size == detail::focusFrame(size.x, size.y, 3, 8, 64).size,
                        "A step lost its constants");
            if (i < 7)
                require(glm::uvec2(work[i].groups.x, work[i].groups.y) == expected[i] && work[i].groups.z == 1,
                        "Group count");
        }
        const auto& last = work.back();
        require(last.writes == std::vector{-1} && last.area.width == size.x && last.area.height == size.y,
                "The blur left its picture");
        require(!std::ranges::contains(last.reads, -1) && std::ranges::contains(last.reads, -2),
                "The last step reads its own picture");
    };
    counts({307, 209}, {{{20, 14}, {10, 7}, {5, 4}, {3, 2}, {2, 1}, {2, 1}, {20, 14}}});
    require(!gpu.waits, "A first use waited");
    counts({1920, 1080}, {{{120, 68}, {60, 34}, {30, 17}, {15, 9}, {8, 5}, {8, 5}, {120, 68}}});
    require(gpu.waits == 1, "Another size replaced images that submitted work reads");
    const auto alive = gpu.alive();
    Groups tiny;
    tiny.fill({1, 1});
    counts({1, 1}, tiny);
    require(gpu.alive() == alive, "Another size kept the old images");
    blur.pass.release(0);
    require(!gpu.alive(), "A released view kept its images");
}

// Two histories take turns, and three frames are in flight.
void histories() {
    Blur blur(1);
    auto& gpu = blur.gpu;
    constexpr glm::uvec2 size{64, 32};
    for (unsigned i = 0; i < 6; ++i)
        blur.draw(size, i % 2);
    const int filled = gpu.fills;
    require(filled == 3 * 6 + 6 * 2, "A step has a table for each frame in flight, and one more for the other history");
    for (unsigned i = 0; i < 12; ++i)
        blur.draw(size, i % 2, float(i)); // The lens opens and closes.
    require(gpu.fills == filled && !gpu.waits, "A steady view binds its images again");
    for (unsigned i = 0; i < 3; ++i)
        blur.draw(size, 0, 8, -9);
    require(gpu.fills == filled + 6 && !gpu.waits, "A new history changes the two steps that read it");
    blur.pass.forget(0);
    const auto& work = blur.draw(size, 0, 8, -9);
    require(gpu.fills == filled + 8 && !gpu.waits && std::ranges::contains(work[0].reads, -9),
            "A view held on to a history that it gave up");
}

void refusal() {
    Blur blur(2);
    auto& gpu = blur.gpu;
    blur.draw({64, 32});
    const auto refused = [&](unsigned slot, unsigned turn, glm::uvec2 size) {
        Recorded::Recorder recorder(gpu);
        try {
            blur.pass.record(gpu, recorder, slot, turn, detail::focusFrame(size.x, size.y, 3, 8, 64), {{-1}}, {{-2}},
                             {-1, rhi::Format::rgba16f});
        } catch (const std::invalid_argument& error) {
            require(error.what() == std::string_view("The focus blur was not prepared for this picture") && recorder.labels.empty(),
                    "A refused blur recorded a part");
            return;
        }
        throw std::runtime_error("A blur without its images was recorded");
    };
    refused(1, 0, {64, 32});
    refused(0, 2, {64, 32});
    refused(0, 0, {64, 33});
}
} // namespace

int main() try {
    recipe();
    effect();
    histories();
    refusal();
    std::cout << "Focus recipe, order, histories and refusals passed\n";
} catch (const std::exception& e) {
    std::cerr << "Focus test failed: " << e.what() << '\n';
    return 1;
}
