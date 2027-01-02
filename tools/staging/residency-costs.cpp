// SPDX-License-Identifier: MIT
// Compare two planner revisions with the same compiler, platform and optimization level.
// cl /std:c++latest /O2 /EHsc /I. /Foout/plan.obj /Feout/plan.exe tools/staging/residency-costs.cpp
// out/plan.exe
// Timings include request generation and verification. Compare both checksums before interpreting times.
#include "raysynapse/world/residency.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <limits>
#include <optional>
#include <span>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace {

using raysynapse::world::Demand;
using raysynapse::world::Residency;
using raysynapse::world::Ticket;

struct Hasher {
    uint64_t state = 0xcbf29ce484222325ULL;

    void mix(uint64_t v) noexcept {
        state ^= v + 0x9e3779b97f4a7c15ULL + (state << 6) + (state >> 2);
        state *= 0x100000001b3ULL;
    }
};

struct Rng {
    uint64_t state;

    explicit Rng(uint64_t seed) noexcept : state(seed) {}

    uint64_t next_u64() noexcept {
        uint64_t z = (state += 0x9e3779b97f4a7c15ULL);
        z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
        z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
        return z ^ (z >> 31);
    }

    uint64_t range(uint64_t lo, uint64_t hi) noexcept {
        return lo + (next_u64() % (hi - lo + 1));
    }

    bool chance(uint32_t pct) noexcept {
        return (next_u64() % 100) < pct;
    }

    template <typename T>
    void shuffle(std::vector<T>& v) noexcept {
        for (size_t i = v.size(); i > 1; --i) {
            const size_t j = static_cast<size_t>(next_u64() % i);
            std::swap(v[i - 1], v[j]);
        }
    }
};

struct Metrics {
    std::string_view name;
    uint64_t selectCalls = 0;
    uint64_t totalDemands = 0;
    uint64_t issues = 0;
    uint64_t completesOk = 0;
    uint64_t completesStale = 0;
    uint64_t failsOk = 0;
    uint64_t failsStale = 0;
    uint64_t retries = 0;
    uint64_t residentHits = 0;
    uint64_t residentMisses = 0;
    uint64_t exceptionsCaught = 0;
    uint64_t finalBytes = 0;
    uint64_t finalDesired = 0;
    uint64_t finalPending = 0;
    uint64_t finalReady = 0;
    uint64_t finalFailed = 0;
    Hasher all;
    Hasher logical;
    double elapsedMs = 0.0;
};

constexpr uint32_t kNoSlot = 0xFFFFFFFFu;

void record_state(Metrics& m, const Residency& r) noexcept {
    const uint64_t b = r.bytes();
    const uint64_t d = static_cast<uint64_t>(r.desired());
    const uint64_t p = static_cast<uint64_t>(r.pending());
    const uint64_t rd = static_cast<uint64_t>(r.ready());
    const uint64_t f = static_cast<uint64_t>(r.failed());
    for (uint64_t v : {b, d, p, rd, f}) {
        m.all.mix(v);
        m.logical.mix(v);
    }
}

void do_select(Metrics& m, Residency& r, std::span<const Demand> demands) {
    r.select(demands);
    ++m.selectCalls;
    m.totalDemands += demands.size();
    record_state(m, r);
}

std::optional<Ticket> do_issue(Metrics& m, Residency& r) {
    const auto t = r.issue();
    m.all.mix(t.has_value() ? 1ULL : 0ULL);
    m.logical.mix(t.has_value() ? 1ULL : 0ULL);
    if (t) {
        ++m.issues;
        const uint64_t cur = r.current(*t) ? 1ULL : 0ULL;
        const uint64_t pend = static_cast<uint64_t>(r.pending());
        m.all.mix(t->id);
        m.all.mix(t->serial);
        m.all.mix(t->slot);
        m.all.mix(cur);
        m.all.mix(pend);
        m.logical.mix(t->id);
        m.logical.mix(t->serial);
        m.logical.mix(cur);
        m.logical.mix(pend);
    }
    return t;
}

