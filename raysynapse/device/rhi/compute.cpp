// SPDX-License-Identifier: MIT
#include "compute.hpp"

namespace raysynapse::gpu::rhi {
namespace {
using enum BindingAccess;

bool writes(BindingAccess access) {
    return access == store || access == storageWrite || access == storageReadWrite;
}

bool overlaps(const Binding& a, const Binding& b) {
    const auto* x = std::get_if<BufferBinding>(&a.resource);
    const auto* y = std::get_if<BufferBinding>(&b.resource);
    const auto* p = std::get_if<ImageBinding>(&a.resource);
    const auto* q = std::get_if<ImageBinding>(&b.resource);
    if (x && y) {
        if (x->buffer.object != y->buffer.object)
            return x->buffer.allocation && x->buffer.allocation == y->buffer.allocation;
        return x->range.offset < y->range.offset + y->range.size &&
               y->range.offset < x->range.offset + x->range.size;
    }
    if (p && q) {
        if (p->view.object != q->view.object &&
            !(p->view.allocation && p->view.allocation == q->view.allocation))
            return false;
        const auto& u = p->range;
        const auto& v = q->range;
        return (unsigned(u.aspects) & unsigned(v.aspects)) &&
               u.firstMip < v.firstMip + v.mipCount && v.firstMip < u.firstMip + u.mipCount &&
               u.firstLayer < v.firstLayer + v.layerCount && v.firstLayer < u.firstLayer + u.layerCount;
    }
    // Buffer and view object keys belong to different namespaces. A shared
    // allocation is an alias unless a placement contract proves otherwise.
    if (x && q)
        return x->buffer.allocation && x->buffer.allocation == q->view.allocation;
    if (y && p)
        return y->buffer.allocation && y->buffer.allocation == p->view.allocation;
    return false;
}

void check(Domain owner, BindingSlot slot, const Binding& bound) {
    if (slot.slot != bound.slot || slot.access != bound.access)
        throw std::invalid_argument("Descriptor does not match the program layout");
    if (const auto* image = std::get_if<ImageBinding>(&bound.resource)) {
        image->view.validate(owner);
        const auto& r = image->range;
        if ((slot.access != sample && slot.access != store) || !slot.format || slot.format != image->format ||
            !unsigned(r.aspects) || (unsigned(r.aspects) & ~7u) ||
            ((unsigned(r.aspects) & unsigned(Aspect::color)) && r.aspects != Aspect::color) ||
            !r.mipCount || r.mipCount > image->mips || r.firstMip > image->mips - r.mipCount ||
            !r.layerCount || r.layerCount > image->layers || r.firstLayer > image->layers - r.layerCount ||
            (slot.access == store && (r.mipCount != 1 || r.aspects != Aspect::color)))
            throw std::invalid_argument("Incompatible shader image view");
    } else if (const auto* buffer = std::get_if<BufferBinding>(&bound.resource)) {
        buffer->buffer.validate(owner);
        if (slot.format || !buffer->range.fits(buffer->capacity) ||
            (slot.access != uniform && slot.access != storageRead &&
             slot.access != storageWrite && slot.access != storageReadWrite))
            throw std::invalid_argument("Incompatible shader buffer range");
    } else {
        std::get<Import<Sampler>>(bound.resource).validate(owner);
        if (slot.access != sampler || slot.format)
            throw std::invalid_argument("Expected a sampler binding");
    }
}
} // namespace

void validateBindings(Domain owner, const LayoutDesc& layout, const DescriptorTable& table, unsigned inlineBytes) {
    layout.layout.validate(owner);
    table.table.validate(owner);
    if (layout.layout != table.layout || layout.slots.size() != table.bindings.size() ||
        inlineBytes != layout.inlineBytes || inlineBytes % 4)
        throw std::invalid_argument("Incompatible binding layout or inline constant size");
    for (std::size_t i = 0; i < table.bindings.size(); ++i) {
        const auto& binding = table.bindings[i];
        if (i && binding.slot <= table.bindings[i - 1].slot)
            throw std::invalid_argument("Duplicate or unordered binding slot");
        check(owner, layout.slots[i], binding);
        for (const auto& prior : table.bindings.first(i))
            if ((writes(binding.access) || writes(prior.access)) && overlaps(binding, prior))
                throw std::invalid_argument("Incompatible overlapping bindings in one shader invocation");
    }
}

void ComputeEncoder::check(const ComputeProgram& program, const DescriptorTable& table, Groups groups,
                           unsigned inlineBytes) const {
    if (recorded || count >= commands.size())
        throw std::logic_error("Compute recording is closed or full");
    if (!groups.x || !groups.y || !groups.z || groups.x > maximum.x || groups.y > maximum.y ||
        groups.z > maximum.z || program.shader.empty())
        throw std::invalid_argument("Invalid compute program or dispatch dimensions");
    program.pipeline.validate(domain);
    validateBindings(domain, program.layout, table, inlineBytes);
}

} // namespace raysynapse::gpu::rhi
