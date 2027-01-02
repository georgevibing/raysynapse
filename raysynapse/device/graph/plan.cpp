// SPDX-License-Identifier: MIT
#include "validate.hpp"
#include <map>
#include <utility>

namespace raysynapse::gpu::graph {
Range slice(const Range& parent, const Range& relative) {
    return detail::compose(parent, relative);
}

void Plan::requireReturn(Version value, const Range& range, State state) const {
    detail::check(range);
    if (const auto* image = std::get_if<rhi::ImageRange>(&range))
        detail::require(image->mipCount <= 32, "Invalid returned mip count");
    // publish() partitions each external resource into disjoint cells.
    auto remaining = detail::units(range);
    for (const auto& cell : returned) {
        if (cell.version.resource != value.resource)
            continue;
        if (const auto part = detail::intersect(cell.range, range)) {
            detail::require(cell.initialized && cell.version == value && cell.state == state,
                            "Incorrect returned version or state");
            remaining -= detail::units(*part);
        }
    }
    detail::require(!remaining, "Incomplete returned range");
}

namespace {
using namespace detail;

// Each row is the set of preceding passes, closed transitively when scheduled.
// Input order resolves ready ties, but never substitutes for a required dependency.
struct Dependencies {
    struct Producer {
        Index pass = none;
        bool atomic = false;
        std::size_t lifetime = 0; // One-based index into Plan::versions, assigned in first-use order.
    };
    std::map<std::pair<Index, Index>, Producer> producers;
    std::vector<std::vector<bool>> before;
    explicit Dependencies(const Batch& batch) : before(batch.passes.size(), std::vector<bool>(batch.passes.size())) {
        for (Index i = 0; i < batch.resources.size(); ++i)
            if (const auto& boundary = batch.resources[i].external) {
                if (boundary->parts.empty())
                    producers.try_emplace({i, boundary->version});
                for (const auto& part : boundary->parts)
                    if (part.version != none)
                        producers.try_emplace({i, part.version});
            }
        for (Index i = 0; i < batch.passes.size(); ++i) {
            const auto& pass = batch.passes[i];
            validatePass(batch, pass);
            for (Index j = 0; j < i; ++j)
                require(pass.name != batch.passes[j].name, "Duplicate pass ID, view and occurrence");
            for (auto parent : pass.after) {
                require(parent < before.size() && parent != i && !before[i][parent], "Invalid or duplicate dependency");
                before[i][parent] = true;
            }
            for (const auto& use : pass.uses) {
                if (!writes(use.state.access))
                    continue;
                // One atomic dispatch may consume several prior versions and
                // publish a single new one. visit() still checks each interval
                // against its own input, so overlapping writes cannot qualify.
                const bool atomic = use.state.access == Access::atomic;
                const auto [it, inserted] =
                    producers.try_emplace({use.version.resource, use.version.number}, Producer{i, atomic});
                require(inserted || (atomic && it->second.atomic && it->second.pass == i),
                        "More than one producer for a logical version");
            }
        }
        for (Index i = 0; i < batch.passes.size(); ++i)
            for (const auto& use : batch.passes[i].uses) {
                const auto input = writes(use.state.access) ? use.previous : use.version.number;
                if (input == none)
                    continue;
                const auto it = producers.find({use.version.resource, input});
                require(it != producers.end(), "Missing producer for input version");
                const auto producer = it->second.pass;
                require(producer != i, "Pass reads its own output");
                if (!batch.explicitOrder && producer != none)
                    before[i][producer] = true;
            }
    }
    void schedule(std::vector<Index>& order) {
        const auto count = before.size();
        std::vector<bool> done(count);
        while (order.size() != count) {
            Index i = 0;
            for (; i < count; ++i) {
                if (done[i])
                    continue;
                Index j = 0;
                while (j < count && (!before[i][j] || done[j]))
                    ++j;
                if (j == count)
                    break;
            }
            require(i < count, "Cycle in pass dependencies");
            for (Index j = 0; j < count; ++j)
                if (before[i][j])
                    for (Index k = 0; k < count; ++k)
                        if (before[j][k])
                            before[i][k] = true;
            done[i] = true;
            order.push_back(i);
        }
    }
    void ordered(Index earlier, Index later) const {
        if (earlier != none && later != none)
            require(before[later][earlier], "Conflicting uses need an ordered dependency");
    }
};

struct Operation {
    Index pass;
    State state;
};
struct Binding {
    Index pass;
    const Use* use; // The immutable batch owns both the state and its exact local range.
};
struct Cell {
    Range range;
    Index value = none;
    std::optional<Operation> writer, last;
    std::vector<Operation> readers, layoutSources;
};

void include(Lifetime& span, Index position) {
    span.first = std::min(span.first, position);
    span.last = std::max(span.last, position);
}

struct Compiler {
    const Batch& batch;
    Dependencies deps;
    Plan plan;
    std::vector<std::vector<Cell>> regions;
    std::vector<std::vector<Binding>> users;
    explicit Compiler(const Batch& input)
        : batch(input), deps(input), regions(input.resources.size()), users(input.resources.size()) {
        deps.schedule(plan.order);
        plan.objects.resize(input.resources.size());
        for (Index r = 0; r < input.resources.size(); ++r) {
            const auto& resource = input.resources[r];
            const auto& external = resource.external;
            if (!external) {
                regions[r].push_back({whole(resource)});
                continue;
            }
            include(plan.objects[r], 0);
            include(plan.objects[r], Index(plan.order.size()) + 1);
            const Operation entry{none, external->entry};
            const auto imported = [&](Range range, Index value) {
                Cell cell{range, value};
                cell.last = entry;
                if (value != none)
                    touch({r, value}, 0);
                // Discarding contents says nothing about an outstanding read or write.
                if (writes(entry.state.access))
                    cell.writer = entry;
                else
                    cell.readers.push_back(entry);
                regions[r].push_back(std::move(cell));
            };
            if (external->parts.empty())
                imported(whole(resource), external->initialized ? external->version : none);
            for (const auto& part : external->parts)
                imported(part.range, part.version);
        }
    }