bool do_complete(Metrics& m, Residency& r, Ticket t) {
    const uint64_t before = r.current(t) ? 1ULL : 0ULL;
    const bool ok = r.complete(t);
    const uint64_t after = r.current(t) ? 1ULL : 0ULL;
    const auto res = r.resident(t.id);
    if (ok)
        ++m.completesOk;
    else
        ++m.completesStale;
    m.all.mix(0xC001ULL);
    m.all.mix(t.id);
    m.all.mix(t.serial);
    m.all.mix(t.slot);
    m.all.mix(before);
    m.all.mix(ok ? 1ULL : 0ULL);
    m.all.mix(after);
    m.all.mix(res.has_value() ? 1ULL : 0ULL);
    m.all.mix(res.value_or(kNoSlot));

    m.logical.mix(0xC001ULL);
    m.logical.mix(t.id);
    m.logical.mix(t.serial);
    m.logical.mix(before);
    m.logical.mix(ok ? 1ULL : 0ULL);
    m.logical.mix(after);
    m.logical.mix(res.has_value() ? 1ULL : 0ULL);
    record_state(m, r);
    return ok;
}

bool do_fail(Metrics& m, Residency& r, Ticket t) {
    const uint64_t before = r.current(t) ? 1ULL : 0ULL;
    const bool ok = r.fail(t);
    const uint64_t after = r.current(t) ? 1ULL : 0ULL;
    if (ok)
        ++m.failsOk;
    else
        ++m.failsStale;
    m.all.mix(0xFA11ULL);
    m.all.mix(t.id);
    m.all.mix(t.serial);
    m.all.mix(t.slot);
    m.all.mix(before);
    m.all.mix(ok ? 1ULL : 0ULL);
    m.all.mix(after);

    m.logical.mix(0xFA11ULL);
    m.logical.mix(t.id);
    m.logical.mix(t.serial);
    m.logical.mix(before);
    m.logical.mix(ok ? 1ULL : 0ULL);
    m.logical.mix(after);
    record_state(m, r);
    return ok;
}

void do_retry(Metrics& m, Residency& r) {
    m.all.mix(0x4E74ULL);
    m.logical.mix(0x4E74ULL);
    record_state(m, r);
    r.retry();
    ++m.retries;
    record_state(m, r);
}

void probe_resident(Metrics& m, const Residency& r, uint64_t id) noexcept {
    const auto slot = r.resident(id);
    if (slot)
        ++m.residentHits;
    else
        ++m.residentMisses;
    m.all.mix(id);
    m.all.mix(slot.has_value() ? 1ULL : 0ULL);
    m.all.mix(slot.value_or(kNoSlot));
    m.logical.mix(id);
    m.logical.mix(slot.has_value() ? 1ULL : 0ULL);
}

void finalize_metrics(Metrics& m, const Residency& r, double elapsedMs) noexcept {
    m.finalBytes = r.bytes();
    m.finalDesired = static_cast<uint64_t>(r.desired());
    m.finalPending = static_cast<uint64_t>(r.pending());
    m.finalReady = static_cast<uint64_t>(r.ready());
    m.finalFailed = static_cast<uint64_t>(r.failed());
    m.elapsedMs = elapsedMs;
}

// Pure deterministic page size per page ID (immutable page contract).
uint64_t world_page_bytes(uint64_t id) noexcept {
    static constexpr uint64_t kSizes[] = {
        64ULL * 1024,  128ULL * 1024, 256ULL * 1024, 384ULL * 1024,
        512ULL * 1024, 768ULL * 1024, 1024ULL * 1024, 2048ULL * 1024,
    };
    const uint64_t h = (id * 0x9e3779b97f4a7c15ULL) >> 56;
    if ((id % 97) == 0)
        return 140ULL * 1024 * 1024; // Oversized sentinel (> 128 MiB budget)
    return kSizes[h & 7ULL];
}

