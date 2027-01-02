// SPDX-License-Identifier: MIT
#pragma once

#include "baked.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <stdexcept>
#include <type_traits>
#include <utility>
#include <variant>

namespace raysynapse::render {

// Lossless, bitwise-exact CPU storage for per-vertex BakedLight rows (including signed zero
// and arbitrary float bit patterns). Default-constructs empty with zero heap storage.
//
// Packing is opt-in via BakedStorage(span) / pack(span) / assign(span) and copies all rows
// during the call without retaining any pointer to the caller's span. Rows are partitioned
// into 4096-row pages (with a shorter tail page when size is not a multiple of 4096), each
// stored in the narrowest exact representation:
//   - uniform: one 12-byte value shared across the page (0 extra row bytes)
//   - open-lamps: 8 bytes/row when every row has lamps == {255, 255, 255, 255}
//   - full: 12 bytes/row otherwise
//
// Cost and exception safety:
//   - Packing allocates once for the page table and at most once per non-uniform page.
//   - set() updates in place with zero allocations unless the affected page must promote
//     (uniform -> open-lamps, uniform -> full, or open-lamps -> full), which allocates only
//     that page and frees any replaced open-lamps buffer on commit.
//   - Out-of-bounds indices or ranges throw std::out_of_range without modifying state or output.
//   - Allocation failures throw std::bad_alloc and preserve the existing BakedStorage intact.
class BakedStorage {
  public:
    static constexpr std::size_t pageRows = 4096;

    BakedStorage() noexcept = default;

    explicit BakedStorage(std::span<const BakedLight> rows) {
        if (rows.empty())
            return;
        const std::size_t pages = (rows.size() - 1) / pageRows + 1;
        auto built = std::make_unique<Page[]>(pages);
        for (std::size_t pageIndex = 0; pageIndex < pages; ++pageIndex) {
            const std::size_t start = pageIndex * pageRows;
            const std::size_t len = std::min(pageRows, rows.size() - start);
            const auto slice = rows.subspan(start, len);

            const FullRow first = toRow(slice[0]);
            bool allSame = true;
            bool allOpen = (first.lamps == openLamps);
            for (std::size_t i = 1; i < len; ++i) {
                const FullRow cur = toRow(slice[i]);
                if (cur != first)
                    allSame = false;
                if (cur.lamps != openLamps)
                    allOpen = false;
                if (!allSame && !allOpen)
                    break;
            }

            if (allSame) {
                built[pageIndex].emplace<FullRow>(first);
            } else if (allOpen) {
                auto open = std::make_unique<OpenRow[]>(len);
                for (std::size_t i = 0; i < len; ++i)
                    open[i] = OpenRow{slice[i].bounce, skyBits(slice[i].sky)};
                built[pageIndex].emplace<std::unique_ptr<OpenRow[]>>(std::move(open));
            } else {
                auto full = std::make_unique<FullRow[]>(len);
                for (std::size_t i = 0; i < len; ++i)
                    full[i] = toRow(slice[i]);
                built[pageIndex].emplace<std::unique_ptr<FullRow[]>>(std::move(full));
            }
        }
        count_ = rows.size();
        pages_ = std::move(built);
    }

    BakedStorage(const BakedStorage& other) {
        const std::size_t pages = other.pageCount();
        if (pages == 0)
            return;
        auto copied = std::make_unique<Page[]>(pages);
        for (std::size_t pageIndex = 0; pageIndex < pages; ++pageIndex) {
            const Page& src = other.pages_[pageIndex];
            const std::size_t len = other.pageLength(pageIndex);
            if (const auto* uniform = std::get_if<FullRow>(&src)) {
                copied[pageIndex].emplace<FullRow>(*uniform);
            } else if (const auto* open = std::get_if<std::unique_ptr<OpenRow[]>>(&src)) {
                auto buf = std::make_unique<OpenRow[]>(len);
                std::copy_n(open->get(), len, buf.get());
                copied[pageIndex].emplace<std::unique_ptr<OpenRow[]>>(std::move(buf));
            } else {
                const auto& full = std::get<std::unique_ptr<FullRow[]>>(src);
                auto buf = std::make_unique<FullRow[]>(len);
                std::copy_n(full.get(), len, buf.get());
                copied[pageIndex].emplace<std::unique_ptr<FullRow[]>>(std::move(buf));
            }
        }
        count_ = other.count_;
        pages_ = std::move(copied);
    }

    BakedStorage& operator=(const BakedStorage& other) {
        if (this != &other) {
            BakedStorage copy(other);
            swap(copy);
        }
        return *this;
    }

    BakedStorage(BakedStorage&& other) noexcept
        : count_(std::exchange(other.count_, 0)), pages_(std::move(other.pages_)) {}

