// SPDX-License-Identifier: MIT
#pragma once

#include "../rhi/effects.hpp"
#include "visibility.hpp"
#include <algorithm>
#include <array>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace engine::gpu::passes::visibility {

// The samples of the depth image are part of the binding.
template<bool four>
inline constexpr std::array<rhi::Slot, 3> coverSlots{{
    {.number = 0, .access = rhi::BindingAccess::uniform, .block = true},
    {.number = 1, .access = rhi::BindingAccess::storageWrite},
    {.number = 2, .access = rhi::BindingAccess::sample, .texel = rhi::Texel::exact, .multisampled = four},
}};
inline constexpr std::array<rhi::Slot, 3> reduceSlots{{
    {.number = 0, .access = rhi::BindingAccess::uniform, .block = true},
    {.number = 1, .access = rhi::BindingAccess::storageReadWrite},
    {.number = 3, .access = rhi::BindingAccess::uniform, .place = 1}, // The level that it reads.
}};

// The programs: the first level from depth with one sample or with four, and the levels after it.
inline constexpr std::array<const char*, 2> coverPrograms{"depth-pyramid", "depth-pyramid4"};
inline constexpr const char* reduceProgram = "depth-pyramid-reduce";

// The farthest depth of every square of a picture, one pyramid for each view, for what tests against it: clusters and hidden
// objects. Without memory for it a view draws everything. See ../depth-pyramid.hpp and shaders/depth-pyramid.slang.
template<rhi::EffectDevice Gpu>
class DepthPyramid {
  public:
    // Enough for reserve(), ahead of the programs.
    void open(unsigned views) { eyes.resize(views); }
    // The programs for depth with this many samples. With `later` a browser compiles them in the background. Asking again makes
    // only what is missing.
    void add(Gpu& gpu, unsigned views, unsigned samples, bool later) {
        open(views);
        const auto program = [&](const char* file, std::span<const rhi::Slot> slots, unsigned bytes) {
            return gpu.kernel({.file = file, .entry = "depthPyramid", .label = "Depth pyramid", .slots = slots, .constantBytes = bytes, .later = later});
        };
        if (!reduce)
            reduce = program(reduceProgram, reduceSlots, sizeof(glm::uvec4));
        if (!ready()) {
            covers.create(gpu, views, 1, coverSlots<true>, 0);
            levels.create(gpu, views, pyramid::MIPS - 1, reduceSlots, sizeof(glm::uvec4));
        }
        if (auto& first = cover[samples > 1]; !first)
            first = samples > 1 ? program(coverPrograms[1], coverSlots<true>, 0) : program(coverPrograms[0], coverSlots<false>, 0);
    }
    [[nodiscard]] bool ready() const { return levels.ready(); } // The last that all kinds of depth share.
    // Whether a view with this many samples has its programs, and why it never will.
    [[nodiscard]] rhi::Compiled state(const Gpu& gpu, unsigned samples) const {
        const auto& first = cover[samples > 1];
        return first && reduce ? std::max(gpu.state(*reduce), gpu.state(*first)) : rhi::Compiled::coming;
    }
    [[nodiscard]] std::string fault(const Gpu& gpu, unsigned samples) const {
        const auto& first = cover[samples > 1];
        if (first && gpu.state(*first) == rhi::Compiled::refused)
            return gpu.fault(*first);
        return reduce ? gpu.fault(*reduce) : std::string();
    }
    // Forgets the programs that were refused, so that add() tries again. No table holds anything for one that never ran.
    void retryPrograms(const Gpu& gpu) {
        for (auto* const each : {&reduce, &cover[0], &cover[1]})
            if (*each && gpu.state(**each) == rhi::Compiled::refused)
                each->reset();
    }

    // Before a frame of a view: whether there is memory for a picture of this size. A window that somebody drags asks for
    // half as much again, so that its next sizes need no other buffer. A smaller one keeps what it has.
    [[nodiscard]] rhi::Fit reserve(Gpu& gpu, unsigned view, glm::uvec2 pixels) {
        auto& eye = eyes.at(view);
        if (eye.pixels == pixels)
            return rhi::Fit::yes;
        const std::uint64_t bytes = 4ull * pyramid::Pyramid(pixels).texels, had = eye.texels.bytes();
        const auto fit = rhi::fits(gpu, "Depth bounds", {{eye.texels, bytes, had ? bytes / 8 * 12 : 0}});
        if (eye.texels.bytes() != had) // What it held is gone, and the tables would hold on to the old one.
            eye.pixels = {}, covers.release(view), levels.release(view);
        return fit;
    }
    // Something changed that may leave more memory.
    void retry() {
        for (auto& eye : eyes)
            eye.texels.retry();
    }
    // Whether a view has one, maybe of an older size. Without that nothing can test against it.
    [[nodiscard]] bool has(unsigned view) const { return bool(eyes.at(view).texels); }
    [[nodiscard]] bool any() const { return std::ranges::any_of(eyes, [](const auto& eye) { return bool(eye.texels); }); }
    [[nodiscard]] std::uint64_t bytes() const {
        std::uint64_t all = 0;
        for (const auto& eye : eyes)
            all += eye.texels.bytes();
        return all;
    }
    [[nodiscard]] const typename Gpu::Buffer& texels(unsigned view) const { return eyes.at(view).texels.buffer(); }

