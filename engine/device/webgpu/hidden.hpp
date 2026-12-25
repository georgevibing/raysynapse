#pragma once
// Quality::occlusionCulling on WebGPU: the passes that count what shows of each draw. What they test: ../hidden.hpp.
// Program: ../shaders/hidden.slang. Mirrors d3d12/hidden.hpp.

#include "compute.hpp"
#include "scene-pass.hpp"
#include "../hidden.hpp"
#include "../hud.hpp"
#include "timing.hpp"
#include <algorithm>
#include <array>
#include <vector>

namespace engine::webgpu {

class HiddenPass {
  public:
    static constexpr unsigned SLOTS = 1 + unsigned(gpu::maxTargets); // Window, then each render target.
    // Why this device cannot, or null.
    static const char* fit(const wgpu::Limits& limits) {
        if (limits.maxStorageBuffersPerShaderStage < 4 || limits.maxComputeWorkgroupsPerDimension < gpu::hidden::COMMANDS ||
            limits.maxVertexBuffers < 4 || limits.maxVertexAttributes < 9)
            return "This device allows too few resources for a compute shader";
        return nullptr;
    }
    // With `later` the browser compiles in the background. Draw nothing before arrived().
    void create(const wgpu::Device& device, const ComputePrograms::Load& load, bool later) {
        using namespace wgpu;
        gpu = device;
        programs.begin(device, later);
        const auto compute = ShaderStage::Compute;
        const auto written = [&](unsigned id) {
            return BindGroupLayoutEntry{.binding = id, .visibility = compute, .buffer = {.type = BufferBindingType::Storage}};
        };
        const auto frames = uniform(0, compute);
        tests = programs.kind({frames, storage(1, compute), storage(2, compute), written(4)});
        counts = programs.kind({frames, written(3), storage(4, compute)});
        writes = programs.kind({frames, storage(3, compute), storage(5, compute), written(6), written(7)});
        const char* const label = "Occlusion culling";
        programs.add(test, label, load("hidden-test"), tests, "hiddenTest");
        programs.add(start, label, load("hidden-starts"), counts, "hiddenStarts");
        programs.add(draws, label, load("hidden-draws"), writes, "hiddenDraws");
        const auto small = [&](std::uint64_t bytes, BufferUsage type) {
            const BufferDescriptor desc{.label = "Occlusion culling", .usage = type | BufferUsage::CopyDst, .size = bytes};
            return gpu.CreateBuffer(&desc);
        };
        frame = small(sizeof(gpu::hidden::Constants), BufferUsage::Uniform);
        groups = small(12, BufferUsage::Indirect);
        results.create(device);
        eyes.resize(SLOTS);
    }
    [[nodiscard]] bool ready() const { return !eyes.empty(); }
    [[nodiscard]] bool arrived() { return programs.arrived(); }
    [[nodiscard]] std::uint64_t bytes() const {
        std::uint64_t sum = 0;
        for (const auto& buffer : {boxes, commands, bits, starts, expected, objects, args})
            sum += buffer ? buffer.GetSize() : 0;
        return sum;
    }

