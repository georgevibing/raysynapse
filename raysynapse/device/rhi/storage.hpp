// SPDX-License-Identifier: MIT
#pragma once

#include "types.hpp"
#include <atomic>
#include <memory>
#include <utility>
#include <vector>

namespace raysynapse::gpu::rhi {

// One owner per device incarnation. Recording and modification of the same
// table are serialized by the caller. Workers borrow only the resolved data.
class Session final {
  public:
    Session() : current{nextDevice(), 1} {}
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;

    [[nodiscard]] Domain domain() const noexcept { return current; }
    [[nodiscard]] bool accepts(Domain key) const noexcept { return !lost && key == current; }
    void invalidate() noexcept { lost = true; }

    // Only the owner of the replacement device can advance this epoch. Old
    // tables remain invalid, including when a late callback still holds one.
    void restart() {
        if (!lost) throw std::logic_error("Cannot replace a live RHI session");
        if (current.epoch == std::numeric_limits<std::uint64_t>::max())
            throw std::overflow_error("Device epoch exhausted");
        ++current.epoch;
        generation = 0;
        lost = false;
    }

    // Shared across tables so that a slot in another table cannot match.
    std::uint32_t issue(Domain owner) {
        if (!accepts(owner)) throw std::logic_error("Inactive RHI device");
        if (generation == std::numeric_limits<std::uint32_t>::max())
            throw std::overflow_error("Resource generations exhausted");
        return ++generation;
    }

  private:
    static std::uint64_t nextDevice() {
        static std::atomic<std::uint64_t> next{1};
        auto id = next.load(std::memory_order_relaxed);
        for (;;) {
            if (id == std::numeric_limits<std::uint64_t>::max())
                throw std::overflow_error("Device identities exhausted");
            if (next.compare_exchange_weak(id, id + 1, std::memory_order_relaxed)) return id;
        }
    }

    Domain current;
    std::uint32_t generation = 0;
    bool lost = false;
};

// A slot contains the native backing itself. A view or binding retains the
// resolved version it was built from, never a lookup into a mutable slot.
// A flight retains the resolved object even after this slot is reused.
template<class Ref, class Native>
class Storage final {
  public:
    using Pin = std::shared_ptr<const Native>;
    explicit Storage(Session& owner) : session(owner), domain(owner.domain()) {}
    Storage(const Storage&) = delete;
    Storage& operator=(const Storage&) = delete;

    template<class... Args>
    Ref create(Args&&... args) {
        const auto generation = session.issue(domain);
        auto object = std::make_shared<Native>(std::forward<Args>(args)...);
        if (free == end) {
            if (slots.size() >= end) throw std::length_error("Resource slots exhausted");
            slots.emplace_back();
            free = static_cast<std::uint32_t>(slots.size() - 1);
        }
        const auto index = free;
        auto& slot = slots[index];
        free = slot.next;
        slot = {std::move(object), generation, end};
        return Ref{{domain, index, generation}};
    }

    [[nodiscard]] Pin get(Ref ref) const {
        if (ref.id.domain != domain || !session.accepts(domain) || ref.id.slot >= slots.size())
            throw std::invalid_argument("Foreign or inactive device resource");
        const auto& slot = slots[ref.id.slot];
        if (!slot.object || slot.generation != ref.id.generation)
            throw std::invalid_argument("Expired resource generation");
        return slot.object;
    }

    void release(Ref ref) {
        (void)get(ref);
        auto& slot = slots[ref.id.slot];
        auto old = std::move(slot.object);
        slot.next = free;
        free = ref.id.slot;
    }

  private:
    static constexpr auto end = std::numeric_limits<std::uint32_t>::max();
    struct Slot {
        Pin object;
        std::uint32_t generation = 0, next = end;
    };
    Session& session;
    const Domain domain;
    std::vector<Slot> slots;
    std::uint32_t free = end;
};

} // namespace raysynapse::gpu::rhi
