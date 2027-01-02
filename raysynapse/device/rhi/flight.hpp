// SPDX-License-Identifier: MIT
#pragma once

#include "storage.hpp"
#include <cstddef>

namespace raysynapse::gpu::rhi {

struct Ticket {
    Domain domain;
    std::uint64_t serial = 0;
    bool operator==(const Ticket&) const = default;
};

enum class QueueState { idle, preparing, recorded, submitted, uncertain };

// Owned by a native in-flight slot, never by a single view. Queue tickets refer
// to this device's ordered graphics queue. Neither a view's return value nor a
// surface's presentation result proves the GPU has released anything.
// Created and imported resources share the same submission boundary. The
// native queue may assign its serial before recording or only on acceptance.
class SubmissionState final {
  public:
    SubmissionState() = default;
    SubmissionState(const SubmissionState&) = delete;
    SubmissionState& operator=(const SubmissionState&) = delete;

    [[nodiscard]] QueueState state() const noexcept { return phase; }
    [[nodiscard]] Ticket ticket() const noexcept { return active; }

    void begin(Domain owner) {
        if (phase != QueueState::idle || !owner.device || !owner.epoch)
            throw std::logic_error("Cannot begin an occupied or inactive flight");
        active = {owner, 0};
        phase = QueueState::preparing;
    }

    void seal(std::uint64_t serial = 0) {
        if (phase != QueueState::preparing || (serial && !advances({active.domain, serial})))
            throw std::logic_error("Invalid recording or non-increasing completion ticket");
        active.serial = serial;
        phase = QueueState::recorded;
    }

    // Call before the first queue-visible operation. An error after this point
    // must leave the entire batch pinned unless native rejection is certain.
    void submitting() {
        if (phase != QueueState::recorded)
            throw std::logic_error("Unsealed recording");
        awaiting = true;
        phase = QueueState::uncertain;
    }

    bool submitted(Ticket accepted) noexcept {
        if (!awaiting) return false;
        awaiting = false;
        if (!advances(accepted) || (active.serial && active != accepted))
            return false; // No trustworthy fence. Only teardown may release these objects.
        active = last = accepted;
        phase = QueueState::submitted;
        return true;
    }

    // Only the queue adapter can prove that no submit took place. Once
    // acceptance, loss or a missing signal was reported, this cannot release it.
    bool rejected() noexcept {
        if (!awaiting) return false;
        clear();
        return true;
    }

    void quarantine() noexcept {
        awaiting = false;
        if (phase == QueueState::submitted) phase = QueueState::uncertain;
    }

    bool complete(Ticket completed) noexcept {
        if (phase != QueueState::submitted || completed.domain != active.domain ||
            completed.serial < active.serial)
            return false;
        // A later fence may retire several slots. No new submission on this
        // queue may reuse a serial at or below that observed completion.
        last = completed;
        clear();
        return true;
    }

    bool abandon() noexcept {
        if (phase != QueueState::preparing && phase != QueueState::recorded) return false;
        clear();
        return true;
    }

    // Called only after the native queue has been drained or torn down.
    // Invalidation alone is not permission to release an uncertain batch.
    bool queueDestroyed(Domain destroyed) noexcept {
        if (phase == QueueState::idle || destroyed != active.domain) return false;
        clear();
        return true;
    }

  private:
    bool advances(Ticket value) const noexcept {
        return value.domain == active.domain && value.serial &&
               (last.domain != active.domain || value.serial > last.serial);
    }
    void clear() noexcept {
        if (phase == QueueState::uncertain && active.serial)
            last = active;
        active = {};
        awaiting = false;
        phase = QueueState::idle;
    }
    Ticket active{}, last{};
    QueueState phase = QueueState::idle;
    bool awaiting = false;
};

class Flight final {
  public:
    [[nodiscard]] QueueState state() const noexcept { return submission.state(); }
    [[nodiscard]] Ticket ticket() const noexcept { return submission.ticket(); }

    void begin(const Session& owner, std::size_t count) {
        if (state() != QueueState::idle || !owner.accepts(owner.domain()))
            throw std::logic_error("Cannot begin an occupied or lost flight");
        pins.reserve(count);
        budget = count;
        submission.begin(owner.domain());
    }

    template<class Ref, class Native>
    [[nodiscard]] const Native& retain(const Storage<Ref, Native>& storage, Ref ref) {
        if (state() != QueueState::preparing || pins.size() >= budget)
            throw std::logic_error("Reserve all references before recording");
        if (ref.id.domain != ticket().domain)
            throw std::invalid_argument("Resource belongs to another submission domain");
        auto pin = storage.get(ref);
        auto& object = *pin;
        pins.emplace_back(std::move(pin)); // begin() reserved the room, so this cannot throw.
        return object;
    }

    // The adapter must hold the prepared objects from this point until
    // abandonment or a native completion signal. A queue-side upload is its
    // own accepted batch if it can succeed independently of later work.
    void seal(const Session& owner, std::uint64_t serial) {
        if (!owner.accepts(ticket().domain) || !serial)
            throw std::logic_error("Invalid recording or non-increasing completion ticket");
        submission.seal(serial);
    }

    void submitting() { submission.submitting(); }
    void signalled() noexcept { submission.submitted(ticket()); }
    void quarantine() noexcept { submission.quarantine(); }

    [[nodiscard]] bool complete(Ticket completed) noexcept {
        if (!submission.complete(completed)) return false;
        pins.clear();
        return true;
    }

    [[nodiscard]] bool abandon() noexcept {
        if (!submission.abandon()) return false;
        pins.clear();
        return true;
    }

    void queueDestroyed(Domain destroyed) noexcept {
        if (submission.queueDestroyed(destroyed)) pins.clear();
    }

  private:
    std::vector<std::shared_ptr<const void>> pins;
    std::size_t budget = 0;
    SubmissionState submission;
};

} // namespace raysynapse::gpu::rhi
