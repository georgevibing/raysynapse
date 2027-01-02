// SPDX-License-Identifier: MIT
#pragma once

#include "imports.hpp"
#include <span>
#include <string_view>
#include <variant>

namespace raysynapse::gpu::rhi {

using Compute = Handle<struct ComputeTag>;
using BindingLayout = Handle<struct BindingLayoutTag>;
using BindingSet = Handle<struct BindingSetTag>;
using Sampler = Handle<struct SamplerTag>;

// Binding slots are in shader order. The format is the portable image format
// identifier (zero for a buffer or sampler). Inline constants belong to the
// layout, not to a resource.
enum class BindingAccess { uniform, storageRead, storageWrite, storageReadWrite, sample, store, sampler };
struct BindingSlot {
    unsigned slot;
    BindingAccess access;
    unsigned format = 0;
};
struct LayoutDesc {
    Import<BindingLayout> layout;
    std::span<const BindingSlot> slots;
    unsigned inlineBytes = 0;
};
struct BufferBinding {
    Import<Buffer> buffer;
    ByteRange range;
    std::uint64_t capacity;
};
struct ImageBinding {
    Import<View> view;
    ImageRange range;
    unsigned format;
    unsigned mips = 1, layers = 1;
};
struct Binding {
    unsigned slot;
    BindingAccess access;
    std::variant<BufferBinding, ImageBinding, Import<Sampler>> resource;
};
struct DescriptorTable {
    Import<BindingSet> table;
    Import<BindingLayout> layout;
    std::span<const Binding> bindings;
};
struct ComputeProgram {
    Import<Compute> pipeline;
    LayoutDesc layout;
    std::string_view shader;
};
struct Groups {
    unsigned x, y = 1, z = 1;
    bool operator==(const Groups&) const = default;
};

void validateBindings(Domain, const LayoutDesc&, const DescriptorTable&, unsigned inlineBytes);

template<class Visit>
void visitBindings(const DescriptorTable& table, Visit visit) {
    visit(table.layout);
    visit(table.table);
    for (const auto& binding : table.bindings) {
        if (const auto* image = std::get_if<ImageBinding>(&binding.resource))
            visit(image->view);
        else if (const auto* buffer = std::get_if<BufferBinding>(&binding.resource))
            visit(buffer->buffer);
        else
            visit(std::get<Import<Sampler>>(binding.resource));
    }
}

// One command per dispatch, including repeated uses of the same kernel.
// The owner lends immutable layout and descriptor storage until record returns.
// The flight retains the physical generations through native completion.
struct Dispatch {
    Import<Compute> pipeline;
    Import<BindingLayout> layout;
    Import<BindingSet> table;
    std::span<const Binding> bindings;
    Groups groups;
};

class ComputeEncoder {
  public:
    ComputeEncoder(Domain owner, std::span<Dispatch> scratch, Groups limits = {65535, 65535, 65535})
        : domain(owner), commands(scratch), maximum(limits) {}
    ComputeEncoder(const ComputeEncoder&) = delete;
    ComputeEncoder& operator=(const ComputeEncoder&) = delete;

    template<std::size_t N>
    void dispatch(Lease<N>& lease, const ComputeProgram& program, const DescriptorTable& table,
                  Groups groups, unsigned inlineBytes = 0) {
        if (failed)
            throw std::logic_error("Abandon a rejected compute batch before retrying");
        failed = true;
        check(program, table, groups, inlineBytes);
        lease.retain(program.pipeline);
        visitBindings(table, [&](const auto& resource) { lease.retain(resource); });
        commands[count++] = {program.pipeline, table.layout, table.table, table.bindings, groups};
        failed = false;
    }

    // Reject the whole batch before the first native command or queue write.
    // Once encoding starts even a throwing native sink cannot replay a prefix.
    template<std::size_t N, class Lower>
    void record(const Lease<N>& lease, Lower&& lower) {
        if (failed || recorded || lease.state() != QueueState::recorded)
            throw std::logic_error("Compute recording requires a sealed lease");
        const auto batch = commands.first(count);
        for (const auto& command : batch) {
            lease.require(command.pipeline);
            visitBindings({command.table, command.layout, command.bindings},
                          [&](const auto& resource) { lease.require(resource); });
        }
        recorded = true;
        for (const auto& command : batch)
            lower(command);
    }

  private:
    void check(const ComputeProgram&, const DescriptorTable&, Groups, unsigned inlineBytes) const;

    Domain domain;
    std::span<Dispatch> commands;
    Groups maximum;
    std::size_t count = 0;
    bool recorded = false, failed = false;
};

} // namespace raysynapse::gpu::rhi
