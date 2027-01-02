// CPU checks for the draws that keep their triangles because Scene::baked has values for them.
#include "baked-draws.hpp"
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <stdexcept>
#include <vector>

namespace {
using raysynapse::gpu::detail::BakedDraws;
namespace render = raysynapse::render;
int failures = 0;
void expect(bool ok, const char* what) {
    if (!ok) {
        std::fprintf(stderr, "baked-draws: FAILED %s\n", what);
        ++failures;
    }
}
const auto dark = render::bakeLight({0, 0, 0}, 0);

// `meshes` triangles with vertices of their own, and one draw for each.
render::Scene scene(unsigned meshes) {
    render::Scene out;
    out.nodes.emplace_back();
    out.materials.emplace_back();
    for (unsigned i = 0; i < meshes; ++i) {
        out.draws.push_back({0, 0, 3 * i, 3});
        for (unsigned k = 0; k < 3; ++k)
            out.indices.push_back(3 * i + k), out.vertices.emplace_back();
    }
    return out;
}

void values() {
    auto s = scene(3);
    BakedDraws draws;
    draws.begin(s);
    expect(!draws(0) && !draws(2), "a scene without baked light has none");
    s.baked.resize(6);
    s.baked[4] = dark;
    draws.begin(s);
    expect(!draws(0), "neutral entries are no values");
    expect(draws(1), "one other vertex is enough");
    expect(!draws(2), "a draw behind the end of the entries has none");
    s.baked[4] = {};
    s.baked[3].lamps[2] = 0;
    draws.begin(s);
    expect(draws(1), "a lamp that does not reach it is a value");
    s.draws.push_back({0, 0, 3, 3}), s.draws.push_back({0, 0, 0, 0});
    draws.begin(s);
    expect(draws(3), "a copy has the values of its mesh");
    expect(!draws(4), "a draw without triangles has none");
}

void edits() {
    auto s = scene(3);
    s.baked.assign(9, {});
    BakedDraws draws;
    draws.begin(s);
    expect(!draws(0) && !draws(1) && !draws(2), "neutral to begin with");
    const auto edit = [&](render::SceneEdit::Range vertices, render::SceneEdit::Range indices = {0, 0}, render::SceneEdit::Range of = {0, 0}) {
        draws.edited({.vertices = {&vertices, 1}, .indices = {&indices, 1}, .draws = {&of, 1}});
    };
    s.baked[4] = dark;
    expect(!draws(1), "nothing changes before the edit");
    edit({4, 1});
    expect(draws(1) && !draws(0) && !draws(2), "an edit adds a value");
    s.baked[4] = {};
    edit({4, 1});
    expect(!draws(1), "an edit takes it away again");
    s.baked[8] = dark;
    edit({3, 3});
    expect(!draws(2), "a mesh that the edit does not list stays as it was");
    edit({8, 1});
    expect(draws(2), "the last vertex counts");
    // Another mesh for a draw, by its indices and by its range.
    s.indices[0] = 8;
    edit({0, 0}, {0, 1});
    expect(draws(0), "new indices reach a value");
    s.draws[1].firstIndex = 6;
    edit({0, 0}, {0, 0}, {1, 1});
    expect(draws(1), "a draw that shows another mesh has its values");
    // One more draw.
    s.draws.push_back({0, 0, 3, 3});
    edit({0, 0}, {0, 0}, {3, 1});
    expect(!draws(3), "a new draw is looked at");
}

void lengths() {
    auto s = scene(3);
    BakedDraws draws;
    draws.begin(s);
    expect(!draws(1), "none before");
    // The entries arrive at run time. Those behind the old end count without being listed.
    s.baked.assign(9, {});
    s.baked[4] = dark;
    expect(!draws(1), "the device has not read them");
    draws.edited({});
    expect(draws(1) && !draws(0), "all of them are new");
    s.baked.clear();
    expect(draws(1) && !draws(0), "the device still has them");
    draws.edited({});
    expect(!draws(1), "none after");
    // A caller that released its arrays gets triangles, which have the correct values.
    s.baked.assign(9, {});
    draws.begin(s);
    s.baked.clear();
    expect(draws(0), "entries that are gone");
    s.baked.assign(9, {});
    draws.begin(s);
    s.indices.clear();
    expect(draws(0), "triangles that are gone");
}

bool exactRow(const render::BakedLight& a, const render::BakedLight& b) {
    return a.bounce == b.bounce && a.lamps == b.lamps &&
           std::bit_cast<std::uint32_t>(a.sky) == std::bit_cast<std::uint32_t>(b.sky);
}

template <class Ex, class Fn>
bool throws(Fn&& fn) {
    try {
        fn();
        return false;
    } catch (const Ex&) {
        return true;
    }
}

void packedRangeAndSuffix() {
    constexpr std::size_t page = render::BakedStorage::pageRows;
    constexpr std::size_t count = page * 2 + 37;
    constexpr std::size_t suffix = 64;
    render::Scene s;
    s.baked.resize(count);
    // Page 0: uniform open-lamps row.
    const auto uniformRow = render::bakeLight({0.25f, 0.5f, 0.125f}, 0.75f);
    for (std::size_t i = 0; i < page; ++i)
        s.baked[i] = uniformRow;
    // Page 1: varying open-lamps rows including -0.0f bit pattern at page boundary.
    for (std::size_t i = 0; i < page; ++i) {
        const float sky = i == 0 ? -0.0f : static_cast<float>(i % 257) / 256.f;
        s.baked[page + i] = render::BakedLight{static_cast<std::uint32_t>(i * 17u + 3u), {255, 255, 255, 255}, sky};
    }
    // Page 2: partial tail page with mixed non-open lamp masks.
    for (std::size_t i = 0; i < count - page * 2; ++i)
        s.baked[page * 2 + i] = render::BakedLight{static_cast<std::uint32_t>(i + 100u),
                                                   {static_cast<std::uint8_t>(255 - i), 128, 64, 255}, 0.5f};

    const std::vector<render::BakedLight> expected = s.baked;
    // Unpacked writeBaked fast path sends original vector span directly.
    const render::BakedLight* directPtr = nullptr;
    std::size_t directChunks = 0;
    render::detail::writeBaked(s, 10, 200, [&](std::size_t at, std::span<const render::BakedLight> chunk) {
        if (directChunks == 0) {
            directPtr = chunk.data();
            expect(at == 10 && chunk.size() == 200, "unpacked writeBaked emits one contiguous span");
        }
        ++directChunks;
    });
    expect(directChunks == 1 && directPtr == s.baked.data() + 10, "unpacked writeBaked borrows Scene::baked directly");

    expect(s.compactBaked(), "multi-page compressible scene compacts");
    expect(s.baked.empty() && s.baked.capacity() == 0, "compactBaked frees vector capacity");
    expect(s.bakedCount() == count && s.packedBaked.size() == count, "packed count matches");
    expect(s.packedBaked.storageBytes() < count * sizeof(render::BakedLight), "packed storage uses less heap");

    // Verify exact bakedRange across all three pages plus neutral suffix.
    constexpr std::size_t first = page - 5;
    constexpr std::size_t spanLen = (count - first) + suffix;
    const auto got = render::detail::bakedRange(s, first, spanLen);
    bool allExact = got.size() == spanLen;
    for (std::size_t i = 0; i < spanLen && allExact; ++i) {
        const auto want = first + i < count ? expected[first + i] : render::BakedLight{};
        allExact = exactRow(got[i], want);
    }
    expect(allExact, "bakedRange matches bitwise across pages and neutral suffix");

    // Verify writeBaked across pages and neutral suffix with bounded chunk sizes.
    std::size_t cursor = first;
    bool streamExact = true;
    bool chunksBounded = true;
    render::detail::writeBaked(s, first, spanLen, [&](std::size_t at, std::span<const render::BakedLight> chunk) {
        if (at != cursor || chunk.empty())
            streamExact = false;
        const std::size_t limit = at < count ? render::detail::packedBakedChunk : render::detail::neutralBaked.size();
        if (chunk.size() > limit)
            chunksBounded = false;
        for (std::size_t i = 0; i < chunk.size() && streamExact; ++i) {
            const auto want = at + i < count ? expected[at + i] : render::BakedLight{};
            streamExact = exactRow(chunk[i], want);
        }
        cursor += chunk.size();
    });
    expect(cursor == first + spanLen && streamExact, "writeBaked streams exact rows across pages and neutral suffix");
    expect(chunksBounded, "writeBaked uses bounded scratch chunks");

    // Suffix-only writeBaked.
    std::size_t suffixTotal = 0;
    bool suffixNeutral = true;
    render::detail::writeBaked(s, count + 12, 100, [&](std::size_t at, std::span<const render::BakedLight> chunk) {
        if (at != count + 12 + suffixTotal)
            suffixNeutral = false;
        for (const auto& row : chunk)
            if (!exactRow(row, render::BakedLight{}))
                suffixNeutral = false;
        suffixTotal += chunk.size();
    });
    expect(suffixTotal == 100 && suffixNeutral, "writeBaked suffix past packed end is neutral");
}

void packedLampPromotionAndEdits() {
    constexpr std::size_t page = render::BakedStorage::pageRows;
    constexpr unsigned meshes = static_cast<unsigned>(page / 3 + 4);
    auto s = scene(meshes);
    s.baked.assign(s.vertices.size(), render::BakedLight{});
    expect(s.compactBaked(), "uniform neutral scene compacts");

    BakedDraws draws;
    draws.begin(s);
    const unsigned d0 = 1;
    const unsigned d1 = static_cast<unsigned>(page / 3 + 2); // Vertices strictly in page 1.
    expect(!draws(d0) && !draws(d1), "packed neutral draws are cluster-eligible");

    const auto edit = [&](render::SceneEdit::Range vertices) {
        draws.edited({.vertices = {&vertices, 1}});
    };

    // Uniform -> open-lamps promotion in page 0.
    const std::size_t v0 = static_cast<std::size_t>(d0) * 3u + 1u;
    const auto openBounce = render::bakeLight({0.4f, 0.2f, 0.1f}, 0.5f);
    s.setBaked(v0, openBounce);
    expect(exactRow(s.bakedAt(v0), openBounce), "uniform -> open-lamps setBaked preserves row");
    expect(!draws(d0), "packed BakedDraws waits for edited()");
    edit({static_cast<std::uint32_t>(v0), 1});
    expect(draws(d0) && !draws(d1), "packed edit invalidates only touched draw");

    // Open-lamps -> full promotion in page 0 (non-open lamp mask).
    const std::size_t v0b = static_cast<std::size_t>(d0) * 3u + 2u;
    const render::BakedLight lampRow{openBounce.bounce, {255, 64, 255, 192}, 0.8f};
    s.setBaked(v0b, lampRow);
    expect(exactRow(s.bakedAt(v0), openBounce) && exactRow(s.bakedAt(v0b), lampRow),
           "open-lamps -> full promotion keeps neighbor and new lamp mask");

    // Uniform -> full promotion directly on page 1.
    const std::size_t v1 = static_cast<std::size_t>(d1) * 3u;
    const render::BakedLight lampOnly{0, {255, 255, 0, 255}, 1.f};
    s.setBaked(v1, lampOnly);
    expect(exactRow(s.bakedAt(v1), lampOnly), "uniform -> full promotion writes lamp mask");
    edit({static_cast<std::uint32_t>(v1), 1});
    expect(draws(d1), "lamp-only packed value marks draw non-neutral");

    // Restore neutral values and invalidate back to cluster-eligible.
    s.setBaked(v0, {});
    s.setBaked(v0b, {});
    s.setBaked(v1, {});
    edit({static_cast<std::uint32_t>(v0), 2});
    edit({static_cast<std::uint32_t>(v1), 1});
    expect(!draws(d0) && !draws(d1), "restoring neutral in packed storage re-enables clusters");

    // Range validation on bakedAt / setBaked.
    expect(throws<std::out_of_range>([&] { (void)s.bakedAt(s.vertices.size()); }),
           "bakedAt rejects out-of-range index");
    expect(throws<std::out_of_range>([&] { s.setBaked(s.vertices.size(), dark); }),
           "setBaked rejects out-of-range index");
}

void packExpandAndFallback() {
    // Empty and tiny fallback.
    render::Scene empty;
    expect(!empty.compactBaked() && empty.baked.empty() && empty.packedBaked.empty(), "empty compactBaked returns false");
    empty.expandBaked();
    expect(empty.bakedCount() == 0, "expandBaked on empty is a no-op");

    render::Scene tiny;
    tiny.baked.assign(2, dark);
    expect(!tiny.compactBaked() && tiny.packedBaked.empty() && tiny.baked.size() == 2,
           "tiny scene stays unpacked when page overhead exceeds vector size");

    // Incompressible full rows (both tight resize and push_back slack) stay unpacked.
    for (bool withPushBack : {false, true}) {
        render::Scene full;
        if (!withPushBack)
            full.baked.resize(64);
        for (std::size_t i = 0; i < 64; ++i) {
            const render::BakedLight row{static_cast<std::uint32_t>(i),
                                         {static_cast<std::uint8_t>(i), 128, 64, 32}, 0.5f};
            if (withPushBack)
                full.baked.push_back(row);
            else
                full.baked[i] = row;
        }
        expect(!full.compactBaked() && full.packedBaked.empty() && full.baked.size() == 64,
               "incompressible full rows stay unpacked");
        expect(!full.compactBaked(), "incompressible compactBaked is idempotent");
    }

    // Pack / idempotent pack / expand / idempotent expand round-trip.
    render::Scene rt;
    rt.baked.resize(5000);
    for (std::size_t i = 0; i < rt.baked.size(); ++i)
        rt.baked[i] = i < 4096 ? dark : render::BakedLight{static_cast<std::uint32_t>(i), {255, 255, 255, 255}, -0.0f};
    const auto original = rt.baked;
    expect(rt.compactBaked(), "round-trip compacts");
    expect(rt.compactBaked(), "compactBaked is idempotent when packed");
    expect(rt.baked.empty() && rt.baked.capacity() == 0, "vector stays freed after idempotent compactBaked");
    rt.expandBaked();
    expect(rt.packedBaked.empty() && rt.packedBaked.storageBytes() == 0, "expandBaked releases packed storage");
    expect(rt.baked.size() == original.size(), "expandBaked restores size");
    bool same = true;
    for (std::size_t i = 0; i < original.size() && same; ++i)
        same = exactRow(rt.baked[i], original[i]);
    expect(same, "expandBaked preserves bitwise exact rows");
    rt.expandBaked();
    expect(rt.baked.size() == original.size() && rt.packedBaked.empty(), "expandBaked is idempotent");

    // Ambiguous dual representation is rejected across all helpers.
    auto amb = scene(10);
    amb.baked.assign(30, render::BakedLight{});
    expect(amb.compactBaked(), "prepare packed scene for ambiguity check");
    BakedDraws draws;
    draws.begin(amb);
    amb.baked.push_back(dark); // Now both baked and packedBaked are non-empty.
    auto checkAmbiguous = [&](auto fn, const char* what) {
        expect(throws<std::invalid_argument>(fn), what);
    };
    checkAmbiguous([&] { (void)amb.bakedCount(); }, "bakedCount rejects both set");
    checkAmbiguous([&] { (void)amb.bakedAt(0); }, "bakedAt rejects both set");
    checkAmbiguous([&] { amb.setBaked(0, {}); }, "setBaked rejects both set");
    checkAmbiguous([&] { (void)amb.compactBaked(); }, "compactBaked rejects both set");
    checkAmbiguous([&] { amb.expandBaked(); }, "expandBaked rejects both set");
    checkAmbiguous([&] { (void)render::detail::bakedRange(amb, 0, 2); }, "bakedRange rejects both set");
    checkAmbiguous([&] { render::detail::writeBaked(amb, 0, 2, [](std::size_t, std::span<const render::BakedLight>) {}); },
                   "writeBaked rejects both set");
    checkAmbiguous([&] { draws.begin(amb); }, "BakedDraws::begin rejects both set");
    checkAmbiguous([&] { draws.edited({}); }, "BakedDraws::edited rejects both set");
    checkAmbiguous([&] { (void)draws(0); }, "BakedDraws::operator() rejects both set");

    // Packed BakedDraws fallback when packed storage is dropped without edited().
    amb.baked.clear();
    draws.begin(amb);
    amb.packedBaked.clear();
    expect(draws(0), "dropped packedBaked safely keeps triangles");
    draws.edited({});
    expect(!draws(0), "edited() observes cleared packedBaked");
}

void packedNoGiantAllocations() {
    constexpr std::size_t pages = 16;
    constexpr std::size_t packedCount = render::BakedStorage::pageRows * pages;
    constexpr std::size_t totalStream = 1000000;
    render::Scene s;
    s.baked.assign(packedCount, dark);
    expect(s.compactBaked(), "16-page uniform scene compacts");
    expect(s.baked.capacity() == 0 && s.packedBaked.storageBytes() <= pages * 128,
           "16-page uniform packed storage stays tiny");
    std::size_t seen = 0;
    bool ok = true;
    render::detail::writeBaked(s, 0, totalStream, [&](std::size_t at, std::span<const render::BakedLight> chunk) {
        if (at != seen || chunk.empty())
            ok = false;
        const std::size_t maxChunk = at < packedCount ? render::detail::packedBakedChunk : render::detail::neutralBaked.size();
        if (chunk.size() > maxChunk)
            ok = false;
        if (at < packedCount && !exactRow(chunk.front(), dark))
            ok = false;
        if (at >= packedCount && !exactRow(chunk.front(), render::BakedLight{}))
            ok = false;
        seen += chunk.size();
    });
    expect(ok && seen == totalStream, "1M-row writeBaked streams in bounded chunks without giant allocations");
}
} // namespace

int main() {
    values();
    edits();
    lengths();
    packedRangeAndSuffix();
    packedLampPromotionAndEdits();
    packExpandAndFallback();
    packedNoGiantAllocations();
    return failures != 0;
}
