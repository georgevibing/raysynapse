// SPDX-License-Identifier: MIT
#pragma once

#include "../passes/scene-programs.hpp"
#include "scene-pass.hpp"
#include <optional>

// WebGPU programs for the list in passes/scene-programs.hpp.
namespace raysynapse::webgpu {
namespace programs = gpu::passes::programs;

// The programs of one surface look.
struct LookPrograms {
    Sides whole;                   // Empty where only reduced versions draw.
    std::optional<Versions> brief; // Versions without the parts a frame does not use.
};
using ScenePrograms = programs::Table<LookPrograms>;

// Fixed-function state of an entry, and the entry points of its shader files.
inline void describe(Program& program, const programs::Program& entry) {
    using enum gpu::rhi::Look;
    using programs::Blend;
    using programs::Channels;
    const auto& of = entry.state;
    const auto look = entry.look;
    const bool paged = look == page || look == solidPage || look == marks;
    program.vs = look == sun ? "vsLight" : paged ? "vsPage" : "vsScene";
    program.ps = look == sun ? "psLight" : paged ? "psPage" : look == depth || look == cutDepth ? "psDepth" : "psScene";
    program.depth = {.test = of.test == programs::Test::always ? wgpu::CompareFunction::Always
                             : of.reversed                     ? wgpu::CompareFunction::GreaterEqual
                                                               : wgpu::CompareFunction::LessEqual,
                     .writes = of.writesDepth,
                     .marks = of.marks};
    if (of.test == programs::Test::same)
        throw std::logic_error("A browser draws after a depth with the test that wrote it");
    static constexpr std::array formats{HDR, wgpu::TextureFormat::RGBA8Unorm, wgpu::TextureFormat::RG8Unorm};
    program.targets.clear();
    for (const auto& target : std::span(of.colours).first(of.targets)) {
        auto& made = program.targets.emplace_back(Program::Target{.format = formats.at(std::size_t(target.colour))});
        switch (target.blend) {
        case Blend::off: break;
        case Blend::over: made.mix = mixes::over; break;
        case Blend::bands: made.mix = mixes::bands; break;
        case Blend::forget: made.mix = mixes::forget; break;
        case Blend::count: made.mix = mixes::count; break;
        case Blend::most: made.mix = mixes::most; break;
        }
        made.writes = target.writes == Channels::none ? wgpu::ColorWriteMask::None
                      : target.writes == Channels::red ? wgpu::ColorWriteMask::Red
                                                       : wgpu::ColorWriteMask::All;
    }
    program.samples = of.samples, program.mask = of.mask;
    program.numbers = of.numbers, program.baked = of.baked, program.widths = of.widths;
    program.over = programs::Names::blends(look);
    program.emits = of.emits;
}
} // namespace raysynapse::webgpu
