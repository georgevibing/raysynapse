// SPDX-License-Identifier: MIT
#pragma once
#include "compute.hpp"

namespace raysynapse::gpu::rhi {

struct Indexed {
    unsigned firstIndex, indexCount, firstInstance, instanceCount;
};

// A producer may write a per-draw word before the standard five indexed
// arguments. Stride includes that word. Offsets always address the full record.
struct Indirect {
    BufferBinding arguments;
    std::uint64_t version;
    unsigned stride, count;

    [[nodiscard]] std::uint64_t offset(unsigned index) const {
        if (index >= count)
            throw std::out_of_range("Indirect index outside the command run");
        return arguments.range.offset + std::uint64_t(index) * stride;
    }
};

struct GraphicsBinding {
    Import<Graphics> pipeline;
    Import<BindingLayout> layout;
    Import<BindingSet> material;
};

struct Mesh {
    BufferBinding vertices, indices;
    unsigned vertexStride, indexStride;
};

// Native recording borrows the same resolved mesh for a sequence of draws.
// Indexed ranges address the bound index view, never the full allocation.
class GraphicsEncoder {
  public:
    GraphicsEncoder(Domain owner, Mesh mesh, unsigned instances)
        : domain(owner), geometry(mesh), instanceCount(instances) {
        const auto check = [&](const BufferBinding& input, unsigned stride) {
            input.buffer.validate(owner);
            if (!stride || !input.range.fits(input.capacity) || input.range.size % stride)
                throw std::invalid_argument("Invalid graphics buffer range or stride");
        };
        check(mesh.vertices, mesh.vertexStride);
        check(mesh.indices, mesh.indexStride);
        if ((mesh.indexStride != 2 && mesh.indexStride != 4) || mesh.indices.range.offset % mesh.indexStride)
            throw std::invalid_argument("Invalid index format or offset");
    }

    [[nodiscard]] Indexed indexed(Indexed draw) const {
        const auto indices = geometry.indices.range.size / geometry.indexStride;
        if (draw.firstIndex > indices || draw.indexCount > indices - draw.firstIndex ||
            draw.firstInstance > instanceCount || draw.instanceCount > instanceCount - draw.firstInstance)
            throw std::invalid_argument("Indexed draw exceeds the bound range");
        return draw;
    }

    [[nodiscard]] Indirect indirect(const Indirect& written, std::uint64_t version, unsigned first,
                                    unsigned count) const {
        const auto& input = written.arguments;
        input.buffer.validate(domain);
        if (!version || written.version != version || (written.stride != 20 && written.stride != 24) ||
            !input.range.fits(input.capacity) || input.range.offset % 4 ||
            input.range.size != std::uint64_t(written.count) * written.stride ||
            !count || first >= written.count || count > written.count - first)
            throw std::invalid_argument("Invalid or stale indirect draw range");
        for (const auto& source : {geometry.vertices.buffer, geometry.indices.buffer})
            if (source.backing() == input.buffer.backing() || source.object == input.buffer.object)
                throw std::invalid_argument("Indirect writer aliases the bound geometry");
        auto run = written;
        run.arguments.range = {written.offset(first), std::uint64_t(count) * written.stride};
        run.count = count;
        return run;
    }

    template<std::size_t N>
    void retain(Lease<N>& lease) const {
        lease.retain(geometry.vertices.buffer);
        lease.retain(geometry.indices.buffer);
    }

    void validate(const GraphicsBinding& state) const {
        state.pipeline.validate(domain);
        state.layout.validate(domain);
        state.material.validate(domain);
    }

  private:
    Domain domain;
    Mesh geometry;
    unsigned instanceCount;
};

} // namespace raysynapse::gpu::rhi
