// SPDX-License-Identifier: MIT
#pragma once

#include "../rhi/effects.hpp"
#include "../sky-graph.hpp"
#include <array>
#include <exception>
#include <string>
#include <utility>
#include <vector>

namespace raysynapse::gpu::passes::sky {

[[nodiscard]] constexpr rhi::Format format(detail::SkyFormat from) {
    using enum detail::SkyFormat;
    switch (from) {
    case half4: return rhi::Format::rgba16f;
    case byte4: return rhi::Format::rgba8;
    case byte2: return rhi::Format::rg8;
    case single: return rhi::Format::r32f;
    case bits2: return rhi::Format::rg32u;
    case bits4: return rhi::Format::rgba32u;
    }
    return rhi::Format::none;
}
[[nodiscard]] constexpr rhi::Slot slot(const detail::SkyBinding& bind) {
    using enum rhi::BindingAccess;
    using detail::SkyBind;
    using detail::SkyShape;
    const bool numbers = bind.shape == SkyShape::numbers, writes = bind.kind == SkyBind::writes;
    rhi::Slot made{.number = bind.at, .access = numbers ? writes ? storageWrite : storageRead : writes ? store : sample, .place = bind.slot,
                   .shape = bind.shape == SkyShape::layers   ? rhi::Shape::layers
                            : bind.shape == SkyShape::volume ? rhi::Shape::volume
                                                             : rhi::Shape::flat};
    if (made.access == store)
        made.format = format(bind.format);
    switch (bind.kind) {
    case SkyBind::constants: made.access = uniform, made.block = true; break;
    case SkyBind::wrap: made.repeats = true; [[fallthrough]];
    case SkyBind::smooth: made.access = sampler; break;
    case SkyBind::many: made.multisampled = true; [[fallthrough]];
    case SkyBind::exact: made.texel = rhi::Texel::exact; break;
    case SkyBind::bits: made.texel = rhi::Texel::integer; break;
    case SkyBind::reads:
    case SkyBind::writes: break;
    }
    return made;
}

// Programs that are compiled in the background on first use, where the device supports it.
template<rhi::EffectDevice Gpu>
class Arrival {
  public:
    // `make` requests all of `kernels`, once. Returns whether they are ready.
    [[nodiscard]] bool want(Gpu& gpu, std::span<const typename Gpu::Kernel> kernels, auto&& make) {
        if (complete || !why.empty())
            return complete;
        try {
            make();
        } catch (const std::exception& error) { // The sky draws without them and reports the error.
            why = error.what();
            return false;
        }
        complete = true;
        for (const auto& kernel : kernels) {
            const auto state = gpu.state(kernel);
            complete &= state == rhi::Compiled::ready;
            if (state == rhi::Compiled::refused && why.empty())
                why = gpu.fault(kernel);
        }
        return complete;
    }
    // The error that keeps them from becoming ready. Empty while they still can.
    [[nodiscard]] const std::string& fault() const { return why; }

  private:
    std::string why;
    bool complete = false;
};

// Runs the passes of the lists that ../sky-graph.hpp describes. All views share the images and buffers, which are in `read`
// between two runs. Each view has its own constants and tables, because frames in flight are counted per view. Unchanged
// bindings are not written again.
template<rhi::EffectDevice Gpu>
class Graph {
    using Source = typename Gpu::Source;

