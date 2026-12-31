// SPDX-License-Identifier: MIT
#include "fixtures.hpp"
#include <iostream>
#include <limits>

namespace tests {
void focusTests(Suite&);
void displayTests(Suite&);
void resolveTests(Suite&);
void upscaleTests(Suite&);
void scatterTests(Suite&);
namespace {
Batch pair() {
    return {{buffer(0)}, {pass(1, {access(0, 1, write)}), pass(2, {access(0, 1, read)})}};
}

void order(Suite& t) {
    Spy idle;
    const auto empty = record({}, Current{device, ticket, {}}, idle);
    t.check(empty.order.empty() && !idle.queueWrites && !empty.peakBytes, "Empty graph must not start recording");
    auto b = pair();
    std::swap(b.passes[0], b.passes[1]);
    auto query = pass(3, {});
    query.effect = Effect::query;
    b.passes.insert(b.passes.begin() + 1, query);
    t.check(t.run(b).order == std::vector<Index>{1, 2, 0}, "Stable ready tie and query root");
    b.passes[2].after = {0};
    t.reject(b, "Cycle");
    b = pair();
    b.passes[0].after = {1};
    b.passes[1].after = {0};
    t.reject(b, "Cycle");
    b.passes[0].after = {1, 1};
    t.reject(b, "duplicate dependency");
    b.passes[0].after = {0};
    t.reject(b, "Invalid or duplicate");
    b.passes[0].after = {2};
    t.reject(b, "Invalid or duplicate");
    b = pair();
    b.explicitOrder = true;
    t.reject(b, "ordered dependency"); // Field API forbids inferred order.
    query.after = {0};
    b.passes.push_back(query);
    b.passes[1].after = {2};
    t.check(t.run(b).order == std::vector<Index>{0, 2, 1}, "Transitive host dependency");
    b = pair();
    b.passes[1].uses = {access(0, 2, write)};
    t.reject(b, "ordered dependency");
    b.passes[1].after = {0};
    const auto plan = t.run(b);
    t.check(edge(plan, Hazard::writeAfterWrite, 0, 1) && !edge(plan, Hazard::layout, 0, 1),
            "Same-state writes need visibility");
    b.passes[1].uses[0].version.number = 1;
    t.reject(b, "More than one producer");
    b = pair();
    b.passes[1].uses.push_back(access(0, 2, write, ByteRange{32, 1}));
    t.reject(b, "ordered dependency");
    b = pair();
    b.passes.push_back(pass(3, {access(0, 1, read)}));
    b.passes.push_back(pass(4, {access(0, 2, write)}, {1}));
    t.reject(b, "ordered dependency"); // The second reader has not completed.
    b.passes.back().after = {1, 2};
    const auto multi = t.run(b);
    t.check(edge(multi, Hazard::writeAfterRead, 1, 3) && edge(multi, Hazard::writeAfterRead, 2, 3) &&
                edge(multi, Hazard::writeAfterWrite, 0, 3),
            "Intervening readers");
    b.passes.push_back(pass(5, {access(0, 1, read)}, {3}));
    t.reject(b, "Stale");
    b = pair();
    auto modify = access(0, 2, atomic);
    b.passes[1].uses = {modify};
    t.reject(b, "prior version");
    b.passes[1].uses[0].previous = 1;
    const auto rmw = t.run(b);
    t.check(edge(rmw, Hazard::readAfterWrite, 0, 1) && edge(rmw, Hazard::writeAfterWrite, 0, 1),
            "Atomic reads prior content");
    b.passes[1].uses[0] = access(0, 1, {Stage::draw, Access::indirect, Layout::general});
    t.check(edge(t.run(b), Hazard::readAfterWrite, 0, 1), "Storage to indirect dependency");
}
void atomicRanges(Suite& t) {
    constexpr ByteRange left{0, 32}, right{32, 32};
    auto a = access(0, 3, atomic, left), b = access(0, 3, atomic, right);
    a.previous = 1;
    b.previous = 2;
    Batch batch{{buffer(0)},
                {pass(1, {access(0, 1, write, left), access(0, 2, write, right)}), pass(2, {a, b}),
                 pass(3, {access(0, 3, read)})}};
    const auto plan = t.run(batch);
    t.check(plan.versions.size() == 3 && life(plan, {0, 3}) == Lifetime{2, 3},
            "One atomic producer joins disjoint source versions");
    batch.passes[1].uses[1].range = ByteRange{31, 33};
    t.reject(batch, "Stale");
    batch.passes[1].uses[1] = access(0, 3, write, right);
    t.reject(batch, "More than one producer");
    batch.passes[1].uses = {a};
    batch.passes[2].uses = {b};
    t.reject(batch, "More than one producer");
}

void handles(Suite& t) {
    auto b = pair();
    auto r = snapshot(b);
    r[0].bound.object.generation++;
    t.reject(b, "generation", {device, ticket, r});
    r = snapshot(b);
    r[0].bound.allocation.generation++;
    t.reject(b, "generation", {device, ticket, r});
    r = snapshot(b);
    r[0].validThrough = ticket - 1;
    t.reject(b, "expired", {device, ticket, r});
    t.reject(b, "Foreign", {{device.device, device.epoch + 1}, ticket, r});
    b.resources[0].object.domain.device++;
    t.reject(b, "Foreign");
    b = pair();
    b.resources[0].object.generation = 0;
    t.reject(b, "generation");
    b = pair();
    b.resources[0].usages = allow(Access::storageRead);
    t.reject(b, "Unsupported use");
    b = pair();
    b.passes[0].uses[0].state.stage = Stage::transfer;
    t.reject(b, "Unsupported use");
    b = pair();
    b.passes[0].uses[0].state.access = Access(255);
    t.reject(b, "Unsupported use");
    b = pair();
    b.resources.push_back(b.resources[0]);
    t.reject(b, "Duplicate resource");
    b = pair();
    b.passes[1].uses[0].range = ImageRange{};
    t.reject(b, "Unsupported use");
    b = pair();
    b.passes[1].uses[0].range = ByteRange{1, 64};
    t.reject(b, "Unsupported use");
    b.passes[1].uses[0].range = ByteRange{std::numeric_limits<Bytes>::max(), 2};
    t.reject(b, "overflowing");
    b.passes[1].uses[0].range = ByteRange{0, 0};
    t.reject(b, "Empty");
}

void aliases(Suite& t) {
    auto a = buffer(0), b = buffer(1);
    a.capacity = 128;
    b.capacity = 128;
    b.allocation = a.allocation;
    b.placement.offset = 64;
    Batch g{{a, b}, {pass(1, {access(0, 1, write), access(1, 1, write)})}};
    t.check(t.run(g).peakBytes == 128, "Disjoint placements, one allocation");
    g.resources[1].placement.offset = 63;
    t.reject(g, "lifetimes overlap");
    g.passes = {pass(1, {access(0, 1, write)}), pass(2, {access(1, 1, write)})};
    t.reject(g, "ordered dependency");
    g.passes[1].after = {0};
    const auto sequential = t.run(g);
    t.check(sequential.peakBytes == 128 && edge(sequential, Hazard::alias, 0, 1), "Legal sequential alias");
    g.passes.push_back(pass(3, {access(0, 1, read)}, {1}));
    t.reject(g, "lifetimes overlap");
    g.passes.pop_back();
    g.resources[0].external = Boundary{0, true, read, read};
    t.reject(g, "lifetimes overlap");
    g.resources[0] = a;
    g.resources[1].capacity = 129;
    t.reject(g, "Conflicting allocation");
    g.resources[1] = b;
    g.resources[1].allocation.generation++;
    t.reject(g, "Conflicting allocation");
    g.resources[1] = b;
    g.resources[1].placement.offset = 65;
    t.reject(g, "Invalid placement");
    g.resources[1] = b;
    g.resources.push_back(buffer(2, 32));
    g.passes = {pass(1, {access(0, 1, write)}), pass(2, {access(2, 1, write, ByteRange{0, 32})}),
                pass(3, {access(1, 1, write)})};
    t.check(t.run(g).peakBytes == 160, "Allocation remains live between first and last suballocations");
    g.resources[0].capacity = g.resources[1].capacity = std::numeric_limits<Bytes>::max();
    t.reject(g, "memory total overflow");
}
void versions(Suite& t) {
    auto b = pair();
    b.passes.erase(b.passes.begin());
    t.reject(b, "Missing producer");
    b.resources[0].external = Boundary{1, false, write, read};
    t.reject(b, "uninitialized");
    b.resources[0].external->initialized = true;
    auto active = snapshot(b);
    active[0].bound.external->version++;
    t.reject(b, "changed binding", {device, ticket, active});
    active = snapshot(b);
    active[0].bound.external->entry = read;
    t.reject(b, "changed binding", {device, ticket, active});
    b.passes.push_back(pass(2, {access(0, 2, write)}, {0}));
    b.passes.back().name.view = 1;
    b.passes.back().effect = Effect::history;
    auto p = t.run(b);
    t.check(p.objects.front() == Lifetime{0, 3} && life(p, {0, 1}) == Lifetime{0, 1} &&
                life(p, {0, 2}) == Lifetime{2, 3} && p.returned[0].version == Version{0, 2},
            "External object and logical version lifetimes");
    t.check(edge(p, Hazard::readAfterWrite, none, 0) && edge(p, Hazard::readAfterWrite, 1, none),
            "Entry and return hazards");
    b.resources[0].external = Boundary{2, true, p.returned[0].state, read};
    b.passes = {pass(3, {access(0, 2, read)})};
    b.passes.front().effect = Effect::readback;
    t.check(t.run(b).order.size() == 1, "Reimport returned version for next consumer");
    b.passes[0].uses[0].version.number = 1;
    t.reject(b, "Missing producer");
}

void subranges(Suite& t) {
    const auto nested = slice(slice(ByteRange{2, 58}, ByteRange{4, 41}), ByteRange{7, 9});
    t.check(nested == Range{ByteRange{13, 9}}, "Nested buffer view");
    auto b = pair();
    b.passes[1] = pass(2, {access(0, 2, write, nested)}, {0});
    b.passes.push_back(pass(
        3, {access(0, 1, read, ByteRange{0, 13}), access(0, 1, read, ByteRange{22, 42}), access(0, 2, read, nested)},
        {1}));
    auto plan = t.run(b);
    t.check(plan.edges.size() == 4, "Only changed byte interval gets a new writer");
    b.passes[2].uses[0].range = ByteRange{12, 2};
    t.reject(b, "Stale");
    b.passes[2].uses[0].range = ByteRange{0, 13};
    b.passes[2].uses[0].version.number = 2;
    t.reject(b, "Stale");
    b = pair();
    b.passes[0].uses[0].range = ByteRange{0, 32};
    b.passes[1].uses[0] = access(0, 2, write, ByteRange{32, 32});
    t.check(t.run(b).edges.empty(), "Disjoint buffer ranges need no dependency");
    b.passes[1].uses[0].range = ByteRange{31, 32};
    t.reject(b, "ordered dependency");

    // Exhaustively compare a nested depth-only write to the untouched stencil,
    // layer and mip cells. The reference examines individual texels of the grid.
    auto ds = image(0);
    const auto both = Aspect(6);
    ds.shape = {Extent{16, 16}, 5, 5, 1, 3, both};
    ds.capacity = ds.placement.size = 16384;
    ds.usages = allow(Access::depthWrite) | allow(Access::sample);
    const State sampledDepth{Stage::fragment, Access::sample, Layout::depthRead};
    ds.external = Boundary{1, true, sampledDepth, sampledDepth};
    const auto region = slice(ImageRange{1, 3, 1, 4, both}, ImageRange{1, 1, 1, 2, Aspect::depth});
    Use change{{0, 2}, region, depth, none, Load::clear, Store::store};
    Batch graph{{ds}, {pass(1, {change}), pass(2, {}, {0})}};
    graph.passes[0].extent = {4, 4};
    for (auto aspect : {Aspect::depth, Aspect::stencil})
        for (Index m = 0; m < 5; ++m)
            for (Index layer = 0; layer < 5; ++layer) {
                const bool changed = aspect == Aspect::depth && m == 2 && (layer == 2 || layer == 3);
                graph.passes[1].uses.push_back(
                    access(0, changed ? 2u : 1u, sampledDepth, ImageRange{m, 1, layer, 1, aspect}));
            }
    const auto imagePlan = t.run(graph);
    t.check(imagePlan.returned.size() == 50, "All depth/stencil, layer and mip cells retained");
    for (auto& use : graph.passes[1].uses) {
        use.version.number = 3 - use.version.number;
        t.reject(graph, "Stale");
        use.version.number = 3 - use.version.number;
    }
    graph.passes[0].uses[0].range = ImageRange{2, 1, 2, 2, Aspect::color};
    t.reject(graph, "Unsupported use");
    graph.passes[0].uses[0].range = ImageRange{2, 1, none, 2, Aspect::depth};
    t.reject(graph, "overflowing");
    graph.passes[0].uses[0].range = ImageRange{2, 1, 4, 2, Aspect::depth};
    t.reject(graph, "Unsupported use");
}

void attachments(Suite& t) {
    Batch b{{image(0)}, {pass(1, {attachment(0, 1, Store::discard)}), pass(2, {access(0, 1, fragment, ImageRange{})})}};
    t.reject(b, "discarded");
    b.passes[1].uses = {attachment(0, 2)};
    auto& load = b.passes[1].uses[0];
    load.load = Load::load;
    load.previous = 1;
    t.reject(b, "discarded");
    b.passes[0].uses[0].store = Store::store;
    const auto loaded = t.run(b);
    t.check(edge(loaded, Hazard::readAfterWrite, 0, 1) && edge(loaded, Hazard::writeAfterWrite, 0, 1),
            "Attachment load and store");
    b.passes[0].uses[0].load = Load::load;
    t.reject(b, "prior version");
    auto source = attachment(0, 1, Store::discard);
    source.resolveInto = 1;
    b = {{image(0, {8, 8}, 4), image(1)},
         {pass(1, {source, access(1, 1, resolve, ImageRange{})}), pass(2, {access(1, 1, fragment, ImageRange{})})}};
    t.check(edge(t.run(b), Hazard::readAfterWrite, 0, 1), "Resolve before discarding multisample source");
    b.resources[1].shape.samples = 4;
    t.reject(b, "single-sample");
    b.resources[1].shape.samples = 1;
    b.resources[1].shape.format = 4;
    t.reject(b, "single-sample");
    b.resources[1].shape.format = 2;
    b.passes[0].uses[0].resolveInto = none;
    t.reject(b, "one source");
    auto d = image(0);
    d.shape.aspects = Aspect::depth;
    d.usages = allow(Access::depthRead) | allow(Access::sample);
    d.external = Boundary{1, true, depthRead, depthRead};
    const ImageRange r{0, 1, 0, 1, Aspect::depth};
    const State sampleDepth{Stage::fragment, Access::sample, Layout::depthRead};
    b = {{d}, {pass(1, {{{0, 1}, r, depthRead, none, Load::load, Store::store}, access(0, 1, sampleDepth, r)})}};
    const auto bothReads = t.run(b);
    t.check(bothReads.edges.size() == 2 && edge(bothReads, Hazard::handoff, none, 0) &&
                edge(bothReads, Hazard::handoff, 0, none),
            "Read-only depth and sampling share one scope with only boundary handoffs");
    b.passes[0].uses[0].store = Store::discard;
    t.reject(b, "Read-only depth");
    auto screen = image(0);
    screen.external = Boundary{0, false, present, present};
    b = {{screen}, {pass(1, {attachment(0, 1)}), pass(2, {access(0, 1, present, ImageRange{})})}};
    t.reject(b, "presentation");
    b.passes[1].effect = Effect::present;
    const auto shown = t.run(b);
    t.check(shown.returned[0].state == present &&
                std::ranges::none_of(shown.edges, [](const auto& e) { return e.after == none; }),
            "Presentation must be terminal");
    b.resources[0].external->exit = color;
    t.reject(b, "Presented image must return in its presentation state");
    b.resources[0].external->exit = present;
    t.check(t.run(b).returned[0].state == present, "Corrected presentation boundary");
    b.passes.push_back(pass(3, {attachment(0, 2)}, {1}));
    t.reject(b, "Access after presentation");
    b.passes.pop_back();
    b.passes[0].uses[0].store = Store::discard;
    t.reject(b, "discarded");
}
// Check precise errors on graphs with an observable callback before the bad declaration.
void exactRefusal(Suite& t, const Batch& batch, std::string_view reason) {
    const auto now = snapshot(batch);
    Spy spy;
    try {
        (void)record(batch, {device, ticket, now}, spy);
    } catch (const std::invalid_argument& issue) {
        if (issue.what() != reason)
            throw std::runtime_error("Expected " + std::string(reason) + ", got " + issue.what());
        t.check(!spy.queueWrites && !spy.callbacks && spy.seen.empty(), "Rejected graph reached callback or encoder");
        ++t.refusals;
        return;
    }
    throw std::runtime_error("Expected rejection: " + std::string(reason));
}

bool dependency(const Plan& plan, Hazard hazard, Index before, Index after, Index resource, Range range,
                State source, State destination) {
    return std::ranges::any_of(plan.edges, [&](const Edge& e) {
        return e.hazard == hazard && e.before == before && e.after == after && e.resource == resource &&
               e.range == range && e.source == source && e.destination == destination;
    });
}

void aliasScopes(Suite& t) {
    auto a = buffer(0), b = buffer(1, 32);
    b.allocation = a.allocation;
    a.capacity = b.capacity = 128;
    const State fragmentWrite{Stage::fragment, Access::storageWrite, Layout::general};
    Batch batch{{a, b}, {pass(1, {access(0, 1, fragmentWrite, ByteRange{0, 32})}),
                         pass(2, {access(0, 2, write, ByteRange{32, 32})}),
                         pass(3, {access(1, 1, write, ByteRange{0, 32})}, {0, 1})}};
    auto p = t.run(batch);
    t.check(dependency(p, Hazard::alias, 0, 2, 1, ByteRange{0, 32}, fragmentWrite, write),
            "An earlier alias writer was lost behind a later disjoint write");
    // Opaque object placement requires both sides of each allowed alias hand-off.
    batch.resources[0].placement.offset = 8;
    batch.resources[1].placement.offset = 24;
    batch.passes[2].uses.front().range = ByteRange{0, 12};
    batch.passes.push_back(pass(4, {access(1, 2, fragmentWrite, ByteRange{12, 20})}, {0, 1}));
    p = t.run(batch);
    t.check(p.edges.size() == 4, "Both source and destination users must survive alias planning");
    for (Index i = 0; i < 2; ++i)
        for (Index j = 2; j < 4; ++j) {
            const auto& from = batch.passes[i].uses.front();
            const auto& to = batch.passes[j].uses.front();
            t.check(std::ranges::any_of(p.edges, [&](const Edge& e) {
                return e.hazard == Hazard::alias && e.priorResource == 0 && e.resource == 1 && e.before == i &&
                       e.after == j && e.priorRange == from.range && e.range == to.range &&
                       e.source == from.state && e.destination == to.state;
            }), "Alias hand-off collapsed a stage or local range");
        }
    batch.passes.back().after = {1};
    exactRefusal(t, batch, "Conflicting uses need an ordered dependency");
    batch.passes.back().after = {0, 1};
    batch.resources[1].placement.offset = 72;
    t.check(t.run(batch).edges.empty(), "Adjacent placements must not alias");
    batch.resources[1].placement.offset = 24;
    batch.passes.push_back(pass(5, {access(0, 1, read, ByteRange{0, 32})}, {2, 3}));
    exactRefusal(t, batch, "Aliased resource lifetimes overlap");

    auto target = image(0);
    target.shape.layers = 2;
    target.placement.size *= 2;
    target.capacity = b.capacity = target.placement.size;
    b.allocation = target.allocation;
    const ImageRange layer{0, 1, 1, 1, Aspect::color};
    auto output = attachment(0, 1);
    output.range = layer;
    batch = {{target, b}, {pass(1, {output}), pass(2, {access(1, 2, write, ByteRange{4, 8})}, {0})}};
    p = t.run(batch);
    t.check(p.edges.size() == 1 && p.edges.front().priorRange == Range{layer} &&
                dependency(p, Hazard::alias, 0, 1, 1, ByteRange{4, 8}, color, write),
            "Image-to-buffer alias lost the chosen layer or destination bytes");
}

void boundaryScopes(Suite& t) {
    auto a = buffer(0);
    a.external = Boundary{7, true, write, read};
    const ByteRange middle{16, 8};
    Batch batch{{a}, {pass(1, {access(0, 7, read, middle)})}};
    auto p = t.run(batch);
    t.check(p.edges.size() == 3 && dependency(p, Hazard::readAfterWrite, none, 0, 0, middle, write, read) &&
                dependency(p, Hazard::readAfterWrite, none, none, 0, ByteRange{0, 16}, write, read) &&
                dependency(p, Hazard::readAfterWrite, none, none, 0, ByteRange{24, 40}, write, read),
            "Partial read lost untouched external visibility or double-counted the visible interval");
    p = t.run({{a}, {}});
    t.check(p.order.empty() && p.edges.size() == 1 &&
                dependency(p, Hazard::readAfterWrite, none, none, 0, ByteRange{0, 64}, write, read),
            "Boundary-only synchronization was skipped");

    for (auto entry : {write, read}) {
        a.external = Boundary{7, false, entry, read};
        const auto hazard = entry == write ? Hazard::writeAfterWrite : Hazard::writeAfterRead;
        batch = {{a}, {pass(1, {access(0, 8, write)})}};
        p = t.run(batch);
        t.check(p.edges.size() == 2 && dependency(p, hazard, none, 0, 0, ByteRange{0, 64}, entry, write) &&
                    dependency(p, Hazard::readAfterWrite, 0, none, 0, ByteRange{0, 64}, write, read),
                "Discarded contents must retain outstanding entry accesses");
        a.external = Boundary{none, false, entry, read, {{ByteRange{0, 32}, none}, {ByteRange{32, 32}, 7}}};
        batch = {{a}, {pass(1, {access(0, 8, write, ByteRange{0, 32})})}};
        p = t.run(batch);
        t.check(dependency(p, hazard, none, 0, 0, ByteRange{0, 32}, entry, write),
                "Partitioned discard lost its incoming access");
        batch.passes[0].uses.front().range = ByteRange{0, 31};
        exactRefusal(t, batch, "External read of uninitialized contents");
    }

    auto r = image(0);
    const State copy{Stage::transfer, Access::copySource, Layout::copySource};
    r.usages |= allow(Access::copySource);
    r.external = Boundary{1, true, fragment, copy};
    const ImageRange all{};
    batch = {{r}, {pass(1, {access(0, 1, fragment, all)}), pass(2, {access(0, 1, sampled, all)}),
                   pass(3, {access(0, 1, copy, all)}, {0, 1})}};
    p = t.run(batch);
    t.check(dependency(p, Hazard::layout, 0, 2, 0, all, fragment, copy) &&
                dependency(p, Hazard::layout, 1, 2, 0, all, sampled, copy),
            "A layout change must retain both graphics and compute readers");
    batch.passes.back().after = {1};
    exactRefusal(t, batch, "Pass 3, view 0, occurrence 0: Conflicting uses need an ordered dependency");
    batch.passes.pop_back();
    p = t.run(batch);
    t.check(dependency(p, Hazard::layout, 0, none, 0, all, fragment, copy) &&
                dependency(p, Hazard::layout, 1, none, 0, all, sampled, copy),
            "Layout change on return lost a contributing reader");
    batch.passes.push_back(pass(3, {access(0, 1, copy, all)}, {0, 1}));
    batch.passes.push_back(pass(4, {access(0, 1, sampled, all)}, {2}));
    p = t.run(batch);
    t.check(dependency(p, Hazard::layout, 2, 3, 0, all, copy, sampled) &&
                dependency(p, Hazard::layout, 3, none, 0, all, sampled, copy) &&
                !edge(p, Hazard::layout, 0, none) && !edge(p, Hazard::layout, 1, none),
            "A previous layout interval was replayed on return");

    r.shape.layers = 2;
    r.capacity = r.placement.size *= 2;
    r.external = Boundary{1, true, color, copy};
    const ImageRange second{0, 1, 1, 1, Aspect::color};
    p = t.run({{r}, {pass(1, {access(0, 1, sampled, all)})}});
    t.check(dependency(p, Hazard::layout, none, none, 0, second, color, copy) &&
                dependency(p, Hazard::readAfterWrite, none, none, 0, second, color, copy) &&
                dependency(p, Hazard::layout, 0, none, 0, all, sampled, copy),
            "Untouched image layer needs both a layout transition and write visibility");
}

void readerFrontiers(Suite& t) {
    auto r = image(0);
    const State copy{Stage::transfer, Access::copySource, Layout::copySource};
    r.usages |= allow(Access::copySource);
    r.external = Boundary{1, true, copy, fragment};
    const ImageRange all{};
    Batch fan{{r}, {pass(1, {access(0, 1, copy, all)}), pass(2, {access(0, 1, fragment, all)}, {0}),
                    pass(3, {access(0, 1, sampled, all)})}, true};
    for (bool explicitOrder : {true, false}) {
        fan.explicitOrder = explicitOrder;
        for (int permutation = 0; permutation < 2; ++permutation) {
            exactRefusal(t, fan, "Pass 3, view 0, occurrence 0: Conflicting uses need an ordered dependency");
            auto& independent = fan.passes[permutation ? 1 : 2];
            independent.after = {0};
            const auto plan = t.run(fan);
            for (Index i : {1u, 2u}) {
                const auto stage = fan.passes[i].uses.front().state;
                t.check(dependency(plan, Hazard::layout, 0, i, 0, all, copy, stage) &&
                            dependency(plan, Hazard::layout, none, i, 0, all, copy, stage),
                        "A new layout needs every consumer stage in either declaration order");
            }
            t.check(!edge(plan, Hazard::layout, 0, none), "Returning an active scope must not replay a transition");
            independent.after.clear();
            std::swap(fan.passes[1], fan.passes[2]);
        }
    }

    r.external = Boundary{1, true, fragment, fragment};
    Batch first{{r}, {pass(1, {access(0, 1, sampled, all)})}};
    const auto previous = t.run(first);
    t.check(previous.edges.size() == 2 &&
                dependency(previous, Hazard::handoff, none, 0, 0, all, fragment, sampled) &&
                dependency(previous, Hazard::handoff, 0, none, 0, all, sampled, fragment),
            "Compute reader must join the exported fragment scope");
    const auto& returned = previous.returned.front();
    r.external = Boundary{returned.version.number, returned.initialized, returned.state, color};
    const auto next = t.run({{r}, {pass(2, {attachment(0, 2)})}});
    t.check(dependency(next, Hazard::writeAfterRead, none, 0, 0, all, fragment, color) &&
                dependency(next, Hazard::layout, none, 0, 0, all, fragment, color),
            "Reimported overwrite must wait on the joined scope");

    r.external = Boundary{1, true, fragment, sampled};
    const auto empty = t.run({{r}, {}});
    t.check(empty.edges.size() == 1 && dependency(empty, Hazard::handoff, none, none, 0, all, fragment, sampled),
            "A reader scope change at the boundary remains observable");
    r.external = Boundary{1, true, fragment, fragment};
    t.check(t.run({{r}, {pass(1, {access(0, 1, fragment, all)})}}).edges.empty(),
            "Identical reader scopes need no handoff");
}

void uniforms(Suite& t) {
    auto params = buffer(0);
    const ByteRange range{0, 32};
    for (auto stage : {Stage::compute, Stage::fragment}) {
        const State uniform{stage, Access::uniformRead, Layout::general};
        Batch batch{{params}, {pass(1, {access(0, 1, write, range)}), pass(2, {access(0, 1, uniform, range)})}};
        exactRefusal(t, batch, "Unsupported use, range or state");
        batch.resources[0].usages |= allow(Access::uniformRead);
        const auto plan = t.run(batch);
        t.check(dependency(plan, Hazard::readAfterWrite, 0, 1, 0, range, write, uniform),
                "Uniform read must depend on its producer with the actual shader stage");
        batch.passes[1].uses[0].state.layout = Layout::sampled;
        exactRefusal(t, batch, "Unsupported use, range or state");
        batch.passes[1].uses[0].state = {Stage::transfer, Access::uniformRead, Layout::general};
        exactRefusal(t, batch, "Unsupported use, range or state");
        auto texture = image(0);
        texture.usages |= allow(Access::uniformRead);
        batch = {{texture}, {pass(1, {attachment(0, 1)}), pass(2, {access(0, 1, uniform, ImageRange{})})}};
        exactRefusal(t, batch, "Unsupported use, range or state");
    }
}

void passScopes(Suite& t) {
    auto root = pass(1, {});
    root.program = root.bindingLayout = 0;
    root.effect = Effect::query;
    auto d = image(0);
    d.shape.aspects = Aspect::depth;
    d.usages = allow(Access::depthWrite) | allow(Access::depthRead);
    auto e = d;
    e.object.slot = e.allocation.slot = 1;
    const ImageRange plane{0, 1, 0, 1, Aspect::depth};
    const Use first{{0, 1}, plane, depth, none, Load::clear, Store::store};
    auto second = first;
    second.version.resource = 1;
    Batch batch{{d, e}, {root, pass(2, {first, second})}};
    exactRefusal(t, batch, "Multiple depth attachments in one scope");
    batch.resources[1].external = Boundary{1, true, depthRead, depthRead};
    batch.passes[1].uses[1] = {{1, 1}, plane, depthRead, none, Load::load, Store::store};
    exactRefusal(t, batch, "Multiple depth attachments in one scope");
    batch.passes[1].uses.erase(batch.passes[1].uses.begin());
    t.check(t.run(batch).order.size() == 2, "Read-only depth alone remains legal");

    batch = {{image(0), buffer(1)}, {root, pass(2, {attachment(0, 1), access(1, 1, write)})}};
    exactRefusal(t, batch, "Mixed execution scopes in one pass");
    batch.resources[0].external = Boundary{1, true, fragment, fragment};
    batch.passes[1].uses[0] = access(0, 1, fragment, ImageRange{});
    exactRefusal(t, batch, "Mixed execution scopes in one pass");
    const State copy{Stage::transfer, Access::copyTarget, Layout::copyTarget};
    batch.resources[1].usages |= allow(Access::copyTarget);
    batch.passes[1].uses[1].state = copy;
    exactRefusal(t, batch, "Mixed execution scopes in one pass");
    batch.passes[1].uses[1].state = {Stage::fragment, Access::storageWrite, Layout::general};
    t.check(t.run(batch).order.size() == 2, "Multiple fragment bindings must remain legal");

    for (auto effect : {Effect::none, Effect::query, Effect::callback, Effect::readback, Effect::history,
                        Effect::publish}) {
        for (auto use : {access(0, 1, write), attachment(0, 1)}) {
            if (use.state == write)
                use.range = ImageRange{};
            auto invalid = pass(2, {use});
            invalid.effect = effect;
            invalid.program = invalid.bindingLayout = 0;
            batch = {{image(0)}, {root, invalid}};
            exactRefusal(t, batch, "Missing program or layout");
            batch.passes.back().program = 2;
            exactRefusal(t, batch, "Missing program or layout");
            batch.passes.back().bindingLayout = 2;
            t.check(t.run(batch).order.size() == 2, "Valid effect-tagged work refused");
        }
    }
    auto target = buffer(0);
    target.usages |= allow(Access::copyTarget);
    auto transfer = pass(2, {access(0, 1, copy)});
    transfer.program = transfer.bindingLayout = 0;
    transfer.effect = Effect::readback;
    t.check(t.run({{target}, {root, transfer}}).order.size() == 2,
            "An isolated transfer and empty query need no program");
}

void boundaries(Suite& t) {
    auto ext = buffer(0);
    ext.external = Boundary{7, true, write, read};
    auto host = pass(1, {access(0, 7, read, ByteRange{16, 8})});
    host.effect = Effect::callback;
    auto upload = pass(2, {access(0, 9, write, ByteRange{16, 8})}, {0});
    upload.effect = Effect::publish;
    auto readback = pass(3, {access(0, 9, read, ByteRange{16, 8})}, {1});
    readback.effect = Effect::readback;
    auto query = pass(4, {}, {2});
    query.effect = Effect::query;
    Batch b{{ext}, {host, upload, readback, query}};
    const auto current = snapshot(b);
    Spy s;
    const auto plan = record(b, {device, ticket, current}, s);
    t.check(s.callbacks == 4 && plan.returned.size() == 3, "Root effects and split external intervals");
    for (const auto& cell : plan.returned) {
        const auto range = std::get<ByteRange>(cell.range);
        t.check(cell.version.number == (range.offset == 16 ? 9u : 7u) && cell.state == read && cell.initialized,
                "External prior contents preserved outside the write");
    }
    b.passes[1].after.clear();
    t.reject(b, "ordered dependency");
    b.passes[1].after = {0};
    b.passes.push_back(pass(5, {access(0, 7, read, ByteRange{18, 1})}, {3}));
    t.reject(b, "Stale"); // Even the earlier callback and uploads must stay unencoded.
    b.passes.pop_back();
    t.check(t.run(b).order == plan.order, "Roots recover after invalid tail");
    // The next recording imports the prior output verbatim, not one guessed
    // resource-wide version for the touched and untouched data.
    ext.external = Boundary{none, false, read, read};
    for (const auto& cell : plan.returned)
        ext.external->parts.push_back({cell.range, cell.version.number});
    Batch next{{ext},
               {pass(5, {access(0, 7, read, ByteRange{0, 16}), access(0, 9, read, ByteRange{16, 8}),
                         access(0, 7, read, ByteRange{24, 40})})}};
    t.check(t.run(next).returned.size() == 3, "Round-trip imported ranges");
    auto active = snapshot(next);
    active[0].bound.external->parts.front().version++;
    t.reject(next, "changed binding", {device, ticket, active});
    auto& parts = next.resources[0].external->parts;
    parts.push_back(parts.front());
    t.reject(next, "Overlapping import");
    parts.pop_back();
    parts[0].version = none;
    t.reject(next, "Missing producer");
    parts.pop_back();
    t.reject(next, "Incomplete partitioned import");
    ext.external = Boundary{3, false, write, read};
    Batch partial{{ext}, {pass(1, {access(0, 8, write, ByteRange{0, 32})})}};
    t.reject(partial, "External read");
    partial.passes[0].uses.push_back(access(0, 9, write, ByteRange{32, 32}));
    t.check(t.run(partial).returned.size() == 2, "Full coverage from separate disjoint writes");

    const auto badSlice = [&](Range parent, Range child) {
        try {
            (void)slice(parent, child);
        } catch (const std::invalid_argument&) {
            t.check(true, "Nested range refused");
            return;
        }
        throw std::runtime_error("Nested view escaped its parent");
    };
    badSlice(ByteRange{16, 8}, ByteRange{7, 2});
    badSlice(ByteRange{16, 8}, ImageRange{});
    badSlice(ImageRange{3, 2, 5, 3, Aspect::depth}, ImageRange{0, 1, 1, 1, Aspect::stencil});
    badSlice(ImageRange{3, 2, 5, 3, Aspect::depth}, ImageRange{0, 1, 2, 2, Aspect::depth});
}
} // namespace
void exercise(Suite& t) {
    auto run = [&](const char* name, auto test) {
        std::cout << name << "... ";
        test(t);
        std::cout << "OK\n";
    };
    run("Ordering", order);
    run("Atomic ranges", atomicRanges);
    run("Domains", handles);
    run("Aliasing", aliases);
    run("Versions", versions);
    run("Subranges", subranges);
    run("Attachments", attachments);
    run("Boundaries", boundaries);
    run("Focus", focusTests);
    run("Display", displayTests);
    run("Resolve", resolveTests);
    run("Upscaling", upscaleTests);
    run("Skin light", scatterTests);
    run("Alias scopes", aliasScopes);
    run("Boundary scopes", boundaryScopes);
    run("Reader frontiers", readerFrontiers);
    run("Uniform buffers", uniforms);
    run("Pass scopes", passScopes);
}
} // namespace tests

int main() try {
    tests::Suite suite;
    tests::exercise(suite);
    std::cout << suite.checks << " checks, " << suite.refusals << " refused graphs with zero encoder calls\n";
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
