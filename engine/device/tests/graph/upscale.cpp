// SPDX-License-Identifier: MIT
#include "../../passes/upscale.hpp"
#include "../passes/recorded.hpp"
#include "fixtures.hpp"
#include <map>
#include <set>

namespace tests {
// The kept picture holds three things one after the other, and the scene draws its blended surfaces between them. Declare the
// steps for the graph from what each program binds, with that draw and the upscaler among them, and compare the order that
// follows with what the view records.
namespace {
namespace up = passes::upscale;
using up::Program, up::Resource;
using test::Recorded;
using Work = std::vector<Recorded::Recorder::Work>;
constexpr up::Extent render{70, 40};
constexpr Extent full{render.width, render.height};
constexpr Index imported = 4; // The version of what the frame has at the start, cleared masks too, or keeps from the last one.
constexpr Index at(Resource one) { return Index(one); }
constexpr int id(Resource one) { return -1 - int(one); }

struct Case {
    bool reflections, clouds, compares, gas;
};

// The steps on one side of the upscaler, with what others do between them.
struct Frame {
    Batch batch;
    std::vector<Index> steps; // The program of each pass, or none for those of others.
    std::map<Index, Index> versions;
    std::map<Index, std::vector<Index>> users; // The passes that wrote or read the present version of each.

    explicit Frame(std::span<const up::Use> outside) {
        for (Index i = 0; i < at(Resource::count); ++i) {
            const auto one = Resource(i);
            const bool numbers = one == Resource::frame || one == Resource::exposure || one == Resource::sky || one == Resource::drift;
            batch.resources.push_back(numbers ? buffer(i) : image(i, full));
            if (numbers)
                batch.resources.back().usages |= allow(Access::uniformRead);
            const auto found = std::ranges::find(outside, one, &up::Use::of);
            const auto rest = numbers ? State{Stage::fragment, Access::uniformRead, Layout::general} : fragment;
            batch.resources.back().external = found == outside.end() ? Boundary{imported, true, rest, rest}
                                                                      : Boundary{imported, true, found->outside.first, found->outside.last};
            versions[i] = imported;
        }
    }
    void add(Program program) {
        const auto& step = up::step(program);
        std::vector<Use> uses;
        for (const auto& input : step.reads) {
            const auto of = at(input.of);
            const auto use = up::state(step, input);
            if (use == up::written)
                uses.push_back(access(of, ++versions[of], use, ImageRange{}));
            else if (use.access == Access::sample)
                uses.push_back(access(of, versions[of], use, ImageRange{}));
            else
                uses.push_back(access(of, versions[of], use));
        }
        if (step.into != Resource::count)
            uses.push_back(over(step.into));
        push(Index(program), std::move(uses));
    }
    // Draws of the scene, and the upscaler.
    void blend() { push(none, {over(Resource::colour), over(Resource::motion), over(Resource::mask)}); }
    void enlarge() {
        push(none, {access(at(Resource::composed), versions[at(Resource::composed)], tests::sampled, ImageRange{}),
                    access(at(Resource::motion), versions[at(Resource::motion)], tests::sampled, ImageRange{}),
                    access(at(Resource::mask), versions[at(Resource::mask)], tests::sampled, ImageRange{}),
                    access(at(Resource::result), ++versions[at(Resource::result)], write, ImageRange{})});
    }

