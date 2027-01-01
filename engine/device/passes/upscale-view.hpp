// SPDX-License-Identifier: MIT
#pragma once

#include "../lost-device.hpp"
#include "../no-memory.hpp"
#include "fsr31.hpp"
#include "upscale.hpp"
#include <array>
#include <cstdint>
#include <new>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

// An upscaler makes a sharp picture as large as the window from a smaller picture of the scene and from the frames before it.
// FSR 3.1 is the one that every device has. This file holds what stands around it in one view, from top to bottom:
//   Scene, Pictures   the images that a view borrows, and those of its own
//   Around            the steps of one frame in their order. An upscaler with images of its own uses them too
//   Shared            the programs, made once for all views
//   Upscaler          what surrounds the frames: which size draws and which one is asked for, its memory, the change from one to
//                     the other, and why there is none. temporal::UpscalePolicy asks, and a game reads the answers there
//
// One frame. The mask tells the upscaler where the frames before it are of no use:
//   begin                       clears the mask
//   reflections, clouds         mark reflected light and clouds that changed since the last frame
//   snapshot                    keeps the scene as it is before its blended surfaces, which draw next
//   composite, coverage         mark what they changed, and where gas can be
//   remember                    keeps the reflected light for the next frame
//   Upscaler::encode            compose, then FSR, then finish with what the view shows
//   submitted or discarded      with the ticket of encode
// bridge::Masks says which of the middle steps a frame needs. Without an upscaler `spatial` is the only step.
//
// `At` is what an adapter adds, one object for each view:
//   Commands, recorder(commands)     a list of the API, and a recorder of the shared effects for it
//   lent(resource, source, use)      an image of the scene or the numbers of the frame, for a step that uses it like this
//   lent(image, use)                 the same of an image of the view
//   target(picture)                  one of those, to draw into
//   made(pictures)                   before the first frame that uses them. An API that draws through views makes its own here
//   cost(tier, render, output, compares)   the memory of one size with its histories. One budget holds for all of them, but each
//                                    API counts what it can know: the places on the card, or the sum of the texels
//   leaves()                         an object that stays true until all frames that were sent before it are over
//   overlaps                         what draws goes on until the next size is there. A browser gives that some frames later, and
//                                    the others at once, so they never need the memory of both
namespace engine::gpu::passes::upscale {

// Of the camera that the view draws with. The reflected light may be missing.
template<class Gpu>
struct Scene {
    typename Gpu::Source colour{}, motion{}, depth{}, reflected{};
    Extent size{}; // Of these images, and of what the view shows.
    bool operator==(const Scene&) const = default;
};
template<class Gpu>
struct Pictures {
    Extent render{}, output{};
    std::array<typename Gpu::Image, unsigned(Picture::count)> all{};
    bool compares = false; // Otherwise the second one is empty.
    [[nodiscard]] typename Gpu::Image& operator[](Picture one) { return all[unsigned(one)]; }
    [[nodiscard]] const typename Gpu::Image& operator[](Picture one) const { return all[unsigned(one)]; }
};
// In their order, without the second one where nothing is compared.
void each(bool compares, auto&& work) {
    for (unsigned i = 0; i < unsigned(Picture::count); ++i)
        if (compares || Picture(i) != Picture::before)
            work(Picture(i));
}
[[nodiscard]] inline std::vector<rhi::ImageDesc> wanted(Extent render, Extent output, bool compares) {
    std::vector<rhi::ImageDesc> made;
    each(compares, [&](Picture one) {
        const auto& image = images[unsigned(one)];
        const auto size = image.shown ? output : render;
        made.push_back({.size = {size.width, size.height}, .format = image.format, .label = image.label, .drawn = image.drawn && !image.stored,
                        .either = image.drawn && image.stored});
    });
    return made;
}

// The steps of upscale.hpp in one view, whoever made its images. `frame` is the constants of the scene in this frame.
template<rhi::EffectDevice Gpu, class At>
class Around {
  public:
    using Source = typename Gpu::Source;
    using Lent = typename Gpu::Lent;
    using Target = typename Gpu::Target;
    using Commands = typename At::Commands;
    using CloudInputs = typename View<Gpu>::CloudInputs;

    At at;
    Around(Gpu& owner, const Programs<Gpu>& programs, At adapter, bool exposed)
        : at(std::move(adapter)), view(owner, programs), photometric(exposed) {}

