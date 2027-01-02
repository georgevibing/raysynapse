// Portable CPU checks for render::Skinning and the animation adapter. The
// reference evaluates the GPU data layout on the CPU; it is not a GPU result.
#include "skinning.hpp"
#include "../device/pose-need.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <limits>
#include <stdexcept>
#include <type_traits>
#include <vector>

namespace {
using namespace raysynapse;
using render::Vertex;

static_assert(!std::is_constructible_v<render::Skinning, render::Scene&&>);
static_assert(!std::is_constructible_v<render::Skinning, render::Scene&&,
                                       std::span<const render::SkinActor>, render::Skinning::Rest>);
static_assert(!std::is_constructible_v<render::Skinning, render::Scene&&,
                                       std::span<const render::SkinActor>, render::Skinning::Rest, render::Skinning::Output>);
static_assert(!std::is_constructible_v<render::Skinning, render::Scene&&, std::span<const render::SkinActor>,
                                       render::Skinning::Rest, render::Skinning::Output, render::Skinning::Weights>);

void require(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}
void rejects(const std::function<void()>& call, const char* message) {
    try {
        call();
    } catch (const std::invalid_argument&) {
        return;
    }
    throw std::runtime_error(message);
}
bool close(glm::vec3 a, glm::vec3 b, float tolerance = 1e-4f) {
    return glm::length(a - b) <= tolerance * (1 + glm::length(b));
}
glm::mat4 translation(glm::vec3 t) {
    glm::mat4 m(1);
    m[3] = glm::vec4(t, 1);
    return m;
}
Vertex vertex(glm::vec3 p, float tag) {
    const auto n = glm::normalize(glm::vec3(tag - .5f, 1, .3f));
    const auto t = glm::normalize(glm::cross(n, glm::vec3(0, 0, 1)));
    return {
        p, n, {tag, 1 - tag}, glm::vec4(t, tag > .5f ? -1.f : 1.f), {tag, .25f, 1 - tag, .5f + tag * .25f}};
}
animation::Track turn(uint32_t bone, glm::vec3 axis, float radians) {
    const auto q = glm::angleAxis(radians, glm::normalize(axis));
    return {animation::Channel::rotation,
            bone,
            animation::Interpolation::linear,
            {0, 1},
            {{0, 0, 0, 1}, {q.x, q.y, q.z, q.w}}};
}

// Nonuniform scale on the root, a reflected leaf and up to eight sparse slots.
animation::Rig limb() {
    animation::Rig rig;
    rig.bones = {{"root", -1, {{0, 0, 0}, {1, 0, 0, 0}, {1.5f, .5f, 1}}},
                 {"mid", 0, {{0, 1, 0}, {1, 0, 0, 0}, {1, 1, 1}}},
                 {"leaf", 1, {{0, 1, 0}, {1, 0, 0, 0}, {-1, 1.2f, 1}}}};
    rig.bindings = {{0, glm::mat4(1)}, {1, translation({0, -1, 0})}, {2, translation({0, -2, 0})}};
    for (int i = 0; i < 12; ++i) {
        const float y = float(i) * .25f;
        rig.vertices.push_back(vertex({float(i % 3) * .2f - .2f, y, float(i % 2) * .1f}, float(i) / 11));
        animation::Influence f{};
        if (i < 3) {
            f.weights[0] = 1;
        } else if (i < 6) {
            f.bindings = {0, 0, 0, 1, 0, 0, 0, 2};
            f.weights = {.25f, 0, 0, .5f, 0, 0, 0, .25f};
        } else if (i < 9) {
            f.bindings = {1, 2};
            f.weights = {.6f, .4f};
        } else {
            f.bindings = {0, 0, 0, 0, 0, 0, 0, 2};
            f.weights[7] = 1;
        }
        rig.influences.push_back(f);
    }
    rig.clips.push_back({"bend", 1, {turn(1, {0, 0, 1}, 1.f), turn(2, {1, 0, 0}, -.7f)}});
    return rig;
}
// A different topology with one morph that has deltas and one that has none.
animation::Rig flag() {
    animation::Rig rig;
    rig.bones = {{"pole", -1, {{2, 0, 0}, {1, 0, 0, 0}, {1, 1, 1}}},
                 {"cloth", 0, {{.5f, 1, 0}, {1, 0, 0, 0}, {1, 1, 1}}}};
    rig.bindings = {{1, translation({-2.5f, -1, 0})}, {0, translation({-2, 0, 0})}};
    for (int i = 0; i < 5; ++i) {
        rig.vertices.push_back(vertex({2.f + float(i) * .2f, 1, 0}, float(i) / 4));
        animation::Influence f{};
        f.bindings = {0, 1};
        f.weights = {float(i) * .25f, 1 - float(i) * .25f};
        if (i == 0)
            f = {{1}, {1}};
        rig.influences.push_back(f);
    }
    rig.morphs = {{"wave", 0, {{1, {0, .1f, 0}, {}, {}}}}, {"empty", 0, {}}};
    rig.clips.push_back({"flap", 1, {turn(1, {0, 1, 0}, .9f)}});
    return rig;
}

struct Fixture {
    animation::Rig a = limb(), b = flag();
    std::vector<render::SkinWeights> wa = animation::skinWeights(a), wb = animation::skinWeights(b);
    render::Scene scene;
    Fixture() {
        scene.vertices.push_back(vertex({0, 0, 0}, 0)); // static prefix
        scene.vertices.insert(scene.vertices.end(), a.vertices.begin(), a.vertices.end());
        scene.vertices.insert(scene.vertices.end(), b.vertices.begin(), b.vertices.end());
        scene.draws.resize(3);
        scene.deform = {1, 1, 0};
    }
    [[nodiscard]] std::vector<render::SkinActor> actors() const {
        return {animation::skinActor(a, wa, 1), animation::skinActor(b, wb, uint32_t(1 + a.vertices.size()))};
    }
};

void validation() {
    Fixture f;
    const auto good = f.actors();
    rejects([&] { render::Skinning s(f.scene, {}); }, "Empty actor list");
    {
        auto scene = f.scene;
        scene.deform = {};
        rejects([&] { render::Skinning s(scene, good); }, "Missing deformation tail");
    }
    auto broken = [&](auto&& edit, const char* message) {
        auto list = good;
        edit(list);
        rejects([&] { render::Skinning s(f.scene, list); }, message);
    };
    broken([](auto& l) { l[0].firstVertex = 0; }, "Actor before the tail");
    broken([](auto& l) { l[1].firstVertex += 1; }, "Gap between actors");
    broken([](auto& l) { l.pop_back(); }, "Tail not covered");
    broken([](auto& l) { std::swap(l[0], l[1]); }, "Unordered actors");
    broken([](auto& l) { l[0].weights = l[0].weights.first(3); }, "Weight count mismatch");
    broken([](auto& l) { l[0].joints = 0; }, "Zero joints");
    broken([](auto& l) { l[0].joints = 2; }, "Joint out of range");
    broken([](auto& l) { l[1].rest = {}; }, "Empty actor");
    auto weights = [&](auto&& edit, const char* message) {
        auto copy = f.wa;
        edit(copy);
        auto list = good;
        list[0].weights = copy;
        rejects([&] { render::Skinning s(f.scene, list); }, message);
    };
    weights([](auto& w) { w[4].weights[3] = -.5f; }, "Negative weight");
    weights([](auto& w) { w[4].weights[3] = std::numeric_limits<float>::quiet_NaN(); }, "NaN weight");
    weights([](auto& w) { w[0].weights[0] = .9f; }, "Unnormalized weights");
    weights([](auto& w) { w[0].weights[0] = std::numeric_limits<float>::infinity(); }, "Infinite weight");
    {
        auto rest = f.a.vertices;
        rest[2].normal.y = std::numeric_limits<float>::infinity();
        auto list = good;
        list[0].rest = rest;
        rejects([&] { render::Skinning s(f.scene, list); }, "Non-finite rest vertex");
    }
    render::Skinning skinning(f.scene, good);
    require(skinning.actors() == 2 && skinning.vertices() == 17 && skinning.joints() == 5 &&
                skinning.joints(1) == 2 && skinning.vertices(0) == 12 && skinning.firstVertex() == 1,
            "Setup sizes");
    skinning.associate(f.scene);
    {
        auto copy = f.scene;
        rejects([&] { skinning.associate(copy); }, "Foreign scene");
        f.scene.vertices.push_back({});
        rejects([&] { skinning.associate(f.scene); }, "Changed tail size");
        f.scene.vertices.pop_back();
        f.scene.deform.firstDraw = 0;
        rejects([&] { skinning.associate(f.scene); }, "Changed first deformed draw");
        f.scene.deform.firstDraw = 1;
        f.scene.draws.emplace_back();
        rejects([&] { skinning.associate(f.scene); }, "Changed draw count");
        f.scene.draws.pop_back();
        skinning.associate(f.scene);
    }
    // Zero-weight slots point at the actor's first joint, active slots are global.
    const auto& single = skinning.influences()[12]; // flag vertex 0 is {{1}, {1}}
    require(single.joints[0] == 4 && single.joints[1] == 3 && single.weights[1] == 0, "Single global joint");
    const auto& inf = skinning.influences()[13];
    require(inf.joints[0] == 3 && inf.joints[1] == 4 && inf.weights[2] == 0, "Global joint indices");

    const auto revision = skinning.revision();
    std::vector<glm::mat4> wrong(2, glm::mat4(1));
    require(!skinning.setPalette(0, wrong), "Palette size mismatch");
    std::vector<glm::mat4> bad(3, glm::mat4(1));
    bad[1][3].x = std::numeric_limits<float>::quiet_NaN();
    require(!skinning.setPalette(0, bad), "Non-finite palette");
    require(!skinning.setPalette(2, wrong), "Actor out of range");
    require(skinning.revision() == revision && skinning.palette(0)[1] == glm::mat4(1),
            "Rejected palettes keep the resident pose");
    bad[1] = translation({1, 2, 3});
    require(skinning.setPalette(0, bad) && skinning.revision() == revision + 1, "Accept a finite palette");
    require(skinning.setPalette(0, bad) && skinning.revision() == revision + 1,
            "Identical pose keeps revision");
    bad[2][3].x = -0.f;
    require(skinning.setPalette(0, bad) && skinning.revision() == revision + 2, "Signed zero is a new pose");
    bad[2][3].x = 0.f;
    require(skinning.setPalette(0, bad) && skinning.revision() == revision + 3, "Restore positive zero");

    // Explicit row layout, independent of GLM storage.
    glm::mat4 m(1);
    for (int c = 0; c < 4; ++c)
        for (int r = 0; r < 4; ++r)
            m[c][r] = float(c * 4 + r + 1);
    require(skinning.setPalette(1, std::vector{m, glm::mat4(1)}), "Second actor palette");
    std::vector<float> rows(skinning.joints() * render::Skinning::JOINT_FLOATS);
    skinning.pack(rows);
    const float* j = rows.data() + 3 * 12;
    const float expected[12] = {1, 2, 3, 13, 5, 6, 7, 14, 9, 10, 11, 15};
    for (int i = 0; i < 12; ++i)
        require(j[i] == expected[i], "Palette rows are column xyz plus translation component");
    rejects([&] { skinning.pack(std::span(rows).first(12)); }, "Short palette rows");

    require(skinning.profile(false).count == 17 && skinning.profile(true).motion == 1 &&
                skinning.profile(false).joints == 5,
            "Frame profile");
    rejects([&] { (void)skinning.profile(true, 1); }, "Partial packed motion");
}

void fixedStorage() {
    using render::detail::skinCapacity;
    constexpr auto max = render::Skinning::MAX_VERTICES;
    static_assert(skinCapacity(0, 0, false, 1024, max) == 0);
    static_assert(skinCapacity(3, 0, false, 1024, max) == 3);
    static_assert(skinCapacity(131073, 0, false, 1024, max) == 131073);
    static_assert(skinCapacity(131073, 0, true, 1024, max) == 262144);
    static_assert(skinCapacity(3, 0, true, 1024, max) == 1024);
    static_assert(skinCapacity(100, 2048, true, 1024, max) == 2048);
    static_assert(skinCapacity(1600, 1024, true, 1024, 1700) == 1700);
    static_assert(skinCapacity(1800, 1024, true, 1024, 1700) == 1800);
    static_assert(skinCapacity(96 * 513, 0, false, 0, 65536) == 96 * 513);
    static_assert(skinCapacity(96 * 513, 0, true, 0, 60000) == 60000);
}

void destinations() {
    using Skinning = render::Skinning;
    using Output = Skinning::Output;
    using Range = render::SceneEdit::Range;
    using gpu::detail::checkSkinWrites;
    using gpu::detail::fitsSkinOutput;
    Fixture f;
    const Skinning separate(f.scene, f.actors()), growing(f.scene);
    require(separate.output() == Output::separate && growing.output() == Output::separate &&
                !fitsSkinOutput(nullptr, 16, 4096) && !fitsSkinOutput(&separate, 16, 4096) &&
                !fitsSkinOutput(&growing, 16, 4096), "Direct skinning is opt-in and fixed");
    rejects([&] { Skinning wrong(f.scene, f.actors(), Skinning::Rest::copy, Output(3)); }, "Unknown skin output");
    Skinning fixed(f.scene, f.actors(), Skinning::Rest::copy, Output::scene);
    const auto bytes = fixed.vertices() * sizeof(Vertex);
    require(fitsSkinOutput(&fixed, 16, bytes) && !fitsSkinOutput(&fixed, 256, bytes) &&
                !fitsSkinOutput(&fixed, 16, bytes - 1) && !fitsSkinOutput(&fixed, 0, bytes),
            "One prefix vertex fits a 16-byte alignment, and the bound range must cover the whole tail");
    const std::array<Range, 2> prefix{{{0, 1}, {2, 0}}};
    checkSkinWrites(&fixed, prefix);
    for (const auto range : {Range{0, 2}, Range{1, 1}, Range{UINT32_MAX, 2}}) {
        checkSkinWrites(&separate, {&range, 1});
        checkSkinWrites(&growing, {&range, 1});
        rejects([&] { checkSkinWrites(&fixed, {&range, 1}); }, "A vertex upload would overwrite the last pose");
    }
    fixed.associate(f.scene);
    checkSkinWrites(&fixed, prefix);
    require(fixed.output() == Output::scene && !fixed.borrowsRest(), "Output ownership is independent of CPU rest data");
    Fixture aligned;
    gpu::detail::checkSkinSource(aligned.scene, nullptr, true);
    rejects([&] { gpu::detail::checkSkinSource(aligned.scene, &fixed, false); }, "Foreign tail before upload");
    rejects([&] { gpu::detail::checkSkinSource(f.scene, &fixed, true); }, "Conflicting deformation before upload");
    gpu::detail::checkSkinSource(f.scene, &fixed, false);
    aligned.scene.vertices.insert(aligned.scene.vertices.begin(), 3, vertex({0, 0, 0}, 0));
    aligned.scene.deform.firstVertex += 3;
    auto actors = aligned.actors();
    for (auto& actor : actors)
        actor.firstVertex += 3;
    Skinning posed(aligned.scene, actors, Skinning::Rest::scene, Output::scene);
    require(fitsSkinOutput(&posed, 256, bytes), "Four prefix vertices align the storage range without binding the prefix");
}

void checkPairs(const std::byte* bytes, std::span<const render::SkinInfluence> source) {
    for (const auto& row : source) {
        render::detail::SkinPairs packed;
        std::memcpy(&packed, bytes, sizeof(packed));
        for (unsigned j = 0; j < 4; ++j)
            require((packed.joints[j] & 0xffffu) == row.joints[2 * j] &&
                        (packed.joints[j] >> 16) == row.joints[2 * j + 1],
                    "Each pair decodes in slot order including inactive palette offsets");
        require(!std::memcmp(packed.weights, row.weights, sizeof(row.weights)),
                "Eight normalized floats keep every bit and their original slots");
        bytes += sizeof(packed);
    }
}

void compactWeights(render::Skinning::Output destination) {
    using Skin = render::Skinning;
    using Weights = Skin::Weights;
    using render::detail::writeSkinWeights;
    using render::detail::SkinFour;
    Fixture f;
    // Four active slots, including a duplicate joint and an inactive sentinel.
    // The setup normalizes the small excess before either upload.
    f.wb.back() = {{UINT32_MAX, 1, 0, 0, 1, 0, 0, 1}, {0, .13f, 0, .17f, .29f, 0, 0, .4101f}};
    const auto actors = f.actors();
    rejects([&] { Skin bad(f.scene, actors, Skin::Rest::scene, destination, Weights(9)); }, "Unknown weight format");
    const Skin legacy(f.scene, actors), growing(f.scene);
    Skin small(f.scene, actors, Skin::Rest::scene, destination, Weights::compact);
    require(!legacy.compactWeights() && !growing.compactWeights() && growing.weightStride() == 64 &&
                legacy.vertices() * legacy.weightStride() == 1088 &&
                small.compactWeights() && small.vertices() * small.weightStride() == 544,
            "17 fixed vertices need 544 instead of 1088 GPU weight bytes");
    const auto original = small.influences();
    require(original.size_bytes() == 1088 &&
                !std::memcmp(original.data(), legacy.influences().data(), original.size_bytes()),
            "Compaction leaves the public CPU slots intact");
    std::array<SkinFour, 17> packed{};
    const auto bytes = std::as_writable_bytes(std::span(packed));
    writeSkinWeights(bytes.data(), small, 0, 13);
    writeSkinWeights(bytes.data() + 13 * sizeof(SkinFour), small, 13, 4);
    for (size_t i = 0; i < original.size(); ++i) {
        const auto& src = original[i];
        unsigned slot = 0;
        for (unsigned j = 0; j < 8; ++j)
            if (src.weights[j]) {
                require(slot < 4 && packed[i].joints[slot] == src.joints[j] &&
                            !std::memcmp(&packed[i].weights[slot], &src.weights[j], sizeof(float)),
                        "Sparse slots preserve order, global joint numbers and every weight bit");
                ++slot;
            }
        for (; slot < 4; ++slot)
            require(!packed[i].joints[slot] && !packed[i].weights[slot], "Unused compact slots are zero");
    }
    require(small.show(1, false) && small.show(1) && small.reshape(1, actors[1].rest), "Restart and reshape");
    std::array<SkinFour, 17> again{};
    writeSkinWeights(std::as_writable_bytes(std::span(again)).data(), small, 0, 17);
    require(small.compactWeights() && original.data() == small.influences().data() &&
                !std::memcmp(packed.data(), again.data(), sizeof(packed)),
            "Recreating the upload after a shape change gives identical weights");
    for (const bool eight : {false, true}) {
        auto list = actors;
        if (eight)
            list.front().joints = uint32_t(Skin::MAX_JOINTS) - list.back().joints;
        f.wb.back() = {{1, 1, 0, 1, 1, 0, 0, 1}, {.1f, .2f, .15f, .15f, .4001f}};
        if (eight)
            f.wb.back().weights = {.1f, .2f, .15f, .15f, .075f, .125f, .03f, .1701f};
        const Skin full(f.scene, list, Skin::Rest::scene, destination);
        const Skin paired(f.scene, list, Skin::Rest::copy, destination, Weights::compact);
        require(!paired.compactWeights() && paired.weightStride() == 48 && full.weightStride() == 64 &&
                    paired.vertices() * paired.weightStride() == 816, "Five or eight weights fit 48 bytes per vertex");
        std::array<std::byte, 17 * sizeof(render::SkinInfluence)> uploaded{};
        writeSkinWeights(uploaded.data(), full, 0, 17);
        require(!std::memcmp(uploaded.data(), full.influences().data(), uploaded.size()), "The default uploads 64-byte rows");
        uploaded.fill(std::byte{0xab});
        writeSkinWeights(uploaded.data(), paired, 0, 13);
        writeSkinWeights(uploaded.data() + 13 * 48, paired, 13, 4);
        checkPairs(uploaded.data(), full.influences());
        require(uploaded[816] == std::byte{0xab}, "Pair packing stops at the last weight");
        if (eight) {
            render::detail::SkinPairs last;
            std::memcpy(&last, uploaded.data() + 16 * 48, sizeof(last));
            require(last.joints[0] == UINT32_MAX && last.joints[3] == 0xfffffffeu,
                    "Global joint 65535 fits either half of a pair");
        }
    }
}

void sharedWeights(unsigned stride) {
    using Skin = render::Skinning;
    const bool fifth = stride != 32;
    const auto format = stride == 64 ? Skin::Weights::shared : Skin::Weights::compact;
    constexpr uint32_t copies = 32, count = 1024, joints = 5;
    render::Scene scene;
    scene.vertices.assign(1 + copies * count, vertex({0, 0, 0}, 0));
    scene.draws.resize(1 + copies);
    scene.deform = {1, 1, 0};
    std::vector<render::SkinWeights> source(count);
    for (auto& row : source)
        row.weights[7] = 1, row.joints[7] = 4;
    source[0] = {{1, UINT32_MAX, 4, 0, UINT32_MAX, 3, UINT32_MAX, 2},
                 {.125f, 0, .25f, fifth ? .125f : 0.f, 0, .25f, 0, fifth ? .25f : .375f}};
    std::vector<render::SkinActor> actors;
    for (uint32_t i = 0; i < copies; ++i) {
        const auto first = 1 + i * count;
        actors.push_back({std::span(scene.vertices).subspan(first, count), source, joints, first});
    }
    const Skin legacy(scene, actors, Skin::Rest::scene);
    Skin shared(scene, actors, Skin::Rest::scene, Skin::Output::scene, format);
    require(!legacy.sharedWeights() && legacy.weightRows() == copies * count &&
                shared.sharedWeights() && shared.weightRows() == count && shared.compactWeights() == !fifth &&
                shared.weightStride() == stride,
            "One CPU weight span serves all 32 actors even when the GPU needs eight slots");
    const auto flat = legacy.influences();
    for (uint32_t i = 0; i < copies; ++i) {
        std::array<glm::mat4, joints> palette;
        palette.fill(translation({float(i), 0, 0}));
        const auto row = shared.influence(i * count);
        require(shared.setPalette(i, palette) && shared.firstJoint(i) == i * joints &&
                    !std::memcmp(&row, &flat[i * count], sizeof(row)), "Each actor uses its own palette base");
    }
    // Start inside a repeat and end in the last one, before requesting a flat inspection copy.
    constexpr auto first = (copies - 1) * count - 1;
    std::array<std::byte, 3 * sizeof(render::SkinInfluence)> batch{};
    render::detail::writeSkinWeights(batch.data(), shared, first, 3);
    if (stride == 64) {
        require(!std::memcmp(batch.data(), flat.data() + first, batch.size()),
                "Full-width expansion preserves all eight slots across repeated actors");
    } else if (fifth) {
        checkPairs(batch.data(), flat.subspan(first, 3));
    } else {
        constexpr auto base = (copies - 1) * joints;
        const render::detail::SkinFour expected[]{{{base - joints + 4}, {1}},
                                                   {{base + 1, base + 4, base + 3, base + 2}, {.125f, .25f, .25f, .375f}},
                                                   {{base + 4}, {1}}};
        require(!std::memcmp(batch.data(), expected, sizeof(expected)), "Compact upload crosses the palette boundary");
    }
    std::vector<Vertex> shape(count, scene.vertices[1]);
    shape[0].position.y = 2;
    require(shared.reshape(copies - 1, shape), "Reshape only the last copy");
    std::vector<float> rows(shared.joints() * Skin::JOINT_FLOATS);
    std::vector<Vertex> posed(shared.vertices());
    shared.pack(rows);
    shared.reference(rows, {}, false, posed);
    require(close(posed[first].position, {30, 0, 0}) && close(posed[first + 1].position, {31, 2, 0}) &&
                close(posed.front().position, {0, 0, 0}), "Shared weights keep shapes and transforms independent");
    const auto decoded = shared.influences();
    require(decoded.size() == flat.size() && !std::memcmp(decoded.data(), flat.data(), flat.size_bytes()) &&
                shared.weightRows() == count, "Inspection expands all global slots without changing the owned row count");
    std::printf("CPU weight rows (%zu GPU bytes/vertex) %zu -> %zu bytes\n", shared.weightStride(),
                legacy.weightRows() * sizeof(render::SkinInfluence), shared.weightRows() * sizeof(render::SkinInfluence));
    auto other = source;
    other[0].joints[0] = 3;
    actors[0].weights = other;
    const Skin mixed(scene, actors, Skin::Rest::scene, Skin::Output::scene, format);
    require(mixed.weightRows() == 2 * count && mixed.influence(0).joints[0] == 3 &&
                mixed.influence(first + 1).joints[0] == (copies - 1) * joints + 1,
            "A distinct first span keeps its own weights and later repeats rebase from a nonzero palette");
    actors.back().joints = joints - 1;
    rejects([&] { Skin invalid(scene, actors, Skin::Rest::scene, Skin::Output::scene, format); },
            "Reusing weights must validate every actor's joint count");
}

// A, B, A, C, B. The last unique block starts after a repeat. The last
// repeat borrows an actor whose palette already starts above zero.
void storedWeights(unsigned stride) {
    using Skin = render::Skinning;
    const bool fifth = stride != 32;
    const auto format = stride == 64 ? Skin::Weights::shared : Skin::Weights::compact;
    using render::SkinRun;
    using render::detail::visitSkinBlocks;
    using render::detail::writeStoredSkinWeights;
    constexpr uint32_t first[]{0, 3, 7, 10, 11, 15}, stored[]{0, 3, 0, 7, 3}, shift[]{0, 0, 11, 0, 13};
    constexpr uint32_t joints[]{5, 6, 5, 2, 6}, count = 15;
    render::Scene scene;
    scene.vertices.assign(4 + count, vertex({0, 0, 0}, 0));
    scene.draws.resize(6);
    scene.deform = {1, 4};
    std::array<render::SkinWeights, 8> source{};
    for (uint32_t i = 0; i < source.size(); ++i)
        source[i].weights[7] = 1, source[i].joints[7] = i == 7 ? 1 : i % 5;
    source[3] = {{1, 0, 4, 0, 2, 3, 0, 5}, {.125f, 0, .25f, 0, fifth ? .125f : 0.f, .25f, 0, fifth ? .25f : .375f}};
    std::array<render::SkinActor, 5> actors{};
    for (uint32_t i = 0; i < actors.size(); ++i) {
        const auto n = first[i + 1] - first[i];
        actors[i] = {std::span(scene.vertices).subspan(4 + first[i], n), std::span(source).subspan(stored[i], n),
                     joints[i], 4 + first[i]};
    }
    const Skin shared(scene, actors, Skin::Rest::scene, Skin::Output::scene, format);
    const Skin full(scene, actors);
    require(shared.weightRows() == source.size() && shared.weightStride() == stride, "One upload per distinct span");
    std::array<std::byte, 8 * 64 + 1> bytes;
    bytes.fill(std::byte{0xab});
    writeStoredSkinWeights(bytes.data(), shared, 0, 2);
    writeStoredSkinWeights(bytes.data() + 2 * stride, shared, 2, 6);
    require(bytes[8 * stride] == std::byte{0xab}, "Stored uploads stop after the last row");

    // Check each possible clipped run against independent, unshared global indices.
    for (uint32_t start = 0; start <= count; ++start) {
        for (auto end = start; end <= count; ++end) {
            if (stride == 64 && start != end) {
                std::array<std::byte, count * 64 + 1> expanded;
                expanded.fill(std::byte{0xab});
                render::detail::writeSkinWeights(expanded.data(), shared, start, end - start);
                const auto ref = full.influences().subspan(start, end - start);
                require(!std::memcmp(expanded.data(), ref.data(), ref.size_bytes()) &&
                            expanded[ref.size_bytes()] == std::byte{0xab},
                        "A clipped WebGPU upload matches the unshared 64-byte stream");
            }
            uint32_t at = start;
            visitSkinBlocks(shared, {start, end - start}, [&](SkinRun piece, uint32_t row, uint32_t base) {
                require(piece.first == at && at < end, "Nonempty pieces in tail order");
                uint32_t actor = 0;
                while (first[actor + 1] <= at)
                    ++actor;
                require(piece.count == std::min(first[actor + 1], end) - at &&
                            row == stored[actor] + at - first[actor] && base == shift[actor],
                        "Clip storage and preserve the original actor's palette offset");
                for (uint32_t k = 0; k < piece.count; ++k) {
                    const auto* data = bytes.data() + (row + k) * stride;
                    const auto ref = full.influence(at + k);
                    if (stride == 64) {
                        render::SkinInfluence packed;
                        std::memcpy(&packed, data, sizeof(packed));
                        for (auto& joint : packed.joints)
                            joint += base;
                        require(!std::memcmp(&packed, &ref, sizeof(packed)),
                                "Rebasing the stored palette preserves all eight uncompressed slots");
                    } else if (fifth) {
                        render::detail::SkinPairs packed;
                        std::memcpy(&packed, data, sizeof(packed));
                        for (unsigned j = 0; j < 8; ++j) {
                            const auto joint = (packed.joints[j / 2] >> (16 * (j % 2))) & 0xffffu;
                            require(joint + base == ref.joints[j] && packed.weights[j] == ref.weights[j],
                                    "Paired palette lookup matches expanded weights");
                        }
                    } else {
                        render::detail::SkinFour packed;
                        std::memcpy(&packed, data, sizeof(packed));
                        unsigned slot = 0;
                        for (unsigned j = 0; j < 8; ++j)
                            if (ref.weights[j] > 0) {
                                require(slot < 4 && packed.joints[slot] + base == ref.joints[j] &&
                                            packed.weights[slot] == ref.weights[j],
                                        "Four-slot palette lookup matches expanded weights");
                                ++slot;
                            }
                    }
                }
                at += piece.count;
            });
            require(at == end, "Every requested vertex reached exactly once");
        }
    }

    // Distinct backing spans and the default full layout need no split, even across actors.
    auto other = source;
    actors[2].weights = std::span(other).first(3);
    actors[4].weights = std::span(other).subspan(3, 4);
    const Skin unique(scene, actors, Skin::Rest::copy, Skin::Output::separate, format);
    for (const auto* skin : {&unique, &full}) {
        unsigned visits = 0;
        visitSkinBlocks(*skin, {2, 11}, [&](SkinRun piece, uint32_t row, uint32_t base) {
            ++visits;
            require(piece == SkinRun{2, 11} && row == 2 && !base, "Flat upload preserves the entire run");
        });
        require(visits == 1 && !skin->sharedWeights(), "One dispatch for flat weights");
        std::array<std::byte, count * 64> direct{}, expanded{};
        writeStoredSkinWeights(direct.data(), *skin, 2, 11);
        render::detail::writeSkinWeights(expanded.data(), *skin, 2, 11);
        require(direct == expanded, "Stored and expanded bytes agree for flat weights");
    }
    const auto rejectsRange = [](const auto& operation) {
        try {
            operation();
        } catch (const std::out_of_range&) {
            return;
        }
        throw std::runtime_error("Accepted a weight range outside its coordinate space");
    };
    writeStoredSkinWeights(nullptr, shared, 8, 0);
    rejectsRange([&] { writeStoredSkinWeights(bytes.data(), shared, 7, 2); });
    rejectsRange([&] { writeStoredSkinWeights(bytes.data(), shared, 1, std::numeric_limits<size_t>::max()); });
    const auto unexpected = [](SkinRun, uint32_t, uint32_t) { throw std::runtime_error("Partial visit of invalid range"); };
    rejectsRange([&] { visitSkinBlocks(shared, {count - 1, 2}, unexpected); });
    rejectsRange([&] { visitSkinBlocks(shared, {UINT32_MAX, 2}, unexpected); });
}

// Compare every clipped stored range, including the empty ranges at both ends.
void restRanges(const render::Skinning& skin, std::span<const Vertex> expected) {
    using render::detail::writeStoredSkinRest;
    require(skin.restRows() == expected.size(), "Stored rest count");
    std::vector<std::byte> bytes(expected.size_bytes() + 1);
    for (size_t first = 0; first <= expected.size(); ++first) {
        for (size_t n = 0; n <= expected.size() - first; ++n) {
            const auto part = expected.subspan(first, n);
            std::ranges::fill(bytes, std::byte{0xab});
            writeStoredSkinRest(n ? bytes.data() : nullptr, skin, first, n);
            require((!n || !std::memcmp(bytes.data(), part.data(), part.size_bytes())) &&
                        bytes[part.size_bytes()] == std::byte{0xab},
                    "Gather exactly the requested rest rows");
        }
    }
    const auto outside = [&](size_t first, size_t count) {
        try {
            writeStoredSkinRest(bytes.data(), skin, first, count);
        } catch (const std::out_of_range&) {
            return;
        }
        throw std::runtime_error("Accepted rest range outside stored rows");
    };
    outside(expected.size(), 1);
    outside(expected.size() + 1, 0);
    outside(1, std::numeric_limits<size_t>::max());
    outside(std::numeric_limits<size_t>::max(), 2);
}

void fixedScene(unsigned stride) {
    using Skin = render::Skinning;
    const auto format = stride == 64 ? Skin::Weights::shared : Skin::Weights::compact;
    using Order = std::array<unsigned, 5>;
    const auto exercise = [&](Order order, bool mismatch) {
        render::Scene scene;
        scene.vertices.assign(4, vertex({0, 0, 0}, 0));
        scene.draws.resize(6);
        scene.deform = {1, 4};
        constexpr unsigned lengths[]{3, 5, 2, 4, 1};
        std::array<std::array<render::SkinWeights, 5>, 5> weights{};
        std::array<render::SkinActor, 5> actors{};
        std::array<bool, 5> seen{};
        std::vector<Vertex> originals;
        for (unsigned i = 0; i < order.size(); ++i) {
            const auto id = order[i];
            auto& actor = actors[i];
            actor.firstVertex = uint32_t(scene.vertices.size());
            actor.joints = 5;
            actor.weights = std::span(weights[id]).first(lengths[id]);
            for (unsigned k = 0; k < lengths[id]; ++k) {
                weights[id][k] = {{0, 1, 2, 3, 4}, {.25f, .25f, .25f, .125f, .125f}};
                if (stride == 32)
                    weights[id][k].weights = {.25f, .25f, .25f, .25f};
                scene.vertices.push_back(vertex({float(id), float(k), 0}, .25f));
                if (!seen[id])
                    originals.push_back(scene.vertices.back());
            }
            seen[id] = true;
        }
        if (mismatch)
            scene.vertices.back().uv.x += .125f; // Equal positions alone do not suffice.
        for (auto& actor : actors)
            actor.rest = std::span(scene.vertices).subspan(actor.firstVertex, actor.weights.size());
        if (order[2] == order[0])
            actors[2].rest = actors[0].rest; // One repeat shares a pointer. Others share only bytes.
        const auto expanded = std::vector<Vertex>(scene.vertices.begin() + 4, scene.vertices.end());
        Skin fixed(scene, actors, Skin::Rest::fixedScene, Skin::Output::scene, format);
        require(fixed.fixedRest() && fixed.borrowsRest() && fixed.weightRows() == originals.size() &&
                    fixed.weightStride() == stride && fixed.rest().size() == expanded.size(),
                "Fixed rest remains borrowed even when sharing is unavailable");
        Skin flexible(scene, actors, Skin::Rest::scene, Skin::Output::separate, format);
        require(!flexible.fixedRest() && flexible.reshape(0, actors[0].rest) && !flexible.borrowsRest(),
                "Ordinary borrowed shapes still detach on reshape");
        restRanges(flexible, expanded);

        const auto layout = fixed.layout();
        const auto refuse = [&](const auto& operation) {
            try {
                operation();
            } catch (const std::logic_error&) {
                require(fixed.layout() == layout && fixed.borrowsRest(), "Rejected reshape kept its binding and layout");
                return;
            }
            throw std::runtime_error("Accepted a change to fixed rest");
        };
        refuse([&] { (void)fixed.reshape(0, actors[0].rest); });
        const render::SkinRun one{0, 1};
        refuse([&] { (void)fixed.reshape(2, actors[2].rest, std::span(&one, 1)); });
        require(!fixed.reshape(actors.size(), {}), "Unknown actor stays a no-op");
        scene.vertices.reserve(scene.vertices.capacity() + 1);
        require(fixed.rest().data() == scene.vertices.data() + 4 &&
                    !std::memcmp(fixed.rest().data(), expanded.data(), fixed.rest().size_bytes()),
                "Expanded WebGPU rest follows the current scene storage");
        restRanges(fixed, mismatch ? expanded : originals);
        ++scene.deform.revision;
        std::array<std::byte, sizeof(Vertex)> data{};
        rejects([&] { render::detail::writeStoredSkinRest(data.data(), fixed, 0, 1); }, "Stale rest after revision");
    };
    exercise({0, 1, 2, 3, 4}, false);
    exercise({0, 0, 0, 0, 0}, false);
    exercise({0, 1, 0, 2, 1}, false);
    exercise({0, 1, 0, 2, 1}, true);
}

void sceneRest(raysynapse::render::Skinning::Output destination) {
    using Skinning = render::Skinning;
    Fixture f;
    auto& scene = f.scene;
    Skinning copy(scene, f.actors());
    Skinning skin(scene, f.actors(), Skinning::Rest::scene, destination);
    require(!copy.borrowsRest() && skin.borrowsRest() && skin.vertices() == copy.vertices(),
            "Borrowing is opt-in");
    require(copy.rest().data() != scene.vertices.data() + 1 && skin.rest().data() == scene.vertices.data() + 1,
            "Only the fixed scene setup shares the tail");
    f.a.vertices.front().position.x += 1;
    rejects([&] { Skinning different(scene, f.actors(), Skinning::Rest::scene); }, "Reject a changed actor");
    require(skin.rest().front().position == copy.rest().front().position, "The actor can change after setup");

    // Rebuilding a device after scene capacity changes uses the same bytes at the new address.
    for (int i = 0; i < 2; ++i) {
        scene.vertices.front().position.x += 3;
        scene.vertices.reserve(scene.vertices.capacity() + 1);
        skin.associate(scene);
        require(skin.rest().data() == scene.vertices.data() + 1 &&
                    !std::memcmp(skin.rest().data(), copy.rest().data(), copy.rest().size_bytes()),
                "A static edit and reallocation keep rest data");
        std::vector<render::SkinRun> runs;
        skin.runs(runs);
        require(runs.size() == 1 && runs[0].count == skin.vertices(), "The whole borrowed tail is posed");
        render::SkinHistory history;
        require(history.plan(skin, skin.profile(true), false).dispatch, "A new device poses the tail");
    }
    const auto other = scene;
    rejects([&] { skin.associate(other); }, "No other scene can supply recovery data");
    scene.vertices.pop_back();
    rejects([&] { (void)skin.rest(); }, "A truncated borrowed tail cannot be read");
    scene.vertices.push_back(f.b.vertices.back());
    ++scene.deform.revision;
    rejects([&] { skin.associate(scene); }, "Refuse a published change during recovery");
    rejects([&] { (void)skin.profile(false); }, "Refuse a published change before drawing");
    --scene.deform.revision;
    std::vector<float> rows(skin.joints() * Skinning::JOINT_FLOATS);
    skin.pack(rows);
    rejects([&] { skin.reference(rows, {}, false, std::span(scene.vertices).subspan(1)); },
            "A reference pose cannot overwrite the source");
    auto shape = f.b.vertices;
    const auto old = shape[1].position;
    shape[1].position.y += 3;
    const render::SkinRun run{1, 1};
    const auto layout = skin.layout();
    rejects([&] { skin.reshape(1, std::span(shape).first(1)); }, "Refuse an invalid shape");
    require(skin.borrowsRest() && skin.layout() == layout, "A rejected reshape leaves the setup borrowed");
    require(skin.reshape(1, shape, std::span(&run, 1)) && !skin.borrowsRest() && skin.output() == destination,
            "First reshape detaches and keeps the GPU output choice");
    const auto at = skin.firstVertex(1) + 1;
    require(scene.vertices[at].position == old && skin.rest()[at - 1].position == shape[1].position &&
                skin.rest().front().position == copy.rest().front().position,
            "Only the requested range changed and the scene stayed untouched");
    scene.vertices[at].position = {};
    require(skin.rest()[at - 1].position == shape[1].position, "A detached setup owns every vertex");
}

void equivalence(render::Skinning::Rest source) {
    Fixture f;
    render::Skinning skinning(f.scene, f.actors(), source);
    animation::Player pa, pb;
    require(pa.bind(f.a) && pb.bind(f.b) && pa.play(0) && pb.play(0), "Bind players");
    std::vector<Vertex> cpuA(f.a.vertices.size()), cpuB(f.b.vertices.size());
    std::vector<float> rows(skinning.joints() * render::Skinning::JOINT_FLOATS), prior;
    std::vector<Vertex> gpuLayout(skinning.vertices());
    bool first = true;
    for (double t : {0.0, .35, .8}) {
        require(pa.seek(t) && pb.seek(t), "Sample");
        require(animation::writePose(f.a, pa, skinning, 0) == animation::GpuPose::posed &&
                    animation::writePose(f.b, pb, skinning, 1) == animation::GpuPose::posed,
                "Write poses");
        const auto previousA = cpuA, previousB = cpuB;
        require(pa.skin(cpuA, !first) && pb.skin(cpuB, !first), "CPU skin");
        skinning.pack(rows);
        skinning.reference(rows, first ? rows : prior, !first, gpuLayout);
        for (size_t i = 0; i < gpuLayout.size(); ++i) {
            const bool inA = i < cpuA.size();
            const auto& cpu = inA ? cpuA[i] : cpuB[i - cpuA.size()];
            const auto& ref = gpuLayout[i];
            require(close(ref.position, cpu.position), "Position matches Player::skin");
            require(close(ref.normal, cpu.normal), "Normal matches on nonuniform scale");
            require(close(glm::vec3(ref.tangent), glm::vec3(cpu.tangent)) && ref.tangent.w == cpu.tangent.w,
                    "Tangent and handedness match");
            require(ref.uv == cpu.uv, "UV preserved");
            if (first) {
                require(ref.color == cpu.color, "RGBA preserved without motion");
            } else {
                const auto& last = inA ? previousA[i] : previousB[i - cpuA.size()];
                require(close(glm::vec3(ref.color), last.position) && ref.color.w == cpu.color.w,
                        "Prior palette reproduces packed motion");
            }
        }
        for (size_t actor = 0; actor < 2; ++actor) {
            const auto box = skinning.bounds(actor);
            const size_t begin = actor ? cpuA.size() : 0, end = begin + skinning.vertices(actor);
            for (size_t i = begin; i < end; ++i)
                require(glm::all(glm::greaterThanEqual(gpuLayout[i].position, box.minimum)) &&
                            glm::all(glm::lessThanEqual(gpuLayout[i].position, box.maximum)),
                        "Conservative pose bounds");
        }
        prior = rows;
        first = false;
    }
    // A reflected leaf flips tangent handedness, matching the CPU path.
    require(cpuA.back().tangent.w == -f.a.vertices.back().tangent.w, "Reflected joint flips handedness");
}

void morphs() {
    Fixture f;
    render::Skinning skinning(f.scene, f.actors());
    animation::Player pb, pa;
    require(pb.bind(f.b) && pb.play(0) && pa.bind(f.a), "Bind");
    require(pb.morph("empty", .7f), "Inactive morph without deltas");
    require(animation::writePose(f.b, pb, skinning, 1) == animation::GpuPose::posed,
            "Empty morph stays on GPU");
    const auto revision = skinning.revision();
    require(pb.morph("wave", .5f), "Active morph");
    require(animation::writePose(f.b, pb, skinning, 1) == animation::GpuPose::morphs &&
                skinning.revision() == revision,
            "Active morph weights refuse GPU skinning");
    require(animation::writePose(f.b, pa, skinning, 1) == animation::GpuPose::invalid,
            "Player bound elsewhere");
    require(animation::writePose(f.a, pa, skinning, 1) == animation::GpuPose::invalid, "Wrong actor");
    require(animation::writePose(f.a, pa, skinning, 2) == animation::GpuPose::invalid, "Missing actor");
    animation::Player unbound;
    require(animation::writePose(f.a, unbound, skinning, 0) == animation::GpuPose::invalid, "Unbound player");
}

// Two independent rigs with identical sizes cannot feed each other's actor.
void identity() {
    const auto a = limb(), twin = limb();
    const auto wa = animation::skinWeights(a), wt = animation::skinWeights(twin);
    render::Scene scene;
    scene.vertices.assign(a.vertices.begin(), a.vertices.end());
    scene.vertices.insert(scene.vertices.end(), twin.vertices.begin(), twin.vertices.end());
    scene.draws.resize(2);
    scene.deform = {0, 0, 0};
    std::vector actors{animation::skinActor(a, wa, 0),
                       animation::skinActor(twin, wt, uint32_t(a.vertices.size()))};
    animation::Player pa, pt;
    require(pa.bind(a) && pt.bind(twin) && pa.play(0) && pt.play(0) && pa.seek(.5) && pt.seek(.5),
            "Bind twins");
    {
        render::Skinning skinning(scene, actors);
        require(skinning.identity(0) == &a && skinning.identity(1) == &twin, "Actors keep their rig tags");
        require(animation::writePose(twin, pt, skinning, 0) == animation::GpuPose::invalid &&
                    animation::writePose(a, pa, skinning, 1) == animation::GpuPose::invalid,
                "Swapped same-size rigs are rejected");
        require(animation::writePose(a, pa, skinning, 0) == animation::GpuPose::posed &&
                    animation::writePose(twin, pt, skinning, 1) == animation::GpuPose::posed,
                "Matching rigs pose");
    }
    for (auto& actor : actors)
        actor.identity = nullptr;
    render::Skinning untagged(scene, actors);
    require(untagged.identity(0) == nullptr &&
                animation::writePose(twin, pt, untagged, 0) == animation::GpuPose::posed,
            "Untagged low-level actors are checked by size");
}

bool same(std::span<const float> a, std::span<const float> b) {
    return std::ranges::equal(a, b);
}

// Per-device frame history: two consumers, failed submissions, reset and
// motion toggles, unchanged and changed revisions and malformed frames.
void history() {
    Fixture f;
    render::Skinning skinning(f.scene, f.actors());
    const auto still = skinning.profile(false), motion = skinning.profile(true);
    const auto rows = skinning.joints() * render::Skinning::JOINT_FLOATS;
    render::SkinHistory first, second;

    auto plan = first.plan(skinning, still, false);
    require(plan.dispatch && plan.current.size() == rows && plan.prior.empty(), "Initial pose dispatches");
    plan = first.plan(skinning, still, false); // previous submission failed
    require(plan.dispatch, "Uncommitted pose dispatches again");
    first.committed();
    require(!first.plan(skinning, still, false).dispatch, "Unchanged still pose skips");
    first.committed();
    require(!first.plan(skinning, still, true).dispatch, "View reset without motion skips");
    require(second.plan(skinning, still, false).dispatch, "Every consumer dispatches its initial pose");
    second.committed();

    std::vector<glm::mat4> pose(3, glm::mat4(1));
    pose[1] = translation({0, .5f, 0});
    require(skinning.setPalette(0, pose), "Move actor");
    require(first.plan(skinning, still, false).dispatch, "Changed revision dispatches");
    first.committed();
    require(skinning.setPalette(0, pose) && !first.plan(skinning, still, false).dispatch,
            "Identical pose keeps the resident result");
    first.committed();
    require(second.plan(skinning, still, false).dispatch, "Consumers commit independently");

    std::vector<float> resident(rows), moved(rows);
    skinning.pack(resident);
    plan = first.plan(skinning, motion, false);
    require(plan.dispatch && same(plan.current, resident) && same(plan.prior, resident),
            "Motion dispatches an unchanged pose against the last submission");
    first.committed();
    pose[1] = translation({0, 1, 0});
    require(skinning.setPalette(0, pose), "Move again");
    skinning.pack(moved);
    plan = first.plan(skinning, motion, false);
    require(same(plan.current, moved) && same(plan.prior, resident), "Prior rows are the last submission");
    plan = first.plan(skinning, motion, false); // previous submission failed
    require(same(plan.prior, resident), "Failed submissions keep the prior pose");
    plan = first.plan(skinning, motion, true);
    require(same(plan.prior, moved), "View reset uses the current pose as prior");
    first.committed();
    plan = first.plan(skinning, still, false);
    require(plan.dispatch && plan.prior.empty(), "Leaving motion restores RGBA");
    first.committed();
    require(!first.plan(skinning, still, false).dispatch, "Still again skips");
    first.committed();
    (void)first.plan(skinning, motion, false); // dispatched, submission failed
    require(first.plan(skinning, still, false).dispatch, "An uncommitted motion dispatch voids the skip");
    first.committed();

    auto broken = still;
    broken.count += 1;
    rejects([&] { (void)first.plan(skinning, broken, false); }, "Vertex count mismatch");
    broken = still;
    broken.joints -= 1;
    rejects([&] { (void)first.plan(skinning, broken, false); }, "Joint count mismatch");
    broken = still;
    broken.motion = 2;
    rejects([&] { (void)first.plan(skinning, broken, false); }, "Malformed motion flag");
    first.committed(); // nothing pending
    require(!first.plan(skinning, still, false).dispatch, "Rejected frames keep history");

    // The persistent GPU result contains the old shape, which a second application
    // of the palette to this frame's rest vertices cannot reconstruct.
    auto reshaped = std::vector<render::Vertex>(skinning.rest().begin(),
                                                skinning.rest().begin() + skinning.vertices(0));
    reshaped.front().position.x += .05f;
    require(skinning.reshape(0, reshaped), "Changed rest shape");
    plan = first.plan(skinning, motion, false, true);
    require(plan.readPosed && plan.prior.empty(), "Reuse the submitted position across a shape change");
    plan = first.plan(skinning, motion, false, true);
    require(!plan.readPosed && !plan.prior.empty(), "An interrupted dispatch cannot promise a usable output");
    first.committed();
    plan = first.plan(skinning, motion, true, true);
    require(!plan.readPosed && same(plan.prior, plan.current), "A camera cut suppresses old positions");
    first.committed();
    require(skinning.restart(0), "Forget the old pose");
    plan = first.plan(skinning, motion, false, true);
    require(!plan.readPosed && same(plan.prior, plan.current), "Never read a different actor's old vertices");
    first.committed();

    Fixture g;
    render::Skinning other(g.scene, g.actors());
    require(first.plan(other, other.profile(false), false).dispatch, "Another setup starts fresh");

    // Only a part of an actor changes, for example a face. Bounds and stream are those of a whole change.
    const auto size = static_cast<std::uint32_t>(other.vertices(0));
    auto part = std::vector<render::Vertex>(other.rest().begin(), other.rest().begin() + size);
    const std::vector<render::SkinRun> runs{{0, 1}, {size - 1, 1}};
    for (const float by : {3.f, -.5f, 0.f}) {
        auto whole = part;
        for (const auto i : {0u, size - 1})
            whole[i].position.x += by;
        auto partial = whole;
        for (std::uint32_t i = 1; i + 1 < size; ++i)
            partial[i].position = glm::vec3(std::numeric_limits<float>::quiet_NaN()); // These are not read.
        Fixture h;
        render::Skinning reference(h.scene, h.actors());
        const auto since = other.layout();
        require(reference.reshape(0, whole) && other.reshape(0, partial, runs), "Both change");
        const auto a = reference.bounds(0), b = other.bounds(0);
        require(a.minimum == b.minimum && a.maximum == b.maximum, "The same bounds");
        for (std::uint32_t i = 0; i < size; ++i)
            require(other.rest()[i].position == reference.rest()[i].position, "The same vertices");
        std::uint32_t sent = 0;
        require(other.changes(since, [&](std::uint32_t, std::uint32_t count) { sent += count; }) && sent == 2, "Two vertices to send");
    }
    const std::vector<render::SkinRun> outside{{size - 1, 2}}, mixed{{2, 1}, {0, 1}};
    rejects([&] { (void)other.reshape(0, part, outside); }, "A run past the end");
    rejects([&] { (void)other.reshape(0, part, mixed); }, "Runs out of order");
}

// Hidden actors are left out of the dispatch and return without motion.
void hiding() {
    Fixture f;
    render::Skinning skinning(f.scene, f.actors());
    const auto count = [&](std::size_t actor) { return static_cast<std::uint32_t>(skinning.vertices(actor)); };
    std::vector<render::SkinRun> runs;
    skinning.runs(runs);
    require(runs == std::vector<render::SkinRun>{{0, count(0) + count(1)}}, "Everybody is posed in one run");
    render::SkinHistory history;
    const auto still = skinning.profile(false), motion = skinning.profile(true);
    require(history.plan(skinning, motion, false, true).runs.size() == 1, "The first frame poses the whole tail");
    history.committed();

    const auto layout = skinning.layout();
    require(skinning.show(0) && skinning.layout() == layout, "Showing a shown actor changes nothing");
    require(skinning.show(0, false) && !skinning.shown(0) && skinning.shown(1), "Hide the first actor");
    require(!skinning.show(2, false) && !skinning.shown(2), "No such actor");
    require(skinning.changes(layout, [](std::uint32_t, std::uint32_t) { require(false, "Hiding sends no vertices"); }),
            "The change is known");
    std::vector<glm::mat4> pose(3, glm::mat4(1));
    pose[1] = translation({0, .5f, 0});
    require(skinning.setPalette(0, pose), "A hidden actor still takes a pose");
    auto plan = history.plan(skinning, motion, false, true);
    require(plan.dispatch && plan.readPosed && std::ranges::equal(plan.runs, std::vector<render::SkinRun>{{count(0), count(1)}}),
            "Only the second actor is posed, from its own last output");
    history.committed();

    // A body that returns has no usable output and no motion.
    pose[1] = translation({0, 1, 0});
    require(skinning.setPalette(0, pose) && skinning.show(0), "Move and show it again");
    plan = history.plan(skinning, motion, false, true);
    const auto rows = skinning.joints(0) * render::Skinning::JOINT_FLOATS;
    require(plan.dispatch && !plan.readPosed && plan.runs.size() == 1 && plan.runs[0].count == skinning.vertices() &&
                same(plan.prior.first(rows), plan.current.first(rows)),
            "A shown actor starts without motion");
    history.committed();

    // No body to pose: nothing to record, and the next pose is not lost.
    require(skinning.show(0, false) && skinning.show(1, false), "Hide everybody");
    require(!history.plan(skinning, motion, false, true).dispatch, "Nothing to pose");
    history.committed();
    require(skinning.show(1), "Show the second actor");
    plan = history.plan(skinning, still, false, true);
    require(plan.dispatch && plan.runs.size() == 1 && plan.runs[0].first == count(0), "The second actor alone");
    history.committed();
    require(!history.plan(skinning, still, false, true).dispatch, "An unchanged still pose is kept");
    history.committed();
}

// Only the vertices that a frame reads are posed, and motion stays that of the last frame.
void parts(render::Skinning::Output destination) {
    using Runs = std::vector<render::SkinRun>;
    Runs in, out;
    render::SkinNeed::split(Runs{{0, 10}, {20, 5}}, Runs{{2, 3}, {8, 14}}, &in, &out);
    require(in == Runs{{2, 3}, {8, 2}, {20, 2}} && out == Runs{{0, 2}, {5, 3}, {22, 3}}, "Runs split where others start and end");
    in.clear(), out.clear();
    render::SkinNeed::split(Runs{{4, 6}}, {}, &in, &out);
    require(in.empty() && out == Runs{{4, 6}}, "Nothing to share");
    Runs joined{{9, 3}, {0, 4}, {5, 0}, {4, 2}, {8, 2}};
    render::SkinNeed::join(joined);
    require(joined == Runs{{0, 6}, {8, 4}}, "Runs that touch or overlap are one");
    render::SkinNeed::join(joined, 2);
    require(joined == Runs{{0, 12}}, "A narrow gap is posed with them");

    Fixture f;
    render::Skinning skinning(f.scene, f.actors(), render::Skinning::Rest::copy, destination);
    const auto still = skinning.profile(false), motion = skinning.profile(true);
    const auto size = std::uint32_t(skinning.vertices()), first = std::uint32_t(skinning.vertices(0));
    const auto runs = [](const render::SkinHistory::Plan& plan) { return Runs(plan.runs.begin(), plan.runs.end()); };
    const auto move = [&](float x) {
        std::vector<glm::mat4> pose(skinning.joints(0), glm::mat4(1));
        pose[1] = translation({x, 0, 0});
        require(skinning.setPalette(0, pose), "Pose the first actor");
    };
    std::vector<float> rows(skinning.joints() * render::Skinning::JOINT_FLOATS), before = rows;
    render::SkinHistory history;
    render::SkinNeed need{false, {{0, 4}}};
    require(runs(history.plan(skinning, still, false, false, &need)) == need.runs, "Pose what is read");
    history.committed();
    require(!history.plan(skinning, still, false, false, &need).dispatch, "It is there");
    history.committed();
    need.runs = {{2, 6}};
    require(runs(history.plan(skinning, still, false, false, &need)) == Runs{{4, 4}}, "A pose that stays only gets the rest");
    history.committed();
    need.runs = {{0, 8}};
    require(!history.plan(skinning, still, false, false, &need).dispatch, "Both parts are there");
    history.committed();
    require(runs(history.plan(skinning, still, false, false)) == Runs{{8, size - 8}}, "And the rest of everything");
    history.committed();
    history.invalidate();
    require(runs(history.plan(skinning, still, false, false, &need)) == need.runs, "A new vertex buffer has nothing");
    history.committed();

    // Motion: what the last frame posed keeps its positions, the rest takes them from the last joints.
    move(1);
    need.runs = {{0, 4}, {first, 2}};
    auto plan = history.plan(skinning, motion, false, true, &need);
    require(plan.dispatch && !plan.readPosed && plan.kept == 1 && runs(plan) == Runs{{0, 4}, {first, 2}} && !plan.prior.empty(), "Two sources of motion");
    history.committed();
    skinning.pack(before);
    move(2);
    plan = history.plan(skinning, motion, false, true, &need);
    require(plan.readPosed && plan.kept == 2 && plan.prior.empty(), "All of it was posed");
    history.committed();
    // No body is visible for a frame. The pose still counts as the last one.
    move(3);
    need.runs.clear();
    require(!history.plan(skinning, motion, false, true, &need).dispatch, "Nothing is read");
    history.committed();
    skinning.pack(before);
    move(4);
    need.runs = {{0, 4}};
    plan = history.plan(skinning, motion, false, true, &need);
    require(plan.dispatch && plan.kept == 0 && same(plan.prior, before), "Motion from the frame before, though nobody saw it");
    history.committed();

    // A changed shape has its motion in the last positions, so its actor is posed whole.
    const auto rest = f.scene.vertices;
    require(skinning.reshape(1, std::span(rest).subspan(skinning.firstVertex(1), skinning.vertices(1))), "Change its shape");
    move(5);
    plan = history.plan(skinning, motion, false, true, &need);
    require(runs(plan) == Runs{{0, 4}, {first, size - first}}, "The changed actor is posed whole");
    history.committed();
    require(skinning.show(1, false), "Hide it");
    move(6);
    require(runs(history.plan(skinning, motion, false, true, &need)) == Runs{{0, 4}}, "And not at all when hidden");
}

// The old joints do not know that a body had another shape. Only what the last frame posed does.
void shapes() {
    using Runs = std::vector<render::SkinRun>;
    Fixture f;
    render::Skinning skinning(f.scene, f.actors());
    const auto still = skinning.profile(false), motion = skinning.profile(true);
    const auto first = std::uint32_t(skinning.vertices(0)), second = std::uint32_t(skinning.vertices(1));
    const auto rest = f.scene.vertices;
    const auto shape = [&](std::size_t actor) {
        require(skinning.reshape(actor, std::span(rest).subspan(skinning.firstVertex(actor), skinning.vertices(actor))), "Another shape");
    };
    std::vector<float> rows(skinning.joints() * render::Skinning::JOINT_FLOATS);
    render::SkinHistory history;
    const auto plan = [&](const render::SkinProfile& job, bool reset = false, const render::SkinNeed* need = nullptr) {
        const auto made = history.plan(skinning, job, reset, false, need, true);
        return std::pair(Runs(made.runs.begin(), made.runs.begin() + std::ptrdiff_t(made.kept)), made);
    };
    const auto kept = [&](const char* message, const Runs& expected, bool reset = false, const render::SkinNeed* need = nullptr) {
        const auto [runs, made] = plan(motion, reset, need);
        require(made.dispatch && runs == expected, message);
        history.committed();
    };
    const Runs body{{first, second}};
    kept("Nothing was posed before", {});
    kept("Bodies at rest take their motion from the joints", {});
    shape(1);
    kept("The frame in which a shape starts", body);
    shape(1);
    kept("While it moves", body);
    kept("The frame after it stopped", {});
    shape(1);
    require(skinning.restart(0), "Somebody else appears");
    kept("Another body does not take its motion", body);
    shape(1);
    require(skinning.restart(1), "It jumps");
    kept("A jump has no motion", {});
    shape(1);
    kept("A cut has no motion", {}, true);
    shape(1);
    (void)plan(motion);
    kept("An interrupted frame has no output", {});
    require(skinning.show(1, false), "Hide it");
    shape(1);
    kept("Nobody poses it", {});
    shape(1);
    require(skinning.show(1, true), "Show it");
    kept("Its last vertices are old", {});
    shape(1);
    kept("From the next frame on they are not", body);
    // Another version of the mesh reads vertices that the last frame left out.
    const render::SkinNeed few{false, {{0, 4}, {first, 1}}};
    require(skinning.restart(0) && skinning.setPalette(0, std::vector<glm::mat4>(skinning.joints(0), translation({1, 0, 0}))), "Another pose");
    kept("Everything of a body that ever had another shape is posed", {}, false, &few);
    shape(1);
    kept("So all of it is there", body, false, &few);
    // The last vertices of all bodies count in this frame, until a new body arrives.
    shape(1);
    require(skinning.restart(0), "Somebody else appears");
    const auto all = history.plan(skinning, motion, false, true, nullptr, true);
    require(!all.readPosed && all.kept == 1 && all.runs[0] == body[0] && !all.prior.empty(), "The other one keeps its motion");
    history.committed();
    const auto [none, made] = plan(still);
    require(made.dispatch && none.empty() && made.prior.empty(), "A frame without motion reads nothing");
    // A shape that starts while another version comes into use. What was not posed keeps the motion of its joints.
    render::Skinning fresh(f.scene, f.actors());
    history = {};
    (void)history.plan(fresh, motion, false, false, &few, true);
    history.committed();
    fresh.pack(rows);
    require(fresh.reshape(1, std::span(rest).subspan(fresh.firstVertex(1), second)), "Its first shape");
    const auto next = history.plan(fresh, motion, false, false, nullptr, true);
    require(next.kept == 1 && Runs(next.runs.begin(), next.runs.end()) == Runs{{first, 1}, {0, first}, {first + 1, second - 1}} &&
                std::ranges::equal(next.prior, rows),
            "Only posed vertices are read");
}

// Which vertices the triangles of a frame use.
void reading() {
    render::Scene scene;
    scene.vertices.resize(5000);
    scene.deform.firstVertex = 1000, scene.deform.firstDraw = 1;
    scene.indices = {0, 1, 2, 1000, 1001, 4999, 1000, 1001, 1002, 3000, 3001, 3004};
    scene.draws = {{0, 0, 0, 3, {}, {}}, {0, 0, 3, 3, {}, {}}, {0, 0, 9, 3, {}, {}}};
    gpu::detail::PoseNeed reads;
    render::SkinNeed need;
    using Runs = std::vector<render::SkinRun>;
    reads.begin(scene, nullptr);
    reads.end(need);
    require(!need.all && need.runs.empty(), "Nobody looks");
    reads.begin(scene, nullptr);
    reads.add(scene, 0, scene.draws[0]);
    reads.add(scene, 1, {0, 0, 6, 3, {}, {}});
    reads.add(scene, 2, scene.draws[2]);
    reads.end(need);
    require(!need.all && need.runs == Runs{{0, 3}, {2000, 5}}, "The simpler version of one and all of the other");
    reads.begin(scene, nullptr);
    reads.add(scene, 1, scene.draws[1]);
    reads.add(scene, 1, {0, 0, 6, 3, {}, {}});
    reads.end(need);
    require(need.runs == Runs{{0, 4000}}, "The larger version has the vertices of both");
    // Another mesh in its place.
    scene.indices[6] = 1500;
    const render::SceneEdit::Range triangles{6, 3};
    render::SceneEdit edit;
    edit.indices = {&triangles, 1};
    reads.edited(edit);
    reads.begin(scene, nullptr);
    reads.add(scene, 1, {0, 0, 6, 3, {}, {}});
    reads.end(need);
    require(need.runs == Runs{{1, 500}}, "An edit is read again");
    reads.begin(scene, nullptr);
    reads.add(scene, 1, {0, 0, 12, 3, {}, {}});
    reads.end(need);
    require(need.all, "Triangles that are gone need everything");
    scene.deform.firstVertex = 3002;
    reads.begin(scene, nullptr);
    reads.add(scene, 2, scene.draws[2]);
    reads.end(need);
    require(need.all, "So does a draw that also uses still vertices");
    // Many parts far from each other.
    scene.deform.firstVertex = 0, scene.deform.firstDraw = 0;
    scene.vertices.resize(1000 * 1000), scene.indices.clear(), scene.draws.clear();
    for (std::uint32_t i = 0; i < 1000; ++i) {
        scene.draws.push_back({0, 0, 3 * i, 3, {}, {}});
        for (std::uint32_t k = 0; k < 3; ++k)
            scene.indices.push_back(1000 * i + k);
    }
    reads.begin(scene, nullptr);
    for (std::uint32_t i = 0; i < 1000; ++i)
        reads.add(scene, i, scene.draws[i]);
    reads.end(need);
    require(need.runs == Runs{{0, 999003}}, "Too many runs join");
}

// A crowd that arrives in one frame. Only some of its triangles are read then, and the rest of the bodies are posed whole.
void arriving() {
    constexpr std::uint32_t bodies = 5, corners = 3000, indices = gpu::detail::PoseNeed::LOOK / 2;
    render::Scene scene;
    scene.vertices.assign(1 + bodies * corners, vertex({0, 0, 0}, 0));
    scene.deform.firstVertex = 1, scene.deform.firstDraw = 0;
    std::vector<render::SkinWeights> weights(corners);
    for (auto& w : weights)
        w.weights[0] = 1;
    std::vector<render::SkinActor> actors;
    for (std::uint32_t i = 0; i < bodies; ++i) {
        const std::uint32_t first = 1 + i * corners;
        actors.push_back({std::span(scene.vertices).subspan(first, corners), weights, 1, first});
        scene.draws.push_back({0, 0, i * indices, indices, {}, {}});
        for (std::uint32_t k = 0; k < indices; ++k) // The simpler version uses the first hundred.
            scene.indices.push_back(first + k % 100);
    }
    const render::Skinning setup(scene, actors);
    gpu::detail::PoseNeed reads;
    render::SkinNeed need;
    using Runs = std::vector<render::SkinRun>;
    const auto frame = [&] {
        reads.begin(scene, &setup);
        for (std::uint32_t i = 0; i < bodies; ++i)
            reads.add(scene, i, scene.draws[i]);
        reads.end(need);
        return need.runs;
    };
    const auto run = [&](std::uint32_t body, std::uint32_t count) { return render::SkinRun{body * corners, count}; };
    require(frame() == Runs{run(0, 100), run(1, 100), {2 * corners, 3 * corners}} && !need.all, "Two are read, three are posed whole");
    require(frame() == Runs{run(0, 100), run(1, 100), run(2, 100), run(3, 100), run(4, corners)}, "Two more in the next frame");
    require(frame() == Runs{run(0, 100), run(1, 100), run(2, 100), run(3, 100), run(4, 100)}, "And then all of them");
    // One draw with many versions in turn remembers the last ones and is right about all.
    for (std::uint32_t k = 0; k < 50; ++k) {
        reads.begin(scene, &setup);
        reads.add(scene, 0, {0, 0, 3 * k, 3, {}, {}});
        reads.end(need);
        require(need.runs.size() == 1 && need.runs[0].count <= 100, "Each version is read");
    }
}

// High dynamic range affine terms whose translation cancels a large rotated term.
void cancellation() {
    render::Scene scene;
    const glm::vec3 distant(1000, 1000, 1000);
    for (int i = 0; i < 4; ++i)
        scene.vertices.push_back(vertex(distant + glm::vec3(float(i) * 1e-3f, float(i % 2) * 1e-3f, 0), .5f));
    scene.draws.resize(1);
    scene.deform = {0, 0, 0};
    std::vector<render::SkinWeights> weights(scene.vertices.size());
    for (auto& w : weights)
        w.weights[0] = 1;
    const render::SkinActor actor{scene.vertices, weights, 1, 0};
    render::Skinning skinning(scene, std::span(&actor, 1));
    std::vector<float> rows(render::Skinning::JOINT_FLOATS);
    std::vector<Vertex> out(scene.vertices.size());
    for (float scale : {1.f, 1e3f, 4e4f}) {
        glm::mat4 m = glm::mat4_cast(glm::angleAxis(.7f, glm::normalize(glm::vec3(1, 2, 3))));
        for (int c = 0; c < 3; ++c)
            m[c] *= scale;
        m[3] = glm::vec4(-(glm::mat3(m) * distant), 1);
        require(skinning.setPalette(0, std::vector{m}), "Large affine pose");
        skinning.pack(rows);
        skinning.reference(rows, {}, false, out);
        const auto box = skinning.bounds(0);
        for (const auto& v : out)
            require(glm::all(glm::greaterThanEqual(v.position, box.minimum)) &&
                        glm::all(glm::lessThanEqual(v.position, box.maximum)),
                    "Bounds pad cancelled affine terms");
    }
}

// A setup that starts empty and takes actors while the scene changes under it.
void growth() {
    const auto a = limb(), b = flag();
    const auto wa = animation::skinWeights(a), wb = animation::skinWeights(b);
    render::Scene scene;
    scene.vertices.push_back(vertex({0, 0, 0}, 0)); // static prefix
    scene.draws.resize(1);

    Fixture fixed;
    render::Skinning whole(fixed.scene, fixed.actors());
    const auto refused = [](const std::function<void()>& call, const char* message) {
        try {
            call();
        } catch (const std::invalid_argument&) {
        } catch (const std::logic_error&) {
            return;
        }
        throw std::runtime_error(message);
    };
    refused([&] { (void)whole.add(animation::skinActor(fixed.a, fixed.wa, 1)); }, "A fixed setup takes no actor");
    refused([&] { (void)whole.remove(0); }, "A fixed setup loses no actor");
    refused([&] { whole.follow(); }, "A fixed setup follows no tail");
    require(!whole.editable() && whole.alive(1) && !whole.alive(2), "A fixed setup lists its actors");

    render::Skinning skinning(scene);
    require(skinning.editable() && !skinning.actors() && !skinning.vertices() && !skinning.joints(), "Starts empty");
    skinning.associate(scene);
    rejects([&] { (void)skinning.add(animation::skinActor(a, wa, 1)); }, "An actor needs the tail");
    require(!skinning.layout(), "A refused actor changes nothing");

    // The first actor arrives with the tail.
    scene.vertices.insert(scene.vertices.end(), a.vertices.begin(), a.vertices.end());
    scene.draws.resize(2);
    scene.deform = {1, 1, 0};
    rejects([&] { skinning.associate(scene); }, "A device needs the setup to follow the tail first");
    const auto first = skinning.add(animation::skinActor(a, wa, 1));
    skinning.associate(scene);
    require(first == 0 && skinning.actors() == 1 && skinning.vertices() == 12 && skinning.joints() == 3 &&
                skinning.firstVertex() == 1 && skinning.identity(first) == &a,
            "First actor");
    unsigned ranges = 0;
    require(skinning.changes(0, [&](std::uint32_t at, std::uint32_t count) {
        ++ranges;
        require(at == 0 && count == 12, "The first actor's range is listed");
    }) && ranges == 1,
            "Changes since the start");
    const auto layout = skinning.layout();
    require(skinning.changes(layout, [&](std::uint32_t, std::uint32_t) { require(false, "Nothing is new"); }),
            "No changes since now");

    // Refused actors leave the setup as it was.
    rejects([&] { (void)skinning.add(animation::skinActor(a, wa, 1)); }, "Actors must not share vertices");
    rejects([&] { (void)skinning.add(animation::skinActor(b, wb, 13)); }, "An actor must lie inside the tail");
    auto broken = wb;
    broken[2].weights[0] = 2;
    scene.vertices.insert(scene.vertices.end(), b.vertices.begin(), b.vertices.end());
    scene.draws.resize(3);
    rejects([&] { (void)skinning.add({b.vertices, broken, 2, 13}); }, "Weights must be normalized");
    require(skinning.layout() == layout + 1 && skinning.actors() == 1 && skinning.joints() == 3 &&
                skinning.vertices() == 17,
            "A refused actor leaves only the followed tail");
    const auto second = skinning.add(animation::skinActor(b, wb, 13));
    require(second == 1 && skinning.joints() == 5 && skinning.firstJoint(second) == 3, "Second actor");

    // The same poses give the same vertices as a setup built at once.
    animation::Player pa, pb;
    require(pa.bind(a) && pa.play(0) && pa.seek(.4) && pb.bind(b) && pb.play(0) && pb.seek(.7), "Play both");
    require(animation::writePose(a, pa, skinning, first) == animation::GpuPose::posed &&
                animation::writePose(b, pb, skinning, second) == animation::GpuPose::posed &&
                animation::writePose(fixed.a, pa, whole, 0) == animation::GpuPose::invalid,
            "Poses are written by actor number and rig");
    require(whole.setPalette(0, skinning.palette(first)) && whole.setPalette(1, skinning.palette(second)), "Copy poses");
    const auto rows = skinning.joints() * render::Skinning::JOINT_FLOATS;
    std::vector<float> grown(rows), built(rows);
    skinning.pack(grown);
    whole.pack(built);
    std::vector<Vertex> one(17), other(17);
    skinning.reference(grown, {}, false, one);
    whole.reference(built, {}, false, other);
    for (std::size_t i = 0; i < one.size(); ++i)
        require(one[i].position == other[i].position && one[i].normal == other[i].normal &&
                    one[i].tangent == other[i].tangent && one[i].color == other[i].color,
                "A grown setup skins like one built at once");

    // History keeps earlier poses when actors arrive, and new actors start without motion.
    render::SkinHistory history;
    auto plan = history.plan(skinning, skinning.profile(true), false);
    require(plan.dispatch && same(plan.prior, plan.current), "The first frame has no motion");
    history.committed();
    std::vector<float> before(rows);
    skinning.pack(before);
    require(pa.seek(.9) && animation::writePose(a, pa, skinning, first) == animation::GpuPose::posed, "Move the limb");

    // Static vertices arrive below the tail, which moves up by four.
    scene.vertices.insert(scene.vertices.begin() + 1, 4, vertex({1, 1, 1}, .5f));
    scene.deform.firstVertex = 5;
    rejects([&] { skinning.associate(scene); }, "A moved tail must be followed");
    skinning.follow();
    skinning.associate(scene);
    require(skinning.firstVertex() == 5 && skinning.vertices() == 17 && skinning.rest()[0].position == a.vertices[0].position,
            "Actors keep their place in a tail that moved");

    // A third actor reuses nothing yet, so the palette grows.
    scene.vertices.insert(scene.vertices.end(), b.vertices.begin(), b.vertices.end());
    scene.draws.resize(4);
    const auto third = skinning.add(animation::skinActor(b, wb, 22));
    require(third == 2 && skinning.joints() == 7 && skinning.vertices() == 22, "Third actor");
    const auto more = skinning.joints() * render::Skinning::JOINT_FLOATS;
    std::vector<float> now(more);
    skinning.pack(now);
    plan = history.plan(skinning, skinning.profile(true), false);
    require(plan.dispatch && plan.current.size() == more && plan.prior.size() == more, "History grows with the palette");
    require(same(plan.current, now) && same(plan.prior.first(rows), before), "Earlier actors keep their last pose");
    require(same(plan.prior.subspan(rows), plan.current.subspan(rows)), "A new actor starts without motion");
    history.committed();

    // A still frame is skipped until something changes: a pose, the layout or the buffer.
    require(history.plan(skinning, skinning.profile(false), false).dispatch, "Leaving motion dispatches");
    history.committed();
    require(!history.plan(skinning, skinning.profile(false), false).dispatch, "An unchanged still frame is skipped");
    history.invalidate();
    require(history.plan(skinning, skinning.profile(false), false).dispatch, "A replaced vertex buffer is skinned again");
    history.committed();
    require(skinning.restart(first) && !skinning.restart(9), "Restart one actor");
    plan = history.plan(skinning, skinning.profile(true), false);
    const auto limbRows = 3 * render::Skinning::JOINT_FLOATS;
    require(plan.dispatch && same(plan.prior.first(limbRows), plan.current.first(limbRows)),
            "A restarted actor has no motion");
    history.committed();

    // A removed actor frees its number, its vertices and its palette rows.
    require(skinning.remove(second) && !skinning.remove(second) && !skinning.alive(second) &&
                skinning.joints(second) == 0 && skinning.vertices(second) == 0,
            "Remove the second actor");
    require(animation::writePose(b, pb, skinning, second) == animation::GpuPose::invalid, "A removed actor takes no pose");
    require(history.plan(skinning, skinning.profile(false), false).dispatch, "A removal is a layout change");
    history.committed();
    const auto again = skinning.add(animation::skinActor(b, wb, 17));
    require(again == second && skinning.joints() == 7 && skinning.firstJoint(again) == 3 &&
                skinning.palette(again)[0] == glm::mat4(1),
            "Its number and palette rows are used again, in the rest pose");
    const auto box = skinning.bounds(again);
    require(box.minimum.x <= 2 && box.maximum.x >= 2.8f, "A reused actor has its own bounds");

    // The tail cannot shrink under live actors, and long histories ask for everything.
    scene.vertices.resize(scene.vertices.size() - 1);
    rejects([&] { skinning.follow(); }, "The tail still holds an actor");
    scene.vertices.push_back(b.vertices.back());
    for (int i = 0; i < 300; ++i)
        require(skinning.remove(again) && skinning.add(animation::skinActor(b, wb, 17)) == again, "Replace an actor");
    require(!skinning.changes(layout, [](std::uint32_t, std::uint32_t) {}), "Old changes are no longer listed");
    ranges = 0;
    require(skinning.changes(skinning.layout() - 1, [&](std::uint32_t at, std::uint32_t count) {
        ++ranges;
        require(at == 12 && count == 5, "The replaced actor's range");
    }) && ranges == 1,
            "The latest change is listed");
}
} // namespace

int main() try {
    validation();
    fixedStorage();
    destinations();
    raysynapse::render::Scene empty;
    restRanges(raysynapse::render::Skinning(empty), {});
    for (unsigned stride : {32u, 48u, 64u}) {
        sharedWeights(stride);
        storedWeights(stride);
        fixedScene(stride);
    }
    for (const auto output : {raysynapse::render::Skinning::Output::separate, raysynapse::render::Skinning::Output::scene}) {
        compactWeights(output);
        sceneRest(output);
        parts(output);
    }
    equivalence(render::Skinning::Rest::copy);
    equivalence(render::Skinning::Rest::scene);
    morphs();
    identity();
    history();
    growth();
    hiding();
    shapes();
    reading();
    arriving();
    cancellation();
    std::puts("skinning tests passed");
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr, "skinning tests failed: %s\n", e.what());
    return 1;
}
