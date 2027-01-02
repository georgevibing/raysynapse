// SPDX-License-Identifier: MIT
#include "lab.hpp"
#include <set>

namespace hardware {
namespace {
using namespace graph;
using Kind = Event::Kind;
constexpr float nothing[4]{background[0], background[1], background[2], background[3]};
constexpr Index imported = 4, written = 1;

Word word(State state) {
    switch (state.access) {
    case Access::sample: return Word::sampled;
    case Access::storageWrite: return Word::storage;
    case Access::color: return Word::color;
    case Access::copySource: return Word::copySource;
    default: throw std::logic_error("No name for this access");
    }
}
constexpr std::string_view name(Hazard hazard) {
    constexpr std::string_view names[]{"read after write", "write after read", "write after write", "layout", "alias", "handoff"};
    return names[std::size_t(hazard)];
}
bool writing(State state) { return state.access == Access::storageWrite || state.access == Access::color; }

// Real pictures under the names that the graph uses.
class Set {
  public:
    explicit Set(Lab& owner) : lab(owner) {}
    // Pictures of one allocation are places in the same memory. The rest have their own.
    Index add(Shot shot, std::optional<Boundary> external = {}, std::optional<Index> shared = {}, Bytes capacity = 0) {
        constexpr auto usages = allow(Access::sample) | allow(Access::storageWrite) | allow(Access::color) | allow(Access::copySource);
        const auto bytes = capacity ? capacity : shot->bytes;
        const auto allocation = shared ? batch.resources[*shared].allocation : allocations.create(0).id;
        batch.resources.push_back({graph::Kind::image, shot.import.handle.id, allocation, {0, bytes}, bytes, usages,
                                   {shot->extent, 1, 1, 1, 1, rhi::Aspect::color}, std::move(external)});
        shots.push_back(std::move(shot));
        return Index(shots.size() - 1);
    }
    Pass& pass(const Program& program, std::initializer_list<Index> inputs, std::initializer_list<Index> outputs) {
        auto& pass = start(program, shots[*outputs.begin()]->extent, inputs, computeRead);
        for (auto r : outputs) pass.uses.push_back({{r, written}, rhi::ImageRange{}, computeWrite});
        return pass;
    }
    Pass& draw(const Program& program, std::initializer_list<Index> inputs, Index output, Index version, Load load = Load::clear, Store store = Store::store) {
        auto& pass = start(program, shots[output]->extent, inputs, fragmentRead);
        pass.uses.push_back({{output, version}, rhi::ImageRange{}, target, load == Load::load ? version - 1 : none, load, store});
        return pass;
    }
    [[nodiscard]] std::vector<Live> live() const {
        std::vector<Live> result;
        for (const auto& resource : batch.resources) result.push_back({resource, ~Bytes{0}});
        return result;
    }
    Lab& lab;
    Batch batch;
    std::vector<Shot> shots;
    std::vector<const Program*> programs;

  private:
    Pass& start(const Program& program, rhi::Extent extent, std::initializer_list<Index> inputs, State state) {
        const auto id = Index(programs.size() + 1);
        programs.push_back(&program);
        batch.passes.push_back({{id, 0, 0}, id, 1, extent, {}, {}});
        auto& pass = batch.passes.back();
        for (auto r : inputs) {
            const auto& external = batch.resources[r].external;
            pass.uses.push_back({{r, external && external->initialized ? imported : written}, rhi::ImageRange{}, state});
        }
        return pass;
    }
    rhi::Storage<rhi::Handle<struct AllocationTag>, int> allocations{lab.bench->session};
};

// Lowers a plan. Every barrier and attachment scope comes from its edges and actions.
class Encoder {
  public:
    Encoder(const Set& owner, Frame& recording, const Mesh* triangle = nullptr, bool join = true)
        : set(owner), frame(recording), mesh(triangle), merge(join) {}

