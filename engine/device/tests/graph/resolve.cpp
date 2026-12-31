// SPDX-License-Identifier: MIT
#include "../../passes/resolve.hpp"
#include "../passes/recorded.hpp"
#include "fixtures.hpp"
#include <map>

namespace tests {
// The scene draws a foreground into the images that the resolve has read, and that goes over the resolved picture. Declare the
// three steps for the graph from what each program binds, and compare the order that follows with what the pass records.
namespace {
namespace rs = passes::resolve;
using rs::Into, rs::Look, rs::Program, rs::Resource;
using test::Recorded;
using Work = std::vector<Recorded::Recorder::Work>;
constexpr Extent full{70, 40};
constexpr Index imported = 4; // The version of what an earlier frame, or the rest of this one, left.
constexpr Index at(Resource one) { return Index(one); }
constexpr Index written = at(Resource::count), shown = written + 1; // The two colours.

struct Frame {
    Batch batch;
    std::vector<Index> steps; // The step of each pass, or none for that of the scene.
    std::map<Index, Index> versions;

    Frame(const Look& look, Into into, bool foreground) {
        const auto colours = rs::colours(foreground);
        for (Index i = 0; i <= shown; ++i) {
            const bool numbers = i == at(Resource::frame) || i == at(Resource::prior) || i == at(Resource::next) || i == at(Resource::exposure);
            const bool drawn = i == at(Resource::scene) || i == at(Resource::motion);
            batch.resources.push_back(numbers ? buffer(i) : image(i, full, drawn ? look.samples : 1));
            if (i == at(Resource::frame))
                batch.resources.back().usages |= allow(Access::uniformRead);
            const auto& out = i < written ? rs::outside[i] : colours[i - written];
            batch.resources.back().external = Boundary{imported, !out.written, out.first, out.last};
            versions[i] = imported;
        }
        add(Index(Program::resolve), look, into);
        if (!foreground)
            return;
        std::vector<Use> uses;
        for (const auto image : {Resource::scene, Resource::motion})
            uses.push_back(attachment(at(image), ++versions[at(image)]));
        push(none, std::move(uses), {0}); // The resolve reads what this replaces.
        add(Index(Program::foreground), look, into);
    }