  public:
    // `given`: number of leading items that are set by give(). They must be readable whenever a pass reads them.
    Graph(std::span<const detail::SkyProgram> list, std::uint32_t given) : programs(list), lent(given), slots(list.size()), kernels(list.size()), made(list.size()) {
        for (std::size_t i = 0; i < list.size(); ++i)
            for (const auto& bind : list[i].binds)
                slots[i].push_back(slot(bind));
    }
    // Starts compiling all programs, see Arrival. Otherwise each one is compiled when its first pass runs.
    [[nodiscard]] bool want(Gpu& gpu) {
        return arrival.want(gpu, kernels, [&] {
            for (std::uint32_t i = 0; i < programs.size(); ++i)
                make(gpu, i, true);
        });
    }
    [[nodiscard]] const std::string& fault() const { return arrival.fault(); }
    [[nodiscard]] std::uint64_t memory() const { return bytes; }
    void give(std::uint32_t id, const Source& source) { lent.at(id) = source; }
    [[nodiscard]] const typename Gpu::Image& image(std::uint32_t id) const { return items.at(id - lent.size()).image; }
    [[nodiscard]] const typename Gpu::Buffer& buffer(std::uint32_t id) const { return items.at(id - lent.size()).buffer; }
    // The source that programs read. Empty for an item without a size.
    [[nodiscard]] Source source(Gpu& gpu, std::uint32_t id, std::uint32_t level = detail::SkyUse::ALL) const {
        if (id < lent.size())
            return lent[id];
        const auto& item = items.at(id - lent.size());
        if (!item.made.wanted())
            return {};
        if (item.made.shape == detail::SkyShape::numbers)
            return gpu.source(item.buffer);
        return level == detail::SkyUse::ALL ? gpu.source(item.image) : gpu.source(item.image, level);
    }

    // Call when a frame is planned and the previous one was submitted. Nothing changes here until begin().
    void next(Gpu& gpu) {
        for (auto& [id, old] : replaced) {
            if (!old.made.wanted())
                continue;
            if (old.made.shape != detail::SkyShape::numbers)
                gpu.retire(std::move(old.image));
            else
                gpu.retire(std::move(old.buffer));
        }
        replaced.clear(), cleared.clear();
    }
    // Replaces next() if the previous list was abandoned and no work is in flight. Restores what it replaced. Returns
    // whether anything was restored, as begin() does.
    bool lost() {
        const bool changed = !replaced.empty();
        for (const auto id : cleared)
            items[id].zeroed = false;
        cleared.clear();
        for (; !replaced.empty(); replaced.pop_back()) {
            auto& [id, old] = replaced.back();
            bytes += old.made.bytes() - items[id].made.bytes();
            items[id] = std::move(old);
        }
        if (changed)
            forget();
        return changed;
    }
    // Forgets the bindings of a view. Submitted work must not be reading them.
    void release(unsigned view) {
        if (view < views.size())
            views[view].release();
    }