    // Take what came back since the last frame, also in a frame without a test.
    void collect() {
        for (const auto& reading : results.take()) {
            auto& from = eyes.at(reading.tag.slot);
            const auto end = reading.value.begin() + reading.tag.words;
            from.shown.assign(reading.value.begin(), end);
            std::copy_n(end, gpu::hidden::COUNTS, from.last.begin());
        }
    }
    // Upload the boxes of this frame and what the first round draws, after collect().
    void begin(const wgpu::Queue& queue, unsigned slot, gpu::hidden::Plan& plan, const glm::mat4& vp, glm::uvec2 pixels, bool reversed,
               const gpu::pyramid::Seen& seen, const wgpu::Buffer& pyramid) {
        namespace hidden = gpu::hidden;
        using wgpu::BufferUsage;
        auto& eye = eyes.at(slot);
        plan.expect(eye.shown, guess);
        now = {slot, plan.words()};
        count = unsigned(plan.boxes.size());
        // The queue keeps an old buffer until its last frame has run.
        const auto fit = [&](wgpu::Buffer& at, std::uint64_t bytes, BufferUsage more) {
            if (at && at.GetSize() >= bytes)
                return;
            const wgpu::BufferDescriptor desc{.label = "Occlusion culling", .usage = BufferUsage::Storage | more, .size = (bytes + bytes / 2 + 3) & ~std::uint64_t(3)};
            at = gpu.CreateBuffer(&desc);
            for (auto& each : eyes)
                each.pyramid = nullptr;
            counting = nullptr;
        };
        fit(boxes, plan.boxes.size() * sizeof(hidden::Box), BufferUsage::CopyDst);
        fit(commands, std::uint64_t(plan.calls()) * sizeof(hidden::Command), BufferUsage::CopyDst);
        fit(bits, 4ull * guess.size(), BufferUsage::CopyDst | BufferUsage::CopySrc);
        fit(starts, 8ull * 2 * now.words, BufferUsage::None);
        fit(expected, 4ull * plan.places(), BufferUsage::CopyDst | BufferUsage::Vertex);
        fit(objects, 4ull * plan.places(), BufferUsage::Vertex);
        fit(args, 20ull * plan.calls(), BufferUsage::Indirect);
        if (!counting) {
            counting = programs.group(counts, {bind(0, frame), bind(3, starts), bind(4, bits)});
            writing = programs.group(writes, {bind(0, frame), bind(3, starts), bind(5, commands), bind(6, objects), bind(7, args)});
        }
        if (!eye.pyramid || eye.pyramid.Get() != pyramid.Get()) {
            eye.pyramid = pyramid;
            eye.test = programs.group(tests, {bind(0, frame), bind(1, boxes), bind(2, pyramid), bind(4, bits)});
        }
        const hidden::Constants constants{vp, {glm::vec2(pixels), reversed ? 1.f : 0.f, 0}, {count, now.words, 0, 0}, seen.mips};
        queue.WriteBuffer(frame, 0, &constants, sizeof(constants));
        queue.WriteBuffer(boxes, 0, plan.boxes.data(), plan.boxes.size() * sizeof(hidden::Box));
        queue.WriteBuffer(bits, 0, guess.data(), 4 * guess.size());
    }
    // Between the two rounds, with the pyramid of what the first one drew.
    void look(const wgpu::CommandEncoder& encoder) {
        const wgpu::ComputePassDescriptor label{.label = "Look for hidden objects"};
        auto pass = beginPass(encoder, label);
        const auto run = [&](const wgpu::ComputePipeline& program, const wgpu::BindGroup& group, unsigned threads) {
            pass.SetPipeline(program);
            pass.SetBindGroup(0, group);
            pass.DispatchWorkgroups((threads + 63) / 64);
        };
        run(test, eyes.at(now.slot).test, count);
        run(start, counting, now.words);
        pass.SetPipeline(draws);
        pass.SetBindGroup(0, writing);
        pass.DispatchWorkgroupsIndirect(groups, 0);
        pass.End();
        if (const auto room = results.room())
            encoder.CopyBufferToBuffer(bits, 4ull * gpu::hidden::SHOWS * now.words, room, 0, 4ull * (now.words + gpu::hidden::COUNTS));
    }
    // After the last draw of the frame, before its submission. The queue writes all of it ahead of that.
    void close(const wgpu::Queue& queue, const gpu::hidden::Plan& plan) const {
        const std::array<std::uint32_t, 3> all{std::uint32_t(plan.commands.size()), 1, 1};
        queue.WriteBuffer(groups, 0, all.data(), sizeof(all));
        if (!plan.commands.empty())
            queue.WriteBuffer(commands, 0, plan.commands.data(), plan.commands.size() * sizeof(gpu::hidden::Command));
        if (!plan.list.empty())
            queue.WriteBuffer(expected, 0, plan.list.data(), 4 * plan.list.size());
    }
    void submitted() { results.submitted(now); }
    // For ScenePass::showing.
    [[nodiscard]] const wgpu::Buffer& listed() const { return expected; }
    [[nodiscard]] const wgpu::Buffer& counted() const { return objects; }
    [[nodiscard]] const wgpu::Buffer& arguments() const { return args; }
    // What the last finished frame of a view left out. See hidden::Count.
    using Counts = std::array<unsigned, gpu::hidden::COUNTS>;
    [[nodiscard]] const Counts& last(unsigned slot) const { return eyes.at(slot).last; }

  private:
    struct Eye {
        wgpu::Buffer pyramid;
        wgpu::BindGroup test;
        Counts last{};
        std::vector<unsigned> shown; // A bit for each object that showed in that frame.
    };
    struct View {
        unsigned slot = 0, words = 0;
    };
    // The bits of what showed, then the counts. A frame fills as much as it has objects.
    using Results = std::array<unsigned, gpu::hidden::MOST / 32 + 1 + gpu::hidden::COUNTS>;
    wgpu::Device gpu;
    ComputePrograms programs;
    ComputeKind tests, counts, writes;
    wgpu::ComputePipeline test, start, draws;
    wgpu::Buffer frame, groups, boxes, commands, bits, starts, expected, objects, args;
    wgpu::BindGroup counting, writing;
    Readback<Results, View> results;
    std::vector<Eye> eyes;
    std::vector<unsigned> guess; // Plan::expect.
    View now;
    unsigned count = 0;
};

} // namespace engine::webgpu