    void begin(const Batch& batch, const Plan& plan) {
        const auto count = Index(plan.order.size());
        std::vector<Index> position(batch.passes.size());
        for (Index p = 0; p < count; ++p) position[plan.order[p]] = p + 1;
        const auto at = [&](Index pass) { return pass == none ? count + 1 : position[pass]; };
        barriers.resize(count + 2);
        // Readers that follow each other in one layout share the barrier of the first.
        std::map<std::pair<Index, Index>, Index> leaders;
        std::map<Index, std::pair<Index, State>> last;
        for (Index p = 1; p <= count; ++p)
            for (const auto& use : batch.passes[plan.order[p - 1]].uses) {
                const auto r = use.version.resource;
                const auto it = last.find(r);
                const bool follows = it != last.end() && !writing(use.state) && !writing(it->second.second) && it->second.second.layout == use.state.layout;
                const auto leader = follows ? it->second.first : p;
                leaders[{r, p}] = leader;
                auto& barrier = barriers[leader][r];
                put(barrier.after, use.state);
                last.insert_or_assign(r, std::pair{leader, use.state});
            }
        for (const auto& edge : plan.edges) {
            const auto p = at(edge.after);
            const auto leader = edge.after == none ? p : leaders.at({edge.resource, p});
            auto& barrier = barriers[leader][edge.resource];
            if (edge.hazard == Hazard::alias) {
                if (leader != plan.objects[edge.resource].first) continue; // The first use took the memory over.
                barrier.prior = edge.priorResource;
            }
            put(barrier.before, edge.source);
            put(barrier.after, edge.destination);
        }
        // A write after readers also waits for the earlier writer. The barrier of the first reader has done that, and
        // the picture is in the layout of the readers.
        for (auto& row : barriers)
            for (auto& [r, barrier] : row)
                if (!std::ranges::all_of(barrier.before, writing)) std::erase_if(barrier.before, writing);
        for (Index p = 1; p <= count; ++p) {
            const auto& pass = batch.passes[plan.order[p - 1]];
            const auto* color = attachment(pass);
            if (!color) {
                steps.emplace(p, &frame.dispatch(program(pass), {(pass.extent.width + 7) / 8, (pass.extent.height + 7) / 8}, bindings(pass)));
                continue;
            }
            const auto& image = set.shots[color->version.resource];
            frame.retain(image);
            steps.emplace(p, &frame.bind(program(pass), bindings(pass)));
            const bool joins = merge && !scopes.empty() && scopes.back().last == p - 1 && scopes.back().image == &image &&
                color->load == Load::load && barriers[p].size() == 1;
            if (joins) {
                scopes.back().last = p;
                scopes.back().store = color->store;
                barriers[p].clear();
            } else {
                scopes.push_back({p, p, &image, color->load, color->store});
            }
        }
        if (mesh)
            for (const auto& words : {mesh->vertices, mesh->indices}) frame.retain(words);
        frame.seal();
        next = scopes.begin();
    }
    void encode(Index, const Pass& pass) {
        auto& list = *frame.commands;
        witness::mark(++now);
        apply(now);
        auto& step = *steps.at(now);
        if (step.encoder) return frame.run(step);
        if (next->first == now) list.begin(*next->image->object, next->load, next->store, nothing);
        auto& raster = dynamic_cast<Raster&>(*step.program->object);
        if (step.program->slots.empty()) {
            list.bind(raster, *mesh->vertices.object, sizeof(Vertex), *mesh->indices.object);
            list.drawIndexed(unsigned(order.size()));
        } else {
            list.draw(raster, frame.resolve(step.bindings));
        }
        if (next->last != now) return;
        list.end();
        ++next;
        (void)pass;
    }
    void end() {
        witness::mark(++now);
        apply(now);
    }

  private:
    struct Barrier {
        std::vector<State> before, after;
        Index prior = none;
    };
    struct Scope {
        Index first, last;
        const Shot* image;
        Load load;
        Store store;
    };
    static void put(std::vector<State>& states, State state) {
        if (std::ranges::find(states, state) == states.end()) states.push_back(state);
    }
    static const Use* attachment(const Pass& pass) {
        const auto it = std::ranges::find(pass.uses, target, &Use::state);
        return it == pass.uses.end() ? nullptr : &*it;
    }
    const Program& program(const Pass& pass) const { return *set.programs.at(pass.program - 1); }
    std::vector<Shot> bindings(const Pass& pass) const {
        std::vector<Shot> result;
        for (const auto& use : pass.uses)
            if (use.state != target) result.push_back(set.shots[use.version.resource]);
        return result;
    }
    void apply(Index p) {
        for (const auto& [r, barrier] : barriers[p]) {
            auto& picture = *set.shots[r].object;
            if (barrier.prior == none) frame.commands->transition(picture, barrier.before, barrier.after);
            else if (set.lab.bench->shares()) frame.commands->alias(*set.shots[barrier.prior].object, barrier.before, picture, barrier.after);
        }
    }
    const Set& set;
    Frame& frame;
    const Mesh* mesh;
    bool merge;
    std::vector<std::map<Index, Barrier>> barriers; // By position, then by resource.
    std::map<Index, Frame::Step*> steps;
    std::vector<Scope> scopes;
    std::vector<Scope>::iterator next;
    Index now = 0;
};

Plan record(const Set& set, Frame& frame, const Mesh* mesh = nullptr, bool merge = true) {
    Encoder encoder(set, frame, mesh, merge);
    const auto live = set.live();
    return graph::record(set.batch, {set.lab.domain(), 1, live}, encoder);
}

// The same passes on the CPU, in the order of the plan.
std::map<Index, Pixels> simulate(const Set& set, const Plan& plan, std::map<Index, Pixels> pictures) {
    for (auto index : plan.order) {
        const auto& pass = set.batch.passes[index];
        std::vector<const Pixels*> inputs;
        for (const auto& use : pass.uses)
            if (!writing(use.state)) inputs.push_back(&pictures.at(use.version.resource));
        std::vector<std::pair<Index, Pixels>> results;
        for (const auto& use : pass.uses)
            if (writing(use.state)) results.emplace_back(use.version.resource, expected(inputs, pass.extent, unsigned(results.size())));
        for (auto& [r, pixels] : results) pictures.insert_or_assign(r, std::move(pixels));
    }
    return pictures;
}

struct Programs {
    explicit Programs(Lab& lab)
        : seed(lab.kernel("mix-0-1", 0, 1, 0)), one(lab.kernel("mix-1-1", 1, 1, 0)), half(lab.kernel("mix-2-2", 2, 2, 0)),
          gather(lab.kernel("mix-5-2", 5, 2, 0)), compose(lab.raster("full-vs", "compose-ps", 6, false)) {}
    Program seed, one, half, gather, compose;
};
constexpr rhi::Groups groups(rhi::Extent size) { return {(size.width + 7) / 8, (size.height + 7) / 8}; }
// Fill a picture before the graph and leave it in the state in which the graph takes it.
void fill(Frame& frame, const Program& program, std::vector<Shot> shots, State state) {
    auto& step = frame.dispatch(program, groups(shots.back()->extent), shots);
    frame.seal();
    change(*frame.commands, *shots.back().object, {}, computeWrite);
    frame.run(step);
    change(*frame.commands, *shots.back().object, computeWrite, state);
}

// Eight passes over twelve pictures with odd sizes, five levels of reuse and one full-screen pass at the end.
struct Focus {
    enum : Index { scene, feedback, output, level0, level1, level2, level3, shares, ranges, reach, behind, front, count };
    static constexpr rhi::Extent full{307, 209}, layer{154, 105}, grid{10, 7};
    static constexpr std::array<rhi::Extent, count> sizes{full, full, full, layer, rhi::Extent{77, 53}, rhi::Extent{39, 27}, rhi::Extent{20, 14}, layer, grid, grid, layer, layer};

