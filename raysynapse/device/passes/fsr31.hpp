// SPDX-License-Identifier: MIT
#pragma once

#include "../rhi/effects.hpp"
#include "reconstruction.hpp"
#include <optional>
#include <string>

// The nine programs of FSR 3.1 from the composed image to the sharp result. Their schedule, histories and the AMD licence
// are in reconstruction.hpp, and their bindings in ../upscaling/fsr31.hpp.
namespace raysynapse::gpu::passes::reconstruction {
namespace detail {
using Tier = UpscaleFormatTier;

[[nodiscard]] constexpr rhi::Format native(fsr::Format format) {
    switch (format) {
    case fsr::Format::r8Unorm: return rhi::Format::r8;
    case fsr::Format::rg8Unorm: return rhi::Format::rg8;
    case fsr::Format::rgba8Unorm: return rhi::Format::rgba8;
    case fsr::Format::r16Float: return rhi::Format::r16f;
    case fsr::Format::rg16Float: return rhi::Format::rg16f;
    case fsr::Format::rgba16Float: return rhi::Format::rgba16f;
    case fsr::Format::r32Float: return rhi::Format::r32f;
    default: return rhi::Format::none;
    }
}
// The bindings of a program in the order of its sources, starting with the frame constants.
struct Slots {
    std::array<rhi::Slot, 14> all{};
    unsigned count = 0;
    constexpr operator std::span<const rhi::Slot>() const { return std::span(all).first(count); }
};
[[nodiscard]] constexpr Slots slots(const fsr::PassInfo& info, Tier tier) {
    using enum rhi::BindingAccess;
    Slots made;
    const auto add = [&](const rhi::Slot& slot) { made.all[made.count++] = slot; };
    add({.number = 0, .access = uniform, .block = true});
    for (const auto& binding : info.bindings) {
        rhi::Slot slot{.number = binding.number, .access = sample, .place = binding.place, .space = binding.space};
        if (binding.kind == fsr::BindingKind::sampled) {
            slot.texel = binding.filterable ? rhi::Texel::filtered : rhi::Texel::exact;
        } else if (binding.kind == fsr::BindingKind::storageTexture) {
            const auto base = physical(binding.resource, 0).base;
            const auto& of = *std::ranges::find(fsr::resourceInfos, base, &fsr::ResourceInfo::resource);
            slot.access = store, slot.format = native(tier == Tier::narrow ? of.narrow : of.wide);
        } else {
            // The first program writes all of its buffers.
            slot.access = binding.kind == fsr::BindingKind::readBuffer ? storageRead : info.pass == Pass::clear ? storageWrite : storageReadWrite;
        }
        add(slot);
    }
    if (info.linearSampler)
        add({.number = 1, .access = sampler});
    if (info.reductionConstants)
        add({.number = 2, .access = uniform, .place = 1});
    return made;
}

inline constexpr auto imageCount = unsigned(std::ranges::count_if(allocations, [](const auto& own) { return own.levels != 0; }));
inline constexpr auto bufferCount = unsigned(allocations.size()) - imageCount;
// Index of each allocation among the images or the buffers.
inline constexpr auto places = [] {
    std::array<unsigned, allocations.size()> made{};
    unsigned images = 0, buffers = 0;
    for (unsigned i = 0; i < allocations.size(); ++i)
        made[i] = allocations[i].levels ? images++ : buffers++;
    return made;
}();
// Cleared on a camera cut. The other histories are kept.
[[nodiscard]] constexpr bool cut(Resource name) { return name == Resource::lumaSummary || name == Resource::previousAccumulation; }
} // namespace detail

// All memory of one size, for a backend that computes it before the request. The last image is a constant exposure of one.
struct Wanted {
    std::array<rhi::ImageDesc, detail::imageCount + 1> images{};
    std::array<rhi::BufferDesc, detail::bufferCount> buffers{};
};
// With `traced` a test can copy the output of each step.
[[nodiscard]] inline Wanted wanted(UpscaleFormatTier tier, Extent render, Extent output, bool traced = false) {
    Wanted made;
    unsigned next = 0;
    requestStorage(render, output, tier, [&](const fsr::ResourceInfo& info, unsigned, const Storage& spec) {
        const auto i = next++, at = detail::places[i];
        if (spec.bufferBytes)
            made.buffers[at] = {.bytes = spec.bufferBytes, .label = info.name.data()};
        else
            made.images[at] = {.size = {spec.size.width, spec.size.height}, .format = detail::native(spec.format), .label = info.name.data(),
                               .levels = spec.levels, .either = detail::cut(info.resource), .zeroed = true, .copied = traced};
    });
    made.images.back() = {.size = {1, 1}, .format = rhi::Format::r32f, .label = "FSR default exposure", .zeroed = true, .copied = true, .stored = false};
    return made;
}

// Created once for a pipeline. WebGPU compiles the programs after those of the first frame.
template<rhi::EffectDevice Gpu>
class Programs {
  public:
    // Selects the narrow or the wide formats, from whether the device supports storage writes to r8, r16f and rg16f.
    // Bindings, files and images follow tier().
    void create(Gpu& gpu, UpscaleFormatTier formats) {
        if (formats != UpscaleFormatTier::narrow && formats != UpscaleFormatTier::wide)
            throw std::invalid_argument("FSR needs a tier of formats");
        for (const auto& info : fsr::passes) {
            const auto name = std::string(info.shaderStem) + (formats == UpscaleFormatTier::narrow ? "-narrow" : "-wide");
            const auto slots = detail::slots(info, formats);
            kernels[unsigned(info.pass)] = gpu.kernel({.file = name.c_str(), .entry = "main", .label = name.c_str(), .slots = slots,
                                                       .constantBytes = info.reductionConstants ? unsigned(sizeof(fsr::ReductionConstants)) : 0u,
                                                       .later = true, .behind = true});
        }
        tierOf = formats;
    }
    // None until all programs are created.
    [[nodiscard]] UpscaleFormatTier tier() const { return tierOf; }
    // The state of all programs. No view may record before they are ready.
    [[nodiscard]] rhi::Compiled state(Gpu& gpu) const {
        auto all = rhi::Compiled::ready;
        for (const auto& kernel : kernels)
            all = std::max(all, gpu.state(kernel));
        return all;
    }
    [[nodiscard]] std::string fault(Gpu& gpu) const {
        for (const auto& kernel : kernels)
            if (gpu.state(kernel) == rhi::Compiled::refused)
                return gpu.fault(kernel);
        return {};
    }
    [[nodiscard]] const typename Gpu::Kernel& operator[](Pass pass) const { return kernels[unsigned(pass)]; }