    void touch(Version v, Index position) {
        // Every live version already has a producer entry. Reuse its lookup
        // instead of scanning all prior lifetimes for each atomic subrange.
        auto& index = deps.producers.at({v.resource, v.number}).lifetime;
        if (!index) {
            plan.versions.push_back({v, {position, position}});
            index = plan.versions.size();
        } else {
            include(plan.versions[index - 1].life, position);
        }
    }

    void synchronize(Index r, Cell& cell, Operation next, bool reads, bool write) {
        const auto edge = [&](Operation prior, Hazard hazard) {
            deps.ordered(prior.pass, next.pass);
            plan.edges.push_back({hazard, prior.pass, next.pass, r, cell.range, prior.state, next.state});
        };
        const bool returningToReader = next.pass == none &&
            std::ranges::any_of(cell.readers, [&](auto op) { return op.state == next.state; });
        if (cell.writer) {
            // An untouched import may pass directly from a writer to an external
            // reader. An actual read in the very same scope already made it visible.
            const bool visible = returningToReader && cell.writer->pass == none;
            if (reads && !visible)
                edge(*cell.writer, Hazard::readAfterWrite);
            if (write)
                edge(*cell.writer, Hazard::writeAfterWrite);
        }
        if (write)
            for (auto reader : cell.readers)
                edge(reader, Hazard::writeAfterRead);
        const bool transition = cell.last && cell.last->state.layout != next.state.layout;
        if (transition) {
            // Retain every source until the next write or layout change. All
            // readers in this layout contribute destinations to ONE transition,
            // even if the first reader already used the new layout.
            cell.layoutSources.swap(cell.readers);
            cell.readers.clear();
            if (cell.layoutSources.empty())
                cell.layoutSources.push_back(*cell.last);
        } else if (!write) {
            // Only a single state crosses the boundary. Join outstanding reader
            // scopes on return and extend an incoming scope to new readers.
            if (next.pass == none) {
                for (auto reader : cell.readers)
                    if (reader.state != next.state)
                        edge(reader, Hazard::handoff);
            } else if (!cell.readers.empty() && cell.readers.front().pass == none &&
                       cell.readers.front().state != next.state) {
                edge(cell.readers.front(), Hazard::handoff);
            }
        }
        if (transition || (!write && !returningToReader))
            for (auto source : cell.layoutSources)
                edge(source, Hazard::layout);
        if (write) {
            cell.layoutSources.clear();
            cell.readers.clear();
        }
    }

