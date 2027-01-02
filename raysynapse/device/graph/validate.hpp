// SPDX-License-Identifier: MIT
#pragma once
#include "ranges.hpp"
#include <bit>
#include <string>

namespace raysynapse::gpu::graph::detail {
inline bool writes(Access a) {
    return a == Access::storageWrite || a == Access::atomic || a == Access::copyTarget || a == Access::color ||
           a == Access::depthWrite || a == Access::resolve;
}
inline bool attachment(Access a) {
    return a == Access::color || a == Access::depthRead || a == Access::depthWrite || a == Access::resolve;
}
inline bool compatible(const Resource& resource, State state, const Range& range) {
    const auto [stage, access, layout] = state;
    if (!(resource.usages & allow(access)))
        return false;
    const auto* image = std::get_if<ImageRange>(&range);
    const bool color = image && image->aspects == Aspect::color;
    const bool shader = stage == Stage::compute || stage == Stage::fragment;
    switch (access) {
    case Access::sample:
        return image && shader && (layout == Layout::sampled || (!color && layout == Layout::depthRead));
    case Access::uniformRead:
        return !image && shader && layout == Layout::general;
    case Access::storageRead:
    case Access::storageWrite:
    case Access::atomic:
        return shader && layout == Layout::general && (!image || (color && resource.shape.samples == 1));
    case Access::depthRead:
        return image && !color && stage == Stage::attachment && layout == Layout::depthRead;
    case Access::depthWrite:
        return image && !color && stage == Stage::attachment && layout == Layout::depthWrite;
    case Access::resolve:
    case Access::color:
        return color && stage == Stage::attachment && layout == Layout::color;
    case Access::copySource:
        return stage == Stage::transfer && layout == Layout::copySource;
    case Access::copyTarget:
        return stage == Stage::transfer && layout == Layout::copyTarget;
    case Access::indirect:
        return !image && stage == Stage::draw && layout == Layout::general;
    case Access::present:
        return color && resource.external && resource.shape.samples == 1 && stage == Stage::present &&
               layout == Layout::present;
    default:
        return false;
    }
}

inline Bytes units(const Range& range) {
    if (const auto* b = std::get_if<ByteRange>(&range))
        return b->size;
    const auto i = std::get<ImageRange>(range);
    return Bytes(i.mipCount) * i.layerCount * std::popcount(Index(i.aspects));
}
inline void validateImport(const Resource& resource, const Boundary& e) {
    const auto full = whole(resource);
    require(compatible(resource, e.entry, full) && compatible(resource, e.exit, full), "Invalid import boundary state");
    if (e.parts.empty()) {
        require(e.version != none, "Invalid import version");
        return;
    }
    require(!e.initialized && e.version == none, "Ambiguous partitioned import");
    Bytes remaining = units(full);
    for (std::size_t i = 0; i < e.parts.size(); ++i) {
        const auto& range = e.parts[i].range;
        check(range);
        require(intersect(full, range) == range, "Invalid import range");
        for (std::size_t j = 0; j < i; ++j)
            require(!intersect(e.parts[j].range, range), "Overlapping import ranges");
        remaining -= units(range);
    }
    require(!remaining, "Incomplete partitioned import");
}

inline void validateResources(const Batch& batch, Current now) {
    require(now.domain.device && now.domain.epoch && now.serial && now.bindings.size() == batch.resources.size(),
            "Inactive device, submission or binding table mismatch");
    for (Index i = 0; i < batch.resources.size(); ++i) {
        const auto& r = batch.resources[i];
        const auto& current = now.bindings[i];
        require(r.object.domain == now.domain && r.allocation.domain == now.domain && r.object.generation &&
                    r.allocation.generation && r == current.bound && current.validThrough >= now.serial,
                "Foreign, expired or changed binding, generation or import");
        require((r.kind == Kind::buffer || r.kind == Kind::image) && r.placement.fits(r.capacity) && r.usages &&
                    !(r.usages >> Index(Access::count)),
                "Invalid placement, kind or usage mask");
        check(whole(r));
        if (r.kind == Kind::image) {
            const auto& s = r.shape;
            require(s.extent.width && s.extent.height && s.format && std::has_single_bit(s.samples) &&
                        (s.samples == 1 || s.mips == 1) &&
                        s.mips <= Index(std::bit_width(std::max(s.extent.width, s.extent.height))),
                    "Invalid image shape");
        }
        if (r.external)
            validateImport(r, *r.external);
        for (Index j = 0; j < i; ++j) {
            const auto& other = batch.resources[j];
            require(r.kind != other.kind || r.object.slot != other.object.slot,
                    "Duplicate resource slot. Declare subviews on one resource");
            if (r.allocation.slot == other.allocation.slot)
                require(r.allocation == other.allocation && r.capacity == other.capacity,
                        "Conflicting allocation generation or capacity");
        }
    }
}

inline Extent extentOf(const Resource& resource, const Range& range) {
    const auto& i = std::get<ImageRange>(range);
    const auto size = resource.shape.extent;
    return {std::max(1u, size.width >> i.firstMip), std::max(1u, size.height >> i.firstMip)};
}
inline void validatePass(const Batch& batch, const Pass& pass) {
    require(pass.name.id && pass.extent.width && pass.extent.height && pass.effect >= Effect::none &&
                pass.effect <= Effect::publish && (!pass.uses.empty() || pass.effect == Effect::query),
            "Invalid pass identity, extent or effect");
    std::vector<unsigned> resolved(pass.uses.size());
    Index samples = 0, layers = 0;
    bool present = false, depthBound = false;
    std::optional<Stage> scope;
    for (const auto& use : pass.uses) {
        const auto id = use.version;
        require(id.resource < batch.resources.size() && id.number != none, "Invalid logical version");
        const auto& r = batch.resources[id.resource];
        check(use.range);
        require(intersect(whole(r), use.range) == use.range && compatible(r, use.state, use.range),
                "Unsupported use, range or state");
        const auto a = use.state.access;
        // A graphics scope can combine draw, fragment and attachment operations.
        // Dispatch, transfer and presentation each require their own scope.
        const auto stage = use.state.stage;
        const auto group = stage == Stage::draw || stage == Stage::attachment ? Stage::fragment : stage;
        require(!scope || *scope == group, "Mixed execution scopes in one pass");
        scope = group;
        if (a == Access::depthRead || a == Access::depthWrite) {
            require(!depthBound, "Multiple depth attachments in one scope");
            depthBound = true;
        }
        present |= a == Access::present;
        if (a == Access::present)
            require(r.external->exit == use.state, "Presented image must return in its presentation state");
        const bool loading = use.load == Load::load && writes(a);
        require((use.previous != none) == (a == Access::atomic || loading), "Missing or spurious prior version");
        if (attachment(a)) {
            const auto& view = std::get<ImageRange>(use.range);
            require(view.mipCount == 1 && pass.extent == extentOf(r, use.range), "Attachment mip or extent mismatch");
            if (a != Access::resolve) {
                if (!samples) {
                    samples = r.shape.samples;
                    layers = view.layerCount;
                }
                require(samples == r.shape.samples && layers == view.layerCount, "Attachment samples or layers differ");
            }
        }
        if (a == Access::color || a == Access::depthWrite)
            require(use.load >= Load::load && use.load <= Load::discard &&
                        (use.store == Store::store || use.store == Store::discard),
                    "Missing attachment load or store");
        else if (a == Access::depthRead)
            require(use.load == Load::load && use.store == Store::store, "Read-only depth must preserve contents");
        else
            require(use.load == Load::none && use.store == Store::none, "Unexpected attachment operations");
    }
    // Effects describe observability. A query or callback cannot hide executable work.
    const bool executable = scope == Stage::compute || scope == Stage::fragment || pass.effect == Effect::none ||
                            pass.effect == Effect::history || pass.effect == Effect::publish;
    require((pass.program && pass.bindingLayout) || (!executable && !pass.program && !pass.bindingLayout),
            "Missing program or layout");
    require(present == (pass.effect == Effect::present), "Undeclared presentation");
    for (const auto& source : pass.uses) {
        if (source.resolveInto == none)
            continue;
        require(source.state.access == Access::color && source.resolveInto < pass.uses.size(),
                "Invalid resolve source");
        const auto& target = pass.uses[source.resolveInto];
        const auto& a = batch.resources[source.version.resource];
        const auto& b = batch.resources[target.version.resource];
        require(target.state.access == Access::resolve && a.shape.samples > 1 && b.shape.samples == 1 &&
                    a.shape.format == b.shape.format && std::get<ImageRange>(target.range).layerCount == layers,
                "Resolve requires matching single-sample color output");
        ++resolved[source.resolveInto];
    }
    for (std::size_t i = 0; i < pass.uses.size(); ++i)
        if (pass.uses[i].state.access == Access::resolve)
            require(resolved[i] == 1, "Each resolve output needs one source");
}
} // namespace raysynapse::gpu::graph::detail
