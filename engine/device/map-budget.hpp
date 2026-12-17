#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <utility>

namespace engine::gpu::detail {

// Charges count resources, upload storage and descriptor address space.
// They do not estimate the private memory used by a particular driver.
struct MapCharge {
    static constexpr uint64_t generation = 96ull << 20;
    static constexpr uint64_t ceiling = 512ull << 20;
    uint64_t textures{}, staging{}, descriptors{};
    bool operator==(const MapCharge&) const = default;

    static MapCharge table(uint64_t count, uint64_t stride) {
        if (!count || !stride || count > ceiling / stride)
            throw std::invalid_argument("Invalid descriptor footprint");
        constexpr uint64_t page = 65536;
        return {0, 0, (count * stride + page - 1) / page * page};
    }
    void image(uint64_t texture, uint64_t upload) {
        if (!texture || !upload || textures > generation || staging > generation ||
            texture > generation - textures || upload > generation - staging)
            throw std::invalid_argument("Invalid or oversized replacement resource");
        textures += texture;
        staging += upload;
    }
    uint64_t bytes() const {
        if (textures > ceiling || staging > ceiling || descriptors > ceiling)
            throw std::invalid_argument("Invalid replacement charge");
        return textures + staging + descriptors;
    }
};

// One render thread. A successful build must transfer sole ownership of
// the unpublished resources. Never edit from a draw callback. Only call
// submitted after the previous slot fence completed and this frame's queue
// signal succeeded. A recording failure must not cache an open transfer.
template <class Resources, size_t Slots> class MapBudget {
    static_assert(Slots > 0);
    using Owner = std::shared_ptr<Resources>;
    struct Entry {
        Owner resources;
        MapCharge charge;
    };
    Entry live, spare;
    std::array<Entry, Slots> held;
    uint64_t limit, high = 0;
    bool unsent = false, poisoned = false, building = false;

    void check() const {
        if (poisoned || building)
            throw std::logic_error("Map replacement unavailable");
    }
    MapCharge owners(bool includeSpare) const {
        std::array<const Resources*, Slots + 2> seen{};
        size_t n = 0;
        MapCharge total;
        const auto add = [&](const Entry& entry) {
            if (!entry.resources)
                return;
            for (size_t i = 0; i < n; ++i)
                if (seen[i] == entry.resources.get())
                    return;
            seen[n++] = entry.resources.get();
            total.textures += entry.charge.textures;
            total.staging += entry.charge.staging;
            total.descriptors += entry.charge.descriptors;
        };
        add(live);
        for (const auto& entry : held)
            add(entry);
        if (includeSpare)
            add(spare);
        return total;
    }

  public:
    explicit MapBudget(uint64_t available = MapCharge::ceiling) : limit(available) {
        if (!limit || limit > MapCharge::ceiling)
            throw std::invalid_argument("Invalid aggregate map allowance");
    }
    MapBudget(const MapBudget&) = delete;
    MapBudget& operator=(const MapBudget&) = delete;
    Resources* active() const { return live.resources.get(); }
    bool pending() const { return unsent; }
    bool failed() const { return poisoned; }
    MapCharge usage() const { return owners(true); }
    uint64_t peakReservation() const { return high; }

    void reset() {
        check();
        live = {};
        unsent = false;
    }
    void submitted(size_t slot) {
        check();
        auto& old = held.at(slot);
        if (old.resources && old.resources.use_count() == 1)
            spare = std::move(old);
        old = live;
        unsent = false;
    }
    void fail() noexcept { poisoned = true; }

    template <class Build> void replace(MapCharge next, Build&& build) {
        check();
        if (!next.textures || !next.staging || !next.descriptors || next.textures > MapCharge::generation ||
            next.staging > MapCharge::generation)
            throw std::invalid_argument("Invalid generation charge");
        const auto required = next.bytes();
        const auto pinned = owners(false).bytes();
        if (required > limit - pinned)
            throw std::length_error("Live map budget exceeded");

        // A shape change can allocate before it drops the old resources.
        // Assume no alias savings, or release a completed spare up front.
        uint64_t reserved = pinned + required;
        if (spare.resources) {
            const auto cached = spare.charge.bytes();
            if (cached <= limit - reserved)
                reserved += cached;
            else
                spare = {};
        }
        if (reserved > high)
            high = reserved;
        building = true;
        try {
            auto cached = std::move(spare.resources);
            auto candidate = build(std::move(cached));
            if (!candidate || candidate.use_count() != 1)
                throw std::logic_error("Expected exclusive map ownership");
            live = {std::move(candidate), next};
            unsent = true;
        } catch (...) {
            // The spare is disposable. The previously accepted generation,
            // including an unsubmitted transfer, has not been mutated.
            building = false;
            throw;
        }
        building = false;
    }
};
} // namespace engine::gpu::detail
