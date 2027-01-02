#pragma once

#include "map-set.hpp"
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <stdexcept>
#include <utility>

namespace raysynapse::gpu::detail {

// Charges count resources, upload storage and descriptor address space.
// They do not estimate the private memory used by a particular driver.
struct MapCharge {
    uint64_t textures{}, staging{}, descriptors{};
    bool operator==(const MapCharge&) const = default;

    static MapCharge table(uint64_t count, uint64_t stride) {
        if (!count || !stride || count > UINT32_MAX || stride > UINT32_MAX)
            throw std::invalid_argument("Invalid descriptor footprint");
        constexpr uint64_t page = 65536;
        return {0, 0, (count * stride + page - 1) / page * page};
    }
    void image(uint64_t texture, uint64_t upload) {
        // A driver reports UINT64_MAX for a resource that it cannot create.
        if (!texture || !upload || texture > UINT64_MAX / 4 - textures || upload > UINT64_MAX / 4 - staging)
            throw std::invalid_argument("The device cannot create a replacement map of this size and format");
        textures += texture;
        staging += upload;
    }
    uint64_t bytes() const { return textures + staging + descriptors; }
    uint64_t local() const { return textures + descriptors; } // Staging is system memory.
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
    MapBudget() = default;
    MapBudget(const MapBudget&) = delete;
    MapBudget& operator=(const MapBudget&) = delete;
    Resources* active() const { return live.resources.get(); }
    bool pending() const { return unsent; }
    bool failed() const { return poisoned; }
    MapCharge usage() const { return owners(true); }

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

    // `free`: local memory that the driver reports, without the sets that this object holds.
    template <class Build> void replace(MapCharge next, std::optional<uint64_t> free, Build&& build) {
        check();
        if (!next.textures || !next.staging || !next.descriptors)
            throw std::invalid_argument("A replacement of material maps needs at least one image");
        if (free) {
            // The memory of a completed spare is available. One of another size is released up front if both do not fit.
            const auto room = optionalShare(*free);
            requireMaps(next.local(), room + (spare.resources ? spare.charge.local() : 0));
            if (next.local() > room && spare.charge != next)
                spare = {};
        } else {
            const auto pinned = owners(false).bytes();
            const auto room = pinned < mapBudget ? mapBudget - pinned : 0;
            requireMaps(next.bytes(), room);
            // A shape change can allocate before it drops the old resources.
            // Assume no alias savings, or release a completed spare up front.
            if (spare.resources && spare.charge.bytes() > room - next.bytes())
                spare = {};
        }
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
} // namespace raysynapse::gpu::detail
