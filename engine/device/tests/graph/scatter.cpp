// SPDX-License-Identifier: MIT
#include "../../passes/scatter.hpp"
#include "../passes/recorded.hpp"
#include "fixtures.hpp"
#include <map>

namespace tests {
// The skin light orders its own steps between two passes of the scene. Declare them for the graph from the images that
// each one reads and writes, and compare the order that follows with what the pass records.
namespace {
namespace sc = passes::scatter;
using sc::Kernel, sc::Texture;
using test::Recorded;
using Work = std::vector<Recorded::Recorder::Work>;
constexpr glm::uvec2 full{70, 40};
constexpr Index samples = 4, imported = 4; // The version of what the frame has before.
constexpr Index at(Texture image) { return Index(image); }

struct Named {
    std::string program;
    std::vector<Index> reads;
    Index writes, from;
};
struct Frame {
    Batch batch;
    std::vector<Named> named; // One for each step, after the pass that draws the surfaces.
    unsigned levels = detail::scatterLevels(full);

    // Each level is a resource of its own. The first one of both chains has the number of its image.
    [[nodiscard]] Index of(Texture image, unsigned level) const {
        return level ? Index(Texture::count) + (image == Texture::blurred ? levels : 0) + level : at(image);
    }
    Frame() {
        const Extent view{full.x, full.y}, padded{detail::scatterPadded(full.x, full), detail::scatterPadded(full.y, full)};
        const auto size = [&](unsigned level) { return Extent{padded.width >> level, padded.height >> level}; };
        for (Index i = 0; i <= of(Texture::blurred, levels - 1); ++i)
            batch.resources.push_back(image(i, view, samples));
        for (auto chain : {Texture::light, Texture::blurred})
            for (unsigned level = 0; level < levels; ++level)
                batch.resources[of(chain, level)] = image(of(chain, level), size(level));
        for (auto lent : {Texture::picture, Texture::motion})
            batch.resources[at(lent)].external = Boundary{imported, true, color, color};

        const auto draws = [&](std::initializer_list<Texture> kept, std::initializer_list<Texture> cleared) {
            std::vector<Use> uses;
            for (auto image : kept)
                uses.push_back(over(image));
            for (auto image : cleared)
                uses.push_back(attachment(at(image), 1));
            push(std::move(uses), view);
        };
        draws({Texture::picture, Texture::motion}, {Texture::lit, Texture::pigment});
        sc::each(levels, [&](const sc::Step& step) {
            const auto& program = sc::programs[unsigned(step.kernel)];
            Named next{program.stem, {}, of(step.writes, step.level), step.level - 1};
            std::vector<Use> uses;
            const auto read = [&](Index one, Index version) {
                uses.push_back(access(one, version, fragment, ImageRange{}));
            };
            if (step.kernel == Kernel::halve)
                read(of(step.writes, step.level - 1), 1), next.reads.push_back(at(step.writes));
            for (auto image : program.reads) {
                next.reads.push_back(at(image));
                const bool chain = image == Texture::light || image == Texture::blurred;
                for (unsigned level = 0; level < (chain ? levels : 1); ++level)
                    read(of(image, level), image == Texture::motion ? imported + 1 : 1);
            }
            if (step.writes == Texture::picture)
                uses.push_back(over(step.writes));
            else
                uses.push_back(attachment(next.writes, 1));
            push(std::move(uses), step.writes == Texture::picture ? view : size(step.level));
            named.push_back(std::move(next));
        });
        draws({Texture::picture, Texture::motion}, {});
        batch.passes.back().effect = Effect::publish;
    }