    BakedStorage& operator=(BakedStorage&& other) noexcept {
        if (this != &other) {
            pages_ = std::move(other.pages_);
            count_ = std::exchange(other.count_, 0);
        }
        return *this;
    }

    ~BakedStorage() = default;

    [[nodiscard]] static BakedStorage pack(std::span<const BakedLight> rows) {
        return BakedStorage(rows);
    }

    void assign(std::span<const BakedLight> rows) {
        BakedStorage next(rows);
        swap(next);
    }

    void clear() noexcept {
        pages_.reset();
        count_ = 0;
    }

    void swap(BakedStorage& other) noexcept {
        std::swap(count_, other.count_);
        pages_.swap(other.pages_);
    }

    friend void swap(BakedStorage& a, BakedStorage& b) noexcept { a.swap(b); }

    [[nodiscard]] std::size_t size() const noexcept { return count_; }
    [[nodiscard]] bool empty() const noexcept { return count_ == 0; }

    // Heap storage reserved by the page table and all page buffers, in bytes
    // (exact allocated capacities; excludes sizeof(*this)).
    [[nodiscard]] std::size_t storageBytes() const noexcept {
        const std::size_t pages = pageCount();
        if (pages == 0)
            return 0;
        std::size_t bytes = pages * sizeof(Page);
        for (std::size_t pageIndex = 0; pageIndex < pages; ++pageIndex) {
            const Page& page = pages_[pageIndex];
            if (std::holds_alternative<std::unique_ptr<OpenRow[]>>(page))
                bytes += pageLength(pageIndex) * sizeof(OpenRow);
            else if (std::holds_alternative<std::unique_ptr<FullRow[]>>(page))
                bytes += pageLength(pageIndex) * sizeof(FullRow);
        }
        return bytes;
    }

    [[nodiscard]] BakedLight at(std::size_t index) const {
        if (index >= count_)
            throw std::out_of_range("BakedStorage index out of range");
        return fromRow(readRow(pages_[index / pageRows], index % pageRows));
    }

    [[nodiscard]] BakedLight operator[](std::size_t index) const { return at(index); }

    void read(std::size_t first, std::span<BakedLight> out) const {
        if (first > count_ || out.size() > count_ - first)
            throw std::out_of_range("BakedStorage::read range out of bounds");
        if (out.empty())
            return;
        std::size_t remaining = out.size();
        std::size_t dstOffset = 0;
        std::size_t pageIndex = first / pageRows;
        std::size_t rowOffset = first % pageRows;
        while (remaining > 0) {
            const std::size_t chunk = std::min(remaining, pageRows - rowOffset);
            const Page& page = pages_[pageIndex];
            BakedLight* dst = out.data() + dstOffset;
            if (const auto* uniform = std::get_if<FullRow>(&page)) {
                const BakedLight value = fromRow(*uniform);
                std::fill_n(dst, chunk, value);
            } else if (const auto* open = std::get_if<std::unique_ptr<OpenRow[]>>(&page)) {
                const OpenRow* src = open->get() + rowOffset;
                for (std::size_t i = 0; i < chunk; ++i)
                    dst[i] = BakedLight{src[i].bounce, openLamps, std::bit_cast<float>(src[i].skyBits)};
            } else {
                const FullRow* src = std::get<std::unique_ptr<FullRow[]>>(page).get() + rowOffset;
                for (std::size_t i = 0; i < chunk; ++i)
                    dst[i] = fromRow(src[i]);
            }
            remaining -= chunk;
            dstOffset += chunk;
            ++pageIndex;
            rowOffset = 0;
        }
    }

    void set(std::size_t index, const BakedLight& value) {
        if (index >= count_)
            throw std::out_of_range("BakedStorage::set index out of range");
        const std::size_t pageIndex = index / pageRows;
        const std::size_t rowOffset = index % pageRows;
        const std::size_t len = pageLength(pageIndex);
        const FullRow next = toRow(value);
        Page& page = pages_[pageIndex];

        if (auto* uniform = std::get_if<FullRow>(&page)) {
            if (*uniform == next)
                return;
            if (len == 1) {
                *uniform = next;
                return;
            }
            if (uniform->lamps == openLamps && next.lamps == openLamps) {
                auto promoted = std::make_unique<OpenRow[]>(len);
                std::fill_n(promoted.get(), len, OpenRow{uniform->bounce, uniform->skyBits});
                promoted[rowOffset] = OpenRow{next.bounce, next.skyBits};
                page.emplace<std::unique_ptr<OpenRow[]>>(std::move(promoted));
            } else {
                auto promoted = std::make_unique<FullRow[]>(len);
                std::fill_n(promoted.get(), len, *uniform);
                promoted[rowOffset] = next;
                page.emplace<std::unique_ptr<FullRow[]>>(std::move(promoted));
            }
            return;
        }

        if (auto* open = std::get_if<std::unique_ptr<OpenRow[]>>(&page)) {
            if (next.lamps == openLamps) {
                (*open)[rowOffset] = OpenRow{next.bounce, next.skyBits};
                return;
            }
            auto promoted = std::make_unique<FullRow[]>(len);
            const OpenRow* src = open->get();
            for (std::size_t i = 0; i < len; ++i)
                promoted[i] = FullRow{src[i].bounce, openLamps, src[i].skyBits};
            promoted[rowOffset] = next;
            page.emplace<std::unique_ptr<FullRow[]>>(std::move(promoted));
            return;
        }

        std::get<std::unique_ptr<FullRow[]>>(page)[rowOffset] = next;
    }