  private:
    std::array<typename Gpu::Kernel, std::size(fsr::passes)> kernels;
    UpscaleFormatTier tierOf = UpscaleFormatTier::none;
};

// Inputs from the renderer for a frame. The programs read the first four and overwrite the whole result. The colour has the
// render size and the result the output size. The others have the size of `scene`.
template<class Gpu>
struct Loans {
    const typename Gpu::Lent &color, &depth, &motion, &masks, &result;
    Extent scene;
    const typename Gpu::Lent* exposure = nullptr; // One texel. Null if the image is already exposed.
};

// The histories of one view. A backend requests a size, and accepts it in the frame in which its own images change to it.
template<rhi::EffectDevice Gpu>
class View {
    using Recorder = typename Gpu::Recorder;
    using Source = typename Gpu::Source;
    using Lent = typename Gpu::Lent;
    using State = rhi::State;

  public:
    // Whether the memory for this size is available. WebGPU answers some frames later, so repeat the call until then. The
    // accepted size stays in use meanwhile and after a refusal. The next call after a refusal requests it again.
    [[nodiscard]] rhi::Fit prepare(Gpu& gpu, const Programs<Gpu>& programs, Extent render, Extent output, bool traced = false) {
        idle("Another size of FSR");
        if (now && now->fits(render, output)) {
            next.reset();
            return rhi::Fit::yes;
        }
        if (!next || !next->fits(render, output)) {
            const Schedule plan(render, output);
            if (!tables.back().ready())
                bindings(gpu, programs.tier());
            const auto all = wanted(programs.tier(), render, output, traced);
            next.reset();
            next.emplace(plan, gpu.request(all.images, all.buffers));
        }
        const auto answer = next->memory.state();
        if (answer == rhi::Fit::no)
            refused = next->memory.missing(), next.reset();
        return answer;
    }
    // The resource of the last refusal, if the API reports it.
    [[nodiscard]] const char* missing() const { return refused; }
    // Switches to the last available size, without a history.
    void accept(Gpu& gpu) {
        idle("Another size of FSR");
        if (!next)
            return;
        if (next->memory.state() != rhi::Fit::yes)
            throw std::logic_error("FSR has no memory for this size yet");
        leave(gpu);
        now.emplace(std::move(*next));
        next.reset();
    }
    // Whether a size was accepted.
    explicit operator bool() const { return now.has_value(); }
    [[nodiscard]] Extent render() const { return now ? now->plan.render : Extent{}; }
    [[nodiscard]] Extent output() const { return now ? now->plan.output : Extent{}; }

