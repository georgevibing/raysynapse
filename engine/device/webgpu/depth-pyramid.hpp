#pragma once
// The farthest depth of every square of a picture on WebGPU, one for each view. What it is for:
// ../depth-pyramid.hpp. Program: ../shaders/depth-pyramid.slang. Mirrors d3d12/depth-pyramid.hpp.

#include "compute.hpp"
#include "scene-pass.hpp"
#include "../depth-pyramid.hpp"
#include "../hud.hpp"
#include "timing.hpp"
#include <array>
#include <utility>
#include <vector>

namespace engine::webgpu {

class DepthPyramid {
  public:
    static constexpr unsigned SLOTS = 1 + unsigned(gpu::maxTargets); // Window, then each render target.
    // `one` and `four`: the samples of the depth it will see.
    void create(const wgpu::Device& device, const ComputePrograms::Load& load, bool one, bool four, bool later) {
        using namespace wgpu;
        gpu = device;
        programs.begin(device, later);
        const auto compute = ShaderStage::Compute;
        const BindGroupLayoutEntry written{.binding = 1, .visibility = compute, .buffer = {.type = BufferBindingType::Storage}};
        auto level = uniform(3, compute);
        level.buffer.hasDynamicOffset = true;
        level.buffer.minBindingSize = 16;
        const char* const label = "Depth pyramid";
        const char* const entry = "depthPyramid";
        covers = programs.kind({uniform(0, compute), written, level});
        programs.add(reduce, label, load("depth-pyramid-reduce"), covers, entry);
        for (const bool several : {false, true})
            if (several ? four : one) {
                first[several].kind = programs.kind(
                    {uniform(0, compute), written,
                     {.binding = 2, .visibility = compute, .texture = {.sampleType = TextureSampleType::UnfilterableFloat, .multisampled = several}}});
                programs.add(first[several].program, label, load(several ? "depth-pyramid4" : "depth-pyramid"), first[several].kind, entry);
            }
        const BufferDescriptor each{.label = "Depth bounds", .usage = BufferUsage::Uniform | BufferUsage::CopyDst, .size = 256 * gpu::pyramid::MIPS};
        levels = gpu.CreateBuffer(&each);
        std::vector<unsigned> numbers(64 * gpu::pyramid::MIPS);
        for (unsigned i = 0; i < gpu::pyramid::MIPS; ++i)
            numbers[64 * i] = i;
        gpu.GetQueue().WriteBuffer(levels, 0, numbers.data(), numbers.size() * 4);
        eyes.resize(SLOTS);
    }
    [[nodiscard]] bool ready() const { return !eyes.empty(); }
    [[nodiscard]] bool arrived() { return programs.arrived(); }
    [[nodiscard]] std::uint64_t bytes() const {
        std::uint64_t all = 0;
        for (const auto& eye : eyes)
            all += eye.texels ? eye.texels.GetSize() : 0;
        return all;
    }
    // Once for each frame of a view, before anything reads it. `vp` is the camera of this frame.
    gpu::pyramid::Seen begin(const wgpu::Queue& queue, unsigned slot, glm::uvec2 pixels, bool reversed, const glm::mat4& vp, bool cut) {
        using wgpu::BufferUsage;
        auto& eye = eyes.at(slot);
        if (eye.pixels != pixels) {
            eye.shape = gpu::pyramid::Pyramid(pixels);
            const wgpu::BufferDescriptor desc{.label = "Depth bounds", .usage = BufferUsage::Storage, .size = 4ull * eye.shape.texels};
            eye.texels = gpu.CreateBuffer(&desc); // The queue keeps the old one until its last frame has run.
            const gpu::pyramid::Constants constants{{glm::vec2(pixels), reversed ? 1.f : 0.f, 0}, eye.shape.mips};
            const wgpu::BufferDescriptor sizes{.label = "Depth bounds", .usage = BufferUsage::Uniform | BufferUsage::CopyDst, .size = sizeof(constants)};
            eye.constants = gpu.CreateBuffer(&sizes);
            queue.WriteBuffer(eye.constants, 0, &constants, sizeof(constants));
            eye.cover = eye.look = nullptr;
            eye.pixels = pixels;
            cut = true;
        }
        return {eye.shape.mips, std::exchange(eye.before, vp), !cut};
    }
    // Look at the depth that this view has now.
    void cover(const wgpu::CommandEncoder& encoder, unsigned slot, const wgpu::TextureView& depth, unsigned samples) {
        auto& eye = eyes.at(slot);
        const auto& look = first[samples > 1];
        if (!eye.look || eye.depth.Get() != depth.Get()) {
            eye.depth = depth;
            eye.look = programs.group(look.kind, {bind(0, eye.constants), bind(1, eye.texels), bind(2, depth)});
        }
        if (!eye.cover) {
            auto level = bind(3, levels);
            level.size = 16;
            eye.cover = programs.group(covers, {bind(0, eye.constants), bind(1, eye.texels), level});
        }
        const wgpu::ComputePassDescriptor label{.label = "Depth pyramid"};
        auto pass = beginPass(encoder, label);
        const auto fill = [&](unsigned level) {
            pass.DispatchWorkgroups((eye.shape.mips[level].y + 7) / 8, (eye.shape.mips[level].z + 7) / 8);
        };
        pass.SetPipeline(look.program);
        pass.SetBindGroup(0, eye.look);
        fill(0);
        pass.SetPipeline(reduce);
        for (std::uint32_t level = 0; level + 1 < eye.shape.levels; ++level) {
            const std::uint32_t at = 256 * level;
            pass.SetBindGroup(0, eye.cover, 1, &at);
            fill(level + 1);
        }
        pass.End();
    }
    [[nodiscard]] const wgpu::Buffer& texels(unsigned slot) const { return eyes.at(slot).texels; }

  private:
    struct Look {
        ComputeKind kind;
        wgpu::ComputePipeline program;
    };
    struct Eye {
        wgpu::Buffer texels, constants;
        gpu::pyramid::Pyramid shape;
        glm::uvec2 pixels{0};
        glm::mat4 before{1};
        wgpu::BindGroup look, cover;
        wgpu::TextureView depth;
    };
    wgpu::Device gpu;
    ComputePrograms programs;
    ComputeKind covers;
    wgpu::ComputePipeline reduce;
    std::array<Look, 2> first; // One sample, then four.
    wgpu::Buffer levels;
    std::vector<Eye> eyes;
};

} // namespace engine::webgpu
