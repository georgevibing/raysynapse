// SPDX-License-Identifier: MIT
#include "../../passes/stream.hpp"
#include "../../passes/deform.hpp"
#include "../../transport.hpp"
#include <cstring>
#include <iostream>

namespace {
using namespace engine;
namespace st = gpu::passes::stream;
using Range = st::Edit::Range;

void require(bool condition, const char* message) {
    if (!condition)
        throw std::runtime_error(message);
}

template<class Error = std::invalid_argument, class Test>
void reject(std::string_view reason, Test test) {
    try {
        test();
    } catch (const Error& issue) {
        if (issue.what() == reason)
            return;
        throw;
    }
    throw std::runtime_error("Expected a refused scene upload");
}

void ranges() {
    render::Scene scene;
    scene.vertices.resize(10);
    scene.indices = {0, 1, 2, 4, 5, 6, 9};
    constexpr st::Resident before{8, 6, 0, 0, 0};
    std::array vertices{Range{6, 1}, Range{2, 3}, Range{1, 2}, Range{6, 1}, Range{10, 0}};
    const std::array indices{Range{5, 2}, Range{3, 2}};
    const st::Edit edit(scene, {.vertices = vertices, .indices = indices}, before);
    vertices.fill({}); // The caller can release its list after planning.
    require(edit.vertices.size() == 2 && edit.vertices[0].first == 1 && edit.vertices[0].count == 4 &&
                edit.vertices[1].first == 6 && edit.vertices[1].count == 1 && edit.vertexRows == 5,
            "Union dirty vertices without filling holes");
    require(edit.indices.size() == 1 && edit.indices[0].first == 3 && edit.indices[0].count == 4 &&
                edit.indexRows == 4 && edit.vertexBytes == 10 * sizeof(render::Vertex) &&
                edit.indexBytes == 7 * sizeof(std::uint32_t),
            "Rows and bytes use different units");

    // A real upload has padding outside its published ranges, separate
    // light rows, optional promotion and a final buffer for object IDs.
    const st::Uploads layout(edit, 16, 8, 24, 12);
    constexpr auto v = sizeof(render::Vertex);
    const gpu::rhi::CopyRegion expected[]{{0, v, 4 * v}, {4 * v, 6 * v, v},
                                          {5 * v, 12, 16}, {5 * v + 16, 16, 64}, {5 * v + 80, 96, 16},
                                          {5 * v + 120, 8, 32}, {5 * v + 152, 48, 8}};
    unsigned seen = 0;
    for (const auto* copies : {&layout.vertices, &layout.indices, &layout.baked, &layout.lamps})
        copies->each([&](auto, gpu::rhi::CopyRegion region) {
            require(seen < std::size(expected) && region == expected[seen++] && region.fits(layout.bytes, 10 * v),
                    "Packed stream lost its source or destination range");
        });
    require(seen == std::size(expected) && layout.open == gpu::rhi::ByteRange{5 * v + 96, 24} &&
                layout.numbers == gpu::rhi::ByteRange{5 * v + 160, 12} && layout.bytes == 5 * v + 172,
            "Auxiliary scene streams overlap");
    std::uint64_t cursor = 0;
    reject("Invalid scene upload alignment or stride", [&] { st::Copies(edit.indices, 3, 32, cursor); });
    reject<std::length_error>("Scene copy exceeds its allocation", [&] { st::Copies(edit.vertices, 4, 27, cursor); });
    require(!cursor, "A rejected late range advanced staging");
    cursor = SIZE_MAX - 3;
    reject<std::length_error>("Scene copy exceeds its allocation", [&] { st::Copies(edit.vertices, 4, 28, cursor); });
    reject<std::length_error>("Invalid scene upload reservation", [&] { st::Uploads(edit, 0, 0, SIZE_MAX - 3); });
    cursor = 16;
    const st::Copies retry(edit.vertices, 4, 28, cursor);
    require(cursor == 36 && retry.count() == 2 && retry.bytes() == 20, "Valid retry with a nonzero staging base");

    // Exhaustively compare pairs of half-open intervals to a per-row mask.
    for (unsigned a = 0; a <= 10; ++a)
        for (unsigned b = a; b <= 10; ++b)
            for (unsigned c = 0; c <= 10; ++c)
                for (unsigned d = c; d <= 10; ++d) {
                    const std::array changes{Range{a, b - a}, Range{c, d - c}};
                    const st::Edit plan(scene, {.vertices = changes}, before);
                    unsigned end = 0, total = 0;
                    std::array<bool, 10> written{};
                    for (auto r : plan.vertices) {
                        require(r.count && r.first + r.count <= 10 && (!total || end < r.first),
                                "Unordered, adjacent or overlapping patches");
                        end = r.first + r.count;
                        total += r.count;
                        for (auto i = r.first; i < end; ++i)
                            written[i] = true;
                    }
                    const st::Uploads upload(plan);
                    require(total == plan.vertexRows && upload.bytes == total * v && upload.lamps.empty() &&
                                upload.indices.empty() && upload.baked.empty(),
                            "Repeated rows charged twice");
                    for (unsigned i = 0; i < 10; ++i)
                        require(written[i] == ((i >= a && i < b) || (i >= c && i < d)), "Wrong row mask");
                }

    const auto exact = st::growth(40, 64, 64);
    const auto moved = st::growth(40, 68, 64);
    require(!exact.replace && !exact.preserve && moved.replace && moved.preserve == 40,
            "Growth must copy published bytes, never unused space");
    require(st::growth(0, 4, 0).replace && !st::growth(0, 0, 0).replace, "Empty allocation");
    reject("Invalid resident scene buffer extent", [] { (void)st::growth(5, 9, 4); });
    reject("Invalid resident scene buffer extent", [] { (void)st::growth(5, 4, 9); });

    const Range wrap{UINT32_MAX, 2};
    reject("Edited vertices or indices are outside the scene", [&] {
        st::Edit(scene, {.vertices = {&wrap, 1}}, before);
    });
    const Range partial{6, 2};
    reject("Edited vertices or indices are outside the scene", [&] {
        st::Edit(scene, {.indices = {&partial, 1}}, before);
    });
    reject("A scene can only grow under its device", [&] { st::Edit(scene, {}, {11, 6, 0, 0, 0}); });
    reject("SceneEdit::levelsOnly takes images alone", [&] { st::Edit(scene, {.levelsOnly = true}, before); });
    scene.indices[6] = 10;
    reject("Scene index references a missing vertex", [&] { st::Edit(scene, {}, before); });
    scene.indices[6] = 9;
    scene.indices[3] = 10;
    reject("Scene index references a missing vertex", [&] { st::Edit(scene, {.indices = indices}, before); });
    require(st::Edit(scene, {}, before).indices.empty(), "Unpublished CPU changes are not scanned");
}

void growth() {
    // A replacement may have less room than the requested capacity, but it
    // must fit the published prefix and the final edited row.
    constexpr st::Allocation live{1, 16}, next{2, 20};
    const auto plan = st::growth(12, 20, live.bytes);
    const auto bad = "Invalid scene replacement buffer";
    const auto shortBuffer = "Scene growth exceeds its physical buffers";
    reject(bad, [&] { (void)plan.prefix(live); });
    reject(bad, [&] { (void)plan.prefix(live, {1, 20}); });
    reject(bad, [&] { (void)st::growth(12, 16, 16).prefix(live, next); });
    reject<std::length_error>(shortBuffer, [&] { (void)plan.prefix({1, 11}, next); });
    reject<std::length_error>(shortBuffer, [&] { (void)plan.prefix({0, 16}, next); });
    reject<std::length_error>(shortBuffer, [&] { (void)plan.prefix(live, {2, 19}); });
    reject<std::length_error>(shortBuffer, [&] { (void)st::growth(12, 16, 16).prefix({1, 15}); });
    require(!st::growth(0, 20, 0).prefix({}, next) && !st::growth(12, 16, 16).prefix(live),
            "First allocation and in-place patches have no prefix copy");

    constexpr auto shortStage = "Scene patch exceeds its staging buffer";
    reject<std::length_error>(shortStage, [] { st::checkStaging(8, 8, 15); });
    reject<std::length_error>(shortStage, [] { st::checkStaging(1, 8, 16); });
    reject<std::length_error>(shortStage, [] { st::checkStaging(UINT64_MAX - 3, 8, UINT64_MAX); });
    st::checkStaging(0, 0, 0);

    // Model a successful retry. The old allocation remains readable by
    // earlier frames, and a patch overwrites the middle of the copied prefix.
    const std::array<unsigned, 4> prior{0, 1, 2, 99};
    std::array<unsigned, 5> target{7, 7, 7, 7, 7};
    const std::array<unsigned, 4> staged{0, 0, 9, 8};
    const std::array rows{Range{1, 1}, Range{4, 1}};
    std::uint64_t cursor = 8;
    const st::Copies patches(rows, 4, sizeof(target), cursor);
    st::checkStaging(8, patches.bytes(), sizeof(staged));
    std::memcpy(target.data(), prior.data(), std::size_t(plan.prefix(live, next)));
    patches.each([&](auto, gpu::rhi::CopyRegion op) {
        target.at(op.destination / 4) = staged.at(op.source / 4);
    });
    require(target == std::array<unsigned, 5>{0, 9, 2, 7, 8} && prior[1] == 1,
            "Retry copied spare bytes, reordered a patch or overwrote a reader");
}

void images() {
    render::Scene scene;
    scene.textures.resize(5);
    scene.materials.resize(2);
    constexpr st::Resident before{0, 0, 0, 2, 4};
    const std::array ids{1u, 4u};
    const st::Edit edit(scene, {.textures = ids, .levelsOnly = true}, before);
    const std::vector<render::MaterialMaps> rows{{0, 2, 3}, {1, 2, 3}};
    require(!edit.dirty(0, rows, rows[0]) && edit.dirty(1, rows, rows[1]) &&
                edit.dirty(0, rows, rows[1]) && edit.dirty(2, rows, rows[0]),
            "Only changed, rebound and appended rows need fresh tables");
    std::vector<render::LobeMaps> lobes(1);
    require(!edit.dirty(0, lobes, lobes[0]), "Untouched material lobes");
    lobes[0].back() = 4;
    require(edit.dirty(0, lobes, lobes[0]), "Replaced image in the last lobe slot");
    reject("Invalid material texture", [&] { (void)edit.dirty(0, rows, render::MaterialMaps{1, 2, 5}); });
    reject("List every appended texture", [&] { st::Edit(scene, {}, before); });
    for (const auto invalid : {std::array{4u, 4u}, std::array{4u, 5u}}) {
        reject("List each edited texture once", [&] { st::Edit(scene, {.textures = invalid}, before); });
    }
    const st::Edit retry(scene, {.textures = ids}, before);
    require(retry.replaced(1) && retry.replaced(4) && !retry.replaced(0), "Retry after rejected replacement");
}

void poseFrames() {
    namespace df = gpu::passes::deform;
    struct Tail {
        unsigned commits = 0;
        std::uint64_t scene = 1, resident = 0;
        struct Revision {
            std::uint64_t value;
        };
        [[nodiscard]] Revision recorded() const noexcept { return {scene}; }
        void committed(Revision copy) {
            ++commits;
            resident = copy.value;
        }
    } tail;
    struct Palette {
        unsigned commits = 0;
        void committed() { ++commits; }
    } palette;
    constexpr bool target = true, window = false, cut = true, turn = false;
    df::Frame frame;
    const auto begin = [&](std::uint64_t turnId, bool offscreen, bool reset) {
        return frame.begin(turnId, offscreen, reset, tail);
    };
    const auto accept = [&](df::View view, bool offscreen, unsigned count = 4) {
        df::submitted(frame, offscreen, tail, view.owns(count) ? &palette : nullptr);
        return view;
    };
    require(!accept(begin(1, target, turn), target).share && accept(begin(1, target, turn), target).share &&
                accept(begin(1, window, turn), window).share && tail.commits == 3 && palette.commits == 1,
            "The first view poses and only the owner publishes it");
    require(!accept(begin(2, target, cut), target).reset && !accept(begin(2, window, cut), window).share,
            "A cut beside the window keeps its motion, and a window cut poses again");
    accept(begin(3, window, turn), window, 0);
    require(tail.commits == 6 && palette.commits == 3, "Rows without actors have no palette to publish");
    // A refused target leaves an earlier pose of the frame. A refused window ends the frame.
    accept(begin(4, target, turn), target);
    require(begin(4, target, turn).share, "A refused target hides the pose of its sibling");
    require(accept(begin(4, target, turn), target).share, "Retry with the pose that the queue holds");
    require(begin(4, window, turn).share && !begin(4, target, turn).share,
            "The view after a lost window must pose again");
    // The window waited for another target, so nothing told the adapter that this frame is over.
    accept(begin(5, target, turn), target);
    require(!begin(6, target, turn).share, "A held window left a stale pose for the next frame");
    accept(begin(7, target, turn), target);
    frame.presented();
    require(begin(7, target, cut).reset, "Targets without a window view restart on their own cut");
    const auto late = begin(8, window, turn);
    ++tail.scene; // A pass of the host publishes vertices after this view copied its rows.
    accept(late, window);
    require(tail.resident + 1 == tail.scene, "Rows published during a view were marked as uploaded");
    accept(begin(9, window, turn), window);
    require(tail.resident == tail.scene, "The next view must upload those rows");
}

void poses() {
    namespace df = gpu::passes::deform;
    require(df::View(true, false, false, false).share && !df::View(true, false, true, false).share &&
                df::View(true, true, true, true).share && !df::View(false, true, false, false).share &&
                !df::View(false, true, true, true).reset && df::View(false, true, true, false).reset,
            "Pose sharing must follow the first view and the window cut");
    auto bend = render::BendProfile::pose({}, {}, 129);
    bend.inputBase = 1;
    bend.outputBase = 2;
    constexpr auto v = sizeof(render::Vertex);
    const df::Bend work(bend, 130, 131, 3 * v, 132 * v);
    require(work.groups == 2 && work.copy.source == 2 * v && work.copy.destination == 3 * v &&
                work.copy.bytes == 129 * v, "Bend source, result and scene offsets");
    reject("Invalid bend range", [&] { df::Bend(bend, 130, 130, 3 * v, 132 * v); });
    reject("Invalid bend target", [&] { df::Bend(bend, 130, 131, 3 * v, 132 * v - 1); });
    require(!df::View(true, true, false, false).owns(8) && !df::View(false, false, false, false).owns(0) && df::View(false, false, false, false).owns(8),
            "No commit for a borrowed or absent pose");
}

void frames() {
    render::Scene scene;
    gpu::detail::SkinUpload empty(scene);
    const st::Frame blank(empty, {}, 0, 0, 0);
    require(blank.instances.empty() && blank.skin.empty(), "Empty scene requires no upload");

    scene.vertices.resize(40);
    scene.draws.resize(3);
    scene.deform = {1, 4, 0};
    gpu::detail::SkinUpload skin(scene), other(scene);
    const std::array<render::Instance, 3> instances{};
    constexpr auto stride = sizeof(render::Vertex);
    const auto publish = [&](unsigned first) {
        ++scene.deform.revision;
        require(scene.deform.record(first, 2), "Publish deformation");
    };
    publish(12);
    reject("Unexpected scene instance count", [&] { st::Frame(skin, instances, 2, 40 * stride, sizeof(instances)); });
    reject<std::length_error>("Scene instances exceed the upload buffer", [&] {
        st::Frame(skin, instances, 3, 40 * stride, sizeof(instances) - 1);
    });
    reject<std::length_error>("Skin upload exceeds the vertex buffer", [&] {
        st::Frame(skin, instances, 3, 14 * stride - 1, sizeof(instances));
    });
    const st::Frame skipped(skin, instances, 3, 0, sizeof(instances), true);
    require(skipped.skin.empty() && skipped.instances.data() == instances.data(), "Device deformation path");

    // A discarded recording cannot consume the revision. Another reader may
    // have fallen behind independently of the first one's accepted submission.
    const auto prepare = [&](const auto& source) {
        return st::Frame(source, instances, 3, 40 * stride, sizeof(instances));
    };
    require(prepare(skin).skin.bytes == 2 * stride, "Discard first recording");
    const auto recorded = other.recorded();
    publish(4);
    const auto retry = prepare(skin);
    require(retry.skin.size() == 2 && retry.skin.bytes == 4 * stride && retry.skin.items[0].offset == 4 * stride &&
                retry.skin.items[1].offset == 12 * stride && retry.skin.items[1].bytes.data() ==
                    reinterpret_cast<const std::byte*>(scene.vertices.data() + 12),
            "Retry keeps prior unsent bytes");
    skin.committed();
    require(prepare(skin).skin.empty() && prepare(other).skin.bytes == 4 * stride,
            "Only the accepted owner advances");
    other.committed(recorded);
    const auto remaining = prepare(other);
    require(remaining.skin.size() == 1 && remaining.skin.bytes == 2 * stride &&
                remaining.skin.items[0].offset == 4 * stride, "Present consumes only the recorded revision");
    ++scene.deform.revision;
    require(prepare(skin).skin.bytes == 36 * stride, "Missing history uploads the whole tail");
    scene.vertices.push_back({});
    reject("Rebuild the device when the vertex range changes", [&] { (void)prepare(skin); });
}
} // namespace

int main() try {
    ranges();
    growth();
    images();
    poseFrames();
    poses();
    frames();
    std::cout << "Geometry streaming, 4356 interval pairs, texture replacement, bends and skin/instance uploads passed\n";
    return 0;
} catch (const std::exception& issue) {
    std::cerr << issue.what() << '\n';
    return 1;
}