    // Returns the ticket of this frame. Its histories become valid for the next frame in submitted(). `after` is called
    // after each step.
    std::uint64_t record(Gpu& gpu, Recorder& recorder, const Programs<Gpu>& programs, const Loans<Gpu>& loans, const fsr::Constants& camera,
                         auto&& after) {
        if (!now)
            throw std::logic_error("FSR records before it accepted a size");
        const std::array<const Lent*, 6> lends{&loans.result, &loans.color, &loans.depth, &loans.motion, &loans.masks, loans.exposure};
        const auto lent = std::span(lends).first(loans.exposure ? 6 : 5);
        for (const auto* read : lent.subspan(1))
            if (read->source == loans.result.source)
                throw std::invalid_argument("FSR writes its result over an image that it reads");
        Order order{*now};
        Source constants{};
        const auto begin = [&](const Frame& frame) {
            auto values = frame.constants;
            if (values.reset)
                values.startInfo = fsr::resetFrameInfo;
            constants = gpu.write(block, std::as_bytes(std::span(&values, 1)), false);
            clear(gpu, recorder, frame, constants, order);
        };
        const auto steps = now->plan.steps();
        const auto invoke = [&](const Dispatch& step, unsigned previous) {
            const auto& info = step.program();
            const auto& kernel = programs[step.pass];
            auto& own = tables[unsigned(step.pass)];
            std::array<Source, std::tuple_size_v<decltype(detail::Slots::all)>> sources{};
            sources[0] = constants;
            unsigned count = 1;
            order.next();
            for (const auto& binding : info.bindings) {
                sources[count++] = source(gpu, loans, binding.resource, previous);
                if (owned(physical(binding.resource, previous).base))
                    order.need(index(binding.resource, previous), binding.kind);
            }
            const auto reduction = now->plan.reduction();
            const auto extra = info.reductionConstants ? std::as_bytes(std::span(&reduction, 1)) : std::span<const std::byte>{};
            const auto table = own.bind(gpu, 0, previous, kernel, extra, std::span<const Source>(sources).first(count));
            recorder.begin(info.shaderStem.data());
            if (&step == &steps.front())
                recorder.borrow(lent);
            order.send(recorder);
            recorder.dispatch(kernel, own.tables, table, {step.groups.width, step.groups.height, 1});
            if (&step == &steps.back()) {
                order.rest(recorder);
                recorder.give(lent);
            }
            recorder.end();
            after(step.pass, previous);
        };
        return recording.encode(now->plan, loans.scene, camera, begin, invoke, [] {});
    }
    std::uint64_t record(Gpu& gpu, Recorder& recorder, const Programs<Gpu>& programs, const Loans<Gpu>& loans, const fsr::Constants& camera) {
        return record(gpu, recorder, programs, loans, camera, [](Pass, unsigned) {});
    }
    // Call one of these two for each ticket, before the next frame. Returns whether the ticket is the pending one.
    [[nodiscard]] bool submitted(std::uint64_t ticket) noexcept { return recording.submitted(ticket); }
    [[nodiscard]] bool discarded(std::uint64_t ticket) noexcept { return recording.discard(ticket); }
    [[nodiscard]] std::uint64_t pending() const noexcept { return recording.pending(); }
    // The next frame shows another scene. Previous colour and luminance are kept, as in the SDK of AMD.
    void reset() { recording.reset(); }
    // The upscaler is off.
    void release(Gpu& gpu) {
        idle("The end of FSR");
        next.reset();
        leave(gpu);
    }
    // A resource of a traced view, by name.
    [[nodiscard]] const typename Gpu::Image& image(Resource name, unsigned previous) const { return now->image(index(name, previous)); }
    [[nodiscard]] const typename Gpu::Buffer& buffer(Resource name, unsigned previous) const { return now->buffer(index(name, previous)); }

  private:
    struct Held {
        Schedule plan;
        typename Gpu::Set memory;
        [[nodiscard]] bool fits(Extent render, Extent output) const { return plan.render == render && plan.output == output; }
        [[nodiscard]] const typename Gpu::Image& image(unsigned i) const { return memory.images[detail::places[i]]; }
        [[nodiscard]] const typename Gpu::Buffer& buffer(unsigned i) const { return memory.buffers[detail::places[i]]; }
        [[nodiscard]] const typename Gpu::Image& one() const { return memory.images.back(); }
    };
    // States of the view's images and buffers during a frame. All of them are in `read` between frames.
    class Order {
      public:
        explicit Order(const Held& of) : held(of) { at.fill(State::read); }
        // The frame loaded this buffer, so it is open.
        void loaded(unsigned i) { opened[i] = true; }
        void next() { ++step; }
        // The access of the next program. It can write several levels of one image.
        void need(unsigned i, fsr::BindingKind kind) {
            if (std::exchange(seen[i], step) == step)
                return;
            const bool reads = kind == fsr::BindingKind::sampled || kind == fsr::BindingKind::readBuffer;
            const auto to = reads ? State::read : State::write;
            const bool first = !allocations[i].levels && !std::exchange(opened[i], true);
            if (first && allocations[i].slot.base != Resource::frameInfo)
                return add(i, State::none, to); // The first step writes all of the others.
            if (first)
                add(i, State::read, State::read);
            if (at[i] != State::read || to != State::read)
                add(i, at[i], to);
        }
        void rest(Recorder& recorder) {
            for (unsigned i = 0; i < at.size(); ++i)
                if (at[i] != State::read)
                    add(i, at[i], State::read);
            send(recorder);
        }
        void send(Recorder& recorder) {
            if (count)
                recorder.order(std::span<const rhi::Change<Gpu>>(changes).first(count));
            count = 0;
        }