    // Until the next call. The spatial filter needs no pictures. An upscaler that takes the mask as a hint compares nothing and
    // leaves out the clouds.
    void use(const Scene<Gpu>& from, const Pictures<Gpu>* own = nullptr, bool hint = false) {
        release();
        scene = from, hinted = hint;
        if (lit())
            draw(own);
    }
    // The same scene with other pictures.
    void draw(const Pictures<Gpu>* own) {
        release();
        if (own)
            at.made(*own);
        pictures = own;
        view.create(compares());
    }
    // Before the owner gives up the pictures. The spatial filter goes on.
    void release() {
        view.release();
        pictures = nullptr;
    }
    // A scene is there.
    [[nodiscard]] bool lit() const { return !(scene.colour == Source{}); }
    [[nodiscard]] const Scene<Gpu>& lights() const { return scene; }
    [[nodiscard]] bool compares() const { return pictures && pictures->compares && lit(); }
    [[nodiscard]] const typename Gpu::Image& own(Picture one) const {
        if (const auto* const found = picture(one))
            return *found;
        throw std::logic_error("This view has no image for that step of the upscaling");
    }
    // The same one, or nothing while no upscaler draws. The result is sharp light, with the depth of the surface in alpha.
    [[nodiscard]] const typename Gpu::Image* picture(Picture one) const {
        return pictures && (one != Picture::before || pictures->compares) ? &(*pictures)[one] : nullptr;
    }

    // Before the scene, with a target that clears. From here to finish() in the order of a frame.
    void begin(Commands to, const Target& mask) {
        view.discarded();
        (void)own(Picture::mask);
        decltype(auto) recorder = at.recorder(to);
        recorder.begin("Upscale masks");
        recorder.open(mask, rhi::Extent{pictures->output.width, pictures->output.height});
        recorder.close(mask);
        recorder.end();
    }
    void reflections(Commands to, const Source& frame) {
        if (compares())
            record(to, frame, [&](auto& recorder, const auto& lend) { view.reflections(recorder, lend, at.target(Picture::mask), area()); });
    }
    // After the sky has encoded its maps. False if this view has no place for its high clouds.
    [[nodiscard]] bool take(const CloudInputs& of) { return view.take(hinted ? CloudInputs{} : of, compares()); }
    // Whether it recorded anything.
    bool clouds(Commands to, const Source& frame, bool cut) {
        bool found = false;
        record(to, frame, [&](auto& recorder, const auto& lend) { found = view.drift(recorder, lend, at.target(Picture::mask), area(), cut); });
        return found;
    }
    void snapshot(Commands to, const Source& frame) {
        record(to, frame, [&](auto& recorder, const auto& lend) { view.snapshot(recorder, lend, area()); });
    }
    void composite(Commands to, const Source& frame) {
        record(to, frame, [&](auto& recorder, const auto& lend) { view.composite(recorder, lend, at.target(Picture::mask), area()); });
    }
    void coverage(Commands to, const Source& frame, const detail::VolumeFrame& smoke) {
        record(to, frame, [&](auto& recorder, const auto& lend) { view.coverage(recorder, lend, at.target(Picture::mask), area(), smoke); });
    }
    void remember(Commands to, const Source& frame) {
        record(to, frame, [&](auto& recorder, const auto& lend) { view.remember(recorder, lend, at.target(Picture::before), area()); });
    }
    void compose(Commands to, const Source& frame) {
        record(to, frame, [&](auto& recorder, const auto& lend) { view.compose(recorder, lend, area()); });
    }
    // A linear one leaves the display to the output pass, whose exposure it reads.
    void finish(Commands to, const Source& frame, const Target& into, bool linear, const Source& exposure) {
        finish(to, frame, into, linear, exposure, area());
    }
    void spatial(Commands to, const Source& frame, Extent render, Extent output, const Target& into, bool linear, const Source& exposure) {
        if (!lit())
            throw std::logic_error("The spatial filter has no scene");
        finish(to, frame, into, linear, exposure, bridge::prepare(render, output, false, photometric));
    }

    void submitted() { view.submitted(); }
    void discarded() { view.discarded(); }
    void cut() { view.cut(); }

