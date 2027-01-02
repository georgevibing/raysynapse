// SPDX-License-Identifier: MIT
#include "baked-storage.hpp"
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <new>
#include <span>
#include <stdexcept>
#include <utility>
#include <vector>

namespace {

// Deterministic allocation hook for verifying zero-churn paths and bad_alloc strong safety.
struct AllocControl {
    bool counting = false;
    std::size_t allocations = 0;
    bool failArmed = false;
    std::size_t failCountdown = 0;
};

AllocControl& allocControl() noexcept {
    static AllocControl control;
    return control;
}

struct AllocCountGuard {
    AllocCountGuard() noexcept {
        auto& c = allocControl();
        c.allocations = 0;
        c.counting = true;
    }
    ~AllocCountGuard() { allocControl().counting = false; }
    [[nodiscard]] std::size_t count() const noexcept { return allocControl().allocations; }
};

struct FailAtGuard {
    explicit FailAtGuard(std::size_t nthAllocation) noexcept {
        auto& c = allocControl();
        c.failCountdown = nthAllocation;
        c.failArmed = true;
    }
    ~FailAtGuard() {
        auto& c = allocControl();
        c.failArmed = false;
        c.failCountdown = 0;
    }
};

} // namespace

void* operator new(std::size_t size) {
    auto& c = allocControl();
    if (c.counting)
        ++c.allocations;
    if (c.failArmed) {
        if (c.failCountdown <= 1) {
            c.failArmed = false;
            c.failCountdown = 0;
            throw std::bad_alloc{};
        }
        --c.failCountdown;
    }
    if (void* ptr = std::malloc(size ? size : 1))
        return ptr;
    throw std::bad_alloc{};
}

void* operator new[](std::size_t size) { return ::operator new(size); }
void operator delete(void* ptr) noexcept { std::free(ptr); }
void operator delete(void* ptr, std::size_t) noexcept { std::free(ptr); }
void operator delete[](void* ptr) noexcept { std::free(ptr); }
void operator delete[](void* ptr, std::size_t) noexcept { std::free(ptr); }