    // Once for each frame of a view that has one, before anything reads it. `vp` is the camera of this frame. Where reserve()
    // had no yes, `room` is false. Nothing is hidden then, and record() must not run.
    [[nodiscard]] pyramid::Seen begin(Gpu& gpu, unsigned view, glm::uvec2 pixels, bool reversed, const glm::mat4& vp, bool cut, bool room = true) {
        auto& eye = eyes.at(view);
        if (eye.pixels != pixels) {
            if (room) {
                const pyramid::Pyramid shape(pixels);
                if (!eye.block)
                    eye.block = gpu.block({sizeof(pyramid::Constants), "Depth pyramid"});
                eye.shape = shape;
                eye.pixels = pixels;
            }
            cut = true;
        }
        const float side = reversed ? 1.f : 0.f;
        cut |= eye.constants.screen.z != side;
        eye.constants = {{glm::vec2(eye.pixels), side, 0}, eye.shape.mips};
        eye.opened = false;
        return {eye.shape.mips, std::exchange(eye.before, vp), cut, std::exchange(eye.covered, false) && !cut};
    }
    // Before something reads the depth of the last frame.
    void keep(typename Gpu::Recorder& recorder, unsigned view) {
        auto& eye = eyes.at(view);
        order(recorder, eye, rhi::State::read, rhi::State::read);
        eye.opened = true;
    }
    // Look at the depth that this view has now.
    void record(Gpu& gpu, typename Gpu::Recorder& recorder, unsigned view, unsigned samples, const typename Gpu::Lent& depth) {
        auto& eye = eyes.at(view);
        const auto constants = gpu.write(*eye.block, std::as_bytes(std::span(&eye.constants, 1)), false);
        const auto pyramid = gpu.source(eye.texels.buffer());
        const std::array loans{&depth};
        recorder.borrow(loans);
        recorder.begin("Depth pyramid");
        order(recorder, eye, eye.opened ? rhi::State::read : rhi::State::none, rhi::State::write);
        Depth(samples).record(eye.shape, eye.texels.bytes(), [&](const auto& level, bool four) {
            const auto& program = *cover[four];
            const auto table = covers.bind(gpu, view, 0, program, {}, std::array{constants, pyramid, depth.source});
            recorder.dispatch(program, covers.tables, table, {level.x, level.y});
        }, [&](const auto& level) {
            const glm::uvec4 from(level.index - 1, 0, 0, 0);
            const auto table = levels.bind(gpu, view, level.index - 1, *reduce, std::as_bytes(std::span(&from, 1)), std::array{constants, pyramid});
            order(recorder, eye, rhi::State::write, rhi::State::write);
            recorder.dispatch(*reduce, levels.tables, table, {level.x, level.y});
        });
        order(recorder, eye, rhi::State::write, rhi::State::read);
        recorder.end();
        recorder.give(loans);
        eye.covered = true;
    }
    // Let go of the depth image that a view bound. Submitted work must not read it. The pyramid stays for the next size.
    void release(unsigned view) { covers.release(view); }

  private:
    struct Eye {
        rhi::Asked<Gpu> texels;
        std::optional<typename Gpu::Block> block;
        pyramid::Constants constants{};
        pyramid::Pyramid shape;
        glm::uvec2 pixels{0};
        glm::mat4 before{1};
        bool covered = false; // The last frame looked at its depth.
        bool opened = false;  // This frame reads what the last one left.
    };
    static void order(typename Gpu::Recorder& recorder, const Eye& eye, rhi::State from, rhi::State to) {
        recorder.order(std::array{rhi::Change<Gpu>{.buffer = &eye.texels.buffer(), .from = from, .to = to}});
    }
    std::optional<typename Gpu::Kernel> reduce;
    std::array<std::optional<typename Gpu::Kernel>, 2> cover; // One sample, then four.
    rhi::LiveTables<Gpu> covers, levels;
    std::vector<Eye> eyes;
};

} // namespace engine::gpu::passes::visibility
