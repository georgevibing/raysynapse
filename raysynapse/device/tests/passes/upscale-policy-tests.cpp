// SPDX-License-Identifier: MIT
// One view and the rules for its technique, against a device that says yes, no or later.
#include "../../passes/temporal.hpp"
#include "../../transport.hpp"
#include <cstdio>

namespace {
using namespace raysynapse::gpu;
using namespace raysynapse::gpu::passes::temporal;
using upscaling::Extent;
using enum UpscaleReason;
using State = UpscaleHost::Answer::State;

void check(bool good, const std::string& message) {
    if (!good)
        throw std::runtime_error(message);
}
// A rule that the policy replaced must fail the check that covers it.
template<class Check>
void rejects(Check&& old, const std::string& message) {
    try {
        old();
    } catch (const std::runtime_error&) {
        return;
    }
    throw std::runtime_error(message);
}

constexpr std::uint64_t MIB = 1024 * 1024;
const Extent hd{1920, 1080};

struct Device final : UpscaleHost {
    // What the device can do.
    Offer offer{.tier = UpscaleFormatTier::narrow, .limits = {.textureDimension2D = 16384, .storageBindingBytes = 2048 * MIB, .bufferBytes = 2048 * MIB},
                .history = TemporalHistory::automatic, .restores = true, .historyLimit = 128 * MIB};
    std::array<Answer, 3> upscale{}; // DLSS, AMD's runtime and built-in FSR.
    bool vendor = false, enlarges = true, filterRefused = false;
    bool noPictures = false, noFields = false, later = false; // Refusals, and an answer in a later frame.
    bool keepsPictures = false; // This device never gives its stock pictures up.
    bool releasesFirst = false; // A refused attempt has already released the stock pictures and the history.
    bool finished = true;       // No submission uses the old images.
    std::uint64_t elsewhere = 0;
    std::uint64_t others = 0; // Optional parts of other views.
    std::uint64_t budget = 65536 * MIB;
    std::optional<std::uint64_t> left, share; // `left`: the free part of `budget`, if the driver reports it.
    // What the view holds.
    Extent size = hd;
    bool pictures = true;
    std::uint64_t field = 0, part = 0;
    Extent accepted{};
    std::optional<Wanted> making;
    // What was asked for.
    std::array<unsigned, 3> attempts{};
    unsigned asked = 0, edits = 0, waits = 0;
    Wanted last{};
    UpscalePolicy* policy = nullptr;

    std::uint64_t stock() const { return (pictures ? pair() : 0) + 2 * field; }
    std::uint64_t pair() const { return std::uint64_t(size.width) * size.height * 16; }
    std::uint64_t pictureBytes() override { return pair(); }

    void edited(bool) override { ++edits; }
    Offer open() override { return offer; }
    void vendors(UpscaleSupport& support, bool, bool fresh) override {
        if (fresh && vendor)
            for (auto* entry : {&support.dlss, &support.fsrRuntime}) {
                entry->available = true, entry->reason = none, entry->providerVersion = "9";
                for (unsigned i = 0; i < 6; ++i) {
                    const auto render = upscaling::renderSize(size, UpscaleMode(i));
                    entry->modes[i] = {true, none, render.width, render.height, 100 * MIB};
                }
            }
    }
    bool refresh(bool) override { return false; }
    Memory memory() override {
        return {elsewhere + stock() + part, stock() + part, part + (keepsPictures ? 0 : stock()), keepsPictures || !pictures ? 0 : pair()};
    }
    std::optional<detail::GpuMemory> card() override {
        if (!left)
            return std::nullopt;
        return detail::GpuMemory{.budget = budget, .used = budget - *left, .optional = 2 * field + part + others, .histories = 2 * field};
    }
    Answer attempt(upscaling::Choice& choice, const upscaling::PlanInput&) override {
        const unsigned index = choice.active == UpscaleActive::dlss ? 0 : choice.active == UpscaleActive::fsr31 ? 2 : 1;
        ++attempts[index];
        const bool ready = upscale[index].state == State::ready;
        if (ready ? !keepsPictures : releasesFirst) {
            if (field)
                policy->gaveUp();
            pictures = false, field = 0;
        }
        if (!ready)
            return upscale[index];
        part = choice.estimatedBytes;
        accepted = choice.render;
        return {};
    }
    Live live() override {
        return {.pictures = pictures, .fields = field != 0, .filter = enlarges, .upscaled = part ? accepted : Extent{},
                .partPending = upscale[2].state == State::preparing, .restoring = making.has_value(), .busy = !finished,
                .share = share};
    }
    Answer refusal() { return {State::refused, memoryRefused, noPictures ? "A stock picture was refused" : "A history was refused"}; }
    void take(const Wanted& wanted) {
        pictures |= wanted.pictures;
        if (wanted.field)
            field = wanted.field;
    }
    Answer accept() override {
        const auto wanted = *making;
        if (later)
            return {State::preparing};
        making.reset();
        if ((wanted.pictures && noPictures) || (wanted.field && noFields))
            return refusal();
        take(wanted);
        return {};
    }
    Answer restore(const Wanted& wanted) override {
        ++asked;
        last = wanted;
        if (!finished)
            ++waits;
        if (later) {
            making = wanted;
            return {State::preparing};
        }
        if ((wanted.pictures && noPictures) || (wanted.field && noFields))
            return refusal();
        take(wanted);
        return {};
    }
    Answer filter(const upscaling::Choice&) override {
        return filterRefused ? Answer{State::refused, memoryRefused, "The spatial filter was refused"} : Answer{};
    }
    void release() override { part = 0, accepted = {}; }
    std::uint64_t bytes() override { return stock() + part; }
};

struct View {
    Device device;
    UpscalePolicy policy;
    upscaling::View owner;
    upscaling::PlanInput input;