  private:
    Use over(Resource one) {
        auto use = attachment(at(one), versions[at(one)] + 1);
        use.previous = versions[at(one)]++, use.load = Load::load;
        return use;
    }
    void push(Index step, std::vector<Use> uses) {
        // What a pass replaces is no longer needed. The versions alone do not say so, because the images are the same.
        const auto number = Index(batch.passes.size());
        std::vector<Index> after;
        for (const auto& use : uses) {
            auto& last = users[use.version.resource];
            if (use.state == up::written || use.state == color) {
                after.insert(after.end(), last.begin(), last.end());
                last.clear();
            }
            last.push_back(number);
        }
        std::ranges::sort(after);
        const auto twice = std::ranges::unique(after);
        after.erase(twice.begin(), twice.end());
        auto p = pass(number + 1, std::move(uses), std::move(after));
        p.extent = full, p.effect = Effect::publish;
        batch.passes.push_back(std::move(p));
        steps.push_back(step);
    }
};

Frame around(const Case& of) {
    std::vector<up::Use> all(up::beforeBlends.begin(), up::beforeBlends.end());
    for (auto& use : all)
        if (const auto later = std::ranges::find(up::afterBlends, use.of, &up::Use::of); later != up::afterBlends.end())
            use.outside.last = later->outside.last, use.outside.written |= later->outside.written;
    for (auto& use : all) // The scene draws into both.
        if (use.of == Resource::colour || use.of == Resource::motion)
            use.outside.written = true;
    Frame frame(all);
    if (of.reflections)
        frame.add(Program::reflections);
    if (of.clouds)
        frame.add(Program::drift), frame.add(Program::clouds);
    if (of.compares)
        frame.add(Program::snapshot);
    frame.blend();
    if (of.compares)
        frame.add(Program::composite);
    if (of.gas)
        frame.add(Program::coverage);
    if (of.reflections)
        frame.add(Program::remember);
    return frame;
}
Frame finished(bool linear) {
    std::vector<up::Use> all(up::aroundUpscaler.begin(), up::aroundUpscaler.end());
    for (auto& use : all) // The upscaler fills one and reads the masks, which only it takes.
        use.outside.written |= use.of == Resource::result;
    all.push_back({Resource::mask, {"Upscaling masks", tests::sampled, tests::sampled}});
    Frame frame(all);
    frame.add(Program::compose), frame.enlarge(), frame.add(linear ? Program::linear : Program::display);
    return frame;
}

// What the view records for the same frame.
struct Recording {
    Recorded gpu;
    up::Programs<Recorded> programs;
    up::View<Recorded> view{gpu, programs};
    Recorded::Recorder recorder{gpu};
    up::Constants area = passes::bridge::prepare(render, render, true, true);

    Recording() {
        for (const auto some : {std::span<const Program>(up::finishes), std::span<const Program>(up::masks), std::span<const Program>(up::gas),
                                std::span<const Program>(up::clouds)})
            programs.add(gpu, some);
        view.create(true);
    }
    static Recorded::Lent lend(Resource one, State use) {
        const bool stores = use == up::written;
        return {{.id = id(one), .stored = stores ? rhi::Format::rgba16f : rhi::Format::none}, stores || use == passes::colour};
    }
    static Recorded::Target target(Resource one, rhi::Format format) { return {.id = id(one), .format = format}; }
    Work masks(const Case& of) {
        const auto mask = target(Resource::mask, rhi::Format::rg8);
        detail::HighFrame now{};
        const auto sky = [&] {
            up::View<Recorded>::CloudInputs in{.sky = {.id = id(Resource::sky)}, .high = &now, .used = {35, 20}, .active = true};
            for (unsigned i = 0; i < in.count; ++i)
                in.images[i] = {.id = id(Resource::high) - int(i)};
            return in;
        }();
        if (of.clouds) { // Of the frame before, which the clouds of this one have left.
            Recorded::Recorder before(gpu);
            if (!view.take(sky, true) || view.drift(before, lend, mask, area, true))
                throw std::runtime_error("Clouds marked something without a frame before them");
            before.done(), view.submitted(), gpu.next();
            now.ice.x = 1;
        }
        if (of.reflections)
            view.reflections(recorder, lend, mask, area);
        if (of.clouds && !(view.take(sky, true) && view.drift(recorder, lend, mask, area, false)))
            throw std::runtime_error("Clouds that moved marked nothing");
        if (of.compares)
            view.snapshot(recorder, lend, area), view.composite(recorder, lend, mask, area);
        if (of.gas) {
            detail::VolumeJob gas{};
            gas.visible = true, gas.rect = {{4, 4}, {40, 30}};
            detail::VolumeFrame smoke;
            smoke.jobs.push_back(gas);
            view.coverage(recorder, lend, mask, area, smoke);
        }
        if (of.reflections)
            view.remember(recorder, lend, target(Resource::before, rhi::Format::rgba16f), area);
        return done();
    }
    Work finish(bool linear) {
        view.compose(recorder, lend, area);
        view.finish(recorder, lend, target(Resource::shown, linear ? rhi::Format::rgba16f : rhi::Format::display), area, linear);
        return done();
    }

