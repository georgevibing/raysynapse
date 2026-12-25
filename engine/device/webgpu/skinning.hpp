#pragma once

#include "scene-pass.hpp"
#include "../../render/skinning.hpp"
#include "timing.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

namespace engine::webgpu {
// Opt-in linear blend skinning of the whole deformation tail. Rest vertices and influences
// are written on the first frame and again where a setup that takes actors later changed.
// Storage doubles when the tail outgrows it. Each frame writes only palette rows and a
// profile for every run of shown actors; queue ordering covers buffers read by earlier
// submissions.
class SkinPass {
    wgpu::ComputePipeline pipeline;
    wgpu::Buffer source, influences, palette, profileBuffer, output;
    std::vector<wgpu::BindGroup> groups; // One for each run. They differ in the profile they read.
    std::vector<std::byte> profiles;
    size_t profileStride{};
    const render::Skinning* setup{};
    render::SkinHistory history;

  public:
    [[nodiscard]] bool active() const { return setup != nullptr; }
    // Empty when disabled and while a setup holds no vertices. Validates the frame before
    // any command is recorded.
    [[nodiscard]] render::SkinProfile profile(bool packedMotion, unsigned firstPackedDraw) const {
        return setup && setup->vertices() ? setup->profile(packedMotion, firstPackedDraw) : render::SkinProfile{};
    }

    void create(const Device& device, const wgpu::Queue&, const wgpu::ShaderModule& module,
                const render::Skinning& skinning, const render::Scene& scene, bool retainPositions) {
        using namespace wgpu;
        skinning.associate(scene);
        if (setup || device.GetLimits(&limits) != Status::Success || limits.maxStorageBuffersPerShaderStage < 4 ||
            (!skinning.editable() && (skinning.rest().empty() || !skinning.joints())))
            throw std::invalid_argument("Invalid skinning allocation");
        fits(skinning);
        gpu = device;
        profileStride = std::max<size_t>(sizeof(render::SkinProfile), limits.minUniformBufferOffsetAlignment);
        const ComputePipelineDescriptor desc{.compute = {.module = module, .entryPoint = "skinVertices"}};
        pipeline = device.CreateComputePipeline(&desc);
        history = {};
        synced = false;
        setup = &skinning;
        retained = retainPositions;
    }

    // The scene was edited: its vertex buffer may be new and the tail may have moved. Call
    // follows() before the edit, which throws std::length_error when the setup has outgrown
    // what this device binds, and edited() after it.
    void follows(const render::Scene& scene) const {
        if (!setup)
            return;
        setup->associate(scene);
        fits(*setup);
    }
    void edited() { history.invalidate(); }
    // Bytes the device holds for rest vertices, influences and results once the next frame
    // has made room for the setup.
    [[nodiscard]] uint64_t reserved() const {
        return setup ? uint64_t(room(setup->vertices())) * (2 * sizeof(render::Vertex) + sizeof(render::SkinInfluence))
                     : 0;
    }

    // Records one dispatch and a copy into the vertex stream before scene
    // passes and returns true. An unchanged still pose records nothing and
    // keeps the last submitted result. Vertices outside `need` keep an old pose.
    bool encode(const wgpu::Queue& queue, const wgpu::CommandEncoder& encoder,
                const wgpu::Buffer& destination, size_t offset, render::SkinProfile job, bool reset, bool shared,
                const render::SkinNeed& need) {
        if (!setup)
            throw std::invalid_argument("Invalid skinning frame");
        const auto bytes = size_t(job.count) * sizeof(render::Vertex);
        const auto extent = destination.GetSize();
        if (offset > extent || offset % sizeof(render::Vertex) || bytes > extent - offset)
            throw std::invalid_argument("Invalid skinning target");
        // A cut on one camera must not erase the other cameras' shared pose.
        const auto plan = history.plan(*setup, job, reset && !(retained && shared), retained && job.count <= capacity, &need);
        if (!plan.dispatch)
            return false;
        sync(queue, plan.current.size_bytes() * 2, plan.runs.size());
        // Still frames write only the current rows. The kernel skips prior rows.
        const auto half = plan.current.size_bytes();
        queue.WriteBuffer(palette, 0, plan.current.data(), half);
        if (!plan.prior.empty())
            queue.WriteBuffer(palette, half, plan.prior.data(), half);
        const auto motion = job.motion;
        for (size_t i = 0; i < plan.runs.size(); ++i) {
            job.motion = motion | (i < plan.kept ? 2u : 0u);
            job.first = plan.runs[i].first, job.count = plan.runs[i].count;
            std::memcpy(profiles.data() + i * profileStride, &job, sizeof(job));
        }
        queue.WriteBuffer(profileBuffer, 0, profiles.data(), plan.runs.size() * profileStride);
        auto pass = beginPass(encoder, wgpu::ComputePassDescriptor{.label = "Skinning"});
        pass.SetPipeline(pipeline);
        for (size_t i = 0; i < plan.runs.size(); ++i) {
            pass.SetBindGroup(0, groups[i]);
            pass.DispatchWorkgroups((plan.runs[i].count + 127u) / 128u, 1, 1);
        }
        pass.End();
        constexpr uint64_t stride = sizeof(render::Vertex);
        for (const auto& run : plan.runs)
            encoder.CopyBufferToBuffer(output, run.first * stride, destination, offset + run.first * stride,
                                       run.count * stride);
        return true;
    }
    // Call beside SkinUpload::committed() after a successful submission.
    void committed() { history.committed(); }