    // Creates and releases items as described, and writes the constants. Call before the first run() of a frame. Returns
    // whether an item changed, in which case the owner must update its tables too.
    bool begin(Gpu& gpu, unsigned view, std::span<const detail::SkyItem> wanted, const detail::SkyList& list) {
        if (views.size() <= view)
            views.resize(view + 1);
        const auto count = wanted.size() - lent.size();
        if (items.size() < count)
            items.resize(count);
        bool changed = false;
        for (std::uint32_t i = 0; i < count; ++i) {
            if (!items[i].made.same(wanted[lent.size() + i]))
                replace(gpu, i, wanted[lent.size() + i]), changed = true;
            items[i].states.assign(items[i].made.levels, rhi::State::read);
            items[i].opened = false;
        }
        if (changed)
            forget(); // The tables would keep released items alive.
        current = view;
        auto& mine = views[view];
        mine.steps.resize(programs.size());
        mine.used.assign(programs.size(), 0);
        if (list.constants.empty())
            return changed;
        // A program binds a whole block, also at the end of the list.
        if (const auto need = list.constants.size() + detail::SkyList::BLOCK; mine.room < need) {
            const auto room = std::max<std::uint64_t>(4096, 2 * need);
            auto larger = gpu.block({room, "Sky pass constants"});
            if (mine.room)
                gpu.retire(std::move(mine.block)), mine.release();
            mine.block = std::move(larger), mine.room = room;
        }
        mine.constants = gpu.write(mine.block, list.constants, false);
        return changed;
    }
    // Draws between two runs can read all results. The first run of a frame has to precede any such draw, even if it has no
    // passes. The recorder must have no open scope.
    void run(Gpu& gpu, typename Gpu::Recorder& recorder, std::span<const detail::SkyPass> passes, const char* label) {
        using detail::SkyPass;
        for (std::uint32_t id = 0; id < items.size(); ++id) { // All items are cleared first, including levels that only a later frame fills.
            auto& item = items[id];
            if (item.zeroed)
                continue;
            cleared.push_back(id), item.zeroed = true;
            if (item.made.wanted())
                item.made.shape == detail::SkyShape::numbers ? recorder.zero(item.buffer) : recorder.zero(item.image);
        }
        if (passes.empty())
            return;
        recorder.begin(label);
        auto& mine = views[current];
        auto before = SkyPass::COPY;
        for (const auto& pass : passes) {
            // Consecutive tiles of one program are disjoint. Another program needs a barrier.
            const bool same = std::exchange(before, pass.program) == pass.program;
            if (pass.program >= programs.size()) {
                transfer(gpu, recorder, mine, pass);
                continue;
            }
            make(gpu, pass.program, false);
            if (!same)
                recorder.part(programs[pass.program].name);
            std::array<Source, SkyPass{}.uses.size()> bound;
            std::size_t count = 0;
            detail::skyUses(programs[pass.program], pass, [&](const detail::SkyBinding& bind, const detail::SkyUse& use) {
                if (bind.kind == detail::SkyBind::constants) {
                    bound[count++] = gpu.part(mine.constants, use.id, detail::SkyList::BLOCK);
                    return;
                }
                if (use.id >= lent.size())
                    enter(items[use.id - lent.size()], use.level, bind.kind == detail::SkyBind::writes ? rhi::State::write : rhi::State::read, !same);
                bound[count++] = source(gpu, use.id, use.level);
            });
            order(recorder);
            // The passes of a frame vary, so each program has its own tables, and gets another one when it runs more often than
            // before.
            auto& steps = mine.steps[pass.program];
            const auto step = mine.used[pass.program]++;
            if (step == steps.size()) {
                rhi::LiveTables<Gpu> more; // This allocation can fail.
                more.create(gpu, 1, 1, slots[pass.program], 0);
                steps.push_back(std::move(more));
            }
            const auto table = steps[step].bind(gpu, 0, 0, kernels[pass.program], {}, std::span(bound).first(count));
            recorder.dispatch(kernels[pass.program], steps[step].tables, table, {pass.groups.x, pass.groups.y, pass.groups.z});
        }
        for (auto& item : items)
            if (item.made.wanted() && !std::ranges::all_of(item.states, [](auto state) { return state == rhi::State::read; }))
                enter(item, detail::SkyUse::ALL, rhi::State::read, false);
        order(recorder);
        recorder.end();
    }

  private:
    struct Item {
        detail::SkyItem made;
        typename Gpu::Image image;
        typename Gpu::Buffer buffer; // Instead of `image`.
        std::vector<rhi::State> states; // One per level.
        bool opened = false; // A buffer that this frame has used.
        bool zeroed = false; // Set by the first run() after its creation, which can be in a later frame.
    };
    struct View {
        typename Gpu::Block block;
        Source constants;
        std::uint64_t room = 0;
        std::vector<std::vector<rhi::LiveTables<Gpu>>> steps; // Per program, then per use of it within a frame.
        std::vector<std::uint32_t> used;