// Scenario 1: Large mixed streaming workload under tight slot & byte budgets.
Metrics run_large_mixed_tight_budget() {
    Metrics m{"large_mixed_tight_budget"};
    const auto t0 = std::chrono::steady_clock::now();

    constexpr uint32_t kCapacity = 256;
    constexpr uint32_t kMaxPending = 32;
    constexpr uint64_t kByteLimit = 128ULL * 1024 * 1024;
    constexpr uint64_t kUniverse = 12000;
    constexpr uint32_t kTicks = 320;

    Residency res(kCapacity, kMaxPending, kByteLimit);
    Rng rng(0x1122334455667788ULL);
    std::vector<Demand> demands;
    demands.reserve(5200);
    std::vector<Ticket> inflight;
    inflight.reserve(kMaxPending * 2);

    for (uint32_t tick = 0; tick < kTicks; ++tick) {
        demands.clear();
        const uint64_t focus = 1 + (static_cast<uint64_t>(tick) * 31) % kUniverse;
        const size_t count = static_cast<size_t>(rng.range(2400, 4400));

        for (size_t i = 0; i < count; ++i) {
            uint64_t id = 0;
            if (i < 600) {
                id = 1 + ((focus + i * 3) % kUniverse);
            } else {
                id = rng.range(1, kUniverse);
            }
            // Exact dyadic priorities with frequent intentional ties.
            const uint64_t dist = id > focus ? (id - focus) : (focus - id);
            const uint64_t bucket = (dist / 16) + rng.range(0, 63);
            const double prio = static_cast<double>(bucket) * 0.25;
            demands.push_back(Demand{id, world_page_bytes(id), prio});

            // ~15% duplicates with varying priority (some better, some worse), same byte size.
            if (rng.chance(15)) {
                const int64_t delta = static_cast<int64_t>(rng.range(0, 12)) - 4;
                const double altPrio =
                    static_cast<double>(static_cast<int64_t>(bucket) + delta) * 0.25;
                demands.push_back(Demand{id, world_page_bytes(id), altPrio});
            }
        }
        rng.shuffle(demands);
        do_select(m, res, demands);

        // Issue up to concurrency limit.
        while (auto t = do_issue(m, res))
            inflight.push_back(*t);

        // Retire a mix of in-flight tickets; keep some across ticks to test superseding.
        size_t keep = 0;
        for (size_t i = 0; i < inflight.size(); ++i) {
            const Ticket t = inflight[i];
            const uint64_t roll = rng.next_u64() % 100;
            if (roll < 70) {
                do_complete(m, res, t);
            } else if (roll < 82) {
                do_fail(m, res, t);
            } else {
                inflight[keep++] = t;
            }
        }
        inflight.resize(keep);

        if ((tick % 11) == 0)
            do_retry(m, res);

        // Probe a deterministic slice of resident queries.
        for (uint64_t p = 0; p < 32; ++p)
            probe_resident(m, res, 1 + ((focus + p * 7) % kUniverse));
    }

    // Drain all remaining in-flight tickets.
    for (Ticket t : inflight)
        do_complete(m, res, t);
    inflight.clear();
    do_retry(m, res);
    while (auto t = do_issue(m, res))
        do_complete(m, res, *t);

    const auto t1 = std::chrono::steady_clock::now();
    finalize_metrics(m, res, std::chrono::duration<double, std::milli>(t1 - t0).count());
    return m;
}