    explicit View(Extent size = hd) {
        device.policy = &policy;
        resize(size);
        input.compositeSnapshot = false;
        for (auto& path : input.temporal)
            path = {true, true, true, none};
        owner.requested = {};
    }
    void resize(Extent size) { input.output = device.size = size; }
    void set(UpscaleMode mode, UpscaleTechnique technique = UpscaleTechnique::automatic) {
        const Upscale next{mode, technique};
        if (next != owner.requested)
            owner.requested = next, ++owner.edits;
    }
    // One picture. A held one completes nothing.
    upscaling::Choice draw() {
        input.request = owner.requested;
        const auto choice = policy.prepare(input, owner, device);
        if (choice.draw)
            upscaling::completed(owner, choice, {}, false, 0);
        else
            owner.state.reason = choice.reason;
        return choice;
    }
    upscaling::Choice draw(unsigned times) {
        for (unsigned i = 1; i < times; ++i)
            (void)draw();
        return draw();
    }
};

constexpr std::array modes{UpscaleMode::native, UpscaleMode::quality, UpscaleMode::balanced, UpscaleMode::performance,
                           UpscaleMode::ultraPerformance};

// The menu reads the sizes that the temporal technique draws.
void sizes() {
    const auto agrees = [](const UpscaleAvailability& menu) {
        for (const auto mode : modes) {
            View view;
            view.set(mode, UpscaleTechnique::temporal);
            const auto drawn = view.draw();
            const auto& row = menu.modes[unsigned(mode)];
            check(drawn.draw && drawn.active == UpscaleActive::temporal && row.available &&
                      Extent{row.width, row.height} == drawn.render,
                  "The menu shows another size than the temporal technique draws");
        }
    };
    View view;
    (void)view.draw();
    const auto& menu = view.owner.state.support.temporal;
    agrees(menu);
    check(menu.modes[2].width == 1287 && menu.modes[2].height == 724 && menu.modes[5].width == 960 && menu.modes[5].height == 540,
          "The temporal sizes at 1080p changed");
    rejects([&] {
        auto old = menu;
        for (const auto mode : modes) {
            const auto size = upscaling::renderSize(hd, mode);
            old.modes[unsigned(mode)].width = size.width, old.modes[unsigned(mode)].height = size.height;
        }
        agrees(old);
    }, "The sizes of built-in FSR passed for the temporal technique");
    view.device.offer.temporal = historyUnavailable;
    view.resize({1280, 720});
    (void)view.draw();
    check(!menu.available && menu.reason == historyUnavailable && menu.modes[1].width == 1280, "A missing history was offered");
}

// Every kind of refusal stands in steady play and is forgotten by the same edits.
void refusals() {
    for (const auto reason : {programMissing, evaluationFailed, memoryRefused, limits}) {
        View view;
        auto& answer = view.device.upscale[2];
        answer = {State::refused, reason, "The program is missing"};
        view.set(UpscaleMode::quality);
        for (unsigned i = 0; i < 1000; ++i)
            check(view.draw().active == UpscaleActive::temporal, "A refusal has no fallback");
        const auto& state = view.owner.state;
        check(view.device.attempts[2] == 1, "A refusal was retried in steady play");
        check(state.reason == reason && state.detail == "The program is missing", "The refusal is not named");
        check(!state.support.fsr.available && state.support.fsr.reason == reason && state.support.fsr.detail == state.detail &&
                  state.support.fsr.modes[2].available,
              "A refused technique is still offered");
        answer = {};
        // Off and back before anything drew.
        view.set(UpscaleMode::off);
        view.set(UpscaleMode::quality);
        check(view.draw().active == UpscaleActive::fsr31 && view.device.attempts[2] == 2, "Off and the mode again did not ask again");
        check(state.support.fsr.available && state.support.fsr.reason == none && state.reason == none && state.detail.empty(),
              "An accepted technique kept its old refusal");
    }
    // Another size and another kind of picture need other memory and other programs.
    for (const bool size : {true, false}) {
        View view;
        view.input.compositeSnapshot = true;
        view.device.upscale[2] = {State::refused, memoryRefused, "No memory"};
        view.set(UpscaleMode::quality);
        (void)view.draw(10);
        view.device.upscale[2] = {};
        if (size)
            view.resize({1280, 720});
        else
            view.input.compositeSnapshot = false;
        check(view.draw().active == UpscaleActive::fsr31, size ? "Another size kept the refusal" : "Reflections that went off kept the refusal");
    }
    // An edit without a refusal prepares nothing twice.
    View view;
    view.set(UpscaleMode::quality);
    (void)view.draw(3);
    const auto edits = view.device.edits;
    view.set(UpscaleMode::off);
    view.set(UpscaleMode::quality);
    (void)view.draw(3);
    check(view.device.edits == edits, "The same request without a refusal was treated as an edit");
    // A failure in the background or while drawing counts from the next picture on.
    view.policy.refuse(2, evaluationFailed, "The camera program failed");
    check(view.draw().active == UpscaleActive::temporal && view.owner.state.reason == evaluationFailed, "A late failure still draws");
    // What this device never offered keeps its own reason.
    view.policy.refuseAll(evaluationFailed, "The camera program failed");
    (void)view.draw();
    check(view.owner.state.support.dlss.reason == backendUnavailable, "A technique that was never offered lost its reason");
}

void order() {
    View view;
    auto& device = view.device;
    device.vendor = true;
    device.upscale[0] = {State::refused, viewLimit, "Four views"};
    device.upscale[1] = {State::refused, memoryRefused, "No memory"};
    view.set(UpscaleMode::performance);
    auto choice = view.draw();
    const auto& state = view.owner.state;
    check(choice.active == UpscaleActive::fsr31 && device.attempts == std::array{1u, 1u, 1u} && state.reason == viewLimit &&
              state.detail == "Four views" && state.providerVersion == upscaling::fsr31::version,
          "Automatic did not go through DLSS, AMD's runtime and built-in FSR");
    check(!state.support.dlss.available && !state.support.fsrRuntime.available && state.support.fsr.available, "The menu forgot a vendor refusal");
    // A refusal of this picture alone is not remembered.
    View token;
    token.device.vendor = true;
    token.device.upscale[0] = {State::refused, limits, {}, true};
    token.set(UpscaleMode::quality);
    check(token.draw().active == UpscaleActive::fsr31Runtime && token.owner.state.support.dlss.available &&
              token.owner.state.providerVersion == "9",
          "A passing refusal was kept");
    token.device.upscale[0] = {};
    check(token.draw().active == UpscaleActive::dlss, "A passing refusal outlived its picture");
    for (const auto technique : {UpscaleTechnique::fsr, UpscaleTechnique::temporal}) {
        View own;
        own.device.vendor = true;
        own.set(UpscaleMode::quality, technique);
        (void)own.draw(5);
        check(!own.device.attempts[0] && !own.device.attempts[1], "A named built-in technique asked a vendor");
        check(own.owner.state.providerVersion == (technique == UpscaleTechnique::fsr ? upscaling::fsr31::version : ""),
              "The reported version is not that of the technique");
    }
}

// Bloom that needs the coverage of each sample, without jitter: only the stock resolve at full size is right.
void nativeSize() {
    View view;
    view.input.allowSuperResolution = false;
    view.input.combinationReason = combinationUnsupported;
    view.input.combinationDetail = "Coverage bloom needs per-sample coverage";
    view.input.jitterEnabled = false;
    for (auto& path : view.input.temporal)
        path.prepared = false;
    view.set(UpscaleMode::quality);
    const auto right = [](const upscaling::Choice& choice, bool stock) {
        check(choice.draw && choice.render == hd && stock, "A view that needs the stock resolve drew a smaller scene");
    };
    const auto drawn = view.draw();
    right(drawn, view.policy.stockOnly());
    check(view.owner.state.reason != none, "Full size has no reason");
    rejects([&] {
        const auto old = upscaling::choose(view.input, view.owner.state.support);
        right(old, false);
    }, "The spatial filter passed for the stock resolve");
    // The first refusal says why, not the size that follows from it.
    View depth;
    depth.input.spatialNeedsDepth = true;
    depth.input.temporalSampling = false;
    depth.set(UpscaleMode::quality);
    const auto choice = depth.draw();
    check(choice.render == hd && choice.reason == requiresNativeSize && depth.policy.stockOnly(), "Rain drew without full-size depth");
    // Without its filter a view draws at full size and says so.
    View filter;
    filter.input.temporalSampling = false;
    filter.device.filterRefused = true;
    filter.set(UpscaleMode::quality);
    check(filter.draw().render == hd && filter.owner.state.reason == samplingUnsupported, "A refused filter drew a smaller scene");
    filter.device.filterRefused = false;
    filter.set(UpscaleMode::balanced);
    check(filter.draw().render != hd, "An edit did not ask for the filter again");
}

// The same view at the same size is admitted alike on every device.
void budgets() {
    using Memory = UpscaleHost::Memory;
    const auto room = [](Memory memory) { return UpscalePolicy::replacementRoom(memory, std::nullopt); };
    const auto rule = [](auto&& room) {
        check(room(Memory{}) == 768 * MIB, "An empty view has another budget");
        check(room(Memory{200 * MIB, 200 * MIB, 200 * MIB}) == 768 * MIB, "What a view gives up counts against its replacement");
        check(room(Memory{200 * MIB, 200 * MIB, 0}) == 768 * MIB, "Pictures that stay reduced the budget of one view");
        check(room(Memory{600 * MIB, 100 * MIB, 100 * MIB}) == 524 * MIB, "Other views do not count against the group");
        check(room(Memory{1100 * MIB, 0, 0}) == 0, "A group over its budget has room");
    };
    rule(room);
    rejects([&] { rule([](Memory m) { return 768 * MIB - std::min(768 * MIB, m.own - m.released); }); },
            "A view budget less its own pictures passed");
    const auto card = [](std::uint64_t free, std::uint64_t optional = 0) {
        return std::optional(detail::GpuMemory{.budget = 65536 * MIB, .used = 65536 * MIB - free, .optional = optional});
    };
    // Of 740 MiB without optional parts, 555 MiB are their share. 100 MiB belong to other parts.
    check(UpscalePolicy::replacementRoom({300 * MIB, 200 * MIB, 200 * MIB, 80 * MIB}, card(440 * MIB, 220 * MIB)) == 455 * MIB,
          "The room is not the share of the free memory with the released part");
    check(UpscalePolicy::replacementRoom({200 * MIB, 200 * MIB, 200 * MIB}, card(40 * MIB, 200 * MIB)) == 200 * MIB,
          "A view cannot replace what it has with the same size");
    check(UpscalePolicy::replacementRoom({1100 * MIB, 0, 0}, card(4096 * MIB)) == 3072 * MIB, "A fixed budget reduced a reported one");
    check(UpscalePolicy::historyRoom({900 * MIB, 300 * MIB, 300 * MIB}, std::nullopt) == 124 * MIB &&
              UpscalePolicy::historyRoom({700 * MIB, 700 * MIB, 0}, std::nullopt) == 68 * MIB &&
              UpscalePolicy::historyRoom({}, card(5)) == 5,
          "The room for a history changed");
    for (const std::uint64_t others : {0, 700, 1000}) {
        View view;
        view.device.elsewhere = others * MIB;
        view.set(UpscaleMode::quality);
        const auto choice = view.draw();
        check((choice.active == UpscaleActive::fsr31) == (others < 1000), "Another admission beside the same views");
        check(others < 1000 || (view.owner.state.reason == memoryBudget && view.owner.state.detail.contains("budget")),
              "A full budget is not named");
    }
    // Reported free memory decides instead of the fixed budgets.
    for (const std::uint64_t left : {10, 4096}) {
        View view;
        view.device.elsewhere = 1000 * MIB;
        view.device.left = left * MIB;
        view.set(UpscaleMode::quality);
        check((view.draw().active == UpscaleActive::fsr31) == (left == 4096), "The choice did not follow the free memory");
    }
}

std::uint64_t pixels(std::uint64_t bytes) { return bytes * hd.width * hd.height; }

// The finer history comes back in the tier of the view profile, where it fits.
void tiers() {
    const auto cycle = [](TemporalHistory tier, std::uint64_t elsewhere = 0) {
        View view;
        view.device.offer.history = tier;
        view.device.field = pixels(tier == TemporalHistory::output ? 8 : 40);
        view.set(UpscaleMode::quality);
        check(view.draw().active == UpscaleActive::fsr31 && !view.device.field && !view.device.pictures, "Super resolution kept the stock history");
        view.device.elsewhere = elsewhere;
        view.set(UpscaleMode::off);
        check(view.draw().active == UpscaleActive::off && view.device.pictures, "Off did not come back");
        check(!view.policy.missesHistory(), "Off came back without its history");
        return view.device.field;
    };
    const auto same = [&](auto&& restored) {
        check(restored(TemporalHistory::automatic) == pixels(40) && restored(TemporalHistory::output) == pixels(8),
              "The restored history has another tier than the view profile");
    };
    same([&](TemporalHistory tier) { return cycle(tier); });
    rejects([&] { same([&](TemporalHistory) { return cycle(TemporalHistory::output); }); }, "The compact history passed for the full one");
    // 1024 MiB for all views. The pictures take 32 MiB, and 100 MiB are too little for the full history.
    check(cycle(TemporalHistory::automatic, 892 * MIB) == pixels(8), "The compact history was not used where only it fits");
    // At 3840 x 2160 the full history needs 633 MiB, more than the sixteenth of a GPU with 8 GB.
    for (const std::uint64_t budget : {7372, 23040}) {
        View view({3840, 2160});
        view.device.offer.historyLimit = 1024 * MIB;
        view.device.budget = budget * MIB, view.device.left = 4096 * MIB;
        view.set(UpscaleMode::quality, UpscaleTechnique::temporal);
        check(view.draw().active == UpscaleActive::temporal && view.device.field == (budget == 7372 ? 8ull : 40ull) * 3840 * 2160,
              "The history does not follow the size of the GPU memory");
    }
    // A history that a refused attempt released does not count against its replacement.
    View lost({2560, 1440});
    lost.device.offer.historyLimit = 1024 * MIB;
    lost.device.budget = 7372 * MIB, lost.device.left = 4096 * MIB;
    lost.device.field = 40ull * 2560 * 1440;
    lost.device.releasesFirst = true;
    lost.device.upscale[2] = {State::refused, memoryRefused, "No memory"};
    lost.set(UpscaleMode::quality);
    check(lost.draw().active == UpscaleActive::temporal && lost.device.field == 40ull * 2560 * 1440,
          "A refused technique left the view with the small history");
    // The stock pictures that it released are required images. They add nothing to the share of optional parts.
    View beside({2560, 1440});
    beside.device = lost.device, beside.device.policy = &beside.policy, beside.device.pictures = true;
    beside.device.others = 400 * MIB, beside.device.left = 219 * MIB;
    beside.set(UpscaleMode::quality);
    check(beside.draw().active == UpscaleActive::temporal && beside.device.field == 8ull * 2560 * 1440,
          "Released stock pictures took room from the optional parts of other views");
    View named;
    named.set(UpscaleMode::quality, UpscaleTechnique::temporal);
    check(named.draw().active == UpscaleActive::temporal && named.device.field == pixels(40) && !named.device.last.pictures,
          "The temporal technique made another history");
}

// A refused allocation costs one try in 300 views. A budget costs none.
void waiting() {
    constexpr unsigned pause = raysynapse::gpu::passes::visibility::MemoryWait::pause;
    const auto steady = [](auto&& tries) {
        check(tries(pause) == 1, "A refused history was tried again in steady play");
        check(tries(1) == 1 && tries(pause) == 1, "A refused history was not tried again after its pause");
    };
    View view;
    auto& device = view.device;
    device.noFields = true;
    view.set(UpscaleMode::quality, UpscaleTechnique::temporal);
    const auto tries = [&](unsigned views) {
        const auto before = device.asked;
        for (unsigned i = 0; i < views; ++i)
            check(view.draw().active == UpscaleActive::single, "A refused history has no fallback");
        return device.asked - before;
    };
    steady(tries);
    rejects([&] { steady([](unsigned views) { return views; }); }, "A try in every view passed");
    rejects([&] { unsigned first = 1; steady([&](unsigned) { return std::exchange(first, 0u); }); }, "A refusal for good passed");
    check(view.owner.state.reason == memoryRefused && view.owner.state.detail == "A history was refused", "The refused history is not named");
    device.noFields = false;
    view.set(UpscaleMode::off);
    view.set(UpscaleMode::quality, UpscaleTechnique::temporal);
    check(view.draw().active == UpscaleActive::temporal, "An edit did not end the pause");

    device.noFields = true;
    device.field = 0;
    (void)view.draw(2);
    device.noFields = false;
    device.offer.history = TemporalHistory::output;
    check(view.draw().active == UpscaleActive::temporal && device.field == pixels(8), "Another view profile kept the pause");

    View full;
    full.device.elsewhere = 1000 * MIB;
    full.set(UpscaleMode::quality, UpscaleTechnique::temporal);
    (void)full.draw(50);
    check(!full.device.asked && full.owner.state.reason == memoryBudget && !full.owner.state.preparing, "A budget was tried on the device");
    full.device.elsewhere = 0;
    check(full.draw().active == UpscaleActive::temporal, "Room that came back was not used");
    View large({7680, 4320});
    large.set(UpscaleMode::quality, UpscaleTechnique::temporal);
    (void)large.draw();
    check(large.owner.state.reason == limits && large.owner.state.detail.contains("per-buffer limit"), "A buffer limit was reported as a budget");
}

// Off always draws a complete picture, also when its finer history does not come back.
void off() {
    for (const bool refused : {true, false}) {
        View view;
        view.device.field = pixels(40);
        view.set(UpscaleMode::quality);
        (void)view.draw();
        view.set(UpscaleMode::off);
        if (refused)
            view.device.noFields = true;
        else
            view.device.elsewhere = 980 * MIB;
        (void)view.draw(2);
        const auto choice = view.draw();
        check(choice.draw && choice.active == UpscaleActive::off && view.device.pictures && !view.device.field, "Off shows no picture");
        check(view.owner.state.reason == (refused ? memoryRefused : memoryBudget) && view.policy.missesHistory(), "Off does not say what is missing");
        const auto asked = view.device.asked;
        (void)view.draw(100);
        check(view.device.asked == asked, "Off asks on every picture");
        view.device.noFields = false, view.device.elsewhere = 0;
        (void)view.draw(300);
        check(view.device.field == pixels(40) && view.owner.state.reason == none, "The history did not come back later");
    }
    // A view that never had the finer history does not ask for it, and one without temporal samples does not need it.
    View own;
    (void)own.draw(3);
    check(!own.device.asked, "Off prepared a history that nothing took");
    own.device.field = pixels(8);
    own.set(UpscaleMode::quality);
    (void)own.draw();
    own.set(UpscaleMode::off);
    own.input.temporalSampling = false;
    check(own.draw().draw && !own.device.field, "A single sample restored a temporal history");
    own.input.temporalSampling = true;
    check(own.draw().draw && own.device.field, "Temporal samples did not bring the history back");
    // 6K: the finer history fits nowhere, and the picture still draws.
    View wide({6016, 3384});
    wide.device.pictures = false;
    check(wide.draw().draw && wide.owner.state.reason == none, "A history that never fits held back Off");
}

// A device that answers later, or whose submitted work still reads the old images.
void transitions() {
    View view;
    auto& device = view.device;
    const auto& state = view.owner.state;
    (void)view.draw(2);
    device.upscale[2] = {State::preparing};
    view.set(UpscaleMode::quality);
    auto choice = view.draw(3);
    check(choice.draw && choice.active == UpscaleActive::off && state.preparing && !state.heldLastPicture && state.reason == notPrepared,
          "The current technique stopped while the next prepares");
    device.upscale[2] = {};
    check(view.draw().active == UpscaleActive::fsr31 && !state.preparing && state.reason == none, "The prepared technique did not take over");
    // Back to the temporal technique: super resolution draws until the history is there.
    device.later = true;
    view.set(UpscaleMode::quality, UpscaleTechnique::temporal);
    choice = view.draw(3);
    check(choice.draw && choice.active == UpscaleActive::fsr31 && choice.render == device.accepted && state.preparing && device.asked == 1,
          "The history is made more than once or nothing draws meanwhile");
    device.later = false;
    choice = view.draw();
    check(choice.active == UpscaleActive::temporal && device.field == pixels(40) && !device.part && !state.preparing, "The finished history was not used");
    // Both do not fit together: super resolution goes first and the last picture stays.
    view.set(UpscaleMode::quality);
    (void)view.draw(2);
    check(state.active == UpscaleActive::fsr31, "FSR did not come back");
    device.elsewhere = 1024 * MIB - device.part - 60 * MIB;
    device.later = true;
    view.set(UpscaleMode::off);
    choice = view.draw();
    check(!choice.draw && !device.part && device.making && state.preparing, "A full budget kept both techniques");
    device.later = false;
    check(view.draw().active == UpscaleActive::off, "Off did not follow its history");
    // Submitted work holds the last picture. It is no refusal, and nothing is allocated.
    View busy;
    busy.device.field = pixels(40);
    busy.set(UpscaleMode::quality);
    (void)busy.draw();
    busy.device.finished = false;
    busy.set(UpscaleMode::off);
    choice = busy.draw(5);
    check(!choice.draw && choice.reason == notPrepared && busy.owner.state.preparing && !busy.device.asked && !busy.device.waits,
          "A view waited for the queue or drew over the images it waits for");
    busy.device.finished = true;
    check(busy.draw().active == UpscaleActive::off, "The view did not go on");
    busy.device.upscale[2] = {State::hold, none, "Waiting for the previous view"};
    busy.set(UpscaleMode::quality);
    choice = busy.draw();
    check(!choice.draw && busy.owner.state.preparing && busy.owner.state.detail == "Waiting for the previous view" &&
              busy.owner.state.active == UpscaleActive::off,
          "A held attempt was reported as a refusal");
}

// A group of targets divides its memory once. Its share replaces the arithmetic of one view.
void shares() {
    View view;
    view.device.keepsPictures = true;
    view.device.share = pixels(8);
    view.set(UpscaleMode::quality, UpscaleTechnique::temporal);
    check(view.draw().active == UpscaleActive::temporal && view.device.field == pixels(8), "A target left its share");
    View none;
    none.device.share = 0;
    none.set(UpscaleMode::quality, UpscaleTechnique::temporal);
    check(none.draw().active == UpscaleActive::single && !none.device.asked, "A target without a share took memory");
}

void unlit() {
    UpscaleState state;
    upscaling::PlanInput input;
    input.output = hd;
    input.request = Upscale{UpscaleMode::quality};
    const auto choice = UpscalePolicy::plain(input, state);
    check(choice.draw && choice.render == hd && state.reason == combinationUnsupported && state.detail.contains("photometric") &&
              !state.preparing && !state.support.fsr.available,
          "A view without physical light prepared a technique");
}

// A view with four samples that upscaling needs with one. The device refuses the new images until told otherwise.
struct Camera {
    // What an implementation gives the memory.
    using Rule = SampleSwitch::Wanted (*)(SampleSwitch::Wanted, const Upscale&);
    Rule rule;
    SampleSwitch memory{};
    SampleSwitch::Wanted wanted{.size = {3840, 2160}};
    upscaling::View view{};
    bool refusing = true, busy = false;
    unsigned tries = 0;