  private:
    [[nodiscard]] Constants area() const {
        if (!pictures)
            throw std::logic_error("This view has no image for that step of the upscaling");
        return bridge::prepare(pictures->render, pictures->output, true, photometric);
    }
    void finish(Commands to, const Source& frame, const Target& into, bool linear, const Source& exposure, const Constants& sizes) {
        if (linear && exposure == Source{})
            throw std::invalid_argument("Linear upscale finish requires exposure state");
        record(to, frame, [&](auto& recorder, const auto& lend) { view.finish(recorder, lend, into, sizes, linear); }, exposure);
    }
    void record(Commands to, const Source& frame, auto&& step, const Source& exposure = {}) {
        const auto lend = [&](Resource one, graph::State use) -> Lent {
            switch (one) {
            case Resource::frame: return at.lent(one, frame, use);
            case Resource::exposure: return at.lent(one, exposure, use);
            case Resource::colour: return at.lent(one, scene.colour, use);
            case Resource::motion: return at.lent(one, scene.motion, use);
            case Resource::reflected: return at.lent(one, scene.reflected, use);
            case Resource::before: return at.lent(own(Picture::before), use);
            case Resource::composed: return at.lent(own(Picture::composed), use);
            case Resource::result: return at.lent(own(Picture::result), use);
            default: throw std::logic_error("A step of the upscaling asks for what the view does not lend");
            }
        };
        decltype(auto) recorder = at.recorder(to);
        step(recorder, lend);
    }
    View<Gpu> view;
    const bool photometric;
    bool hinted = false;
    Scene<Gpu> scene;
    const Pictures<Gpu>* pictures = nullptr;
};

using bridge::Status;
struct Refusal {
    UpscaleReason reason = UpscaleReason::none;
    std::string detail{};
    explicit operator bool() const { return reason != UpscaleReason::none; }
};
// Made once for a pipeline and read by all of its views. A browser compiles the programs after the first picture.
template<rhi::EffectDevice Gpu>
struct Shared {
    Programs<Gpu> around;
    reconstruction::Programs<Gpu> fsr;
    bool ready = false, sharpens = false; // The first and the second of them can draw.
    Refusal lost;                         // Nothing of this can draw, not even the spatial filter.
    Refusal refused;                      // That filter still does.
};

template<rhi::EffectDevice Gpu, class At>
class Upscaler {
  public:
    using Source = typename Gpu::Source;
    using Target = typename Gpu::Target;
    using Commands = typename At::Commands;

    Upscaler(Gpu& owner, const Shared<Gpu>& programs, At adapter, bool photometric)
        : around(owner, programs.around, std::move(adapter), photometric), gpu(owner), shared(programs) {}
    Around<Gpu, At> around;

    // Another scene, or none. Everything starts again.
    void use(const Scene<Gpu>& scene) {
        if (scene == around.lights())
            return;
        release();
        if (around.lit())
            leaving.push_back({0, around.at.leaves(), around.lights()});
        if (!attempt([&] { around.use(scene); }))
            around.use({}); // Not even the spatial filter has its tables.
    }
    // Asks for a size. It draws once progress() has found everything for it.
    void prepare(Extent render, Extent output, bool compares) {
        const Size size{render, output, compares};
        if (asked == size)
            return;
        next.reset();
        if (At::overlaps && now && now->size.output == output && now->size.compares == compares)
            (void)histories.prepare(gpu, shared.fsr, now->size.render, output); // Forgets the histories of an earlier wish.
        else
            leave();
        asked = size;
        if (around.lit()) // Without a scene the refusal of use() stays: nothing can draw.
            refused = {};
    }
    // One step further, between two frames. `room` is what this view may take, with all that bytes() counts.
    void progress(std::uint64_t room) {
        settle();
        if (asked == Size{} || refusal() || !shared.sharpens || !spatial() || (now && now->size == asked) || histories.pending())
            return;
        (void)attempt([&] {
            if (!next) {
                const auto cost = around.at.cost(shared.fsr.tier(), asked.render, asked.output, asked.compares);
                if (cost > room)
                    return refuse(UpscaleReason::memoryBudget, upscaling::budgetDetail("Upscale view", cost, room));
                if (bytes() > room - cost)
                    return leave(); // Both sizes do not fit. The next one waits for the frames that read this one.
                next.emplace(asked, cost, gpu.request(wanted(asked.render, asked.output, asked.compares), {}));
            }
            const auto here = next->memory.state(), beside = histories.prepare(gpu, shared.fsr, asked.render, asked.output);
            if (here == rhi::Fit::no || beside == rhi::Fit::no) {
                const bool beneath = here != rhi::Fit::no;
                const auto* const name = beneath ? histories.missing() : next->memory.missing();
                return refuse(UpscaleReason::memoryRefused, std::string("The graphics card has no memory left for: ") +
                                                                (name ? name : beneath ? "the histories of FSR 3.1" : "the images around FSR 3.1"));
            }
            if (here != rhi::Fit::yes || beside != rhi::Fit::yes)
                return;
            take(); // Both change in one frame, never one before the other.
        });
    }
    [[nodiscard]] Status status() {
        settle();
        Status made{.spatialReady = spatial(), .bytes = bytes()};
        if (now)
            made.render = now->size.render, made.output = now->size.output;
        if (const auto& why = refusal())
            made.state = Status::State::failed, made.reason = why.reason, made.detail = why.detail;
        else if (now && now->size == asked)
            made.state = Status::State::ready;
        else if (!(asked == Size{}) || !made.spatialReady)
            made.state = Status::State::preparing, made.reason = UpscaleReason::notPrepared;
        return made;
    }
    [[nodiscard]] std::uint64_t bytes() const {
        std::uint64_t all = (now ? now->bytes : 0) + (next ? next->bytes : 0);
        for (const auto& old : leaving)
            all += old.held ? old.bytes : 0;
        return all;
    }
    // The upscaler is off. The spatial filter and a later wish find everything else in its place.
    void release() {
        leave();
        asked = {}, refused = {};
    }
    // The next frame shows another scene.
    void reset() {
        histories.reset();
        around.cut();
    }