// Scenario 2: Heavy duplicates, reordered inputs, and canonical vs shuffled equivalence.
Metrics run_duplicate_and_reordered() {
    Metrics m{"duplicate_and_reordered"};
    const auto t0 = std::chrono::steady_clock::now();

    constexpr uint32_t kCapacity = 128;
    constexpr uint32_t kMaxPending = 24;
    constexpr uint64_t kByteLimit = 32ULL * 1024 * 1024;
    constexpr uint64_t kUniverse = 3000;
    constexpr uint32_t kTicks = 360;

    Residency canon(kCapacity, kMaxPending, kByteLimit);
    Residency messy(kCapacity, kMaxPending, kByteLimit);
    Rng rng(0x2233445566778899ULL);

    std::vector<Demand> canonicalDemands;
    std::vector<Demand> messyDemands;
    std::vector<Ticket> inflight;
    canonicalDemands.reserve(1200);
    messyDemands.reserve(3200);

    for (uint32_t tick = 0; tick < kTicks; ++tick) {
        canonicalDemands.clear();
        messyDemands.clear();

        // Alternate small sets (sort + hash path) and large sets (heap + binary-search path).
        const bool smallSet = (tick % 3) == 0;
        const size_t uniqueTarget = smallSet ? static_cast<size_t>(rng.range(60, 220))
                                             : static_cast<size_t>(rng.range(550, 1100));
        const uint64_t stride = kUniverse / uniqueTarget;
        uint64_t id = 1 + (tick % 13);

        for (size_t i = 0; i < uniqueTarget && id <= kUniverse; ++i) {
            const uint64_t bytes = world_page_bytes(id);
            const uint64_t baseBucket = rng.range(0, 120);
            const double minPrio = static_cast<double>(baseBucket) * 0.125;
            canonicalDemands.push_back(Demand{id, bytes, minPrio});

            // Emit 1..4 copies into messyDemands, guaranteeing minPrio is present.
            const uint64_t copies = rng.range(1, 4);
            messyDemands.push_back(Demand{id, bytes, minPrio});
            for (uint64_t c = 1; c < copies; ++c) {
                const double higherPrio = static_cast<double>(baseBucket + rng.range(0, 32)) * 0.125;
                messyDemands.push_back(Demand{id, bytes, higherPrio});
            }
            id += std::max<uint64_t>(1, rng.range(1, std::max<uint64_t>(1, stride)));
        }
        rng.shuffle(messyDemands);

        canon.select(canonicalDemands);
        do_select(m, messy, messyDemands);

        if (canon.bytes() != messy.bytes() || canon.desired() != messy.desired() ||
            canon.pending() != messy.pending() || canon.ready() != messy.ready() ||
            canon.failed() != messy.failed()) {
            throw std::runtime_error("Reordered/duplicate equivalence mismatch after select");
        }

        while (true) {
            const auto ta = canon.issue();
            const auto tb = do_issue(m, messy);
            if (ta != tb)
                throw std::runtime_error("Reordered/duplicate equivalence mismatch after issue");
            if (!tb)
                break;
            inflight.push_back(*tb);
        }

        size_t keep = 0;
        for (Ticket t : inflight) {
            const uint64_t r = rng.next_u64() % 10;
            if (r < 6) {
                const bool oa = canon.complete(t);
                const bool ob = do_complete(m, messy, t);
                if (oa != ob)
                    throw std::runtime_error("Equivalence mismatch on complete");
            } else if (r < 8) {
                const bool oa = canon.fail(t);
                const bool ob = do_fail(m, messy, t);
                if (oa != ob)
                    throw std::runtime_error("Equivalence mismatch on fail");
            } else {
                inflight[keep++] = t;
            }
        }
        inflight.resize(keep);

        if ((tick % 7) == 0) {
            canon.retry();
            do_retry(m, messy);
        }

        for (size_t i = 0; i < canonicalDemands.size(); i += std::max<size_t>(1, canonicalDemands.size() / 24)) {
            const uint64_t qid = canonicalDemands[i].id;
            if (canon.resident(qid) != messy.resident(qid))
                throw std::runtime_error("Equivalence mismatch on resident");
            probe_resident(m, messy, qid);
        }
    }

    for (Ticket t : inflight) {
        (void)canon.complete(t);
        do_complete(m, messy, t);
    }

    const auto t1 = std::chrono::steady_clock::now();
    finalize_metrics(m, messy, std::chrono::duration<double, std::milli>(t1 - t0).count());
    return m;
}

