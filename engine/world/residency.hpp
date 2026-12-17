#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <stdexcept>
#include <unordered_map>
#include <vector>

namespace engine::world {
// Immutable pages. Smaller priorities win. Repeated sources with the same page ID
// coalesce, but changing a page's contents requires a new ID.
struct Demand {
    uint64_t id;
    uint64_t bytes;
    double priority;
};
struct Ticket {
    uint64_t id;
    uint64_t serial;
    uint32_t slot;
    bool operator==(const Ticket&) const = default;
};

// Single-owner scheduler. Issue IO on arbitrary workers, then deliver results
// on the owner thread. Keep an independent coarse representation until complete.
// Slot reuse on a GPU queue requires ordered copies or per-frame buffers.
class Residency {
    enum class State { Empty, Missing, Pending, Ready, Failed };
    struct Slot {
        uint64_t id{}, bytes{}, serial{};
        State state{};
    };
    std::vector<Slot> slots;
    std::vector<uint32_t> order;
    std::unordered_map<uint64_t, uint32_t> indices;
    std::vector<Ticket> inflight;
    uint64_t limit, reserved{}, serial{};
    uint32_t concurrency;

    bool retire(Ticket ticket, State result) {
        const auto it = std::find(inflight.begin(), inflight.end(), ticket);
        if (it == inflight.end())
            return false;
        inflight.erase(it);
        if (!current(ticket))
            return false;
        slots[ticket.slot].state = result;
        return true;
    }

  public:
    Residency(uint32_t capacity, uint32_t maxPending, uint64_t byteLimit)
        : limit(byteLimit), concurrency(maxPending) {
        if (!capacity || !maxPending || !limit || capacity > 1048576 || maxPending > capacity)
            throw std::invalid_argument("Invalid page budgets");
        slots.resize(capacity);
        order.reserve(capacity);
        indices.reserve(capacity);
        inflight.reserve(maxPending);
    }
    void select(std::span<const Demand> sources) {
        std::vector<Demand> ranked(sources.begin(), sources.end());
        for (auto page : ranked) {
            if (!page.id || !page.bytes || !std::isfinite(page.priority))
                throw std::invalid_argument("Invalid page demand");
            const auto prior = indices.find(page.id);
            if (prior != indices.end() && slots[prior->second].bytes != page.bytes)
                throw std::invalid_argument("Resident page size changed");
        }
        std::sort(ranked.begin(), ranked.end(),
                  [](auto a, auto b) { return a.id == b.id ? a.priority < b.priority : a.id < b.id; });
        for (size_t i = 1; i < ranked.size(); ++i)
            if (ranked[i - 1].id == ranked[i].id && ranked[i - 1].bytes != ranked[i].bytes)
                throw std::invalid_argument("Conflicting page sizes");
        ranked.erase(std::unique(ranked.begin(), ranked.end(), [](auto a, auto b) { return a.id == b.id; }),
                     ranked.end());
        std::sort(ranked.begin(), ranked.end(), [](auto a, auto b) {
            return a.priority == b.priority ? a.id < b.id : a.priority < b.priority;
        });
        uint64_t total = 0;
        size_t n = 0;
        std::vector<bool> keep(slots.size());
        for (auto page : ranked) {
            if (n == slots.size())
                break;
            if (page.bytes > limit - total)
                continue;
            total += page.bytes;
            ranked[n++] = page;
            auto currentPage = indices.find(page.id);
            if (currentPage != indices.end())
                keep[currentPage->second] = true;
        }
        for (uint32_t i = 0; i < slots.size(); ++i) {
            if (!keep[i] && slots[i].id) {
                indices.erase(slots[i].id);
                slots[i] = {};
            }
        }
        reserved = total;
        order.clear();
        uint32_t freeSlot = 0;
        for (size_t i = 0; i < n; ++i) {
            auto page = ranked[i];
            auto [entry, added] = indices.try_emplace(page.id);
            if (added) {
                while (slots[freeSlot].id)
                    ++freeSlot;
                entry->second = freeSlot;
                slots[freeSlot] = {page.id, page.bytes, 0, State::Missing};
            }
            order.push_back(entry->second);
        }
    }
    // A superseded read still occupies its IO permit until its result arrives.
    [[nodiscard]] std::optional<Ticket> issue() {
        if (inflight.size() >= concurrency)
            return {};
        for (uint32_t i : order) {
            auto& page = slots[i];
            if (page.state != State::Missing)
                continue;
            if (serial == std::numeric_limits<uint64_t>::max())
                throw std::overflow_error("Page ticket overflow");
            page.serial = ++serial;
            page.state = State::Pending;
            return inflight.emplace_back(Ticket{page.id, page.serial, i});
        }
        return {};
    }
    [[nodiscard]] bool current(Ticket ticket) const {
        if (ticket.slot >= slots.size())
            return false;
        const auto& s = slots[ticket.slot];
        return s.id == ticket.id && s.serial == ticket.serial && s.state == State::Pending;
    }
    bool complete(Ticket ticket) { return retire(ticket, State::Ready); }
    bool fail(Ticket ticket) { return retire(ticket, State::Failed); }
    void retry() {
        for (auto& slot : slots)
            if (slot.state == State::Failed)
                slot.state = State::Missing;
    }
    [[nodiscard]] std::optional<uint32_t> resident(uint64_t id) const {
        auto it = indices.find(id);
        if (it == indices.end() || slots[it->second].state != State::Ready)
            return {};
        return it->second;
    }
    [[nodiscard]] uint64_t bytes() const { return reserved; }
    [[nodiscard]] size_t desired() const { return order.size(); }
    [[nodiscard]] size_t pending() const { return inflight.size(); }
    [[nodiscard]] size_t ready() const {
        return size_t(
            std::count_if(slots.begin(), slots.end(), [](auto& s) { return s.state == State::Ready; }));
    }
    [[nodiscard]] size_t failed() const {
        return size_t(
            std::count_if(slots.begin(), slots.end(), [](auto& s) { return s.state == State::Failed; }));
    }
};
} // namespace engine::world
