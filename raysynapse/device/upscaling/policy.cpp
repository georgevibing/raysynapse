// SPDX-License-Identifier: MIT
#include "../transport.hpp"
#include "../passes/temporal.hpp"

namespace raysynapse::gpu::passes::temporal {
namespace {
using upscaling::Choice;
using upscaling::Extent;
using upscaling::PlanInput;
using State = UpscaleHost::Answer::State;

constexpr unsigned portable = 2; // Index in PlanInput::refused.

constexpr std::uint64_t less(std::uint64_t from, std::uint64_t take) { return from - std::min(from, take); }

UpscaleAvailability& entry(UpscaleSupport& support, unsigned technique) {
    return technique == 0 ? support.dlss : technique == 1 ? support.fsrRuntime : support.fsr;
}
// Index of the technique if the choice is super resolution.
std::optional<unsigned> superResolution(const Choice& choice) {
    if (choice.providerPending)
        return 1u;
    switch (choice.active) {
    case UpscaleActive::dlss: return 0u;
    case UpscaleActive::fsr4:
    case UpscaleActive::fsr31Runtime: return 1u;
    case UpscaleActive::fsr31: return portable;
    default: return std::nullopt;
    }
}
// `budget`: a mode that needs more is not offered.
UpscaleSupport offered(const PlanInput& input, const UpscaleHost::Offer& offer, std::uint64_t budget) {
    UpscaleSupport support;
    support.dlss.provider = UpscaleActive::dlss;
    support.fsrRuntime.provider = UpscaleActive::fsr31Runtime;
    upscaling::decline(support.dlss, UpscaleReason::backendUnavailable);
    upscaling::decline(support.fsrRuntime, UpscaleReason::backendUnavailable);
    support.fsr = upscaling::portableSupport(input.output, input.tier, input.limits, offer.linked, input.compositeSnapshot, budget);
    if (!offer.linked)
        support.fsr.reason = UpscaleReason::notBuilt;
    support.temporal = upscaling::temporalSupport(input.output, offer.temporal);
    return support;
}
} // namespace

bool UpscalePolicy::anyRefused() const noexcept {
    return history || enlarging || std::ranges::any_of(refused, [](const Refusal& r) { return bool(r); });
}
void UpscalePolicy::forget() noexcept {
    refused = {};
    history = enlarging = {};
    bare = false;
    wait.retry();
}
void UpscalePolicy::refuse(unsigned technique, UpscaleReason reason, std::string detail) {
    // A technique that was not offered keeps the reason that is already reported.
    if (entry(support, technique).available)
        refused.at(technique) = {reason == UpscaleReason::none ? UpscaleReason::evaluationFailed : reason, std::move(detail)};
}
void UpscalePolicy::refuseAll(UpscaleReason reason, const std::string& detail) {
    for (unsigned i = 0; i < refused.size(); ++i)
        if (!refused[i])
            refuse(i, reason, detail);
}
void UpscalePolicy::provided(unsigned technique, UpscaleActive provider, std::string version) {
    auto& used = entry(support, technique);
    used.provider = provider;
    used.providerVersion = std::move(version);
}
void UpscalePolicy::publish(UpscaleSupport& menu) const {
    menu = support;
    for (unsigned i = 0; i < refused.size(); ++i)
        if (refused[i]) {
            auto& technique = entry(menu, i);
            technique.available = false;
            technique.reason = refused[i].reason;
            technique.detail = refused[i].detail;
        }
}

std::uint64_t UpscalePolicy::replacementRoom(const UpscaleHost::Memory& memory, std::optional<detail::GpuMemory> card) {
    if (!card)
        return std::min(upscaling::viewBudget, less(upscaling::combinedBudget, less(memory.live, memory.released)));
    card->leaving += memory.stock;
    card->drop(less(memory.released, memory.stock));
    return std::max(card->spare(), memory.released);
}
std::uint64_t UpscalePolicy::historyRoom(const UpscaleHost::Memory& memory, const std::optional<detail::GpuMemory>& card) {
    return card ? card->free() : std::min(less(upscaling::viewBudget, memory.own), less(upscaling::combinedBudget, memory.live));
}

Choice UpscalePolicy::plain(PlanInput input, UpscaleState& state) {
    input.photometric = false;
    const auto choice = upscaling::choose(input, state.support);
    state.preparing = false;
    state.reason = choice.reason;
    state.detail = upscaling::choiceDetail(input, choice, state.support);
    return choice;
}

// The device refused. The next views wait, because another attempt costs a queue wait and a failed allocation.
void UpscalePolicy::rest(Answer& answer) {
    history = {answer.reason, answer.detail};
    wait.refuse();
}

UpscaleHost::Answer UpscalePolicy::restore(UpscaleHost& host, const UpscaleHost::Offer& offer,
                                           std::optional<detail::GpuMemory> card, bool fields, bool needed) {
    auto live = host.live();
    if (live.restoring) {
        auto answer = host.accept();
        if (answer.state != State::ready && answer.state != State::refused)
            return answer;
        if (answer.state == State::refused) {
            bare |= !asked.field;
            rest(answer);
        }
        live = host.live();
    }
    if (live.fields)
        gone = false;
    fields &= !live.fields;
    if (live.pictures && !fields) {
        history = {};
        return {};
    }
    gone |= fields; // Until it exists. A view that requested it here does not create it on its first draw.
    const Answer refusal{State::refused};
    const bool resting = wait.next() != nullptr;
    if (!resting)
        bare = false;

    // The budget check is arithmetic only, so every view repeats it.
    if (!card)
        card = host.card();
    const auto room = historyRoom(host.memory(), card);
    const auto pictures = live.pictures ? 0 : host.pictureBytes();
    asked = {.pictures = !live.pictures};
    bool fits = pictures <= room;
    if (fields && !resting) {
        const auto compact = std::uint64_t(size.width) * size.height * 8;
        if (card)
            card->promised += pictures;
        const auto beside = card ? card->spare() : std::min(windowBudget, less(room, pictures));
        asked.field = live.share ? *live.share
                                 : historyBytes({size.width, size.height}, offer.history, offer.historyLimit, offer.unit, beside,
                                                card ? card->finer() : UINT64_MAX);
        if (!asked.field || !fits) {
            const bool known = bool(history);
            fits = asked.field && fits;
            const upscaling::LimitFailure limit{"temporal history per-buffer limit", offer.historyLimit, compact, " bytes"};
            history = limit.enabled < limit.required
                ? Refusal{UpscaleReason::limits, "Upscaling fallback: " + upscaling::limitDetail(limit, size, size)}
                : Refusal{UpscaleReason::memoryBudget, upscaling::budgetDetail("Upscaling fallback history",
                      pictures + pairBytes(compact, offer.unit), std::min(room, pictures + beside))};
            // Resources that this view released can still count until its last submission completes.
            if (!known && live.busy) {
                history = {};
                return {State::hold};
            }
        }
    } else if (!fields && !fits && !resting)
        history = {UpscaleReason::memoryBudget, upscaling::budgetDetail("Upscaling fallback history", pictures, room)};
    if (resting || !fits) {
        // The stock images alone are enough to draw at full size.
        asked.field = 0;
        if (!fields || live.pictures || !needed || bare || pictures > room)
            return refusal;
    }
    if (live.busy)
        return {State::hold};
    const auto reduced = fields && !asked.field;
    if (!reduced)
        history = {};
    auto answer = host.restore(asked);
    if (answer.state == State::refused) {
        bare |= reduced;
        rest(answer);
        return refusal;
    }
    if (answer.state != State::ready)
        return answer;
    if (reduced)
        return refusal;
    if (fields)
        gone = false;
    return {};
}

Choice UpscalePolicy::prepare(PlanInput input, upscaling::View& owner, UpscaleHost& host) {
    auto& state = owner.state;
    const bool fresh = size != input.output || snapshot != input.compositeSnapshot;
    // Turning it off and on again after a refusal starts a new attempt, even if no image was drawn in between.
    const bool again = std::exchange(edits, owner.edits) != owner.edits && anyRefused();
    const bool edited = again || fresh || request != input.request;
    if (edited) {
        const bool failed = bool(refused[portable]);
        request = input.request;
        forget();
        host.edited(failed);
    }
    const auto offer = host.open();
    input.tier = offer.tier;
    input.limits = offer.limits;
    stock = temporal::stockOnly(input);
    if (offer.temporal != UpscaleReason::none)
        for (auto& path : input.temporal)
            path.prepared = false;
    if (fresh) {
        size = input.output;
        snapshot = input.compositeSnapshot;
        // Free memory changes, so it decides each attempt and not the list.
        support = offered(input, offer, host.card() ? UINT64_MAX : upscaling::viewBudget);
    }
    host.vendors(support, edited, fresh);
    const bool off = !input.request || input.request->mode == UpscaleMode::off;
    // Another view profile needs another history.
    const bool profiled = std::exchange(tier, offer.history) != offer.history;
    if (host.refresh(off) || (std::exchange(restores, offer.restores) != offer.restores) || profiled) {
        history = enlarging = {};
        wait.retry();
    }
    const auto refusals = [&] {
        for (unsigned i = 0; i < refused.size(); ++i)
            if (refused[i])
                input.refused[i] = refused[i].reason;
    };
    refusals();
    const auto before = host.memory();
    const auto initial = off ? std::nullopt : host.card();
    auto card = initial;
    input.availableBytes = replacementRoom(before, card);

    const auto report = [&](const Choice& choice, std::string detail = {}) {
        publish(state.support);
        state.gpuBytes = host.bytes();
        const auto technique = choice.draw ? superResolution(choice) : std::nullopt;
        if (choice.draw)
            state.providerVersion = technique ? entry(state.support, *technique).providerVersion : std::string{};
        // Built only when it can differ, because a steady view calls this in every frame.
        if (!detail.empty())
            state.detail = std::move(detail);
        else if (choice.reason == UpscaleReason::none)
            state.detail.clear();
        else if (!technique || edited || state.reason != choice.reason || state.detail.empty())
            state.detail = upscaling::choiceDetail(input, choice, state.support);
        if (state.detail.empty() && choice.reason != UpscaleReason::none)
            state.detail = choice.reason == history.reason ? history.detail : enlarging.detail;
        return choice;
    };
    const auto hold = [&](Choice choice, std::string detail) {
        choice.draw = false;
        choice.reason = UpscaleReason::notPrepared;
        state.preparing = true;
        return report(choice, std::move(detail));
    };

    // Super resolution, in the order of the request. Every refusal removes one technique, so the loop terminates.
    auto choice = upscaling::choose(input, support);
    bool pending = false, tried = false;
    for (auto technique = superResolution(choice); technique; technique = superResolution(choice)) {
        tried |= *technique == portable;
        auto answer = host.attempt(choice, input);
        if (answer.state == State::ready) {
            state.preparing = false;
            return report(choice);
        }
        if (answer.state == State::hold)
            return hold(choice, std::move(answer.detail));
        if (answer.state == State::preparing) {
            pending = true;
            break;
        }
        input.refused[*technique] = answer.reason == UpscaleReason::none ? UpscaleReason::evaluationFailed : answer.reason;
        if (!answer.passing)
            refuse(*technique, answer.reason, std::move(answer.detail));
        choice = upscaling::choose(input, support);
    }
    if (!tried)
        host.background(off, input.availableBytes);
    refusals();

    // Another technique draws, or the current one continues until the requested one is ready.
    auto live = host.live();
    const bool shown = state.outputWidth > 0;
    const auto current = state.active;
    const bool standing = !refused[portable];
    const bool spatial = live.filter && !enlarging && !stock && !off;
    const bool upscaled = live.upscaled.width && standing && !stock && input.allowSuperResolution && input.jitterEnabled &&
                          input.temporalSampling;
    // With `off` the finer history is restored only after another technique took it. Otherwise the view creates its own. A
    // size whose history does not fit draws without one.
    const bool detail = off ? offer.restores && input.temporalSampling && (!live.pictures || gone || live.unmade) &&
                                  live.share.value_or(detail::temporalBytes(offer.history, size.width, size.height,
                                                                            offer.historyLimit, 2 * offer.historyLimit)) != 0
                            : upscaling::canRestoreTemporal(input);
    const bool filter = !pending && spatial && !detail;
    bool keeps = !pending && shown && current == UpscaleActive::fsr31 && upscaled && !history;
    const auto release = [&] {
        host.release();
        if (!initial)
            return;
        card = initial;
        const auto held = host.memory();
        if (const auto freed = less(before.own, held.own)) {
            const auto now = host.card(); // An attempt can have released the temporal history too.
            const auto stocked = std::min(freed, less(before.stock, held.stock)); // Required images, never optional ones.
            card->leaving += stocked;
            card->drop(freed - stocked, now ? less(card->histories, now->histories) : 0);
        }
    };
    if (!pending && !keeps)
        release();
    const bool needed = pending
        ? (!shown && detail && !(live.pictures && live.fields)) ||
          (shown && current == UpscaleActive::fsr31 && live.cameraPending && !live.pictures && stock)
        : !filter;
    Answer answer;
    if (needed) {
        const auto ask = [&] {
            return restore(host, offer, card, pending ? !shown : detail, !keeps && (off || !spatial));
        };
        answer = ask();
        // The current technique is released first if both do not fit together.
        if (keeps && answer.state == State::refused && history.reason == UpscaleReason::memoryBudget) {
            release();
            keeps = false;
            answer = ask();
        }
    }
    if (answer.state == State::hold)
        return hold(choice, answer.detail.empty() ? "Waiting for the previous view before restoring reconstruction histories"
                                                  : std::move(answer.detail));
    const bool restored = answer.state == State::ready;
    const bool waiting = answer.state == State::preparing && standing && !pending;
    live = host.live();
    bool enlarges = false;
    if (pending || waiting) {
        const bool prepared = detail && !history;
        const bool temporal = !waiting && prepared && live.pictures && live.fields;
        const bool available = current == UpscaleActive::off        ? live.pictures
                               : current == UpscaleActive::temporal ? temporal
                               : current == UpscaleActive::fsr31    ? (pending ? upscaled : keeps)
                                                                    : spatial || (live.pictures && !stock);
        const auto decision = upscaling::choosePending(
            {.hasPicture = shown, .current = current,
             .target = pending ? UpscaleActive::fsr31 : off ? UpscaleActive::off : UpscaleActive::temporal,
             .currentAvailable = available, .temporalPrepared = prepared, .temporalHistoryReady = temporal,
             .offHistoryReady = live.pictures,
             .cameraWaiting = pending && live.cameraPending && current == UpscaleActive::fsr31, .spatialReady = spatial});
        using enum upscaling::PendingAction;
        if (decision.action == keepOff || decision.action == keepFsr || decision.action == upscaling::PendingAction::hold) {
            if (!pending && decision.action != keepFsr)
                release();
            choice = {.reason = decision.reason, .output = input.output, .sceneSamples = input.offSamples,
                      .requestedSamples = input.requestedSamples};
            if (decision.action == keepOff) {
                choice.restoreOffProfile = choice.draw = true;
                choice.render = input.output;
            } else if (decision.action == keepFsr) {
                choice.active = UpscaleActive::fsr31;
                choice.render = live.upscaled;
                choice.formatTier = offer.tier;
                choice.draw = choice.history = choice.jitter = true;
            }
            state.preparing = decision.preparing;
            return report(choice);
        }
        if (pending)
            input.refused[portable] = UpscaleReason::notPrepared;
        enlarges = pending && decision.action == keepSingle;
    }
    if (keeps && !pending)
        release();

    for (auto& path : input.temporal) {
        path.history = !enlarges && restored && live.fields;
        if (!path.history)
            path.reason = history ? history.reason
                          : pending || waiting ? UpscaleReason::notPrepared : UpscaleReason::historyUnavailable;
    }
    choice = upscaling::choose(input, support);
    if (pending)
        choice.reason = UpscaleReason::notPrepared;
    if (choice.active == UpscaleActive::single) {
        bool enlarge = spatial;
        if (enlarge)
            if (auto made = host.filter(choice); made.state == State::refused) {
                enlarging = {made.reason, std::move(made.detail)};
                enlarge = false;
            }
        if (!enlarge) {
            // Do not use the stock resolve on a smaller scene without its history. The stock images are complete at full
            // size, and the first refusal stays as the reported reason.
            const auto reason = !stock && standing && live.filterPending ? UpscaleReason::notPrepared : choice.reason;
            input.requiresNativeSize = true;
            choice = upscaling::choose(input, support);
            if (reason != UpscaleReason::none)
                choice.reason = reason;
            choice.draw = live.pictures;
        }
    } else if (off && !restored) {
        choice.draw = live.pictures;
        choice.reason = history ? history.reason : UpscaleReason::notPrepared;
    }
    const auto use = tried && standing ? upscaling::PreparationUse::superResolution
                     : !off && !stock && choice.active == UpscaleActive::single ? upscaling::PreparationUse::spatial
                                                                               : upscaling::PreparationUse::idle;
    state.preparing = pending || upscaling::isPreparing(
        {.enabled = !off, .use = use,
         .partPending = use == upscaling::PreparationUse::spatial ? live.filterPending : live.partPending,
         .cameraPending = live.cameraPending, .historyPending = live.restoring});
    host.settled(choice);
    return report(choice);
}

bool SampleSwitch::ask(const Wanted& next) {
    if (wanted == next)
        return false;
    wanted = next;
    done();
    return true;
}
void SampleSwitch::hold(UpscaleReason why, std::string_view text) {
    reason = why;
    detail = text;
    refused = false;
}
void SampleSwitch::refuse(UpscaleReason why, std::string text) {
    reason = why;
    detail = std::move(text);
    refused = true;
}
void SampleSwitch::done() noexcept {
    reason = UpscaleReason::none;
    detail.clear();
    refused = false;
}
void SampleSwitch::report(UpscaleState& state) const {
    state.preparing = reason == UpscaleReason::notPrepared;
    state.reason = reason;
    state.detail = detail;
}
void SampleSwitch::wait(upscaling::View& view) const {
    report(view.state);
    upscaling::held(view);
}

} // namespace raysynapse::gpu::passes::temporal
