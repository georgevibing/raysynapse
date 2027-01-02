// SPDX-License-Identifier: MIT
#include "../../passes/display.hpp"
#include "../../transport.hpp"
#include "../passes/recorded.hpp"
#include "fixtures.hpp"
#include <map>

namespace tests {
// Exposure and display share one table, and the bloom has its own list of steps. Declare both for the graph from what each
// program binds, and compare the order that follows with what the pass records.
namespace {
namespace po = passes::output;
using test::Recorded;
using Work = std::vector<Recorded::Recorder::Work>;
constexpr Extent full{70, 32};
constexpr Index imported = 4; // The version of what an earlier frame, or the rest of this one, left.
enum : Index { picture, shown, histogram, exposures, levels }; // `levels` is the first image of the bloom.

// One pass of the graph, with the program that it stands for and the resources in the order of its slots.
struct Named {
    std::string program;
    std::vector<Index> reads, writes;
};
struct Frame {
    Batch batch;
    std::vector<Named> named;
    std::map<Index, Index> versions{{picture, imported}, {shown, imported}, {histogram, imported}, {exposures, imported}};

    Frame(bool automatic, bool pyramid) {
        const po::Bloom bloom(full);
        const auto out = po::outside(automatic, pyramid);
        batch.resources = {image(picture, full), image(shown, full), buffer(histogram), buffer(exposures)};
        batch.resources[picture].external = Boundary{imported, true, out[0].first, out[0].last};
        batch.resources[shown].external = Boundary{imported, false, out[1].first, out[1].last};
        for (auto kept : {histogram, exposures})
            batch.resources[kept].external = Boundary{imported, true, read, read};
        for (const auto& step : bloom.steps())
            batch.resources.push_back(image(levels + step.index, step.to));
        for (const auto& step : po::displaySteps) {
            const bool draws = step.program == po::Program::display;
            if (draws && pyramid)
                for (const auto& level : bloom.steps())
                    lay(level);
            if (draws || automatic)
                add(step, pyramid ? levels + Index(bloom.steps().size()) - 1 : picture);
        }
    }
    void add(const po::Step& step, Index glow) {
        const bool draws = step.program == po::Program::display;
        Named next{step.file};
        std::vector<Use> uses;
        auto resource = step.bound.begin();
        for (const auto& slot : step.slots) {
            if (!slot.resource() || slot.block)
                continue;
            const auto name = *resource++;
            const Index of = name == po::Resource::picture     ? Index(picture)
                             : name == po::Resource::histogram ? Index(histogram)
                             : name == po::Resource::states    ? Index(exposures)
                                                               : glow;
            const bool repeated = std::ranges::contains(next.reads, of);
            next.reads.push_back(of);
            if (slot.access == rhi::BindingAccess::sample) {
                if (!repeated)
                    uses.push_back(access(of, versions[of], draws ? fragment : sampled, ImageRange{}));
            } else if (slot.access == rhi::BindingAccess::storageRead) {
                uses.push_back(access(of, versions[of], {draws ? Stage::fragment : Stage::compute, Access::storageRead, Layout::general}));
            } else {
                auto change = access(of, versions[of] + 1, atomic); // The graph's word for a program that reads and writes.
                change.previous = versions[of]++;
                uses.push_back(change);
                next.writes.push_back(of);
            }
        }
        if (draws) {
            uses.push_back(attachment(shown, ++versions[shown]));
            next.writes.push_back(shown);
        }
        push(std::move(next), std::move(uses), draws ? full : Extent{8, 8}, draws ? Effect::publish : Effect::none);
    }
    void lay(const po::Bloom::Step& step) {
        const auto of = [](unsigned from) { return from == po::Bloom::picture ? Index(picture) : levels + from; };
        const Index into = levels + step.index;
        std::vector<Use> uses{access(of(step.source), versions[of(step.source)], sampled, ImageRange{})};
        if (step.up())
            uses.push_back(access(of(step.detail), versions[of(step.detail)], sampled, ImageRange{}));
        uses.push_back(access(into, versions[into] = 1, write, ImageRange{}));
        push({step.up() ? "bloom-up" : "bloom-down", {of(step.source), of(step.detail)}, {into}}, std::move(uses), step.to, Effect::none);
    }
    void push(Named next, std::vector<Use> uses, Extent extent, Effect effect) {
        auto p = pass(Index(batch.passes.size()) + 1, std::move(uses));
        p.extent = extent, p.effect = effect;
        batch.passes.push_back(std::move(p));
        named.push_back(std::move(next));
    }
};

// What the pass records for the same frame. The picture that it shows has the number -1.
Work recorded(bool automatic, bool pyramid) {
    Recorded gpu;
    po::DisplayPass<Recorded> display;
    display.create(gpu, 1, "output-ps", true);
    Effects effects;
    effects.exposure.mode = automatic ? ExposureMode::automatic : ExposureMode::manual;
    effects.finish.sharpen = .5f;
    if (pyramid)
        effects.finish.bloom = .4f, effects.finish.bloomFilter = BloomFilter::pyramid;
    detail::Constants camera{};
    const po::Mapping finish(effects, 0, false, false, false);
    display.begin(gpu, 0, 1, true, automatic);
    display.prepare(gpu, 0, finish, camera, full, 1, 1);
    Recorded::Recorder recorder(gpu);
    display.open(recorder, 0);
    gpu.world->items.at(display.picture(0).id).write(true);
    display.record(gpu, recorder, 0, {-1, rhi::Format::display});
    recorder.done();
    std::erase_if(recorder.work, [](const auto& done) { return done.kernel == "zero" || done.kernel == "copy"; });
    return std::move(recorder.work);
}

// Whether each program is that of the next pass, and always finds the same resource where the pass names one.
bool follows(const Work& work, std::span<const Index> order, std::span<const Named> named) {
    std::map<Index, int> ids{{shown, -1}};
    std::map<int, Index> names{{-1, shown}};
    const auto same = [&](std::span<const Index> declared, std::span<const int> used) {
        return std::ranges::equal(declared, used, [&](Index resource, int id) {
            return ids.emplace(resource, id).first->second == id && names.emplace(id, resource).first->second == resource;
        });
    };
    return std::ranges::equal(work, order, [&](const auto& done, Index next) {
        const auto& step = named[next];
        const bool framed = step.program.starts_with("output-"); // Its constants come first.
        return done.kernel == step.program && same(step.reads, std::span(done.reads).subspan(framed)) && same(step.writes, done.writes);
    });
}
} // namespace

void displayTests(Suite& t) {
    for (const bool automatic : {false, true})
        for (const bool pyramid : {false, true}) {
            const Frame frame(automatic, pyramid);
            const auto plan = t.run(frame.batch);
            auto work = recorded(automatic, pyramid);
            t.check(follows(work, plan.order, frame.named), "The display records another order than its resources ask for");
            for (std::size_t n = 1; n < work.size(); ++n) {
                std::swap(work[n - 1], work[n]);
                t.check(!follows(work, plan.order, frame.named), "A step that moved went unnoticed");
                std::swap(work[n - 1], work[n]);
            }

            // The order comes from the resources alone, whatever comes first in the list. Only the exposure and the bloom do
            // not depend on each other.
            auto turned = frame.batch;
            std::ranges::reverse(turned.passes);
            const auto place = [&, order = t.run(turned).order](Index of) {
                return std::ranges::find(order, Index(turned.passes.size()) - 1 - of) - order.begin();
            };
            const auto count = Index(turned.passes.size()), exposed = automatic ? 2u : 0u;
            for (Index n = 1; n < count; ++n)
                t.check(place(n - 1) < place(n) || (n == exposed && pyramid), "The order comes from the list and not from the resources");

            // What the pass says about the frame around it is what its steps do.
            const auto out = po::outside(automatic, pyramid);
            for (Index i = 0; i < out.size(); ++i) {
                std::vector<State> uses;
                for (const auto& pass : frame.batch.passes)
                    for (const auto& use : pass.uses)
                        if (use.version.resource == i)
                            uses.push_back(use.state);
                t.check(uses.front() == out[i].first && uses.back() == out[i].last && out[i].written == std::ranges::contains(uses, color),
                        "The display uses the frame in another way than it says");
            }
            t.check(life(plan, {picture, imported}) == Lifetime{0, count + 1} && life(plan, {shown, imported + 1}) == Lifetime{count, count + 1},
                    "Imported and exported versions");
        }

    // Without metering the histogram that the adaptation reads is never written.
    auto missing = Frame(true, false).batch;
    missing.passes.erase(missing.passes.begin());
    t.reject(missing, "Missing producer");
}
} // namespace tests