      private:
        void add(unsigned i, State from, State to) {
            auto& change = changes[count++];
            change = {.from = from, .to = to};
            allocations[i].levels ? void(change.image = &held.image(i)) : void(change.buffer = &held.buffer(i));
            at[i] = to;
        }
        const Held& held;
        std::array<State, allocations.size()> at{};
        std::array<bool, allocations.size()> opened{};
        std::array<unsigned, allocations.size()> seen{};
        std::array<rhi::Change<Gpu>, allocations.size() + 1> changes{};
        unsigned count = 0, step = 0;
    };

    void idle(const char* what) const {
        if (recording.busy())
            throw std::invalid_argument(std::string(what) + " waits for the ticket of the last frame");
    }
    void leave(Gpu& gpu) {
        if (now) {
            for (auto& table : tables)
                table.release(0);
            for (auto& image : now->memory.images)
                gpu.retire(std::move(image));
            for (auto& buffer : now->memory.buffers)
                gpu.retire(std::move(buffer));
            now.reset();
        }
        recording.retire();
    }
    void bindings(Gpu& gpu, UpscaleFormatTier tier) {
        block = gpu.block({.bytes = sizeof(fsr::Constants), .label = "FSR constants"});
        for (const auto& info : fsr::passes)
            tables[unsigned(info.pass)].create(gpu, 1, 2, detail::slots(info, tier), info.reductionConstants ? unsigned(sizeof(fsr::ReductionConstants)) : 0);
    }
    // Clears all resources of a new size, and on a camera cut those that must not persist.
    void clear(Gpu& gpu, Recorder& recorder, const Frame& frame, const Source& constants, Order& order) {
        const bool fresh = !frame.history.valid;
        if (fresh) {
            constexpr float one = 1;
            const std::array texel{rhi::Stroke{.where = {0, 0, 1, 1}, .texels = std::as_bytes(std::span(&one, 1))}};
            recorder.zero(now->one());
            recorder.load(gpu, now->one(), texel);
        } else if (frame.constants.reset) {
            recorder.begin("FSR reset");
        }
        frame.initialize([&](unsigned i, unsigned) {
            const auto& image = now->image(i);
            if (fresh)
                return recorder.zero(image);
            const auto target = gpu.target(image);
            const auto size = imageSize(std::ranges::find(fsr::resourceInfos, allocations[i].slot.base, &fsr::ResourceInfo::resource)->extent,
                                        now->plan.render, now->plan.output);
            recorder.open(target, rhi::Extent{size.width, size.height});
            recorder.close(target);
        }, [&](unsigned i) {
            if (!fresh)
                recorder.end();
            // A copy in this list. A queue write would change the history in WebGPU even if the list is never submitted.
            constexpr auto size = sizeof(fsr::Constants::startInfo);
            const auto from = gpu.part(constants, offsetof(fsr::Constants, startInfo), size);
            const std::array start{rhi::Piece<Gpu>{.from = &from, .size = size}};
            recorder.load(gpu, now->buffer(i), start);
            order.loaded(i);
        });
    }
    [[nodiscard]] Source source(Gpu& gpu, const Loans<Gpu>& loans, Resource name, unsigned previous) const {
        switch (name) {
        case Resource::color: return loans.color.source;
        case Resource::depth: return loans.depth.source;
        case Resource::motion: return loans.motion.source;
        case Resource::masks: return loans.masks.source;
        case Resource::result: return loans.result.source;
        case Resource::exposure: return loans.exposure ? loans.exposure->source : gpu.source(now->one());
        default: break;
        }
        const auto i = index(name, previous);
        return !allocations[i].levels ? gpu.source(now->buffer(i)) : singleMip(name) ? gpu.source(now->image(i), mip(name)) : gpu.source(now->image(i));
    }

    std::optional<Held> now, next;
    std::array<rhi::LiveTables<Gpu>, std::size(fsr::passes)> tables; // For both history indices.
    typename Gpu::Block block;
    Recording recording;
    const char* refused = nullptr;
};

} // namespace raysynapse::gpu::passes::reconstruction