namespace {

using raysynapse::render::BakedLight;
using raysynapse::render::BakedStorage;
constexpr std::size_t kPage = BakedStorage::pageRows;
constexpr std::array<std::uint8_t, 4> kOpen{255, 255, 255, 255};

int gFailures = 0;

void check(bool ok, const char* what) {
    if (!ok) {
        std::fprintf(stderr, "baked-storage-test: FAILED %s\n", what);
        ++gFailures;
    }
}

[[nodiscard]] bool sameBits(const BakedLight& a, const BakedLight& b) noexcept {
    return a.bounce == b.bounce && a.lamps == b.lamps &&
           std::bit_cast<std::uint32_t>(a.sky) == std::bit_cast<std::uint32_t>(b.sky);
}

[[nodiscard]] BakedLight makeRow(std::uint32_t bounce, std::array<std::uint8_t, 4> lamps, std::uint32_t skyBits) {
    return BakedLight{bounce, lamps, std::bit_cast<float>(skyBits)};
}

void verifyExact(const BakedStorage& storage, std::span<const BakedLight> expected, const char* label) {
    check(storage.size() == expected.size(), label);
    check(storage.empty() == expected.empty(), label);
    for (std::size_t i = 0; i < expected.size(); ++i) {
        if (!sameBits(storage.at(i), expected[i]) || !sameBits(storage[i], expected[i])) {
            std::fprintf(stderr, "baked-storage-test: FAILED %s at row %zu\n", label, i);
            ++gFailures;
            return;
        }
    }
    std::vector<BakedLight> bulk(expected.size());
    storage.read(0, bulk);
    for (std::size_t i = 0; i < expected.size(); ++i) {
        if (!sameBits(bulk[i], expected[i])) {
            std::fprintf(stderr, "baked-storage-test: FAILED %s bulk read at row %zu\n", label, i);
            ++gFailures;
            return;
        }
    }
}

void testEmptyAndBounds() {
    BakedStorage empty;
    check(empty.empty() && empty.size() == 0 && empty.storageBytes() == 0, "default empty");
    check(empty == BakedStorage{}, "empty equality");

    {
        AllocCountGuard guard;
        BakedStorage packed = BakedStorage::pack({});
        BakedStorage copied(empty);
        check(packed.empty() && packed.storageBytes() == 0, "pack empty span");
        check(copied.empty() && copied.storageBytes() == 0, "copy empty");
        check(guard.count() == 0, "empty pack/copy allocates nothing");
    }

    // Valid empty read at end.
    empty.read(0, std::span<BakedLight>{});

    auto expectOutOfRange = [](auto&& fn, const char* what) {
        bool threw = false;
        try {
            fn();
        } catch (const std::out_of_range&) {
            threw = true;
        }
        check(threw, what);
    };

    const BakedLight sentinel = makeRow(0x12345678u, {1, 2, 3, 4}, 0x80000000u);
    std::array<BakedLight, 4> buf{sentinel, sentinel, sentinel, sentinel};

    expectOutOfRange([&] { (void)empty.at(0); }, "at(0) on empty");
    expectOutOfRange([&] { (void)empty[0]; }, "operator[](0) on empty");
    expectOutOfRange([&] { empty.set(0, sentinel); }, "set(0) on empty");
    expectOutOfRange([&] { empty.read(0, std::span(buf).first(1)); }, "read non-empty on empty");
    expectOutOfRange([&] { empty.read(1, std::span<BakedLight>{}); }, "read empty past end");
    check(sameBits(buf[0], sentinel), "failed read leaves output untouched");

    std::vector<BakedLight> small(10, BakedLight{});
    BakedStorage s = BakedStorage::pack(small);
    s.read(10, std::span<BakedLight>{}); // Empty range at exact end is valid.
    expectOutOfRange([&] { (void)s.at(10); }, "at(size)");
    expectOutOfRange([&] { (void)s[std::numeric_limits<std::size_t>::max()]; }, "operator[](SIZE_MAX)");
    expectOutOfRange([&] { s.set(10, sentinel); }, "set(size)");
    expectOutOfRange([&] { s.read(10, std::span(buf).first(1)); }, "read past end");
    expectOutOfRange([&] { s.read(8, std::span(buf).first(3)); }, "read partially past end");
    expectOutOfRange([&] { s.read(std::numeric_limits<std::size_t>::max() - 1, buf); }, "read overflow guard");
    for (const auto& item : buf)
        check(sameBits(item, sentinel), "out-of-range read keeps output intact");

    {
        AllocCountGuard guard;
        s.clear();
        check(guard.count() == 0, "clear allocates nothing");
    }
    check(s.empty() && s.size() == 0 && s.storageBytes() == 0, "clear resets size and capacity");
}

void testExactBitsAndSignedZero() {
    constexpr std::uint32_t kPosZero = 0x00000000u;
    constexpr std::uint32_t kNegZero = 0x80000000u;
    constexpr std::uint32_t kSubnormal = 0x00000001u;
    constexpr std::uint32_t kNegSubnormal = 0x80000001u;
    constexpr std::uint32_t kQNaN1 = 0x7fc12345u;
    constexpr std::uint32_t kQNaN2 = 0xffc54321u;

    // Uniform -0.0f page keeps -0.0f bit pattern.
    std::vector<BakedLight> negZeroPage(kPage, makeRow(0u, kOpen, kNegZero));
    BakedStorage sNeg = BakedStorage::pack(negZeroPage);
    verifyExact(sNeg, negZeroPage, "uniform -0.0f page");
    check(sNeg.storageBytes() < kPage, "uniform -0.0f page saves storage");

    // Uniform +0.0f page except one -0.0f row must not collapse to uniform.
    std::vector<BakedLight> mixedZero(kPage, makeRow(0u, kOpen, kPosZero));
    mixedZero[1234] = makeRow(0u, kOpen, kNegZero);
    BakedStorage sMixZero = BakedStorage::pack(mixedZero);
    verifyExact(sMixZero, mixedZero, "+0.0f page with single -0.0f row");
    check(sMixZero != BakedStorage::pack(std::vector<BakedLight>(kPage, makeRow(0u, kOpen, kPosZero))),
          "-0.0f differs from +0.0f in equality");

    // Editing a single row in a +0.0f uniform page to -0.0f promotes to open-lamps and keeps exact bits.
    std::vector<BakedLight> posZeroRef(kPage, makeRow(0u, kOpen, kPosZero));
    BakedStorage sEditZero = BakedStorage::pack(posZeroRef);
    const std::size_t beforeBytes = sEditZero.storageBytes();
    sEditZero.set(4095, makeRow(0u, kOpen, kNegZero));
    posZeroRef[4095] = makeRow(0u, kOpen, kNegZero);
    verifyExact(sEditZero, posZeroRef, "edit +0.0f uniform to -0.0f");
    const std::size_t afterBytes = sEditZero.storageBytes();
    check(afterBytes - beforeBytes >= kPage * 8 && afterBytes - beforeBytes < kPage * 12,
          "+0.0f -> -0.0f promotes to 8-byte open-lamps page");

    // Uniform quiet NaN with payload packs as uniform and reads back exact payload.
    std::vector<BakedLight> nanUniform(kPage, makeRow(0xabcdef01u, {7, 8, 9, 10}, kQNaN1));
    BakedStorage sNanUniform = BakedStorage::pack(nanUniform);
    verifyExact(sNanUniform, nanUniform, "uniform NaN payload");
    check(sNanUniform.storageBytes() < kPage, "identical NaN payload collapses to uniform");

    // Distinct NaN payloads and subnormals preserve exact bits.
    std::vector<BakedLight> special(kPage, makeRow(1u, kOpen, kSubnormal));
    special[0] = makeRow(2u, kOpen, kNegSubnormal);
    special[1] = makeRow(3u, kOpen, kQNaN1);
    special[2] = makeRow(4u, kOpen, kQNaN2);
    special[kPage - 1] = makeRow(0xffffffffu, kOpen, kNegZero);
    BakedStorage sSpecial = BakedStorage::pack(special);
    verifyExact(sSpecial, special, "subnormals and distinct NaN payloads");
}

void testMixedPagesAndPartialBoundaryEdits() {
    // 6 full pages + 37-row partial tail page.
    constexpr std::size_t kTail = 37;
    constexpr std::size_t kTotal = 6 * kPage + kTail;
    std::vector<BakedLight> ref(kTotal);

    // Page 0: uniform open (neutral).
    for (std::size_t i = 0; i < kPage; ++i)
        ref[i] = BakedLight{};

    // Page 1: uniform non-open lamps with -0.0f sky.
    const BakedLight darkRoom = makeRow(0x00442211u, {12, 34, 56, 78}, 0x80000000u);
    for (std::size_t i = 0; i < kPage; ++i)
        ref[kPage + i] = darkRoom;

    // Page 2: nonuniform open-lamps (varying bounce & sky).
    for (std::size_t i = 0; i < kPage; ++i) {
        const std::uint32_t sky = (i % 7 == 0) ? 0x80000000u : std::bit_cast<std::uint32_t>(float(i) / float(kPage));
        ref[2 * kPage + i] = makeRow(static_cast<std::uint32_t>(i * 17u + 3u), kOpen, sky);
    }

    // Page 3: nonuniform full (varying lamps).
    for (std::size_t i = 0; i < kPage; ++i) {
        const std::array<std::uint8_t, 4> lamps{
            static_cast<std::uint8_t>(i & 255u),
            static_cast<std::uint8_t>((i * 3u) & 255u),
            static_cast<std::uint8_t>((i * 7u) & 255u),
            static_cast<std::uint8_t>(255u - (i & 255u)),
        };
        ref[3 * kPage + i] = makeRow(static_cast<std::uint32_t>(i * 29u), lamps, std::bit_cast<std::uint32_t>(0.5f));
    }

    // Page 4: open-lamps differing only at the last row of the page.
    for (std::size_t i = 0; i < kPage; ++i)
        ref[4 * kPage + i] = BakedLight{};
    ref[5 * kPage - 1] = makeRow(99u, kOpen, std::bit_cast<std::uint32_t>(0.25f));

    // Page 5: full differing only in one lamp byte at the last row of the page.
    for (std::size_t i = 0; i < kPage; ++i)
        ref[5 * kPage + i] = BakedLight{};
    ref[6 * kPage - 1] = makeRow(0u, {255, 255, 255, 254}, std::bit_cast<std::uint32_t>(1.0f));

    // Page 6: 37-row partial tail page, initially uniform open.
    for (std::size_t i = 0; i < kTail; ++i)
        ref[6 * kPage + i] = makeRow(42u, kOpen, std::bit_cast<std::uint32_t>(0.75f));

    BakedStorage s = BakedStorage::pack(ref);
    verifyExact(s, ref, "mixed 6+tail initial pack");

    // Cross-page reads spanning every boundary and ending at the partial tail.
    const std::array<std::pair<std::size_t, std::size_t>, 7> windows{{
        {0, 1},
        {kPage - 3, 7},
        {2 * kPage - 5, kPage + 11},
        {3 * kPage + 17, 2 * kPage + 19},
        {5 * kPage - 2, kPage + 4},
        {6 * kPage - 5, kTail + 5},
        {kTotal - 1, 1},
    }};
    for (const auto& [first, count] : windows) {
        std::vector<BakedLight> out(count);
        std::size_t allocs = 0;
        {
            AllocCountGuard guard;
            s.read(first, out);
            allocs = guard.count();
        }
        check(allocs == 0, "read allocates nothing");
        for (std::size_t i = 0; i < count; ++i)
            check(sameBits(out[i], ref[first + i]), "cross-page window read exact");
    }

    // 1. No-op edit on uniform page 0 allocates nothing.
    {
        const std::size_t bytesBefore = s.storageBytes();
        std::size_t allocs = 0;
        {
            AllocCountGuard guard;
            s.set(0, ref[0]);
            allocs = guard.count();
        }
        check(allocs == 0 && s.storageBytes() == bytesBefore, "no-op uniform edit zero alloc");
    }

    // 2. Sky edit on uniform open page 0 promotes page 0 to open-lamps (8 bytes/row).
    {
        const std::size_t bytesBefore = s.storageBytes();
        const BakedLight edited = makeRow(0u, kOpen, std::bit_cast<std::uint32_t>(0.125f));
        s.set(kPage - 1, edited);
        ref[kPage - 1] = edited;
        const std::size_t delta = s.storageBytes() - bytesBefore;
        check(delta >= kPage * 8 && delta < kPage * 12, "page 0 uniform->open growth");
    }

    // 3. Subsequent bounce/sky edits on open page 0 allocate nothing.
    {
        const std::size_t bytesBefore = s.storageBytes();
        const BakedLight e0 = makeRow(777u, kOpen, 0x80000000u);
        const BakedLight e1 = makeRow(888u, kOpen, std::bit_cast<std::uint32_t>(0.5f));
        std::size_t allocs = 0;
        {
            AllocCountGuard guard;
            s.set(0, e0);
            s.set(2048, e1);
            allocs = guard.count();
        }
        ref[0] = e0;
        ref[2048] = e1;
        check(allocs == 0 && s.storageBytes() == bytesBefore, "open->open edit zero churn");
    }

    // 4. Lamp edit on open page 0 promotes page 0 to full (12 bytes/row) and frees open buffer.
    {
        const std::size_t bytesBefore = s.storageBytes();
        const BakedLight shaded = makeRow(888u, {255, 128, 255, 255}, std::bit_cast<std::uint32_t>(0.5f));
        s.set(2048, shaded);
        ref[2048] = shaded;
        const std::size_t delta = s.storageBytes() - bytesBefore;
        check(delta >= kPage * 4 && delta < kPage * 8, "open->full frees old 8-byte buffer");
    }

    // 5. Subsequent edits on full page 0 (including returning lamps to open) allocate nothing.
    {
        const std::size_t bytesBefore = s.storageBytes();
        std::size_t allocs = 0;
        {
            AllocCountGuard guard;
            s.set(2048, BakedLight{});
            allocs = guard.count();
        }
        ref[2048] = BakedLight{};
        check(allocs == 0 && s.storageBytes() == bytesBefore, "full->full edit zero churn");
    }

    // 6. Sky-only edit on uniform non-open page 1 must promote directly to full (other rows have non-open lamps).
    {
        const std::size_t bytesBefore = s.storageBytes();
        const BakedLight openSkyEdit = makeRow(darkRoom.bounce, kOpen, std::bit_cast<std::uint32_t>(0.9f));
        s.set(kPage, openSkyEdit);
        ref[kPage] = openSkyEdit;
        const std::size_t delta = s.storageBytes() - bytesBefore;
        check(delta >= kPage * 12, "uniform non-open promotes directly to full");
        check(sameBits(s.at(kPage + 1), darkRoom), "sibling rows keep non-open lamps");
    }

    // 7. Partial tail page (37 rows) promotes using tail length, not full 4096 rows.
    {
        const std::size_t bytesBefore = s.storageBytes();
        const BakedLight tailSky = makeRow(42u, kOpen, std::bit_cast<std::uint32_t>(0.25f));
        s.set(6 * kPage, tailSky);
        ref[6 * kPage] = tailSky;
        const std::size_t deltaOpen = s.storageBytes() - bytesBefore;
        check(deltaOpen >= kTail * 8 && deltaOpen < kPage * 8, "partial tail uniform->open uses tail length");

        const std::size_t bytesOpen = s.storageBytes();
        const BakedLight tailLamp = makeRow(42u, {1, 2, 3, 4}, std::bit_cast<std::uint32_t>(0.25f));
        s.set(kTotal - 1, tailLamp);
        ref[kTotal - 1] = tailLamp;
        const std::size_t deltaFull = s.storageBytes() - bytesOpen;
        check(deltaFull >= kTail * 4 && deltaFull < kPage * 4, "partial tail open->full uses tail length");
    }

    verifyExact(s, ref, "mixed 6+tail after all promotions");

    // 8. Single-row partial tail page edits in place with zero allocations.
    {
        std::vector<BakedLight> oneTailRef(kPage + 1, BakedLight{});
        BakedStorage oneTail = BakedStorage::pack(oneTailRef);
        const std::size_t bytesBefore = oneTail.storageBytes();
        const BakedLight changed = makeRow(12345u, {10, 20, 30, 40}, 0x80000000u);
        std::size_t allocs = 0;
        {
            AllocCountGuard guard;
            oneTail.set(kPage, changed);
            allocs = guard.count();
        }
        oneTailRef[kPage] = changed;
        check(allocs == 0 && oneTail.storageBytes() == bytesBefore, "1-row tail stays uniform");
        verifyExact(oneTail, oneTailRef, "1-row tail after edit");
    }
}

void testCapacitySavingsWithoutAbiAssumptions() {
    constexpr std::size_t kPages = 8;
    constexpr std::size_t kRows = kPages * kPage;
    constexpr std::size_t kUnpacked = kRows * sizeof(BakedLight); // 12 * kRows

    // All uniform: negligible storage compared to 12 bytes/row.
    {
        std::vector<BakedLight> rows(kRows, makeRow(5u, {100, 150, 200, 250}, std::bit_cast<std::uint32_t>(0.4f)));
        BakedStorage s = BakedStorage::pack(rows);
        check(s.storageBytes() > 0 && s.storageBytes() < kUnpacked / 64, "uniform capacity savings");
    }

    // All open-lamps nonuniform: ~8 bytes/row, strictly well below 12 bytes/row.
    {
        std::vector<BakedLight> rows(kRows);
        for (std::size_t i = 0; i < kRows; ++i)
            rows[i] = makeRow(static_cast<std::uint32_t>(i), kOpen,
                              std::bit_cast<std::uint32_t>(float(i % 1024) / 1024.f));
        BakedStorage s = BakedStorage::pack(rows);
        check(s.storageBytes() >= kRows * 8 && s.storageBytes() < kRows * 9, "open-lamps capacity savings");
    }

    // All full nonuniform: ~12 bytes/row with tiny page-table overhead.
    {
        std::vector<BakedLight> rows(kRows);
        for (std::size_t i = 0; i < kRows; ++i)
            rows[i] = makeRow(static_cast<std::uint32_t>(i), {static_cast<std::uint8_t>(i & 255u), 255, 255, 255},
                              std::bit_cast<std::uint32_t>(1.0f));
        BakedStorage s = BakedStorage::pack(rows);
        check(s.storageBytes() >= kUnpacked && s.storageBytes() < kRows * 13, "full capacity bounds");
    }

    // Page-local promotion leaves untouched uniform pages compact.
    {
        std::vector<BakedLight> rows(kRows, BakedLight{});
        BakedStorage s = BakedStorage::pack(rows);
        s.set(3 * kPage + 10, makeRow(1u, kOpen, std::bit_cast<std::uint32_t>(0.5f)));
        check(s.storageBytes() >= kPage * 8 && s.storageBytes() < 2 * kPage * 8,
              "single-page open promotion keeps other pages uniform");
        s.set(3 * kPage + 11, makeRow(1u, {0, 255, 255, 255}, std::bit_cast<std::uint32_t>(0.5f)));
        check(s.storageBytes() >= kPage * 12 && s.storageBytes() < 2 * kPage * 12,
              "single-page full promotion keeps other pages uniform");
    }
}

void testValueSemantics() {
    std::vector<BakedLight> rows(2 * kPage + 5, BakedLight{});
    rows[3] = makeRow(9u, kOpen, 0x80000000u);
    rows[kPage + 7] = makeRow(11u, {10, 20, 30, 40}, std::bit_cast<std::uint32_t>(0.3f));

    BakedStorage a = BakedStorage::pack(rows);
    BakedStorage b(a);
    check(a == b, "copy ctor equals source");

    // Self copy-assignment preserves contents cleanly.
    const BakedStorage& selfRef = a;
    a = selfRef;
    verifyExact(a, rows, "self copy-assignment");

    // Mutating copy leaves original untouched.
    b.set(0, makeRow(77u, {1, 2, 3, 4}, std::bit_cast<std::uint32_t>(0.2f)));
    check(a != b, "copy is independent");
    verifyExact(a, rows, "original untouched after copy edit");

    // Logical equality ignores promotion history when bits match.
    b.set(0, rows[0]);
    check(a == b, "reverted promoted page equals compact page");
    check(b.storageBytes() > a.storageBytes(), "promoted page retained full encoding");

    // Move construction leaves source valid empty with zero allocations.
    const std::size_t expectedBytes = a.storageBytes();
    std::size_t moveCtorAllocs = 0;
    BakedStorage moved;
    {
        AllocCountGuard guard;
        BakedStorage tmp(std::move(a));
        moveCtorAllocs = guard.count();
        moved = std::move(tmp);
    }
    check(moveCtorAllocs == 0, "move ctor zero alloc");
    check(a.empty() && a.size() == 0 && a.storageBytes() == 0, "moved-from ctor is empty");
    check(moved.storageBytes() == expectedBytes, "move ctor preserved storage");
    verifyExact(moved, rows, "move ctor contents");

    // Move assignment leaves source valid empty with zero allocations.
    BakedStorage target = BakedStorage::pack(std::span(rows).first(10));
    std::size_t moveAssignAllocs = 0;
    {
        AllocCountGuard guard;
        target = std::move(moved);
        moveAssignAllocs = guard.count();
    }
    check(moveAssignAllocs == 0, "move assign zero alloc");
    check(moved.empty() && moved.size() == 0 && moved.storageBytes() == 0, "moved-from assign is empty");
    verifyExact(target, rows, "move assign contents");
}

void testExceptionSafety() {
    // Prepare a mixed source (uniform, open, full, partial tail).
    std::vector<BakedLight> srcRows(3 * kPage + 13, BakedLight{});
    srcRows[kPage + 2] = makeRow(5u, kOpen, std::bit_cast<std::uint32_t>(0.5f));
    srcRows[2 * kPage + 4] = makeRow(6u, {10, 20, 30, 40}, std::bit_cast<std::uint32_t>(0.25f));
    srcRows[3 * kPage + 1] = makeRow(7u, kOpen, 0x80000000u);

    // 1. Exhaustive fail-points during pack().
    {
        std::size_t caught = 0;
        bool succeeded = false;
        for (std::size_t attempt = 1; attempt <= 64; ++attempt) {
            BakedStorage packed;
            try {
                FailAtGuard fail(attempt);
                packed = BakedStorage::pack(srcRows);
                succeeded = true;
            } catch (const std::bad_alloc&) {
                ++caught;
            }
            if (succeeded) {
                verifyExact(packed, srcRows, "pack succeeds after fail-points");
                break;
            }
        }
        check(caught > 0 && succeeded, "pack handles every allocation failure");
    }

    // 2. Strong safety on assign() and copy assignment.
    std::vector<BakedLight> origRows(kPage + 9, makeRow(33u, kOpen, 0x80000000u));
    origRows[5] = makeRow(44u, kOpen, std::bit_cast<std::uint32_t>(0.6f));
    const BakedStorage src = BakedStorage::pack(srcRows);

    {
        BakedStorage dst = BakedStorage::pack(origRows);
        const std::size_t origBytes = dst.storageBytes();
        std::size_t caught = 0;
        bool succeeded = false;
        for (std::size_t attempt = 1; attempt <= 64; ++attempt) {
            bool threw = false;
            try {
                FailAtGuard fail(attempt);
                dst.assign(srcRows);
                succeeded = true;
            } catch (const std::bad_alloc&) {
                threw = true;
                ++caught;
            }
            if (threw) {
                check(dst.storageBytes() == origBytes, "assign failure preserves storageBytes");
                verifyExact(dst, origRows, "assign failure preserves original rows");
            } else {
                verifyExact(dst, srcRows, "assign succeeds after fail-points");
                break;
            }
        }
        check(caught > 0 && succeeded, "assign strong exception safety");
    }

    {
        BakedStorage dst = BakedStorage::pack(origRows);
        const std::size_t origBytes = dst.storageBytes();
        std::size_t caught = 0;
        bool succeeded = false;
        for (std::size_t attempt = 1; attempt <= 64; ++attempt) {
            bool threw = false;
            try {
                FailAtGuard fail(attempt);
                dst = src;
                succeeded = true;
            } catch (const std::bad_alloc&) {
                threw = true;
                ++caught;
            }
            if (threw) {
                check(dst.storageBytes() == origBytes, "copy-assign failure preserves storageBytes");
                verifyExact(dst, origRows, "copy-assign failure preserves original rows");
            } else {
                verifyExact(dst, srcRows, "copy-assign succeeds after fail-points");
                break;
            }
        }
        check(caught > 0 && succeeded, "copy-assign strong exception safety");
    }

    // 3. Strong safety on every set() promotion path: uniform->open, uniform->full, open->full.
    auto testPromotionFail = [](const std::vector<BakedLight>& initial, std::size_t editIndex,
                                const BakedLight& editValue, const char* label) {
        BakedStorage storage = BakedStorage::pack(initial);
        const std::size_t bytesBefore = storage.storageBytes();
        std::size_t caught = 0;
        bool succeeded = false;
        for (std::size_t attempt = 1; attempt <= 16; ++attempt) {
            bool threw = false;
            try {
                FailAtGuard fail(attempt);
                storage.set(editIndex, editValue);
                succeeded = true;
            } catch (const std::bad_alloc&) {
                threw = true;
                ++caught;
            }
            if (threw) {
                check(storage.storageBytes() == bytesBefore, label);
                verifyExact(storage, initial, label);
            } else {
                std::vector<BakedLight> expected = initial;
                expected[editIndex] = editValue;
                verifyExact(storage, expected, label);
                break;
            }
        }
        check(caught > 0 && succeeded, label);
    };

    const std::vector<BakedLight> uniformOpen(kPage, BakedLight{});
    testPromotionFail(uniformOpen, 17, makeRow(9u, kOpen, 0x80000000u), "fail-safety uniform->open");
    testPromotionFail(uniformOpen, 17, makeRow(9u, {10, 255, 255, 255}, std::bit_cast<std::uint32_t>(0.5f)),
                      "fail-safety uniform->full");

    std::vector<BakedLight> openPage(kPage, BakedLight{});
    openPage[0] = makeRow(1u, kOpen, std::bit_cast<std::uint32_t>(0.25f));
    testPromotionFail(openPage, 4095, makeRow(2u, {255, 0, 255, 255}, std::bit_cast<std::uint32_t>(0.75f)),
                      "fail-safety open->full");
}

} // namespace

int main() {
    testEmptyAndBounds();
    testExactBitsAndSignedZero();
    testMixedPagesAndPartialBoundaryEdits();
    testCapacitySavingsWithoutAbiAssumptions();
    testValueSemantics();
    testExceptionSafety();
    if (gFailures != 0) {
        std::fprintf(stderr, "baked-storage-test: %d failure(s)\n", gFailures);
        return 1;
    }
    return 0;
}