  private:
    Device gpu;
    wgpu::Limits limits;
    size_t capacity{}, paletteBytes{}; // Vertices the buffers hold.
    uint64_t seen{};
    bool synced{}, retained{};

    [[nodiscard]] size_t room(size_t count) const {
        return count <= capacity
                   ? capacity
                   : std::min(std::max<size_t>(std::bit_ceil(count), 1024), render::Skinning::MAX_VERTICES);
    }
    void fits(const render::Skinning& skinning) const {
        const uint64_t binding = limits.maxStorageBufferBindingSize;
        if (uint64_t(skinning.vertices()) * sizeof(render::SkinInfluence) > binding ||
            uint64_t(skinning.joints()) * 2 * render::Skinning::JOINT_FLOATS * sizeof(float) > binding ||
            skinning.vertices() > size_t(limits.maxComputeWorkgroupsPerDimension) * 128)
            throw std::length_error("GPU skinning has outgrown what this device binds: " +
                                    std::to_string(skinning.vertices()) + " vertices and " +
                                    std::to_string(skinning.joints()) + " joints");
    }
    // Bring rest vertices, influences and palette room up to date before this frame's
    // dispatch. Queue writes land before the commands of the encoder that follows them.
    void sync(const wgpu::Queue& queue, size_t rows, size_t runs) {
        using namespace wgpu;
        const auto rest = setup->rest();
        const auto weights = setup->influences();
        const auto count = rest.size();
        const auto allocate = [&](BufferUsage usage, uint64_t bytes) {
            BufferDescriptor desc{.label = "Skinning", .usage = usage, .size = bytes};
            return gpu.CreateBuffer(&desc);
        };
        bool rebind = groups.empty();
        if (runs * profileStride > profiles.size()) {
            profiles.resize(std::bit_ceil(runs) * profileStride);
            gpu.replace(profileBuffer, allocate(BufferUsage::Uniform | BufferUsage::CopyDst, profiles.size()));
            rebind = true;
        }
        if (rows > paletteBytes) {
            paletteBytes = std::bit_ceil(rows);
            gpu.replace(palette, allocate(BufferUsage::Storage | BufferUsage::CopyDst, paletteBytes));
            rebind = true;
        }
        if (!synced || seen != setup->layout() || count > capacity) {
            bool whole = !synced;
            if (count > capacity) {
                const auto next = room(count);
                // A binding may not exceed the device limit, so cap the spare room there.
                const auto most = size_t(limits.maxStorageBufferBindingSize / sizeof(render::SkinInfluence));
                const auto size = std::max(count, std::min(next, most));
                // Written whole from the CPU copy. A copy between buffers would run after the
                // queue writes below and put old rows over new ones.
                const auto data = BufferUsage::Storage | BufferUsage::CopyDst;
                gpu.replace(source, allocate(data, uint64_t(size) * sizeof(render::Vertex)));
                gpu.replace(influences, allocate(data, uint64_t(size) * sizeof(render::SkinInfluence)));
                gpu.replace(output, allocate(BufferUsage::Storage | BufferUsage::CopySrc, uint64_t(size) * sizeof(render::Vertex)));
                capacity = size;
                rebind = whole = true;
            }
            const auto send = [&](uint32_t first, uint32_t n) {
                if (first >= count)
                    return;
                n = uint32_t(std::min<size_t>(n, count - first));
                queue.WriteBuffer(source, uint64_t(first) * sizeof(render::Vertex), rest.data() + first,
                                  size_t(n) * sizeof(render::Vertex));
                queue.WriteBuffer(influences, uint64_t(first) * sizeof(render::SkinInfluence), weights.data() + first,
                                  size_t(n) * sizeof(render::SkinInfluence));
            };
            if (whole || !setup->changes(seen, send))
                send(0, uint32_t(count));
            seen = setup->layout();
            synced = true;
        }
        if (rebind)
            groups.clear();
        while (groups.size() < runs) {
            std::array entries{bind(0, profileBuffer), bind(1, source), bind(2, influences), bind(3, palette),
                               bind(4, output)};
            entries[0].offset = groups.size() * profileStride;
            entries[0].size = sizeof(render::SkinProfile);
            const BindGroupDescriptor bindings{.layout = pipeline.GetBindGroupLayout(0),
                                               .entryCount = entries.size(),
                                               .entries = entries.data()};
            groups.push_back(gpu.CreateBindGroup(&bindings));
        }
    }
};
} // namespace engine::webgpu