// Scenario 3: Aggressive cancellation (superseded tickets), stale retirement, and retry storms.
Metrics run_cancellation_and_retry() {
    Metrics m{"cancellation_and_retry"};
    const auto t0 = std::chrono::steady_clock::now();

    constexpr uint32_t kCapacity = 96;
    constexpr uint32_t kMaxPending = 16;
    constexpr uint64_t kByteLimit = 24ULL * 1024 * 1024;
    constexpr uint32_t kTicks = 500;

    Residency res(kCapacity, kMaxPending, kByteLimit);
    Rng rng(0x33445566778899AAULL);

    std::vector<Demand> demands;
    demands.reserve(1024);
    std::vector<Ticket> inflight;
    std::vector<Ticket> stalePool;
    inflight.reserve(64);
    stalePool.reserve(64);

    for (uint32_t tick = 0; tick < kTicks; ++tick) {
        demands.clear();
        // Rapidly shift active band so many pending/ready pages get evicted mid-flight.
        const uint64_t bandBase = 1 + (static_cast<uint64_t>(tick) * 40) % 4000;
        const size_t count = static_cast<size_t>(rng.range(350, 900));

        for (size_t i = 0; i < count; ++i) {
            const uint64_t id = 1 + ((bandBase + i * 2) % 4000);
            const double prio = static_cast<double>(rng.range(0, 200)) * 0.5;
            demands.push_back(Demand{id, world_page_bytes(id), prio});
        }
        do_select(m, res, demands);

        // Attempt to issue even when permits may be saturated by superseded reads.
        for (uint32_t attempts = 0; attempts < kMaxPending + 2; ++attempts) {
            if (auto t = do_issue(m, res))
                inflight.push_back(*t);
            else
                break;
        }

        // Retire ~half of in-flight tickets, mixing current and superseded completions/failures.
        size_t keep = 0;
        for (Ticket t : inflight) {
            const uint64_t roll = rng.next_u64() % 100;
            if (roll < 35) {
                do_complete(m, res, t);
                if (stalePool.size() < 32)
                    stalePool.push_back(t);
            } else if (roll < 65) {
                do_fail(m, res, t);
                if (stalePool.size() < 32)
                    stalePool.push_back(t);
            } else {
                inflight[keep++] = t;
            }
        }
        inflight.resize(keep);

        // Exercise double-retire / stale ticket calls.
        if (!stalePool.empty()) {
            const Ticket stale = stalePool.back();
            stalePool.pop_back();
            if ((tick & 1u) == 0)
                do_complete(m, res, stale);
            else
                do_fail(m, res, stale);
        }

        // Periodic retry of remaining failed pages.
        if ((tick % 5) == 0) {
            do_retry(m, res);
            while (auto t = do_issue(m, res))
                inflight.push_back(*t);
        }

        for (uint64_t k = 0; k < 16; ++k)
            probe_resident(m, res, 1 + ((bandBase + k * 5) % 4000));
    }

    // Drain remaining inflight and verify clean recovery.
    for (Ticket t : inflight)
        do_complete(m, res, t);
    inflight.clear();
    do_retry(m, res);
    while (auto t = do_issue(m, res))
        do_complete(m, res, *t);

    const auto t1 = std::chrono::steady_clock::now();
    finalize_metrics(m, res, std::chrono::duration<double, std::milli>(t1 - t0).count());
    return m;
}

// Scenario 4: Stable sorted-unique plans (fast path, minimal churn, high page count).
Metrics run_stable_plans() {
    Metrics m{"stable_plans"};
    const auto t0 = std::chrono::steady_clock::now();

    constexpr uint32_t kCapacity = 512;
    constexpr uint32_t kMaxPending = 64;
    constexpr uint64_t kByteLimit = 256ULL * 1024 * 1024;
    constexpr uint32_t kTicks = 500;
    constexpr size_t kDemandCount = 2400;

    Residency res(kCapacity, kMaxPending, kByteLimit);
    Rng rng(0x445566778899AABBULL);

    std::vector<Demand> demands;
    demands.reserve(kDemandCount);
    std::vector<Ticket> inflight;
    inflight.reserve(kMaxPending);

    uint64_t windowStart = 1;
    for (uint32_t tick = 0; tick < kTicks; ++tick) {
        if (tick > 0 && (tick % 25) == 0)
            windowStart += 6; // Slow camera drift: swap ~6 pages every 25 frames.

        demands.clear();
        // Strictly ascending unique IDs -> hits sortedUnique fast path.
        for (size_t i = 0; i < kDemandCount; ++i) {
            const uint64_t id = windowStart + i;
            // Top ~512 pages have strongly stable low priority; tail has higher priority.
            const double prio = (i < 480)
                                    ? static_cast<double>(i) * 0.25
                                    : static_cast<double>(500 + ((i + tick) % 1920)) * 0.25;
            demands.push_back(Demand{id, world_page_bytes(id), prio});
        }
        do_select(m, res, demands);

        while (auto t = do_issue(m, res))
            inflight.push_back(*t);

        for (Ticket t : inflight) {
            if (rng.chance(95))
                do_complete(m, res, t);
            else
                do_fail(m, res, t);
        }
        inflight.clear();

        if ((tick % 10) == 0)
            do_retry(m, res);

        for (uint64_t k = 0; k < 24; ++k)
            probe_resident(m, res, windowStart + k * 23);
    }

    do_retry(m, res);
    while (auto t = do_issue(m, res))
        do_complete(m, res, *t);

    const auto t1 = std::chrono::steady_clock::now();
    finalize_metrics(m, res, std::chrono::duration<double, std::milli>(t1 - t0).count());
    return m;
}