    explicit Camera(Rule given) : rule(given) {
        view.submitted = 2;
        view.reset = false;
        view.state.sceneSamples = 4;
        view.state.historyFrames = 2;
        request({UpscaleMode::quality});
    }
    void request(Upscale next) {
        view.requested = next;
        ++view.edits;
    }
    // One frame. True when it draws with the new samples.
    bool frame() {
        wanted.edits = view.edits;
        memory.ask(rule(wanted, view.requested));
        if (memory.rests()) {
        } else if (busy)
            memory.hold(notPrepared, "busy");
        else if (++tries; refusing)
            memory.refuse(memoryRefused, "images");
        else {
            memory.done();
            return true;
        }
        memory.wait(view);
        return false;
    }
    void refused(unsigned count) {
        for (unsigned i = 0; i < 3; ++i) {
            const auto& s = view.state;
            check(!frame() && tries == count && s.reason == memoryRefused && s.detail == "images" && !s.preparing,
                  "A refused change of the samples is not reported, or every frame tries it again");
            check(s.heldLastPicture && s.sceneSamples == 4 && s.historyFrames == 2, "A refused change of the samples lost the last picture");
            check(!view.reset, "A refused change of the samples cut a history that it never touched");
        }
    }
    void draws(unsigned count, const std::string& after) {
        refusing = false;
        check(frame() && tries == count && !memory.rests(), "A refused change of the samples stayed after " + after);
    }
};

void samples() {
    const Camera::Rule shared = [](SampleSwitch::Wanted wanted, const Upscale&) { return wanted; };
    // The rules that the implementations had. One knew the request alone, the other its value and not its edits.
    const Camera::Rule requests = [](SampleSwitch::Wanted wanted, const Upscale&) { return SampleSwitch::Wanted{.edits = wanted.edits}; };
    const Camera::Rule values = [](SampleSwitch::Wanted wanted, const Upscale& request) {
        wanted.edits = unsigned(request.mode) + 16 * unsigned(request.technique);
        return wanted;
    };
    const auto smaller = [](Camera::Rule rule) {
        Camera camera(rule);
        camera.refused(1);
        camera.wanted.size = {1280, 720};
        camera.draws(2, "another size");
    };
    const auto offAndOn = [](Camera::Rule rule) {
        Camera camera(rule);
        camera.refused(1);
        camera.request({UpscaleMode::off});
        camera.request({UpscaleMode::quality});
        camera.draws(2, "Off and the same mode between two frames");
    };
    smaller(shared);
    offAndOn(shared);
    offAndOn(requests);
    smaller(values);
    rejects([&] { smaller(requests); }, "A rule without the size passed");
    rejects([&] { offAndOn(values); }, "A rule without the edits passed");

    Camera camera(shared);
    camera.refused(1);
    ++camera.wanted.targets;
    camera.refused(2);
    ++camera.wanted.profiles;
    camera.refused(3);
    camera.request({UpscaleMode::balanced});
    camera.busy = true;
    for (unsigned i = 0; i < 3; ++i)
        check(!camera.frame() && camera.tries == 3 && camera.view.state.preparing && camera.view.state.reason == notPrepared,
              "Waiting for the last view counts as a refusal");
    camera.busy = false;
    camera.draws(4, "the wait");
    check(!camera.memory.ask(camera.wanted), "The same request is new in the next frame");
}

// The window of a browser while the images of new render targets are on their way. It shows two frames of history before.
struct Window {
    using Wait = void (*)(const SampleSwitch&, upscaling::View&);
    Wait wait;
    SampleSwitch images{};
    SampleSwitch::Wanted wanted{.size = {1920, 1080}};
    upscaling::View view{};
    upscaling::Choice choice{.active = UpscaleActive::fsr31, .render = {1280, 720}, .output = hd, .draw = true, .history = true};
    double time = 0;

