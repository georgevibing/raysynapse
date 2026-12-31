// SPDX-License-Identifier: MIT
#include "../../passes/focus.hpp"
#include "../passes/recorded.hpp"
#include "fixtures.hpp"
#include <map>

namespace tests {
// The focus blur orders its own steps. Declare them for the graph from the images that each one reads and writes, and
// compare the order that follows with what the pass records. Bytes are those of the images without padding.
namespace {
namespace fx = passes::focus;
using fx::Texture;
using test::Recorded;
using Work = std::vector<Recorded::Recorder::Work>;
constexpr glm::uvec2 full{307, 209};
constexpr Index imported = 4; // The version of what the frame lends.
constexpr Index at(Texture image) { return Index(image); }

Batch declare(std::span<const fx::Step> steps) {
    Batch b;
    const auto sizes = detail::focusSizes(full.x, full.y);
    const auto size = [&](Texture image) {
        const auto of = fx::extent(image, sizes, full);
        return Extent{of.x, of.y};
    };
    for (Index i = 0; i < fx::textureCount; ++i)
        b.resources.push_back(image(i, size(Texture(i))));
    for (Index i = 0; i < fx::outside.size(); ++i)
        b.resources[i].external = Boundary{imported, true, fx::outside[i].first, fx::outside[i].last};
    for (const auto& step : steps) {
        auto p = pass(1 + Index(step.kernel), {});
        p.name.occurrence = step.occurrence;
        p.extent = size(step.composite() ? Texture::picture : step.writes.front());
        for (auto image : step.reads)
            p.uses.push_back(access(at(image), at(image) < fx::outside.size() ? imported : 1,
                                    step.composite() ? fragment : sampled, ImageRange{}));
        for (auto image : step.writes)
            p.uses.push_back(access(at(image), 1, write, ImageRange{}));
        if (step.composite()) {
            auto target = attachment(at(Texture::picture), imported + 1);
            target.previous = imported, target.load = Load::load;
            p.uses.push_back(target);
            p.effect = Effect::publish;
        }
        b.passes.push_back(std::move(p));
    }
    return b;
}

// The picture has the number -1 and the history -2.
Work recorded() {
    Recorded gpu;
    fx::FocusPass<Recorded> blur;
    blur.create(gpu, 1);
    blur.prepare(gpu, 0, full);
    Recorded::Recorder recorder(gpu);
    blur.record(gpu, recorder, 0, 0, detail::focusFrame(full.x, full.y, 3, 8, 64), {{-1}}, {{-2}},
                {-1, rhi::Format::rgba16f});
    recorder.done();
    return std::move(recorder.work);
}

// Whether each program is that of the next pass, and always finds the same image where the pass names one.
bool follows(const Work& work, const Plan& plan, std::span<const fx::Step> steps) {
    std::map<Texture, int> images{{Texture::picture, -1}, {Texture::feedback, -2}};
    std::map<int, Texture> names{{-1, Texture::picture}, {-2, Texture::feedback}};
    const auto same = [&](std::span<const Texture> declared, std::span<const int> used) {
        return std::ranges::equal(declared, used, [&](Texture image, int id) {
            return images.emplace(image, id).first->second == id && names.emplace(id, image).first->second == image;
        });
    };
    constexpr std::array shown{Texture::picture};
    return std::ranges::equal(work, plan.order, [&](const auto& done, Index next) {
        const auto& step = steps[next];
        const auto reads = std::span(done.reads).subspan(step.framed()); // Its constants come first.
        return done.kernel == step.program().stem && same(step.reads, reads) &&
               same(step.composite() ? std::span<const Texture>(shown) : step.writes, done.writes);
    });
}
} // namespace

void focusTests(Suite& t) {
    auto b = declare(fx::steps);
    const auto now = snapshot(b);
    const auto plan = t.run(b);
    auto work = recorded();
    t.check(follows(work, plan, fx::steps), "The focus blur records another order than its images ask for");
    for (std::size_t n = 1; n < work.size(); ++n) {
        std::swap(work[n - 1], work[n]);
        t.check(!follows(work, plan, fx::steps), "A step that moved went unnoticed");
        std::swap(work[n - 1], work[n]);
    }
    // The same mistake in the table that the pass records from: the graph puts the tiles first again.
    auto moved = fx::steps;
    std::swap(moved[4], moved[5]);
    t.check(t.run(declare(moved)).order == std::vector<Index>{0, 1, 2, 3, 5, 4, 6, 7},
            "The order comes from the table alone");

    // What the pass says about the frame around it is what its steps do.
    for (Index i = 0; i < fx::outside.size(); ++i) {
        std::vector<State> uses;
        for (const auto& pass : b.passes)
            for (const auto& use : pass.uses)
                if (use.version.resource == i)
                    uses.push_back(use.state);
        const auto& lent = fx::outside[i];
        t.check(uses.front() == lent.first && uses.back() == lent.last && lent.written == std::ranges::contains(uses, color),
                "The focus blur uses the frame in another way than it says");
    }
    t.check(life(plan, {at(Texture::feedback), imported}) == Lifetime{0, 9} &&
                life(plan, {at(Texture::picture), imported + 1}) == Lifetime{8, 9},
            "Imported and exported versions");
    t.check(plan.objects[at(Texture::level0)] == Lifetime{1, 8} && plan.objects[at(Texture::ranges)] == Lifetime{5, 6},
            "Focus resource lifespan");
    // At the gather the tile ranges have expired. The reach, four levels, the shares and both layers are alive.
    constexpr Bytes peak = 8ull * (2 * 307 * 209 + 4 * 154 * 105 + 77 * 53 + 39 * 27 + 20 * 14 + 10 * 7);
    t.check(plan.peakBytes == peak, "Exact focus peak");

    b.explicitOrder = true;
    for (Index n = 1; n < b.passes.size(); ++n)
        b.passes[n].after.push_back(n - 1);
    const auto baseline = t.run(b);
    t.check(baseline.order == plan.order && baseline.objects == plan.objects && baseline.peakBytes == peak,
            "Explicit focus oracle");
    b.passes[7].uses[0].version.number = 8;
    t.reject(b, "Missing producer");
    b = declare(fx::steps);
    b.passes[2].name.occurrence = 0;
    t.reject(b, "Duplicate pass");
    b = declare(fx::steps);
    b.resources[at(Texture::picture)].shape.extent.width -= 1;
    t.reject(b, "extent mismatch");
    b = declare(fx::steps);
    auto resized = now;
    resized[at(Texture::feedback)].bound.object.generation++;
    t.reject(b, "changed binding", {device, ticket, resized});
    b.resources[at(Texture::feedback)] = resized[at(Texture::feedback)].bound;
    t.check(t.run(b).objects == plan.objects, "Rebound focus history");
}
} // namespace tests