// Scenario 5: Tight byte-packing, empty resets, and invalid-input exception safety.
Metrics run_tight_edges_and_validation() {
    Metrics m{"tight_edges_and_validation"};
    const auto t0 = std::chrono::steady_clock::now();

    constexpr uint32_t kCapacity = 64;
    constexpr uint32_t kMaxPending = 8;
    constexpr uint64_t kByteLimit = 1024;
    constexpr uint32_t kTicks = 400;

    Residency res(kCapacity, kMaxPending, kByteLimit);
    Rng rng(0x5566778899AABBCCULL);

    auto small_bytes = [](uint64_t id) noexcept -> uint64_t {
        static constexpr uint64_t kSmall[] = {17, 31, 64, 128, 250, 511, 700, 1200};
        return kSmall[id % 8];
    };

    std::vector<Demand> demands;
    demands.reserve(512);
    std::vector<Ticket> inflight;

    for (uint32_t tick = 0; tick < kTicks; ++tick) {
        if ((tick % 40) == 39) {
            // Empty select clears desired set while in-flight tickets may still exist.
            do_select(m, res, {});
        } else {
            demands.clear();
            const size_t count = static_cast<size_t>(rng.range(120, 420));
            for (size_t i = 0; i < count; ++i) {
                const uint64_t id = rng.range(1, 300);
                const double prio = static_cast<double>(rng.range(0, 40)) * 0.5;
                demands.push_back(Demand{id, small_bytes(id), prio});
            }
            do_select(m, res, demands);
        }

        while (auto t = do_issue(m, res))
            inflight.push_back(*t);

        size_t keep = 0;
        for (Ticket t : inflight) {
            if (rng.chance(75))
                do_complete(m, res, t);
            else if (rng.chance(40))
                do_fail(m, res, t);
            else
                inflight[keep++] = t;
        }
        inflight.resize(keep);

        if ((tick % 13) == 0)
            do_retry(m, res);

        // Periodically inject invalid requests and confirm state is preserved.
        if ((tick % 50) == 25) {
            const uint64_t prevBytes = res.bytes();
            const size_t prevDesired = res.desired();
            const size_t prevReady = res.ready();

            const std::vector<Demand> badCases[] = {
                {Demand{0, 64, 1.0}},
                {Demand{10, 0, 1.0}},
                {Demand{10, 64, std::numeric_limits<double>::quiet_NaN()}},
                {Demand{10, 64, std::numeric_limits<double>::infinity()}},
                {Demand{77, 64, 1.0}, Demand{77, 128, 0.5}},
            };
            for (const auto& bad : badCases) {
                bool caught = false;
                try {
                    res.select(bad);
                } catch (const std::invalid_argument&) {
                    caught = true;
                    ++m.exceptionsCaught;
                }
                if (!caught || res.bytes() != prevBytes || res.desired() != prevDesired ||
                    res.ready() != prevReady) {
                    throw std::runtime_error("Validation/exception-safety failure");
                }
                m.all.mix(caught ? 1ULL : 0ULL);
                m.logical.mix(caught ? 1ULL : 0ULL);
                record_state(m, res);
            }
        }

        for (uint64_t id = 1; id <= 16; ++id)
            probe_resident(m, res, id);
    }

    for (Ticket t : inflight)
        do_complete(m, res, t);

    // Explicit resident page size mismatch check.
    do_select(m, res, std::vector<Demand>{{901, 256, 1.0}});
    if (auto t = do_issue(m, res))
        do_complete(m, res, *t);
    bool sizeMismatchCaught = false;
    try {
        res.select(std::vector<Demand>{{901, 512, 1.0}});
    } catch (const std::invalid_argument&) {
        sizeMismatchCaught = true;
        ++m.exceptionsCaught;
    }
    if (!sizeMismatchCaught || !res.resident(901).has_value())
        throw std::runtime_error("Resident size-change rejection failed");
    m.all.mix(sizeMismatchCaught ? 1ULL : 0ULL);
    m.logical.mix(sizeMismatchCaught ? 1ULL : 0ULL);
    probe_resident(m, res, 901);

    const auto t1 = std::chrono::steady_clock::now();
    finalize_metrics(m, res, std::chrono::duration<double, std::milli>(t1 - t0).count());
    return m;
}