        void release() {
            for (auto& program : steps)
                for (auto& step : program)
                    step.release(0);
        }
    };
    void make(Gpu& gpu, std::uint32_t i, bool beside) {
        if (made[i])
            return;
        const auto& program = programs[i];
        kernels[i] = gpu.kernel({.file = program.name, .entry = program.entry, .label = program.name, .slots = slots[i], .later = beside, .apart = beside});
        made[i] = true;
    }
    void forget() {
        for (auto& view : views)
            view.release();
    }
    void replace(Gpu& gpu, std::uint32_t id, const detail::SkyItem& wanted) {
        Item item{.made = wanted};
        const auto size = wanted.size;
        if (wanted.wanted() && wanted.shape == detail::SkyShape::numbers)
            item.buffer = gpu.buffer({.bytes = size.x, .label = wanted.name, .zeroed = true});
        else if (wanted.wanted())
            item.image = gpu.image({.size = {size.x, size.y},
                                    .format = format(wanted.format),
                                    .label = wanted.name,
                                    .levels = wanted.levels,
                                    .shape = wanted.shape == detail::SkyShape::layers   ? rhi::Shape::layers
                                             : wanted.shape == detail::SkyShape::volume ? rhi::Shape::volume
                                                                                        : rhi::Shape::flat,
                                    .depth = size.z,
                                    .zeroed = true,
                                    .copied = true,
                                    .stored = wanted.format != detail::SkyFormat::byte2});
        bytes += wanted.bytes() - items[id].made.bytes();
        replaced.emplace_back(id, std::exchange(items[id], std::move(item)));
    }
    void transfer(Gpu& gpu, typename Gpu::Recorder& recorder, View& mine, const detail::SkyPass& pass) {
        using detail::SkyPass;
        auto& to = items[pass.uses[1].id - lent.size()];
        rhi::Copy box{.size = {pass.groups.x, pass.groups.y}, .depth = pass.groups.z, .to = {pass.origin.x, pass.origin.y, pass.origin.z},
                      .level = pass.uses[1].level, .texel = detail::skyTexelBytes(to.made.format)};
        enter(to, box.level, rhi::State::read, false);
        if (pass.program == SkyPass::FILL) {
            order(recorder);
            const auto rows = rhi::Copy::row(box.size.width, box.texel) * box.size.height;
            recorder.copy(gpu.part(mine.constants, pass.uses[0].id, rows), to.image, box);
            return;
        }
        auto& from = items[pass.uses[0].id - lent.size()];
        enter(from, pass.program == SkyPass::COPY ? 0 : detail::SkyUse::ALL, rhi::State::read, false);
        order(recorder);
        if (pass.program == SkyPass::COPY) {
            box.from.z = pass.layer;
            recorder.copy(from.image, to.image, box);
        } else
            recorder.copy(gpu.source(from.buffer), to.image, box);
    }
    // Transitions one level, or all of them. `waits`: also add a barrier after an earlier write.
    void enter(Item& item, std::uint32_t level, rhi::State to, bool waits) {
        const auto change = [&](rhi::State from, unsigned which) {
            if (from == to && !(waits && to == rhi::State::write))
                return;
            if (item.made.shape == detail::SkyShape::numbers)
                changes.push_back({.buffer = &item.buffer, .from = from, .to = to});
            else
                changes.push_back({.image = &item.image, .from = from, .to = to, .level = which});
        };
        if (item.made.shape == detail::SkyShape::numbers && !std::exchange(item.opened, true))
            changes.push_back({.buffer = &item.buffer, .from = rhi::State::read, .to = rhi::State::read});
        if (level != detail::SkyUse::ALL && item.states.size() > 1) {
            change(item.states[level], level);
            item.states[level] = to;
            return;
        }
        if (std::ranges::adjacent_find(item.states, std::ranges::not_equal_to()) == item.states.end())
            change(item.states.front(), rhi::everyLevel);
        else
            for (unsigned i = 0; i < item.states.size(); ++i)
                change(item.states[i], i);
        std::ranges::fill(item.states, to);
    }
    void order(typename Gpu::Recorder& recorder) {
        if (!changes.empty())
            recorder.order(changes);
        changes.clear();
    }

    std::span<const detail::SkyProgram> programs;
    std::vector<Source> lent;
    std::vector<std::vector<rhi::Slot>> slots;
    std::vector<typename Gpu::Kernel> kernels;
    std::vector<bool> made;
    std::vector<Item> items;                             // The items after the given ones.
    std::vector<std::pair<std::uint32_t, Item>> replaced; // By this frame.
    std::vector<std::uint32_t> cleared;                   // By this frame, see Item::zeroed.
    std::vector<View> views;
    std::vector<rhi::Change<Gpu>> changes;
    Arrival<Gpu> arrival;
    std::uint64_t bytes = 0;
    unsigned current = 0;
};

} // namespace raysynapse::gpu::passes::sky