  private:
    std::map<Texture, Index> versions{{Texture::picture, imported}, {Texture::motion, imported}};
    Use over(Texture image) {
        auto use = attachment(at(image), versions.at(image) + 1);
        use.previous = versions.at(image)++, use.load = Load::load;
        return use;
    }
    void push(std::vector<Use> uses, Extent extent) {
        auto p = pass(Index(batch.passes.size()) + 1, std::move(uses));
        p.extent = extent;
        batch.passes.push_back(std::move(p));
    }
};

// The picture has the number -1 and its motion -2.
Work recorded() {
    Recorded gpu;
    sc::ScatterPass<Recorded> blur;
    blur.create(gpu, 1, samples);
    blur.reserve(gpu, 0, full);
    Recorded::Recorder recorder(gpu);
    recorder.scene(blur.lit(0), {full.x, full.y});
    recorder.scene(blur.pigment(0), {full.x, full.y});
    blur.record(gpu, recorder, 0, std::array{glm::vec3(.01f)}, glm::mat4(1), full,
                {{.id = -2, .texel = rhi::Texel::exact, .samples = samples}},
                {.id = -1, .format = rhi::Format::rgba16f, .samples = samples});
    recorder.done();
    return std::move(recorder.work);
}

// Whether each program is that of the next pass, and always finds the same image where the pass names one.
bool follows(const Work& work, const Plan& plan, const Frame& frame) {
    std::map<Index, int> images{{at(Texture::picture), -1}, {at(Texture::motion), -2}};
    std::map<int, Index> names{{-1, at(Texture::picture)}, {-2, at(Texture::motion)}};
    const auto same = [&](Index image, int id) {
        return images.emplace(image, id).first->second == id && names.emplace(id, image).first->second == image;
    };
    const auto steps = std::span(plan.order).subspan(1, plan.order.size() - 2);
    return plan.order.front() == 0 && plan.order.back() == frame.named.size() + 1 &&
           std::ranges::equal(work, steps, [&](const auto& done, Index next) {
               if (!next || next > frame.named.size())
                   return false;
               const auto& step = frame.named[next - 1];
               const bool halves = step.program == "scatter-halve", framed = step.program != "scatter-gather";
               // A smaller copy goes into the image that it reads.
               const auto into = halves ? step.reads.front() : step.writes;
               return done.kernel.starts_with(step.program) &&
                      std::ranges::equal(step.reads, std::span(done.reads).subspan(framed), same) &&
                      same(into, done.writes.front()) &&
                      (!halves || (done.from == step.from && done.level == step.from + 1));
           });
}
} // namespace

void scatterTests(Suite& t) {
    const Frame frame;
    const auto plan = t.run(frame.batch);
    auto work = recorded();
    t.check(work.size() == 2 * frame.levels + 1 && follows(work, plan, frame),
            "The skin light records another order than its images ask for");
    for (std::size_t n = 1; n < work.size(); ++n) {
        std::swap(work[n - 1], work[n]);
        t.check(!follows(work, plan, frame), "A step that moved went unnoticed");
        std::swap(work[n - 1], work[n]);
    }
    // The order comes from the images alone, whatever comes first in the list.
    auto turned = frame.batch;
    std::ranges::reverse(turned.passes);
    auto order = t.run(turned).order;
    for (auto& index : order)
        index = Index(turned.passes.size()) - 1 - index;
    t.check(order == plan.order, "The order comes from the list and not from the images");

    // What the pass says about the frame around it is what its steps do.
    for (Index i = 0; i < sc::outside.size(); ++i) {
        std::vector<State> uses;
        for (const auto& pass : std::span(frame.batch.passes).subspan(1, frame.named.size()))
            for (const auto& use : pass.uses)
                if (use.version.resource == i)
                    uses.push_back(use.state);
        const auto& lent = sc::outside[i];
        t.check(uses.front() == lent.first && uses.back() == lent.last && lent.written == std::ranges::contains(uses, color),
                "The skin light uses the frame in another way than it says");
    }
    // The scene draws on into both after the last step, and nothing else of the blur is alive then.
    const auto last = Index(plan.order.size());
    t.check(plan.objects[at(Texture::lit)] == Lifetime{1, last - 1} &&
                plan.objects[at(Texture::light)] == Lifetime{2, last - 1} &&
                plan.objects[at(Texture::blurred)] == Lifetime{2 + frame.levels, last - 1}, "Skin light resource lifespan");

    auto missing = frame.batch;
    missing.passes.erase(missing.passes.begin() + 2);
    t.reject(missing, "Missing producer");
}
} // namespace tests