void print_metrics(const Metrics& m) {
    std::cout << std::left << std::setw(28) << m.name
              << " time_ms=" << std::fixed << std::setprecision(3) << std::setw(8) << m.elapsedMs
              << " selects=" << m.selectCalls
              << " demands=" << m.totalDemands
              << " issues=" << m.issues
              << " ok=" << m.completesOk
              << " stale_ok=" << m.completesStale
              << " fail=" << m.failsOk
              << " stale_fail=" << m.failsStale
              << " retries=" << m.retries
              << " res_hit=" << m.residentHits
              << " res_miss=" << m.residentMisses
              << " exc=" << m.exceptionsCaught
              << " final=(" << m.finalBytes << "," << m.finalDesired << "," << m.finalPending
              << "," << m.finalReady << "," << m.finalFailed << ")"
              << " cksum_all=0x" << std::hex << std::setfill('0') << std::setw(16) << m.all.state
              << " cksum_logical=0x" << std::setw(16) << m.logical.state
              << std::dec << std::setfill(' ') << '\n';
}

} // namespace

int main() {
    const auto totalStart = std::chrono::steady_clock::now();

    const Metrics scenarios[] = {
        run_large_mixed_tight_budget(),
        run_duplicate_and_reordered(),
        run_cancellation_and_retry(),
        run_stable_plans(),
        run_tight_edges_and_validation(),
    };

    Hasher grandAll;
    Hasher grandLogical;
    uint64_t totalSelects = 0;
    uint64_t totalDemands = 0;
    uint64_t totalIssues = 0;
    uint64_t totalCompletes = 0;
    uint64_t totalFails = 0;
    uint64_t totalRetries = 0;
    uint64_t totalExceptions = 0;

    for (const auto& m : scenarios) {
        print_metrics(m);
        grandAll.mix(m.all.state);
        grandLogical.mix(m.logical.state);
        totalSelects += m.selectCalls;
        totalDemands += m.totalDemands;
        totalIssues += m.issues;
        totalCompletes += m.completesOk + m.completesStale;
        totalFails += m.failsOk + m.failsStale;
        totalRetries += m.retries;
        totalExceptions += m.exceptionsCaught;
    }

    const auto totalEnd = std::chrono::steady_clock::now();
    const double totalMs = std::chrono::duration<double, std::milli>(totalEnd - totalStart).count();

    std::cout << "SUMMARY"
              << " total_time_ms=" << std::fixed << std::setprecision(3) << totalMs
              << " selects=" << totalSelects
              << " demands=" << totalDemands
              << " issues=" << totalIssues
              << " completes=" << totalCompletes
              << " fails=" << totalFails
              << " retries=" << totalRetries
              << " exc=" << totalExceptions
              << " grand_cksum_all=0x" << std::hex << std::setfill('0') << std::setw(16)
              << grandAll.state
              << " grand_cksum_logical=0x" << std::setw(16) << grandLogical.state
              << std::dec << std::setfill(' ') << '\n';
    return 0;
}