  private:
    void add(Index number, const Look& look, Into into) {
        const auto& step = rs::steps[number];
        const bool over = step.program == Program::foreground;
        std::vector<Use> uses;
        for (const auto& input : step.reads) {
            if (!rs::holds(input.when, look, into))
                continue;
            // The foreground tests the picture that the resolve wrote just now.
            const auto one = over && input.of == Resource::picture ? written : at(input.of);
            if (input.slot.block)
                uses.push_back(access(one, versions[one], rs::constants));
            else if (input.slot.access == rhi::BindingAccess::sample)
                uses.push_back(access(one, versions[one], fragment, ImageRange{}));
            else if (input.slot.access == rhi::BindingAccess::storageRead)
                uses.push_back(access(one, versions[one], rs::numbers));
            else
                uses.push_back(access(one, ++versions[one], rs::stored));
        }
        if (!over)
            uses.push_back(attachment(written, ++versions[written]));
        if (into != Into::history) {
            auto use = attachment(shown, versions[shown] + 1);
            if (over)
                use.previous = versions[shown], use.load = Load::load;
            ++versions[shown];
            uses.push_back(use);
        }
        push(number, std::move(uses));
    }
    void push(Index step, std::vector<Use> uses, std::vector<Index> after = {}) {
        auto p = pass(Index(batch.passes.size()) + 1, std::move(uses), std::move(after));
        p.extent = full, p.effect = Effect::publish;
        batch.passes.push_back(std::move(p));
        steps.push_back(step);
    }
};

// What the pass records for the same frame. The resources of the view have the numbers of the list above, from -1 downwards.
Work recorded(const Look& look, Into into, bool foreground) {
    Recorded gpu;
    rs::ResolvePass<Recorded> camera;
    camera.create(gpu, 1, look, true, foreground, true);
    Recorded::Recorder recorder(gpu);
    const auto source = [&](Index one, unsigned samples = 1) {
        return Recorded::Source{.id = -1 - int(one), .texel = samples > 1 ? rhi::Texel::exact : rhi::Texel::filtered, .samples = samples};
    };
    const auto lends = [&](Index picture) {
        return rs::ResolvePass<Recorded>::Inputs{.frame = source(at(Resource::frame)), .scene = source(at(Resource::scene), look.samples),
                                                 .motion = source(at(Resource::motion), look.samples), .picture = source(picture),
                                                 .atmosphere = source(at(Resource::atmosphere)), .prior = source(at(Resource::prior)),
                                                 .exposure = source(at(Resource::exposure))};
    };
    const auto format = into == Into::display ? rhi::Format::display : into == Into::linear ? rhi::Format::rgba16f : rhi::Format::none;
    const Recorded::Lent next{source(at(Resource::next)), true}, history{source(written), true};
    const std::array colours{&history};
    recorder.borrow(colours);
    camera.record(gpu, recorder, 0, 0, into, lends(at(Resource::picture)), look.temporal ? &next : nullptr,
                   {.id = into == Into::history ? 0 : -1 - int(shown), .format = format, .second = history.source.id, .beside = rhi::Format::rgba16f}, full);
    recorder.give(colours);
    if (foreground)
        camera.foreground(gpu, recorder, 0, 0, into, lends(written), {.id = -1 - int(shown), .format = format}, full);
    recorder.done();
    return std::move(recorder.work);
}

// Whether the pass records the steps of the graph, each with the resources that its pass there declares.
bool follows(const Work& work, std::span<const Index> order, const Frame& frame, const Look& look, Into into) {
    std::size_t done = 0;
    for (const auto next : order) {
        if (frame.steps[next] == none)
            continue;
        if (done == work.size() || work[done].kernel != rs::file(Program(frame.steps[next]), look, into))
            return false;
        std::vector<int> reads, writes;
        for (const auto& use : frame.batch.passes[next].uses)
            (use.state == rs::stored || use.state == color ? writes : reads).push_back(-1 - int(use.version.resource));
        const auto& step = work[done++];
        auto found = step.writes;
        std::erase(found, 0); // The first target of a program that has none.
        std::ranges::sort(found), std::ranges::sort(writes);
        if (step.reads != reads || found != writes)
            return false;
    }
    return done == work.size();
}
} // namespace

void resolveTests(Suite& t) {
    for (const unsigned samples : {1u, 4u})
        for (const bool temporal : {false, true})
            for (const bool atmosphere : {false, true})
                for (const auto into : {Into::display, Into::linear, Into::history})
                    for (const bool foreground : {false, true}) {
                        if (into == Into::history && (atmosphere || foreground))
                            continue; // Others draw over the history, so it is not what the view shows.
                        const Look look{.light = "physical-", .samples = samples, .atmosphere = atmosphere, .temporal = temporal};
                        const Frame frame(look, into, foreground);
                        const auto plan = t.run(frame.batch);
                        auto work = recorded(look, into, foreground);
                        t.check(follows(work, plan.order, frame, look, into), "The resolve records another order than its resources ask for");

                        // The order does not come from the list.
                        auto turned = frame.batch;
                        const auto turn = [last = Index(turned.passes.size()) - 1](Index& one) { one = last - one; };
                        std::ranges::reverse(turned.passes);
                        for (auto& one : turned.passes)
                            std::ranges::for_each(one.after, turn);
                        auto order = t.run(turned).order;
                        std::ranges::for_each(order, turn);
                        t.check(std::ranges::is_sorted(order), "The order comes from the list and not from the resources");
                        if (foreground) {
                            std::swap(work.front(), work.back());
                            t.check(!follows(work, plan.order, frame, look, into), "A foreground before its picture went unnoticed");
                        }

                        // What the pass says about the frame around it is what its steps do.
                        const auto colours = rs::colours(foreground);
                        for (Index i = 0; i <= shown; ++i) {
                            std::vector<State> uses;
                            for (std::size_t n = 0; n < frame.steps.size(); ++n)
                                for (const auto& use : frame.batch.passes[n].uses)
                                    if (use.version.resource == i && frame.steps[n] != none)
                                        uses.push_back(use.state);
                            const auto& out = i < written ? rs::outside[i] : colours[i - written];
                            t.check(uses.empty() || (uses.front() == out.first && uses.back() == out.last &&
                                                     out.written == (std::ranges::contains(uses, color) || std::ranges::contains(uses, rs::stored))),
                                    "The resolve uses the frame in another way than it says");
                        }
                    }

    // Without the resolve nothing filled the picture that the foreground tests.
    auto missing = Frame({.temporal = true}, Into::display, true).batch;
    missing.passes.erase(missing.passes.begin());
    missing.passes.front().after.clear();
    t.reject(missing, "Missing producer");
}
} // namespace tests