    // Exact bitwise equality of stored rows, independent of page promotion history.
    [[nodiscard]] bool operator==(const BakedStorage& other) const noexcept {
        if (count_ != other.count_)
            return false;
        const std::size_t pages = pageCount();
        for (std::size_t pageIndex = 0; pageIndex < pages; ++pageIndex)
            if (!samePage(pages_[pageIndex], other.pages_[pageIndex], pageLength(pageIndex)))
                return false;
        return true;
    }

  private:
    static constexpr std::array<std::uint8_t, 4> openLamps{255, 255, 255, 255};

    struct OpenRow {
        std::uint32_t bounce = 0;
        std::uint32_t skyBits = 0;
        bool operator==(const OpenRow&) const = default;
    };

    struct FullRow {
        std::uint32_t bounce = 0;
        std::array<std::uint8_t, 4> lamps{255, 255, 255, 255};
        std::uint32_t skyBits = 0;
        bool operator==(const FullRow&) const = default;
    };

    static_assert(sizeof(float) == sizeof(std::uint32_t));
    static_assert(std::is_trivially_copyable_v<BakedLight>);
    static_assert(sizeof(OpenRow) == 8);
    static_assert(sizeof(FullRow) == 12);
    static_assert(std::is_nothrow_move_constructible_v<std::unique_ptr<OpenRow[]>>);
    static_assert(std::is_nothrow_move_constructible_v<std::unique_ptr<FullRow[]>>);

    using Page = std::variant<FullRow, std::unique_ptr<OpenRow[]>, std::unique_ptr<FullRow[]>>;

    [[nodiscard]] static std::uint32_t skyBits(float sky) noexcept {
        return std::bit_cast<std::uint32_t>(sky);
    }

    [[nodiscard]] static FullRow toRow(const BakedLight& light) noexcept {
        return FullRow{light.bounce, light.lamps, skyBits(light.sky)};
    }

    [[nodiscard]] static BakedLight fromRow(const FullRow& row) noexcept {
        return BakedLight{row.bounce, row.lamps, std::bit_cast<float>(row.skyBits)};
    }

    [[nodiscard]] std::size_t pageCount() const noexcept {
        return count_ == 0 ? 0 : (count_ - 1) / pageRows + 1;
    }

    [[nodiscard]] std::size_t pageLength(std::size_t pageIndex) const noexcept {
        return std::min(pageRows, count_ - pageIndex * pageRows);
    }

    [[nodiscard]] static FullRow readRow(const Page& page, std::size_t rowOffset) noexcept {
        if (const auto* uniform = std::get_if<FullRow>(&page))
            return *uniform;
        if (const auto* open = std::get_if<std::unique_ptr<OpenRow[]>>(&page)) {
            const OpenRow& row = (*open)[rowOffset];
            return FullRow{row.bounce, openLamps, row.skyBits};
        }
        return std::get<std::unique_ptr<FullRow[]>>(page)[rowOffset];
    }

    [[nodiscard]] static bool samePage(const Page& a, const Page& b, std::size_t len) noexcept {
        if (const auto* ua = std::get_if<FullRow>(&a)) {
            if (const auto* ub = std::get_if<FullRow>(&b))
                return *ua == *ub;
        } else if (const auto* oa = std::get_if<std::unique_ptr<OpenRow[]>>(&a)) {
            if (const auto* ob = std::get_if<std::unique_ptr<OpenRow[]>>(&b))
                return std::equal(oa->get(), oa->get() + len, ob->get());
        } else if (const auto* fa = std::get_if<std::unique_ptr<FullRow[]>>(&a)) {
            if (const auto* fb = std::get_if<std::unique_ptr<FullRow[]>>(&b))
                return std::equal(fa->get(), fa->get() + len, fb->get());
        }
        for (std::size_t i = 0; i < len; ++i)
            if (readRow(a, i) != readRow(b, i))
                return false;
        return true;
    }

    std::size_t count_ = 0;
    std::unique_ptr<Page[]> pages_;
};

} // namespace raysynapse::render