    // From the picture of the scene to its sharp result. One of submitted() and discarded() follows for each ticket, before the
    // next frame.
    [[nodiscard]] std::uint64_t encode(Commands to, const Source& frame, const upscaling::fsr31::Constants& camera) {
        if (!now)
            throw std::logic_error("The upscaler draws before it is ready");
        around.compose(to, frame);
        auto& at = around.at;
        const auto& scene = around.lights();
        const auto color = at.lent(around.own(Picture::composed), measured), marks = at.lent(around.own(Picture::mask), measured),
                   result = at.lent(around.own(Picture::result), written), depth = at.lent(Resource::depth, scene.depth, measured),
                   motion = at.lent(Resource::motion, scene.motion, measured);
        decltype(auto) recorder = at.recorder(to);
        return histories.record(gpu, recorder, shared.fsr,
                                {.color = color, .depth = depth, .motion = motion, .masks = marks, .result = result, .scene = scene.size}, camera);
    }
    // With what the view shows.
    [[nodiscard]] std::uint64_t encode(Commands to, const Source& frame, const upscaling::fsr31::Constants& camera, const Target& into, bool linear,
                                       const Source& exposure) {
        const auto ticket = encode(to, frame, camera);
        try {
            around.finish(to, frame, into, linear, exposure);
        } catch (...) {
            discarded(ticket);
            throw;
        }
        return ticket;
    }
    void submitted(std::uint64_t ticket) {
        if (!histories.submitted(ticket))
            throw std::invalid_argument("FSR: stale submitted ticket");
        around.submitted();
    }
    void discarded(std::uint64_t ticket) {
        if (!histories.discarded(ticket))
            throw std::invalid_argument("FSR: stale discarded ticket");
        around.discarded();
    }
    [[nodiscard]] std::uint64_t pending() const { return histories.pending(); }

  private:
    struct Size {
        Extent render{}, output{};
        bool compares = false;
        bool operator==(const Size&) const = default;
    };
    struct Next {
        Size size;
        std::uint64_t bytes;
        typename Gpu::Set memory;
    };
    struct Now {
        Size size;
        std::uint64_t bytes;
        Pictures<Gpu> pictures{};
    };
    struct Leaving {
        std::uint64_t bytes;
        decltype(std::declval<At&>().leaves()) held;
        Scene<Gpu> scene{}; // Its owner may have given it up as well.
    };
    [[nodiscard]] const Refusal& refusal() const { return shared.lost ? shared.lost : shared.refused ? shared.refused : refused; }
    [[nodiscard]] bool spatial() const { return shared.ready && !shared.lost && around.lit(); }
    void settle() {
        std::erase_if(leaving, [](const Leaving& old) { return !old.held; });
    }
    // Whatever goes wrong is a refusal, except a card that is gone.
    bool attempt(auto&& work) {
        try {
            work();
            return true;
        } catch (const DeviceLost&) {
            throw;
        } catch (const std::bad_alloc&) {
            refuse(UpscaleReason::memoryRefused, "The upscaler has no memory for its tables");
        } catch (const NoMemory& issue) {
            refuse(UpscaleReason::memoryRefused, issue.what());
        } catch (const std::length_error& issue) {
            refuse(UpscaleReason::memoryBudget, issue.what());
        } catch (const std::exception& issue) {
            refuse(UpscaleReason::evaluationFailed, issue.what());
        }
        return false;
    }
    void refuse(UpscaleReason why, std::string detail) {
        leave();
        refused = {why, std::move(detail)};
    }
    void leave() {
        next.reset();
        histories.release(gpu);
        if (now)
            retire();
    }
    void retire() {
        around.release();
        each(now->size.compares, [&](Picture one) { gpu.retire(std::move(now->pictures[one])); });
        leaving.push_back({now->bytes, around.at.leaves()});
        now.reset();
    }
    void take() {
        if (now)
            retire();
        histories.accept(gpu); // With those of the last size.
        now.emplace(next->size, next->bytes);
        auto& pictures = now->pictures;
        pictures.render = next->size.render, pictures.output = next->size.output, pictures.compares = next->size.compares;
        auto from = next->memory.images.begin();
        each(next->size.compares, [&](Picture one) { pictures[one] = std::move(*from++); });
        next.reset();
        around.draw(&pictures);
    }

    Gpu& gpu;
    const Shared<Gpu>& shared;
    reconstruction::View<Gpu> histories;
    Size asked;
    Refusal refused;
    std::optional<Next> next;
    std::optional<Now> now;
    std::vector<Leaving> leaving;
};

} // namespace engine::gpu::passes::upscale