    explicit Window(Wait given) : wait(given) {
        view.requested = {UpscaleMode::quality};
        images.ask(wanted);
        draw(), draw();
        check(view.state.historyFrames == 2 && !view.state.reset, "The window has no history to keep");
    }
    void draw() {
        const auto next = upscaling::stamp(view, choice, time += .016, false, 0);
        upscaling::completed(view, choice, next, upscaling::needsReset(view.previous, next), 18);
    }
    void open() { // setTargets, and two frames in which the answer is out.
        ++wanted.targets;
        check(images.ask(wanted), "Other render targets are not another try");
        for (unsigned i = 0; i < 2; ++i) {
            images.hold(notPrepared, "on their way");
            wait(images, view);
            check(view.state.preparing && view.state.heldLastPicture && view.state.historyFrames == 2, "The window does not say that it waits");
        }
    }
    void goesOn(const char* after) {
        images.done();
        draw();
        check(view.state.historyFrames == 3 && !view.state.reset && !view.state.heldLastPicture, after);
    }
};

void targets() {
    const Window::Wait shared = [](const SampleSwitch& images, upscaling::View& view) { images.wait(view); };
    const auto opened = [](Window::Wait wait) {
        Window window(wait);
        window.open();
        window.goesOn("A new render target cut the window");
    };
    opened(shared);
    // The rule that the browser had.
    rejects([&] { opened([](const SampleSwitch& images, upscaling::View& view) { images.report(view.state), upscaling::abandoned(view); }); },
            "A window that starts again passed");
    { // The target goes before its images are there.
        Window window(shared);
        window.open();
        window.open();
        window.goesOn("A render target that was never there cut the window");
    }
    { // A refusal persists until the request changes.
        Window window(shared);
        window.open();
        window.images.refuse(memoryRefused, "images");
        for (unsigned i = 0; i < 3; ++i) {
            check(!window.images.ask(window.wanted) && window.images.rests(), "A refusal is asked again in every frame");
            window.images.wait(window.view);
            const auto& state = window.view.state;
            check(state.reason == memoryRefused && !state.preparing && state.heldLastPicture && state.historyFrames == 2,
                  "Refused render targets are not reported, or took the picture of the window");
        }
        ++window.wanted.targets;
        check(window.images.ask(window.wanted) && !window.images.rests(), "Without the targets the refusal stays");
        window.goesOn("Refused render targets cut the window");
    }
    // What changes in the window itself still starts its history again.
    const auto restarts = [&](auto change, const char* what) {
        Window window(shared);
        window.open();
        change(window);
        window.images.done();
        window.draw();
        check(window.view.state.historyFrames == 1 && window.view.state.reset, what);
    };
    restarts([](Window& one) { one.view.requested.mode = UpscaleMode::performance, one.choice.render = {960, 540}; }, "Another mode kept the history");
    restarts([](Window& one) { one.choice.output = {2560, 1440}; }, "Another size kept the history");
    restarts([](Window& one) { one.choice.active = UpscaleActive::temporal; }, "Another technique kept the history");
    restarts([](Window& one) { one.view.reset = true; }, "reset() between the frames got lost");
}
} // namespace

int main() try {
    sizes();
    refusals();
    order();
    nativeSize();
    budgets();
    tiers();
    waiting();
    off();
    transitions();
    shares();
    unlit();
    samples();
    targets();
    std::puts("Upscaling policy passed");
} catch (const std::exception& error) {
    std::fprintf(stderr, "%s\n", error.what());
    return 1;
}
