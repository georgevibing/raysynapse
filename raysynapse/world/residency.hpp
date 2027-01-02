#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <stdexcept>
#include <unordered_map>
#include <utility>
#include <vector>

namespace raysynapse::world {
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
        uint32_t mark{};
        State state{};
    };
    struct Entry {
        Demand page;
        uint32_t slot;
    };
    static constexpr uint32_t invalidSlot = std::numeric_limits<uint32_t>::max();
    std::vector<Slot> slots;
    std::vector<uint32_t> order;
    std::vector<Entry> ranked;
    std::unordered_map<uint64_t, uint32_t> indices;
    std::vector<Ticket> inflight;
    uint64_t limit, reserved{}, serial{};
    size_t nextIssue{}, readyCount{}, failedCount{};
    uint32_t concurrency, epoch{};

    bool retire(Ticket ticket, State result) {
        const auto it = std::find(inflight.begin(), inflight.end(), ticket);
        if (it == inflight.end())
            return false;
        *it = inflight.back();
        inflight.pop_back();
        if (!current(ticket))
            return false;
        slots[ticket.slot].state = result;
        if (result == State::Ready)
            ++readyCount;
        else if (result == State::Failed)
            ++failedCount;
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
        const size_t keepCap = std::max(ranked.capacity(), slots.size() * 4);
        struct ScratchGuard {
            std::vector<Entry>& buf;
            size_t maxKeep;
            bool committed = false;
            ~ScratchGuard() {
                if (!committed) {
                    buf.clear();
                    if (buf.capacity() > maxKeep)
                        std::vector<Entry>().swap(buf);
                }
            }
        } guard{ranked, keepCap};
        ranked.clear();
        if (ranked.capacity() < sources.size())
            ranked.reserve(sources.size());
        bool sortedUnique = true;
        uint64_t prevId = 0;
        for (const auto& page : sources) {
            if (!page.id || !page.bytes || !std::isfinite(page.priority))
                throw std::invalid_argument("Invalid page demand");
            if (page.id <= prevId)
                sortedUnique = false;
            prevId = page.id;
            ranked.push_back({page, invalidSlot});
        }
        if (!sortedUnique) {
            std::sort(ranked.begin(), ranked.end(), [](const Entry& a, const Entry& b) {
                return a.page.id == b.page.id ? a.page.priority < b.page.priority : a.page.id < b.page.id;
            });
            size_t uniqueCount = 1;
            for (size_t i = 1; i < ranked.size(); ++i) {
                if (ranked[i].page.id == ranked[uniqueCount - 1].page.id) {
                    if (ranked[i].page.bytes != ranked[uniqueCount - 1].page.bytes)
                        throw std::invalid_argument("Conflicting page sizes");
                    continue;
                }
                ranked[uniqueCount++] = ranked[i];
            }
            ranked.resize(uniqueCount);
        }
        if (!order.empty() && !ranked.empty()) {
            if (ranked.size() <= order.size() * 4) {
                for (auto& entry : ranked)
                    if (const auto prior = indices.find(entry.page.id); prior != indices.end()) {
                        if (slots[prior->second].bytes != entry.page.bytes)
                            throw std::invalid_argument("Resident page size changed");
                        entry.slot = prior->second;
                    }
            } else {
                for (uint32_t slot : order) {
                    const uint64_t id = slots[slot].id;
                    const auto it = std::lower_bound(
                        ranked.begin(), ranked.end(), id,
                        [](const Entry& e, uint64_t target) { return e.page.id < target; });
                    if (it != ranked.end() && it->page.id == id) {
                        if (slots[slot].bytes != it->page.bytes)
                            throw std::invalid_argument("Resident page size changed");
                        it->slot = slot;
                    }
                }
            }
        }
        std::erase_if(ranked, [this](const Entry& e) { return e.page.bytes > limit; });
        if (++epoch == 0) {
            for (uint32_t slot : order)
                slots[slot].mark = 0;
            epoch = 1;
        }
        auto better = [](const Entry& a, const Entry& b) {
            return a.page.priority == b.page.priority ? a.page.id < b.page.id
                                                      : a.page.priority < b.page.priority;
        };
        uint64_t total = 0;
        size_t selectedBegin = 0, selectedEnd = 0;
        if (ranked.size() > slots.size() * 2) {
            auto worse = [&](const Entry& a, const Entry& b) { return better(b, a); };
            std::make_heap(ranked.begin(), ranked.end(), worse);
            size_t heapEnd = ranked.size(), writeBack = ranked.size();
            while (heapEnd && ranked.size() - writeBack < slots.size() && total < limit) {
                std::pop_heap(ranked.begin(), ranked.begin() + std::ptrdiff_t(heapEnd), worse);
                const Entry entry = ranked[--heapEnd];
                if (entry.page.bytes > limit - total)
                    continue;
                total += entry.page.bytes;
                ranked[--writeBack] = entry;
                if (entry.slot != invalidSlot)
                    slots[entry.slot].mark = epoch;
            }
            std::reverse(ranked.begin() + std::ptrdiff_t(writeBack), ranked.end());
            selectedBegin = writeBack;
            selectedEnd = ranked.size();
        } else {
            std::sort(ranked.begin(), ranked.end(), better);
            for (Entry entry : ranked) {
                if (selectedEnd == slots.size() || total == limit)
                    break;
                if (entry.page.bytes > limit - total)
                    continue;
                total += entry.page.bytes;
                ranked[selectedEnd++] = entry;
                if (entry.slot != invalidSlot)
                    slots[entry.slot].mark = epoch;
            }
        }
        size_t evictCount = 0;
        for (uint32_t slot : order)
            if (slots[slot].mark != epoch)
                ++evictCount;
        const size_t keptCount = order.size() - evictCount;
        const size_t newCount = (selectedEnd - selectedBegin) - keptCount;
        const size_t deficit = newCount > evictCount ? newCount - evictCount : 0;
        size_t preInserted = 0;
        size_t recycleBegin = selectedBegin;
        try {
            for (size_t i = selectedBegin; i < selectedEnd && preInserted < deficit; ++i) {
                if (ranked[i].slot != invalidSlot)
                    continue;
                indices.emplace(ranked[i].page.id, invalidSlot);
                ++preInserted;
                recycleBegin = i + 1;
            }
        } catch (...) {
            for (size_t i = selectedBegin; i < recycleBegin && preInserted; ++i) {
                if (ranked[i].slot == invalidSlot) {
                    indices.erase(ranked[i].page.id);
                    --preInserted;
                }
            }
            throw;
        }
        uint32_t freeSlot = 0;
        for (size_t i = selectedBegin; i < recycleBegin; ++i) {
            if (ranked[i].slot != invalidSlot)
                continue;
            while (slots[freeSlot].mark == epoch)
                ++freeSlot;
            const uint32_t dst = freeSlot++;
            indices.find(ranked[i].page.id)->second = dst;
            ranked[i].slot = dst;
        }
        size_t nextNew = recycleBegin;
        for (uint32_t slot : order) {
            if (slots[slot].mark == epoch)
                continue;
            if (slots[slot].state == State::Ready)
                --readyCount;
            else if (slots[slot].state == State::Failed)
                --failedCount;
            while (nextNew < selectedEnd && ranked[nextNew].slot != invalidSlot)
                ++nextNew;
            if (nextNew < selectedEnd) {
                while (slots[freeSlot].mark == epoch)
                    ++freeSlot;
                const uint32_t dst = freeSlot++;
                auto node = indices.extract(slots[slot].id);
                node.key() = ranked[nextNew].page.id;
                node.mapped() = dst;
                indices.insert(std::move(node));
                ranked[nextNew].slot = dst;
                ++nextNew;
            } else {
                indices.erase(slots[slot].id);
            }
            slots[slot] = {};
        }
        reserved = total;
        order.clear();
        nextIssue = 0;
        for (size_t i = selectedBegin; i < selectedEnd; ++i) {
            const auto& entry = ranked[i];
            if (slots[entry.slot].mark != epoch)
                slots[entry.slot] = {entry.page.id, entry.page.bytes, 0, 0, State::Missing};
            order.push_back(entry.slot);
        }
        guard.committed = true;
        if (ranked.capacity() > std::max<size_t>(slots.size() * 4, sources.size() * 4))
            std::vector<Entry>().swap(ranked);
    }
    // A superseded read still occupies its IO permit until its result arrives.
    [[nodiscard]] std::optional<Ticket> issue() {
        if (inflight.size() >= concurrency)
            return {};
        while (nextIssue < order.size()) {
            const uint32_t i = order[nextIssue];
            auto& page = slots[i];
            if (page.state != State::Missing) {
                ++nextIssue;
                continue;
            }
            if (serial == std::numeric_limits<uint64_t>::max())
                throw std::overflow_error("Page ticket overflow");
            page.serial = ++serial;
            page.state = State::Pending;
            ++nextIssue;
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
        if (!failedCount)
            return;
        for (size_t k = 0; k < order.size(); ++k) {
            if (slots[order[k]].state == State::Failed) {
                slots[order[k]].state = State::Missing;
                if (k < nextIssue)
                    nextIssue = k;
            }
        }
        failedCount = 0;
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
    [[nodiscard]] size_t ready() const { return readyCount; }
    [[nodiscard]] size_t failed() const { return failedCount; }
};
} // namespace raysynapse::world