    void visit(const Use& use, Index pass, Index position) {
        const Index r = use.version.resource;
        const Operation next{pass, use.state};
        const bool write = writes(use.state.access);
        const Index input = write ? use.previous : use.version.number;
        if (!users[r].empty())
            require(users[r].back().use->state.access != Access::present, "Access after presentation");
        include(plan.objects[r], position);
        users[r].push_back({pass, &use});
        if (input != none)
            touch({r, input}, position);
        if (write)
            touch(use.version, position);

        auto& cells = regions[r];
        // New remainder cells lie entirely outside this use. Visit the old cells only.
        const auto count = cells.size();
        for (std::size_t i = 0; i < count; ++i) {
            const auto part = intersect(cells[i].range, use.range);
            if (!part)
                continue;
            if (cells[i].range != *part) {
                const auto old = cells[i];
                remainder(old.range, *part, [&](Range outside) {
                    cells.push_back(old);
                    cells.back().range = outside;
                });
                cells[i].range = *part;
            }
            auto& cell = cells[i];
            if (input != none)
                require(cell.value == input, "Stale, discarded or uninitialized range");
            synchronize(r, cell, next, input != none, write);
            if (write) {
                cell.writer = next;
                cell.value = use.store == Store::discard ? none : use.version.number;
            } else {
                cell.readers.push_back(next);
            }
            cell.last = next;
        }
    }

    void publish() {
        for (Index r = 0; r < regions.size(); ++r) {
            const auto& ext = batch.resources[r].external;
            if (!ext)
                continue;
            for (auto& cell : regions[r]) {
                const bool valid = cell.value != none;
                const bool write = writes(ext->exit.access);
                require(valid || (write && ext->exit.access != Access::atomic),
                        "External read of uninitialized contents");
                if (valid)
                    touch({r, cell.value}, Index(plan.order.size()) + 1);
                // Presentation already consumed this range in its terminal state.
                if (!cell.last || cell.last->state.access != Access::present || cell.last->pass == none)
                    synchronize(r, cell, {none, ext->exit}, !write || ext->exit.access == Access::atomic, write);
                plan.returned.push_back({{r, cell.value}, cell.range, ext->exit, valid});
            }
        }
    }

    void alias(Index a, Index b) {
        if (plan.objects[a].first > plan.objects[b].first)
            std::swap(a, b);
        require(plan.objects[a].last < plan.objects[b].first, "Aliased resource lifetimes overlap");
        // Aliasing concerns the physical placements. Neither a single schedule
        // position nor a byte offset can stand in for every use of a tiled image.
        for (const auto& from : users[a])
            for (const auto& to : users[b]) {
                deps.ordered(from.pass, to.pass);
                plan.edges.push_back({Hazard::alias, from.pass, to.pass, b, to.use->range, from.use->state,
                                      to.use->state, a, from.use->range});
            }
    }

    void physicalMemory() {
        struct Allocation {
            Bytes bytes;
            Lifetime span;
        };
        std::map<Index, Allocation> blocks;
        for (Index i = 0; i < batch.resources.size(); ++i) {
            const auto life = plan.objects[i];
            if (life.first == none)
                continue;
            const auto& r = batch.resources[i];
            auto& block = blocks[r.allocation.slot];
            block.bytes = r.capacity;
            include(block.span, life.first);
            include(block.span, life.last);
            for (Index j = 0; j < i; ++j) {
                const auto& prior = batch.resources[j];
                if (plan.objects[j].first != none && r.allocation == prior.allocation &&
                    intersect(r.placement, prior.placement))
                    alias(i, j);
            }
        }
        for (Index step = 0; step <= plan.order.size() + 1; ++step) {
            Bytes bytes = 0;
            for (const auto& [slot, b] : blocks) {
                if (step < b.span.first || step > b.span.last)
                    continue;
                require(b.bytes <= std::numeric_limits<Bytes>::max() - bytes, "Physical memory total overflow");
                bytes += b.bytes;
            }
            plan.peakBytes = std::max(plan.peakBytes, bytes);
        }
    }
};
} // namespace

Plan compile(const Batch& batch, Current current) {
    require(batch.passes.size() < none - 1 && batch.resources.size() < none, "Graph indices overflow");
    validateResources(batch, current);
    Compiler c(batch);
    Index position = 0;
    for (auto i : c.plan.order) {
        ++position;
        const auto& pass = batch.passes[i];
        try {
            for (const auto& use : pass.uses)
                c.visit(use, i, position);
        } catch (const std::invalid_argument& issue) {
            throw std::invalid_argument("Pass " + std::to_string(pass.name.id) + ", view " +
                                        std::to_string(pass.name.view) + ", occurrence " +
                                        std::to_string(pass.name.occurrence) + ": " + issue.what());
        }
    }
    c.publish();
    c.physicalMemory();
    return std::move(c.plan);
}
} // namespace raysynapse::gpu::graph