    Focus(Lab& lab, const Programs& programs) : set(lab), first(lab), second(lab), third(lab) {
        for (Index i = 0; i < count; ++i) {
            std::optional<Boundary> external;
            if (i == scene) external = Boundary{imported, true, target, target, {}};
            if (i == feedback) external = Boundary{imported, true, fragmentRead, fragmentRead, {}};
            if (i == output) external = Boundary{2, false, target, fragmentRead, {}};
            set.add(lab.shot(sizes[i]), external);
        }
        fill(first, programs.seed, {set.shots[scene]}, computeRead);
        first.submit();
        fill(second, programs.one, {set.shots[scene], set.shots[feedback]}, fragmentRead);
        change(*second.commands, *set.shots[scene].object, computeRead, target);
        second.submit();
        third.retain(set.shots[output]);
        third.seal();
        change(*third.commands, *set.shots[output].object, {}, target);
        third.submit();

        set.pass(programs.half, {scene, feedback}, {level0, shares});
        set.pass(programs.one, {level0}, {level1});
        set.pass(programs.one, {level1}, {level2});
        set.pass(programs.one, {level2}, {level3});
        set.pass(programs.one, {level0}, {ranges});
        set.pass(programs.one, {ranges}, {reach});
        set.pass(programs.gather, {level0, level1, level2, level3, reach}, {behind, front});
        set.draw(programs.compose, {behind, front, reach, feedback, shares, level0}, output, 3).effect = Effect::publish;
    }
    [[nodiscard]] bool ready() { return third.retire() && second.retire() && first.retire(); }
    [[nodiscard]] Pixels wanted(const Plan& plan) const {
        std::map<Index, Pixels> pictures;
        pictures[scene] = expected({}, full);
        const Pixels* const input[]{&pictures[scene]};
        pictures[feedback] = expected(input, full);
        return simulate(set, plan, std::move(pictures)).at(output);
    }
    Data capture(Frame& frame) const {
        change(*frame.commands, *set.shots[output].object, fragmentRead, copyFrom);
        return frame.capture(set.shots[output]);
    }
    Set set;
    Frame first, second, third;
};

// Native calls by position. Position 0 holds what came before the first pass.
std::vector<std::vector<Event>> split(std::span<const Event> events) {
    std::vector<std::vector<Event>> parts(1);
    for (const auto& event : events)
        if (event.kind == Kind::mark) parts.resize(event.x + 1);
        else parts.back().push_back(event);
    return parts;
}
bool commands(const Event& event) { return event.kind != Kind::create && event.kind != Kind::destroy && event.kind != Kind::allocate && event.kind != Kind::free && event.kind != Kind::mark; }

Task explicitOrder(bool control) {
    Lab lab;
    const Programs programs(lab);
    Focus planned(lab, programs), manual(lab, programs);
    Frame a(lab), b(lab);
    (void)witness::take();
    const auto plan = record(planned.set, a);
    const auto left = planned.capture(a);
    a.submit();
    const auto automatic = witness::take();

    // The same work as a host would write it out, without a graph.
    const auto& s = manual.set.shots;
    using F = Focus;
    auto& half = b.dispatch(programs.half, {20, 14}, {{s[F::scene], s[F::feedback], s[F::level0], s[F::shares]}});
    auto& down1 = b.dispatch(programs.one, {control ? 9u : 10u, 7}, {{s[F::level0], s[F::level1]}});
    auto& down2 = b.dispatch(programs.one, {5, 4}, {{s[F::level1], s[F::level2]}});
    auto& down3 = b.dispatch(programs.one, {3, 2}, {{s[F::level2], s[F::level3]}});
    auto& tiles = b.dispatch(programs.one, {2, 1}, {{s[F::level0], s[F::ranges]}});
    auto& spread = b.dispatch(programs.one, {2, 1}, {{s[F::ranges], s[F::reach]}});
    auto& gather = b.dispatch(programs.gather, {20, 14}, {{s[F::level0], s[F::level1], s[F::level2], s[F::level3], s[F::reach], s[F::behind], s[F::front]}});
    auto& compose = b.bind(programs.compose, {{s[F::behind], s[F::front], s[F::reach], s[F::feedback], s[F::shares], s[F::level0]}});
    b.retain(s[F::output]);
    b.seal();
    auto& list = *b.commands;
    const auto fresh = [&](Index r) { change(list, *s[r].object, {}, computeWrite); };
    const auto read = [&](Index r, State state) { change(list, *s[r].object, computeWrite, state); };
    const State both[]{computeRead, fragmentRead};
    const auto readBoth = [&](Index r) { list.transition(*s[r].object, {&computeWrite, 1}, both); };
    change(list, *s[F::scene].object, target, computeRead);
    list.transition(*s[F::feedback].object, {&fragmentRead, 1}, both);
    fresh(F::level0);
    fresh(F::shares);
    b.run(half);
    readBoth(F::level0);
    fresh(F::level1);
    b.run(down1);
    read(F::level1, computeRead);
    fresh(F::level2);
    b.run(down2);
    read(F::level2, computeRead);
    fresh(F::level3);
    b.run(down3);
    fresh(F::ranges);
    b.run(tiles);
    read(F::ranges, computeRead);
    fresh(F::reach);
    b.run(spread);
    read(F::level3, computeRead);
    readBoth(F::reach);
    fresh(F::behind);
    fresh(F::front);
    b.run(gather);
    change(list, *s[F::output].object, target, target);
    read(F::shares, fragmentRead);
    read(F::behind, fragmentRead);
    read(F::front, fragmentRead);
    list.begin(*s[F::output].object, Load::clear, Store::store, nothing);
    list.draw(dynamic_cast<Raster&>(*programs.compose.object), b.resolve(compose.bindings));
    list.end();
    change(list, *s[F::scene].object, computeRead, target);
    change(list, *s[F::feedback].object, computeRead, fragmentRead);
    change(list, *s[F::output].object, target, fragmentRead);
    const auto right = manual.capture(b);
    b.submit();
    const auto direct = witness::take();

    // Number the objects by first use and sort barriers that stand next to each other.
    const auto normal = [](std::vector<Event> events, const Set& set) {
        std::erase_if(events, [](const Event& e) { return !commands(e); });
        std::map<std::uint64_t, std::uint64_t> names;
        for (Index i = 0; i < set.shots.size(); ++i) names[set.shots[i].number] = i + 1;
        for (auto& event : events)
            for (auto* id : {&event.object, &event.other})
                if (*id) *id = names.contains(*id) ? names.at(*id) : 1000;
        for (auto it = events.begin(); it != events.end();) {
            const auto end = std::find_if(it, events.end(), [](const Event& e) { return e.kind != Kind::transition; });
            std::sort(it, end, [](const Event& x, const Event& y) { return x.object < y.object; });
            it = end == events.end() ? end : end + 1;
        }
        return events;
    };
    const auto x = normal(automatic, planned.set), y = normal(direct, manual.set);
    for (std::size_t i = 0; i < std::max(x.size(), y.size()); ++i) {
        const auto same = i < x.size() && i < y.size() && x[i].kind == y[i].kind && x[i].object == y[i].object && x[i].other == y[i].other &&
            x[i].before == y[i].before && x[i].after == y[i].after && x[i].x == y[i].x && x[i].y == y[i].y && x[i].z == y[i].z && x[i].bytes == y[i].bytes;
        if (!same) {
            const auto show = [&](const std::vector<Event>& list) {
                if (i >= list.size()) return std::string("nothing");
                const auto& e = list[i];
                return std::string(text(e.kind)) + " of " + std::to_string(e.object) + " " + std::string(text(e.before)) + ">" + std::string(text(e.after))
                    + " " + std::to_string(e.x) + "," + std::to_string(e.y) + "," + std::to_string(e.z);
            };
            throw std::runtime_error("Commands differ at " + std::to_string(i) + ": graph " + show(x) + ", by hand " + show(y));
        }
    }
    while (!planned.ready() || !manual.ready() || !a.retire() || !b.retire()) co_yield 0;
    std::vector<std::byte> bytes(std::size_t(left->bytes)), other(bytes.size());
    while (!lab.bench->read(*left.object, bytes)) co_yield 0;
    while (!lab.bench->read(*right.object, other)) co_yield 0;
    const auto pixels = tight(Focus::full, bytes);
    compare("Focus by graph", planned.wanted(plan), pixels.bytes);
    require(pixels.bytes == tight(Focus::full, other).bytes, "The pictures of the graph and the explicit order differ");
    save("graph-focus.rgba", pixels.bytes);
    std::cout << x.size() << " native commands and every pixel match the explicit order\n";
}

Task firstLast(bool control) {
    Lab lab;
    const Programs programs(lab);
    Focus focus(lab, programs);
    Frame frame(lab);
    (void)witness::take();
    const auto plan = record(focus.set, frame);
    auto parts = split(witness::take());
    const auto end = Index(plan.order.size()) + 1;
    require(parts.size() == end + 1, "Missing position in the native commands");
    if (control) std::erase_if(parts[end - 1], [&](const Event& e) { return e.object == focus.set.shots[Focus::shares].number; });
    for (Index r = 0; r < Focus::count; ++r) {
        Lifetime seen;
        const auto include = [&](Index p) {
            seen.first = std::min(seen.first, p);
            seen.last = std::max(seen.last, p);
        };
        // The caller made imports before the batch and holds them after it.
        if (focus.set.batch.resources[r].external) include(0), include(end);
        for (Index p = 0; p < parts.size(); ++p)
            for (const auto& event : parts[p])
                if (event.object == focus.set.shots[r].number && (event.kind == Kind::use || event.kind == Kind::begin)) include(p);
        const auto [first, last] = plan.objects[r];
        std::cout << "Picture " << r << " planned " << first << ".." << last << " native " << seen.first << ".." << seen.last << '\n';
        require(seen == plan.objects[r], "Lifetime of picture " + std::to_string(r) + " differs");
    }
    frame.submit();
    while (!focus.ready() || !frame.retire()) co_yield 0;
}

// Pictures that take turns in the same memory. A browser cannot do that, so the picture itself is used again.
struct Place {
    std::shared_ptr<Block> block;
    std::shared_ptr<Picture> picture;
};
Shot put(Lab& lab, Place& place, rhi::Extent extent) {
    if (!lab.bench->shares()) {
        if (!place.picture) place.picture = lab.bench->picture(extent);
        return lab.shot(place.picture);
    }
    if (!place.block) place.block = lab.bench->block(lab.bench->need(extent));
    return lab.shot(lab.bench->picture(extent, place.block, 0));
}
constexpr Boundary result{2, false, computeWrite, copyFrom, {}};

Task peak(bool control) {
    Lab lab;
    const Programs programs(lab);
    constexpr rhi::Extent size{307, 209};
    const auto need = lab.bench->need(size);
    (void)witness::take();
    Set set(lab);
    Place odd, even, last;
    std::array<Place, 4> own;
    std::vector<Index> chain;
    for (Index i = 0; i < 4; ++i) {
        auto& place = control ? own[i] : i % 2 ? even : odd;
        const auto shared = i >= 2 ? std::optional(chain[i - 2]) : std::nullopt;
        chain.push_back(set.add(put(lab, place, size), {}, shared, need));
    }
    const auto output = set.add(put(lab, last, size), result, {}, need);
    const auto made = witness::take();
    set.pass(programs.seed, {}, {chain[0]});
    for (Index i = 1; i < 4; ++i) set.pass(programs.one, {chain[i - 1]}, {chain[i]});
    set.pass(programs.one, {chain[3]}, {output}).effect = Effect::publish;

    Bytes bytes = 0;
    for (const auto& event : made)
        if (event.kind == Kind::allocate) bytes += event.bytes;
    const auto live = set.live();
    const auto plan = compile(set.batch, {lab.domain(), 1, live});
    std::cout << "Planned peak " << plan.peakBytes << " bytes, native " << bytes << " bytes in " << count(made, Kind::allocate)
              << " allocations, separate pictures " << 5 * need << " bytes\n";
    require(bytes == plan.peakBytes, "Native allocations differ from the planned peak");
    require(plan.peakBytes == 3 * need, "The plan did not reuse memory");
    Frame frame(lab);
    change(*frame.commands, *set.shots[output].object, {}, computeWrite);
    record(set, frame);
    const auto readback = frame.capture(set.shots[output]);
    frame.submit();
    while (!frame.retire()) co_yield 0;
    std::vector<std::byte> data(std::size_t(readback->bytes));
    while (!lab.bench->read(*readback.object, data)) co_yield 0;
    const auto pixels = tight(size, data);
    compare("Chain", simulate(set, plan, {}).at(output), pixels.bytes);
    save("graph-peak.rgba", pixels.bytes);
}

Task barriers(bool control) {
    Lab lab;
    const Programs programs(lab);
    Focus focus(lab, programs);
    Frame frame(lab);
    (void)witness::take();
    const auto plan = record(focus.set, frame);
    const auto count = Index(plan.order.size());
    witness::mark(count + 2);
    const auto output = focus.capture(frame);
    auto parts = split(witness::take());
    require(parts.size() == count + 3, "Missing position in the native commands");
    parts.pop_back(); // The copy for this check is no part of the graph.
    std::vector<Index> position(count);
    for (Index p = 0; p < count; ++p) position[plan.order[p]] = p + 1;
    const bool native = lab.bench->shares();
    const auto kind = native ? Kind::transition : Kind::use;
    if (control) {
        auto& part = parts[position[1]];
        part.erase(std::ranges::find_if(part, [&](const Event& e) { return e.kind == kind && e.object == focus.set.shots[Focus::level0].number; }));
    }
    using Found = std::pair<Index, std::size_t>;
    std::set<Found> explained;
    for (const auto& edge : plan.edges) {
        const auto from = edge.before == none ? 0 : position[edge.before], to = edge.after == none ? count + 1 : position[edge.after];
        const auto number = focus.set.shots[edge.resource].number;
        std::string found;
        // A native barrier belongs to the edge if it stands after the earlier pass and not after the later one.
        for (Index p = from + 1; p <= to && found.empty(); ++p)
            for (std::size_t i = 0; i < parts[p].size(); ++i) {
                const auto& e = parts[p][i];
                // In a browser the attachment of a render pass is a usage scope too.
                const bool drawn = !native && e.kind == Kind::begin && word(edge.destination) == Word::color;
                if (e.object != number || (!drawn && (e.kind != kind || e.after != word(edge.destination)))) continue;
                if (native && e.before != word(edge.source)) continue;
                if (!native && p != to) continue;
                explained.insert({p, i});
                found = (native ? "barrier " : "usage scope ") + std::string(text(native ? e.before : word(edge.source))) + ">" + std::string(text(word(edge.destination))) + " at " + std::to_string(p);
                break;
            }
        // A browser sees the return of a picture only at its next use. Direct3D 12 has one state for all readers.
        const bool reads = word(edge.source) == Word::sampled && word(edge.destination) == Word::sampled;
        const bool same = word(edge.source) == word(edge.destination) && edge.source.access == Access::color;
        if (found.empty() && !native && edge.after == none) found = "left to the next usage scope";
        if (found.empty() && native && reads) found = "one state for all readers";
        if (found.empty() && native && same) found = "one state for a target";
        std::cout << "Edge " << from << ">" << to << " picture " << edge.resource << ' ' << name(edge.hazard) << ' ' << text(word(edge.source)) << ">"
                  << text(word(edge.destination)) << " | " << (found.empty() ? "missing" : found) << '\n';
        require(!found.empty(), "No native barrier for edge " + std::to_string(from) + ">" + std::to_string(to) + " of picture " + std::to_string(edge.resource));
    }
    std::size_t first = 0;
    if (native)
        for (Index p = 1; p < parts.size(); ++p)
            for (std::size_t i = 0; i < parts[p].size(); ++i) {
                const auto& e = parts[p][i];
                if (e.kind != kind || explained.contains({p, i})) continue;
                // Only the first use of a transient picture has no edge.
                const auto r = Index(std::ranges::find(focus.set.shots, e.object, &Shot::number) - focus.set.shots.begin());
                require(e.before == Word::none && r < Focus::count && plan.objects[r].first == p, "A native barrier without an edge at " + std::to_string(p));
                ++first;
            }
    std::cout << plan.edges.size() << " edges have a native counterpart, " << first << " barriers start a transient picture\n";
    frame.submit();
    while (!focus.ready() || !frame.retire()) co_yield 0;
    std::vector<std::byte> bytes(std::size_t(output->bytes));
    while (!lab.bench->read(*output.object, bytes)) co_yield 0;
    const auto pixels = tight(Focus::full, bytes);
    compare("Focus", focus.wanted(plan), pixels.bytes);
    save("graph-barriers.rgba", pixels.bytes);
}

Task rejected(bool control) {
    Lab lab;
    const Programs programs(lab);
    Focus focus(lab, programs);
    const auto good = focus.set.batch;
    auto bindings = focus.set.live();
    const auto domain = lab.domain();
    Frame frame(lab);
    (void)witness::take();
    const auto attempt = [&](const std::string& what, const Batch& batch, Current now) {
        Encoder encoder(focus.set, frame);
        const auto reason = refused<std::invalid_argument>([&] { (void)graph::record(batch, now, encoder); }, "Accepted a rejected graph: " + what);
        const auto events = witness::take();
        require(events.empty(), "A rejected graph made " + std::to_string(events.size()) + " native calls");
        std::cout << "Without a native call, " << what << ": " << reason << '\n';
    };
    auto bad = good;
    if (!control) bad.passes[7].uses[0].version.number = 8;
    attempt("missing producer", bad, {domain, 1, bindings});
    bad = good;
    bad.passes[1].after.push_back(3);
    attempt("cycle", bad, {domain, 1, bindings});
    bad = good;
    bad.resources[Focus::output].shape.extent.width -= 1;
    auto smaller = bindings;
    smaller[Focus::output].bound = bad.resources[Focus::output];
    attempt("wrong extent", bad, {domain, 1, smaller});
    auto replaced = bindings;
    ++replaced[Focus::feedback].bound.object.generation;
    attempt("replaced picture", good, {domain, 1, replaced});
    bad = good;
    bad.resources[Focus::level1].allocation = bad.resources[Focus::level0].allocation;
    bad.resources[Focus::level1].capacity = bad.resources[Focus::level0].capacity;
    auto shared = bindings;
    shared[Focus::level1].bound = bad.resources[Focus::level1];
    attempt("shared memory in use", bad, {domain, 1, shared});
    // The same recording takes the corrected graph.
    const auto plan = record(focus.set, frame);
    const auto output = focus.capture(frame);
    frame.submit();
    require(count(witness::take(), Kind::dispatch) == 7, "The corrected graph did not run");
    while (!focus.ready() || !frame.retire()) co_yield 0;
    std::vector<std::byte> bytes(std::size_t(output->bytes));
    while (!lab.bench->read(*output.object, bytes)) co_yield 0;
    const auto pixels = tight(Focus::full, bytes);
    compare("Focus", focus.wanted(plan), pixels.bytes);
    save("graph-rejected.rgba", pixels.bytes);
}

// Three pictures in a row. The last one is read back.
struct Row {
    Row(Lab& lab, const Programs& programs, rhi::Extent extent) : size(extent), set(lab), frame(lab) {
        const auto first = set.add(lab.shot(size)), second = set.add(lab.shot(size)), output = set.add(lab.shot(size), result);
        for (const auto& shot : set.shots) numbers.push_back(shot.number);
        set.pass(programs.seed, {}, {first});
        set.pass(programs.one, {first}, {second});
        set.pass(programs.one, {second}, {output}).effect = Effect::publish;
        change(*frame.commands, *set.shots[output].object, {}, computeWrite);
        plan = record(set, frame);
        wanted = simulate(set, plan, {}).at(output);
        readback = frame.capture(set.shots[output]);
        frame.submit();
    }
    // The caller releases its pictures. Only the submission still references them.
    void drop() {
        for (const auto& shot : set.shots) set.lab.release(shot);
        set.shots.clear();
    }
    [[nodiscard]] std::size_t gone(std::span<const Event> events) const {
        return std::size_t(std::ranges::count_if(events, [&](const Event& e) { return e.kind == Kind::destroy && std::ranges::find(numbers, e.object) != numbers.end(); }));
    }
    rhi::Extent size;
    Set set;
    Frame frame;
    Plan plan;
    Pixels wanted;
    Data readback;
    std::vector<std::uint64_t> numbers;
};

Task resize(bool control) {
    Lab lab;
    const Programs programs(lab);
    witness::hold();
    Row before(lab, programs, {127, 73});
    if (control) witness::open();
    std::vector<rhi::Identity> old;
    for (const auto& shot : before.set.shots) old.push_back(shot.import.handle.id);
    const auto batch = before.set.batch;
    before.drop();
    for (unsigned i = 0; i < 50; ++i) {
        const bool done = lab.bench->completed() >= before.frame.serial;
        if (done) witness::open();
        require(!done, "The earlier submission was not pending");
        co_yield 0;
    }
    (void)witness::take();
    Row after(lab, programs, {201, 111});
    // New pictures sit in the old slots. The batch of the old size must not reach them.
    const auto live = after.set.live();
    std::size_t reused = 0;
    for (const auto& shot : after.set.shots) reused += std::size_t(std::ranges::count(old, shot.import.handle.id.slot, &rhi::Identity::slot));
    const auto reason = refused<std::invalid_argument>([&] { (void)compile(batch, {lab.domain(), 2, live}); }, "Accepted pictures of another size");
    require(reused == 3 && !before.gone(witness::take()), "A pending picture was destroyed or its slot not reused");
    std::cout << "Replaced " << reused << " pictures of " << size(before.size) << " with " << size(after.size) << " while the old frame was pending\n"
              << "Old batch refused: " << reason << '\n';
    witness::open();
    while (!before.frame.retire()) co_yield 0;
    require(before.gone(witness::take()) == 3, "The old pictures outlived their submission");
    while (!after.frame.retire()) co_yield 0;
    for (const auto* row : {&before, &after}) {
        std::vector<std::byte> bytes(std::size_t(row->readback->bytes));
        while (!lab.bench->read(*row->readback.object, bytes)) co_yield 0;
        const auto pixels = tight(row->size, bytes);
        compare(size(row->size), row->wanted, pixels.bytes);
        save(row == &before ? "graph-resize-old.rgba" : "graph-resize-new.rgba", pixels.bytes);
    }
}

Task aliasing(bool control) {
    Lab lab;
    const Programs programs(lab);
    constexpr rhi::Extent size{154, 105};
    (void)witness::take();
    Set set(lab);
    Place shared, other;
    const auto early = set.add(put(lab, shared, size), {}, {}, lab.bench->need(size));
    const auto late = set.add(put(lab, control ? other : shared, size), {}, early, lab.bench->need(size));
    const auto created = count(witness::take(), Kind::allocate);
    const auto one = set.add(lab.shot(size), result), two = set.add(lab.shot(size), result);
    set.pass(programs.seed, {}, {early});
    set.pass(programs.one, {early}, {one}).effect = Effect::publish;
    set.pass(programs.one, {one}, {late}).after = {1}; // Other pixels than the early one.
    set.pass(programs.one, {late}, {two}).effect = Effect::publish;
    Frame frame(lab);
    for (auto r : {one, two}) change(*frame.commands, *set.shots[r].object, {}, computeWrite);
    (void)witness::take();
    const auto plan = record(set, frame);
    const auto events = witness::take();
    const auto planned = std::ranges::count(plan.edges, Hazard::alias, &Edge::hazard);
    const auto native = count(events, Kind::alias);
    require(planned > 0 && created == 1, "The two pictures do not share one allocation");
    if (lab.bench->shares()) {
        const auto it = std::ranges::find(events, Kind::alias, &Event::kind);
        require(native == 1 && it->object == set.shots[late].number && it->other == set.shots[early].number, "No native alias between the two pictures");
        std::cout << planned << " planned alias edges, 1 native aliasing barrier in 1 allocation\n";
    } else {
        require(!native && set.shots[late].number == set.shots[early].number, "A browser cannot alias memory");
        std::cout << planned << " planned alias edges, WebGPU reuses 1 picture and does not alias memory\n";
    }
    const auto left = frame.capture(set.shots[one]), right = frame.capture(set.shots[two]);
    frame.submit();
    while (!frame.retire()) co_yield 0;
    const auto wanted = simulate(set, plan, {});
    require(wanted.at(early).bytes != wanted.at(late).bytes, "Both pictures in the allocation are the same");
    for (const auto& [readback, r, file] : {std::tuple{left, one, "graph-alias-early.rgba"}, std::tuple{right, two, "graph-alias-late.rgba"}}) {
        std::vector<std::byte> bytes(std::size_t(readback->bytes));
        while (!lab.bench->read(*readback.object, bytes)) co_yield 0;
        const auto pixels = tight(size, bytes);
        compare(file, wanted.at(r), pixels.bytes);
        save(file, pixels.bytes);
    }
}

Task attachments(bool control) {
    Lab lab;
    const Programs programs(lab);
    const auto triangle = lab.raster("attributes-vs", "indexed-ps", 0, true);
    const Mesh mesh(lab);
    constexpr rhi::Extent size{127, 73};
    Set set(lab);
    const auto image = set.add(lab.shot(size), Boundary{2, false, target, copyFrom, {}});
    const auto copy = set.add(lab.shot(size), result), scratch = set.add(lab.shot(size));
    set.draw(triangle, {}, image, 3);
    set.draw(triangle, {}, image, 4, Load::load); // Same target, nothing between. One native scope can hold both.
    set.pass(programs.one, {image}, {copy}).uses[0].version.number = 4;
    set.draw(triangle, {}, image, 5, Load::load);
    set.draw(triangle, {}, scratch, 1, Load::clear, Store::discard);
    // The explicit dependency stands for the read of version 4 before version 5.
    set.batch.passes[3].after = {2};
    Frame frame(lab);
    change(*frame.commands, *set.shots[image].object, {}, target);
    change(*frame.commands, *set.shots[copy].object, {}, computeWrite);
    (void)witness::take();
    const auto plan = record(set, frame, &mesh, !control);
    const auto events = witness::take();
    const auto left = frame.capture(set.shots[image]), right = frame.capture(set.shots[copy]);
    frame.submit();

    struct Wanted {
        Index picture;
        unsigned load, store, draws;
    };
    constexpr Wanted wanted[]{{0, 1, 0, 2}, {0, 0, 0, 1}, {2, 1, 1, 1}};
    const auto scopes = count(events, Kind::begin);
    require(scopes == 3, "Expected 3 native scopes and got " + std::to_string(scopes));
    std::size_t i = 0;
    for (auto it = events.begin(); it != events.end(); ++it) {
        if (it->kind != Kind::begin) continue;
        const auto stop = std::find_if(it, events.end(), [](const Event& e) { return e.kind == Kind::end; });
        const auto draws = unsigned(std::count_if(it, stop, [](const Event& e) { return e.kind == Kind::draw; }));
        const auto& [picture, loads, stores, triangles] = wanted[i++];
        constexpr const char* names[2][3]{{"load", "clear", "discard"}, {"store", "discard", ""}};
        std::cout << "Scope " << i << " picture " << picture << " planned " << names[0][loads] << ' ' << names[1][stores] << ", native "
                  << names[0][it->x] << ' ' << names[1][it->y] << " with " << draws << " draws\n";
        require(it->object == set.shots[picture].number && it->x == loads && it->y == stores && draws == triangles, "A native scope differs from the plan");
    }
    while (!frame.retire()) co_yield 0;
    std::vector<std::byte> bytes(std::size_t(left->bytes));
    while (!lab.bench->read(*left.object, bytes)) co_yield 0;
    const auto pixels = tight(size, bytes);
    compare(Case{size, true, "scopes"}, pixels.bytes);
    while (!lab.bench->read(*right.object, bytes)) co_yield 0;
    const Pixels* const source[]{&pixels};
    const auto copied = tight(size, bytes);
    compare("Read between scopes", expected(source, size), copied.bytes);
    save("graph-scopes.rgba", pixels.bytes);
    save("graph-scopes-copy.rgba", copied.bytes);
    (void)plan;
}

Task inFlight(bool control) {
    Lab lab;
    const Programs programs(lab);
    witness::hold();
    Row first(lab, programs, {127, 73}), second(lab, programs, {154, 105});
    first.drop();
    second.drop();
    (void)witness::take();
    for (unsigned i = 0; i < 50; ++i) {
        require(!first.frame.retire(), "Completed while the queue was held");
        co_yield 0;
    }
    require(!first.gone(witness::take()), "Destroyed a picture of a pending frame");
    witness::open(control ? 2 : 1);
    while (!first.frame.retire()) co_yield 0;
    for (unsigned i = 0; i < 50; ++i) {
        const bool early = second.frame.retire();
        if (early) witness::open();
        require(!early, "The second frame completed with the first");
        co_yield 0;
    }
    const auto middle = witness::take();
    require(first.gone(middle) == 3 && !second.gone(middle), "The first completion released the wrong pictures");
    std::cout << "Two frames pending, the first completion released " << first.gone(middle) << " pictures of its own and none of the next\n";
    witness::open();
    while (!second.frame.retire()) co_yield 0;
    require(second.gone(witness::take()) == 3, "The second completion released the wrong pictures");
    for (const auto* row : {&first, &second}) {
        std::vector<std::byte> bytes(std::size_t(row->readback->bytes));
        while (!lab.bench->read(*row->readback.object, bytes)) co_yield 0;
        const auto pixels = tight(row->size, bytes);
        compare(size(row->size), row->wanted, pixels.bytes);
        save(row == &first ? "graph-flight-first.rgba" : "graph-flight-second.rgba", pixels.bytes);
    }
}
} // namespace

std::span<const Mode> graphModes() {
    static constexpr Mode modes[]{
        {"graph-match-explicit", explicitOrder}, {"graph-first-last", firstLast}, {"graph-peak", peak},
        {"graph-barriers", barriers}, {"graph-no-write-rejected", rejected}, {"graph-resize", resize},
        {"graph-aliasing", aliasing}, {"graph-attachment-scope", attachments}, {"graph-resources-in-flight", inFlight},
    };
    return modes;
}
} // namespace hardware