  private:
    Work done() {
        recorder.done();
        std::erase_if(recorder.work, [](const auto& one) { return one.kernel == "open"; }); // Of the mask, before the draws of gas.
        return std::move(recorder.work);
    }
};

// Whether the view records the steps of the graph, each with the resources that its pass there declares.
bool follows(const Work& work, std::span<const Index> order, const Frame& frame) {
    std::size_t done = 0;
    for (const auto next : order) {
        if (frame.steps[next] == none)
            continue;
        if (done == work.size() || work[done].kernel != up::step(Program(frame.steps[next])).file)
            return false;
        std::vector<int> reads, writes;
        for (const auto& use : frame.batch.passes[next].uses)
            (use.state == up::written || use.state == color ? writes : reads).push_back(id(Resource(use.version.resource)));
        auto found = work[done].reads;
        for (auto& one : found)
            one = one > 0 ? id(Resource::drift) : one; // The only one that belongs to the view.
        if (found != reads || work[done++].writes != writes)
            return false;
    }
    return done == work.size();
}

// The order follows from the resources, however the list has the passes.
void compare(Suite& t, const Frame& frame, Work work) {
    const auto plan = t.run(frame.batch);
    t.check(follows(work, plan.order, frame), "The upscaling records another order than its resources ask for");
    auto turned = frame.batch;
    const auto turn = [last = Index(turned.passes.size()) - 1](Index& one) { one = last - one; };
    std::ranges::reverse(turned.passes);
    for (auto& one : turned.passes)
        std::ranges::for_each(one.after, turn);
    auto order = t.run(turned).order;
    std::ranges::for_each(order, turn);
    // Only the gas and the reflected light that the view keeps do not need each other.
    for (std::size_t n = 1; n < order.size(); ++n)
        if (frame.steps[order[n - 1]] == Index(Program::remember) && frame.steps[order[n]] == Index(Program::coverage))
            std::swap(order[n - 1], order[n]);
    t.check(follows(work, order, frame), "The order comes from the list and not from the resources");
    for (std::size_t n = 1; n < work.size(); ++n) {
        std::swap(work[n - 1], work[n]);
        t.check(!follows(work, plan.order, frame), "A step that moved went unnoticed");
        std::swap(work[n - 1], work[n]);
    }
}

// What a list says about the frame is what the steps on that side do.
void agree(Suite& t, std::span<const up::Use> outside, std::span<const Program> programs) {
    std::map<Resource, std::vector<State>> uses;
    for (const auto program : programs) {
        const auto& step = up::step(program);
        for (const auto& input : step.reads)
            uses[input.of].push_back(up::state(step, input));
        if (step.into != Resource::count)
            uses[step.into].push_back(color);
    }
    const std::set own{Resource::frame, Resource::exposure, Resource::sky, Resource::drift, Resource::air, Resource::fibres,
                       Resource::cells, Resource::wide,     Resource::optics}; // Constants, and what the sky fills for itself.
    for (const auto& [one, states] : uses) {
        const auto found = std::ranges::find(outside, one, &up::Use::of);
        t.check((found == outside.end()) == own.contains(one), "The upscaling uses something that it does not name");
        if (found == outside.end())
            continue;
        const bool written = std::ranges::contains(states, color) || std::ranges::contains(states, up::written);
        t.check(found->outside.first == states.front() && found->outside.last == states.back() && found->outside.written == written,
                "The upscaling uses the frame in another way than it says");
    }
    for (const auto& use : outside)
        t.check(uses.contains(use.of), "The upscaling names something that it does not use");
}
} // namespace

void upscaleTests(Suite& t) {
    for (const bool reflections : {false, true})
        for (const bool clouds : {false, true})
            for (const bool gas : {false, true}) {
                const Case of{reflections, clouds, true, gas};
                compare(t, around(of), Recording().masks(of));
            }
    for (const bool linear : {false, true})
        compare(t, finished(linear), Recording().finish(linear));

    agree(t, up::beforeBlends, std::array{Program::reflections, Program::drift, Program::clouds, Program::snapshot});
    agree(t, up::afterBlends, std::array{Program::composite, Program::coverage, Program::remember});
    for (const auto shown : up::finishes)
        agree(t, up::aroundUpscaler, std::array{Program::compose, shown});

    // Without the snapshot the masks would compare with reflected light or with clouds.
    const auto without = [](Batch batch, Index gone) {
        batch.passes.erase(batch.passes.begin() + gone);
        for (auto& one : batch.passes)
            one.after.clear();
        return batch;
    };
    t.reject(without(around({true, true, true, false}).batch, 3), "Missing producer");
    // Without the upscaler there is nothing to sharpen.
    t.reject(without(finished(false).batch, 1), "Missing producer");
}
} // namespace tests
