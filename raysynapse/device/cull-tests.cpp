#include "cull.hpp"
#include "passes/cull.hpp"
#include "tests/passes/recorded.hpp"
#include "../render/renderer.hpp"
#include <cstdio>
#include <exception>
#include <limits>
#include <numbers>
#include <stdexcept>

namespace {
using namespace raysynapse;
namespace cull = raysynapse::gpu::cull;

void require(bool valid, const char* message) {
    if (!valid)
        throw std::runtime_error(message);
}

template <class Error, class Run> void throws(Run run, const char* message) {
    try {
        run();
    } catch (const Error&) {
        return;
    }
    throw std::runtime_error(message);
}

float unit(uint32_t& seed) {
    seed = seed * 1664525u + 1013904223u;
    return float(seed >> 8) / 16777216.f;
}
float signedUnit(uint32_t& seed) {
    return 2 * unit(seed) - 1;
}

cull::Bounds box(glm::vec3 lo, glm::vec3 hi, bool keep = false) {
    return {glm::vec4(lo, keep ? 1.f : 0.f), glm::vec4(hi, 0)};
}
glm::mat4 at(glm::vec3 p) {
    return glm::translate(glm::mat4(1), p);
}
glm::mat4 lens(const render::Perspective& camera) {
    return camera.projection() * camera.view();
}

// A sampled point inside the [0,1] depth clip volume proves visibility.
bool seen(const glm::mat4& vp, const glm::mat4& world, const cull::Bounds& b, uint32_t& seed) {
    const auto inside = [&](glm::vec3 t) {
        const glm::vec3 p = glm::mix(glm::vec3(b.minimum), glm::vec3(b.maximum), t);
        const glm::vec4 c = vp * glm::vec4(glm::vec3(world * glm::vec4(p, 1)), 1);
        return c.w > 0 && std::abs(c.x) <= c.w && std::abs(c.y) <= c.w && c.z >= 0 && c.z <= c.w;
    };
    for (unsigned i = 0; i < 27; ++i)
        if (inside(glm::vec3(float(i % 3), float(i / 3 % 3), float(i / 9)) * .5f))
            return true;
    for (unsigned i = 0; i < 64; ++i)
        if (inside({unit(seed), unit(seed), unit(seed)}))
            return true;
    return false;
}

void predicate() {
    const render::Perspective eye{{0, 0, 0}, {0, 0, -1}, 1.f, 4.f / 3, .1f, 20.f};
    const auto vp = lens(eye);
    const auto cube = box(glm::vec3(-.5f), glm::vec3(.5f));
    require(cull::visible(vp, at({0, 0, -5}), cube), "Keep a box ahead");
    require(cull::visible(vp, at({0, 0, 0}), cube), "Keep a box around the eye");
    require(!cull::visible(vp, at({0, 0, 5}), cube), "Cull a box behind the eye");
    require(!cull::visible(vp, at({-20, 0, -5}), cube), "Cull a box beyond the left plane");
    require(!cull::visible(vp, at({0, 0, -30}), cube), "Cull a box beyond the far plane");
    require(cull::visible(vp, at({-3.9f, 0, -5}), cube), "Keep a box crossing the left plane");

    // Only the shear brings this box into view.
    glm::mat4 shear(1);
    shear[1][0] = 3;
    const auto sheared = at({-4.8f, 0, -5}) * shear;
    uint32_t seed = 7;
    require(!cull::visible(vp, at({-4.8f, 0, -5}), cube), "Cull the unsheared box");
    require(cull::visible(vp, sheared, cube) && seen(vp, sheared, cube, seed), "Keep a sheared box");
    require(cull::visible(vp, glm::scale(at({0, 0, -5}), glm::vec3(-1, 1, 1)), cube), "Keep a mirrored box");

    // Unsupported transforms and explicit opt-outs are never rejected.
    auto projective = at({0, 0, 5});
    projective[0][3] = .1f;
    require(cull::visible(vp, projective, cube), "Keep a projective world");
    auto broken = at({0, 0, 5});
    broken[3][0] = std::numeric_limits<float>::quiet_NaN();
    require(cull::visible(vp, broken, cube), "Keep a non-finite world");
    require(cull::visible(vp, at({0, 0, 5}), box(glm::vec3(-.5f), glm::vec3(.5f), true)),
            "Keep flagged draws");

    render::Perspective parallel = eye;
    parallel.orthoHeight = 4;
    const auto ortho = lens(parallel);
    require(cull::visible(ortho, at({0, 0, -5}), cube), "Keep a box in a parallel view");
    require(cull::visible(ortho, at({3, 0, -5}), cube), "Keep a box crossing a parallel side");
    require(!cull::visible(ortho, at({4, 0, -5}), cube), "Cull a box beside a parallel view");
    require(!cull::visible(ortho, at({0, 0, -40}), cube), "Cull a box beyond a parallel far plane");
    require(!cull::visible(ortho, at({0, 0, 5}), cube), "Cull just behind a parallel view");
    require(!cull::visible(ortho, at({0, 0, 40}), cube), "Cull far behind a parallel view");
}

// Boxes around the near plane of a [0,1] depth lens, in front of the eye.
void nearPlane() {
    const auto speck = box(glm::vec3(-.01f), glm::vec3(.01f));
    for (const float orthoHeight : {0.f, 4.f}) {
        render::Perspective camera{{0, 0, 0}, {0, 0, -1}, 1.f, 4.f / 3, .1f, 20.f};
        camera.orthoHeight = orthoHeight;
        const auto vp = lens(camera);
        std::vector<render::Instance> instances(3);
        instances[0].world = at({0, 0, -.07f}); // between the eye and the near plane
        instances[1].world = at({0, 0, -.1f});  // straddling the near plane
        instances[2].world = at({0, 0, -.2f});  // beyond the near plane
        for (unsigned i = 0; i < 8; ++i) {
            const glm::vec3 p((i & 1) ? .01f : -.01f, (i & 2) ? .01f : -.01f, (i & 4) ? .01f : -.01f);
            const glm::vec4 c = vp * instances[0].world * glm::vec4(p, 1);
            require(c.w > 0 && c.z < 0 && c.z > -c.w, "The clipped box must lie between z = -w and z = 0");
        }
        uint32_t seed = 11;
        require(!cull::visible(vp, instances[0].world, speck) && !seen(vp, instances[0].world, speck, seed),
                "Cull a box clipped by the near plane");
        require(cull::visible(vp, instances[1].world, speck) && seen(vp, instances[1].world, speck, seed),
                "Keep a box straddling the near plane");
        require(cull::visible(vp, instances[2].world, speck) && seen(vp, instances[2].world, speck, seed),
                "Keep a box beyond the near plane");

        // The argument kernel and the host fallback agree with the predicate.
        const std::vector<cull::Bounds> bounds(3, speck);
        const std::vector<cull::Command> commands{{0, 1, 0, 3}, {1, 1, 0, 3}, {2, 1, 0, 3}};
        std::vector<uint32_t> args(commands.size() * cull::WEB_STRIDE);
        cull::execute(cull::params(vp, commands.size(), cull::FIRST_INSTANCE_ID, instances.size()), instances,
                      bounds, commands, args);
        require(args[1] == 0 && args[cull::WEB_STRIDE + 1] == 1 && args[2 * cull::WEB_STRIDE + 1] == 1,
                "Near plane argument counts");
        const std::vector<unsigned> ids{0, 1, 2};
        std::vector<unsigned> kept;
        cull::filter(vp, instances, bounds, ids, kept);
        require(kept == std::vector<unsigned>{1, 2}, "Near plane host fallback");
    }
}

// Random lenses, shears, mirrors, flat and degenerate boxes. Never reject a seen box.
void sweep() {
    uint32_t seed = 12345;
    unsigned rejected = 0, trials = 0;
    while (trials < 6000) {
        const glm::vec3 forward =
            glm::normalize(glm::vec3(signedUnit(seed), .8f * signedUnit(seed), signedUnit(seed) - .01f));
        if (std::abs(forward.y) > .95f)
            continue;
        render::Perspective c{glm::vec3(signedUnit(seed), signedUnit(seed), signedUnit(seed)) * 5.f,
                              forward,
                              .3f + 2.f * unit(seed),
                              .5f + 2.f * unit(seed),
                              .05f + unit(seed),
                              0};
        c.farClip = c.nearClip + 1 + 40 * unit(seed);
        if (trials % 3 == 0)
            c.orthoHeight = .5f + 10 * unit(seed);
        glm::mat4 world(1);
        for (int col = 0; col < 3; ++col)
            for (int row = 0; row < 3; ++row)
                world[col][row] = 2 * signedUnit(seed);
        world[3] = glm::vec4(glm::vec3(signedUnit(seed), signedUnit(seed), signedUnit(seed)) * 25.f, 1);
        const glm::vec3 lo(2 * signedUnit(seed), 2 * signedUnit(seed), 2 * signedUnit(seed));
        glm::vec3 hi = lo + glm::vec3(3 * unit(seed), 3 * unit(seed), 3 * unit(seed));
        if (trials % 7 == 0)
            hi.z = lo.z;
        const auto b = box(lo, hi);
        const auto vp = lens(c);
        if (!cull::visible(vp, world, b)) {
            ++rejected;
            require(!seen(vp, world, b, seed), "False rejection in sweep");
        }
        ++trials;
    }
    require(rejected > 600, "Sweep must exercise rejection");
}

void table() {
    const float nan = std::numeric_limits<float>::quiet_NaN();
    std::vector<render::Draw> draws{{0, 0, 0, 3, {-1, -1, -1}, {1, 1, 1}},
                                    {0, 0, 0, 3, {1, 0, 0}, {0, 1, 1}},
                                    {0, 0, 0, 3, {nan, 0, 0}, {1, 1, 1}},
                                    {0, 0, 0, 3, {0, 0, 0}, {1, 1, 1}}};
    std::vector<cull::Bounds> t;
    require(cull::refresh(draws, 3, t) && t.size() == 4, "Build bounds");
    require(t[0].minimum.w == 0 && t[1].minimum.w == 1 && t[2].minimum.w == 1 && t[3].minimum.w == 1,
            "Keep invalid and deformed draws");
    require(std::isfinite(t[2].minimum.x), "Sanitize non-finite bounds");
    require(!cull::refresh(draws, 3, t), "Report unchanged bounds");
    draws[0].maximum.x = 2;
    require(cull::refresh(draws, 3, t) && t[0].maximum.x == 2, "Follow moving bounds");
    require(cull::refresh(draws, UINT32_MAX, t) && t[3].minimum.w == 0, "Cull without deformation");

    // In-place steady-state refresh performs zero reallocations across unchanged, mutated, and shrunk calls.
    std::vector<render::Draw> dense(256);
    for (unsigned i = 0; i < dense.size(); ++i)
        dense[i] = {i, 0, 0, 3, {-1, -1, -1}, {float(i % 7) + 1.f, 1, 1}};
    std::vector<cull::Bounds> live;
    require(cull::refresh(dense, 200, live) && live.size() == 256, "Build dense bounds");
    const auto* const stableData = live.data();
    const auto stableCap = live.capacity();
    require(!cull::refresh(dense, 200, live), "Steady-state refresh must report unchanged");
    require(live.data() == stableData && live.capacity() == stableCap, "Unchanged refresh reallocated");
    dense[128].maximum.y = 4.f;
    require(cull::refresh(dense, 200, live) && live[128].maximum.y == 4.f, "In-place single edit missed");
    require(live.data() == stableData && live.capacity() == stableCap, "In-place edit reallocated");
    require(cull::refresh(dense, 100, live) && live[100].minimum.w == 1.f && live[99].minimum.w == 0.f,
            "In-place firstSkinned shift missed");
    require(live.data() == stableData && live.capacity() == stableCap, "firstSkinned shift reallocated");
    // Negative control: corrupted NaN in existing table must be detected and repaired.
    live[5].minimum.x = nan;
    require(cull::refresh(dense, 100, live) && live[5].minimum.x == -1.f, "NaN corruption was not repaired");
    require(live.data() == stableData && live.capacity() == stableCap, "Repair reallocated");
    // Shrink in place and empty transition.
    require(cull::refresh(std::span<const render::Draw>(dense).first(64), 100, live) && live.size() == 64,
            "Shrink bounds");
    require(live.data() == stableData && live.capacity() == stableCap, "Shrink reallocated");
    require(cull::refresh({}, 0, live) && live.empty(), "Clear bounds on empty scene");
    require(!cull::refresh({}, 0, live), "Empty scene stays unchanged");
}

// Reference 8-corner visibility check without early exit, verifying exact equivalence including NaN corners.
bool visibleReference(const glm::mat4& viewProjection, const glm::mat4& world, const cull::Bounds& box,
                      float tolerance = cull::TOLERANCE) {
    if (box.minimum.w > .5f || !cull::affine(world))
        return true;
    unsigned outside = 63;
    for (unsigned i = 0; i < 8; ++i) {
        const glm::vec3 p{(i & 1) ? box.maximum.x : box.minimum.x, (i & 2) ? box.maximum.y : box.minimum.y,
                          (i & 4) ? box.maximum.z : box.minimum.z};
        const glm::vec3 w = glm::vec3(world * glm::vec4(p, 1));
        const glm::vec4 c = viewProjection * glm::vec4(w, 1);
        if (!cull::finite(glm::vec3(c)) || !std::isfinite(c.w))
            return true;
        const float m = tolerance * (std::abs(c.x) + std::abs(c.y) + std::abs(c.z) + std::abs(c.w));
        unsigned bits = 0;
        bits |= c.x < -c.w - m ? 1u : 0u;
        bits |= c.x > c.w + m ? 2u : 0u;
        bits |= c.y < -c.w - m ? 4u : 0u;
        bits |= c.y > c.w + m ? 8u : 0u;
        bits |= c.z < -m ? 16u : 0u;
        bits |= c.z > c.w + m ? 32u : 0u;
        outside &= bits;
    }
    return outside == 0;
}

void visibleEquivalence() {
    uint32_t seed = 4242;
    const render::Perspective eye{{0, 0, 0}, {0, 0, -1}, 1.f, 4.f / 3, .1f, 20.f};
    const auto vp = lens(eye);
    for (int i = 0; i < 2000; ++i) {
        glm::mat4 world(1);
        for (int c = 0; c < 3; ++c)
            for (int r = 0; r < 3; ++r)
                world[c][r] = 2 * signedUnit(seed);
        world[3] = glm::vec4(signedUnit(seed) * 15.f, signedUnit(seed) * 15.f, signedUnit(seed) * 15.f, 1);
        const glm::vec3 lo(signedUnit(seed), signedUnit(seed), signedUnit(seed));
        const auto b = box(lo, lo + glm::vec3(2 * unit(seed), 2 * unit(seed), 2 * unit(seed)));
        require(cull::visible(vp, world, b) == visibleReference(vp, world, b),
                "Early-exit visible() diverged from 8-corner reference");
    }
    // Partial NaN: corner 0 inside vs outside while maximum.z is NaN; both must return true.
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const auto nanInside = box({-.5f, -.5f, -5.5f}, {.5f, .5f, nan});
    const auto nanOutside = box({-50.f, -50.f, 5.f}, {-40.f, -40.f, nan});
    require(cull::visible(vp, glm::mat4(1), nanInside) == visibleReference(vp, glm::mat4(1), nanInside) &&
                cull::visible(vp, glm::mat4(1), nanInside),
            "Partial NaN inside box diverged");
    require(cull::visible(vp, glm::mat4(1), nanOutside) == visibleReference(vp, glm::mat4(1), nanOutside) &&
                cull::visible(vp, glm::mat4(1), nanOutside),
            "Partial NaN outside box diverged");
}

void planning() {
    const std::vector<render::Draw> draws{{0, 0, 0, 3, {}, {}},
                                          {0, 0, 0, 3, {}, {}},
                                          {0, 0, 0, 3, {}, {}},
                                          {0, 1, 3, 6, {}, {}},
                                          {0, 0, 0, 3, {}, {}}};
    const std::vector<unsigned> ids{0, 1, 2, 3, 4};
    cull::Plan plan;
    require(plan.build(draws, ids, true, 5), "Plan instance runs");
    const auto& c = plan.commands;
    require(c.size() == 3 && c[0].id == 0 && c[0].count == 3 && c[1].id == 3 && c[1].count == 1 &&
                c[1].firstIndex == 3 && c[1].indexCount == 6 && c[2].id == 4,
            "Merge only adjacent identical draws");
    require(plan.runs.size() == 3 && plan.runs[0].material == 0 && plan.runs[1].material == 1 &&
                plan.runs[2].material == 0 && plan.runs[1].first == 1 && plan.runs[2].count == 1,
            "Bind each material run once");
    require(plan.build(draws, ids, false, 5) && c.size() == 5 && plan.runs.size() == 3 &&
                plan.runs[0].count == 3,
            "One command per draw without runs");
    const std::vector<unsigned> holes{0, 2};
    require(plan.build(draws, holes, true, 5) && c.size() == 2 && c[0].count == 1 && plan.runs.size() == 1,
            "Never span a culling hole");
    require(plan.build(draws, {}, false, 5) && c.empty() && plan.runs.empty(), "Empty pass");
    require(!plan.build(draws, std::vector<unsigned>(6, 0), false, 5), "Overflow requests the host path");
    throws<std::out_of_range>([&] { plan.build(draws, std::vector<unsigned>{9}, false, 5); },
                              "Reject a bad ID");
}

void scheduling() {
    using gpu::passes::Cull;
    std::vector<render::Draw> draws(3, {0, 0, 6, 3, {-.5f, -.5f, 0}, {.5f, .5f, 1}});
    const auto uploaded = draws;
    const std::array<unsigned, 3> ids{0, 1, 2};
    unsigned warnings = 0;
    Cull selection;
    const auto prepare = [&](std::span<const unsigned> opaque, bool available = true) {
        return selection.prepare(draws, uploaded, opaque, UINT32_MAX, 3, false, available, [&] { ++warnings; });
    };
    require(!prepare(ids, false) && !warnings, "Missing first-instance support uses host culling");
    const std::vector<render::Instance> instances(3);
    const glm::mat4 vp(1);
    require(std::ranges::equal(selection.survivors(vp, instances, ids), ids), "Host selection order");
    const auto initial = selection.revision;
    const std::array<unsigned, 4> duplicates{2, 1, 2, 1};
    require(!prepare(duplicates) && !prepare(duplicates) && warnings == 1, "Over-capacity fallback warns once");
    require(prepare(ids) && selection.revision == initial, "Unchanged bounds survive the fallback");
    const Cull::Buffers room{96, 48, 72};
    const auto dx = selection.dispatch(vp, cull::ROOT_ID, 3, room);
    require(dx.groups == 1 && dx.params.info == glm::uvec4(3, 6, 1, 3) && dx.boundsBytes == 96 &&
                dx.commandBytes == 48 && dx.argumentBytes == 72, "Root ID indirect writes");
    auto split = Cull::Buffers{96, 48, 60};
    const auto plain = [&] { return selection.dispatch(vp, cull::FIRST_INSTANCE_ID, 3, split); };
    for (auto* capacity : {&split.bounds, &split.commands, &split.arguments}) {
        --*capacity;
        throws<std::invalid_argument>([&] { (void)plain(); }, "A short buffer must fail before upload");
        ++*capacity;
    }
    throws<std::invalid_argument>([&] { (void)selection.dispatch(vp, cull::ROOT_ID, 3, split); }, "Wrong stride");
    throws<std::invalid_argument>([&] { (void)selection.dispatch(vp, cull::ROOT_ID, 2, room); }, "Short instances");
    draws[1].maximum.x = 2;
    draws[1].firstIndex = 99;
    require(prepare(ids) && selection.revision != initial && selection.table[1].maximum.x == 2 &&
                selection.plan.commands[1].firstIndex == 6, "Retry refreshes bounds but retains uploaded indices");
    const auto retry = plain();
    require(retry.groups == 1 && retry.argumentBytes == 60 && retry.params.info == glm::uvec4(3, 5, 2, 3),
            "First-instance indirect writes");
    require(!prepare(ids, false) && selection.plan.commands.empty() && selection.plan.runs.empty(),
            "Unavailable culler discarded stale indirect commands");
    require(prepare({}) && !plain().groups && !plain().argumentBytes, "Empty selection has no dispatch");
    draws.pop_back();
    throws<std::invalid_argument>([&] { prepare({}); }, "Changed topology invalidates the plan");
}

// The dispatch shared by all three APIs, recorded without a GPU.
void recording() {
    using Gpu = gpu::test::Recorded;
    using Pass = gpu::passes::CullPass<Gpu>;
    render::Scene scene;
    scene.draws.assign(70, {0, 0, 0, 3, {-.5f, -.5f, 0}, {.5f, .5f, 1}});
    std::vector<unsigned> ids(70);
    for (unsigned i = 0; i < 70; ++i)
        ids[i] = i;
    const std::vector<render::Instance> instances(70);
    const glm::mat4 vp(1);
    const auto prepare = [&](Pass& pass, std::span<const unsigned> opaque) { return pass.prepare(scene.draws, opaque, UINT32_MAX, false); };

    Gpu card;
    Pass off;
    require(!off.enabled() && !off.arguments(), "A culler that nobody turned on");
    throws<std::logic_error>([&] { (void)prepare(off, ids); }, "Culling needs its option");
    Pass host;
    host.create(card, scene, cull::FIRST_INSTANCE_ID, {.missing = "No indirect draws"});
    require(host.enabled() && !host.arguments() && !prepare(host, ids) && !card.alive() && !card.kernels, "The processor's choice takes no memory");
    require(std::ranges::equal(host.survivors(vp, instances, ids), ids), "It keeps what shows");
    require(host.reason() == std::string_view("No indirect draws") && !*off.reason(), "It says why");

    // An unsupported or empty scene is not a failed allocation. A missing GPU capability is reported first,
    // because it is permanent.
    const auto why = [](std::size_t draws, const cull::Limits& limits) { return std::string_view(cull::obstacle(draws, limits) ? cull::obstacle(draws, limits) : ""); };
    constexpr auto none = "The scene has no draws", many = "The scene has more draws than the GPU can cull";
    require(why(0, {}) == none && why(1, {}).empty() && why(cull::MAX_COMMANDS, {}).empty() && why(std::size_t(cull::MAX_COMMANDS) + 1, {}) == many,
            "From one draw to the most of a dispatch");
    require(why(128, {.groups = 2}).empty() && why(129, {.groups = 2}) == many, "The groups of a smaller card");
    require(why(10, {.bytes = 10 * sizeof(render::Instance)}).empty() && why(11, {.bytes = 10 * sizeof(render::Instance)}) == many, "Its buffers");
    require(why(0, {.missing = "Nothing"}) == "Nothing" && why(70, {.missing = "Nothing"}) == "Nothing", "What it lacks");

    Pass pass, nothing, large;
    const render::Scene empty;
    nothing.create(card, empty, cull::ROOT_ID, {});
    large.create(card, scene, cull::ROOT_ID, {.groups = 1});
    require(nothing.enabled() && nothing.reason() == std::string_view(none) && large.enabled() && large.reason() == std::string_view(many) && !card.alive() &&
                !card.kernels,
            "Both take nothing");
    require(!nothing.prepare({}, {}, UINT32_MAX, false) && nothing.survivors(vp, {}, {}).empty() && !prepare(large, ids) &&
                std::ranges::equal(large.survivors(vp, instances, ids), ids),
            "The processor chooses");
    for (int buffer = 1; buffer <= 3; ++buffer) {
        card.refuse = buffer;
        throws<std::runtime_error>([&] { pass.create(card, scene, cull::ROOT_ID, {}); }, "No memory");
        require(!pass.enabled(), "A refusal leaves the culler off");
    }
    pass.create(card, scene, cull::ROOT_ID, {});
    require(pass.enabled() && !*pass.reason() && pass.argumentBytes() == 70 * 24 && card.world->items.at(pass.arguments()->id).bytes == 70 * 24 && card.alive() == 3,
            "Three buffers, one of them with an ID beside the counts of each draw");

    const auto frame = [&](std::span<const unsigned> opaque, int upload, bool lost = false) {
        require(prepare(pass, opaque), "The graphics card culls");
        Gpu::Recorder recorder(card);
        pass.record(card, recorder, vp, {.id = upload}, instances.size());
        recorder.done();
        const auto count = pass.arguments()->id;
        require(opaque.empty() || card.world->items.at(count).parts[0].state == gpu::rhi::State::arguments, "The draws can take their counts");
        if (lost)
            card.abandon();
        else
            pass.submitted(), card.next();
        return recorder.work;
    };
    const auto first = frame(ids, -1);
    require(first.size() == 2 && first[0].kernel == "load" && first[0].pieces.at(0).size == 70 * sizeof(cull::Bounds) && first[1].kernel == "cull",
            "The bounds come first");
    const auto& work = first[1];
    cull::Params sent{};
    std::memcpy(&sent, work.constants.data(), work.constants.size());
    require(work.groups.x == 2 && work.reads.at(0) == -1 && work.reads.at(1) == first[0].writes.at(0) && work.writes == std::vector{pass.arguments()->id} &&
                work.constants.size() == 96 && sent.info == glm::uvec4(70, 6, 1, 70) && sent.tune.x == cull::TOLERANCE,
            "One dispatch for 70 draws");
    for (unsigned i = 1; i < Gpu::flights; ++i)
        (void)frame(ids, -1);
    const auto fills = card.fills;
    for (unsigned i = 0; i < 4; ++i)
        require(frame(ids, -1).size() == 1, "Bounds that did not change stay");
    scene.draws[3].maximum.x = 2;
    require(frame(ids, -1).size() == 2 && frame(ids, -1).size() == 1 && card.fills == fills, "Changed bounds come once and bind nothing again");
    (void)frame(ids, -2);
    require(card.fills == fills + 1, "Another upload is bound");

    // When the bounds have no memory or the command list is not executed, the next frame uploads them again.
    scene.draws[4].maximum.y = 2;
    card.unstaged = 1;
    throws<std::runtime_error>([&] { (void)frame(ids, -1); }, "No memory for the bounds");
    card.abandon();
    require(frame(ids, -1, true).size() == 2 && frame(ids, -1).size() == 2 && frame(ids, -1).size() == 1, "The bounds of a list that was given up come again");
    require(frame({}, -1).empty(), "Nothing opaque, nothing to do");
}

void kernel() {
    const render::Perspective eye{{0, 0, 0}, {0, 0, -1}, 1.f, 4.f / 3, .1f, 20.f};
    const auto vp = lens(eye);
    std::vector<render::Instance> instances(4);
    instances[0].world = at({0, 0, -5});
    instances[1].world = at({0, 0, 5});
    instances[2].world = at({0, 0, 5});
    instances[3].world = at({0, 0, -5});
    const std::vector<cull::Bounds> bounds(4, box(glm::vec3(-.5f), glm::vec3(.5f)));
    const std::vector<cull::Command> commands{{0, 1, 0, 3}, {1, 2, 3, 3}, {2, 2, 6, 3}, {3, 5, 9, 3}};
    std::vector<uint32_t> args(commands.size() * cull::ROOT_STRIDE, 99);
    cull::execute(cull::params(vp, commands.size(), cull::ROOT_ID, instances.size()), instances, bounds,
                  commands, args);
    const std::vector<uint32_t> root{0, 3, 1, 0, 0, 0, 1, 3, 0, 3, 0, 0, 2, 3, 2, 6, 0, 0, 3, 3, 5, 9, 0, 0};
    require(args == root, "Root layout keeps culled slots with zero instances");
    args.assign(commands.size() * cull::WEB_STRIDE, 99);
    cull::execute(cull::params(vp, commands.size(), cull::FIRST_INSTANCE_ID, instances.size()), instances,
                  bounds, commands, args);
    const std::vector<uint32_t> web{3, 1, 0, 0, 0, 3, 0, 3, 0, 1, 3, 2, 6, 0, 2, 3, 5, 9, 0, 3};
    require(args == web, "WebGPU layout passes the draw ID as firstInstance");
    throws<std::invalid_argument>([&] { (void)cull::params(vp, 1, 3, 4); }, "Reject a mixed layout");
    throws<std::invalid_argument>(
        [&] { (void)cull::params(vp, size_t(cull::MAX_COMMANDS) + 1, cull::ROOT_ID, 4); },
        "Reject too many commands");
    throws<std::invalid_argument>(
        [&] {
            cull::execute(cull::params(vp, 4, cull::ROOT_ID, 4), instances, bounds, commands,
                          std::span(args).first(4));
        },
        "Reject a short argument buffer");
    require(cull::groups(0) == 0 && cull::groups(1) == 1 && cull::groups(64) == 1 && cull::groups(65) == 2,
            "Dispatch size");
    std::vector<unsigned> kept;
    const std::vector<unsigned> ids{3, 1, 0, 2};
    cull::filter(vp, instances, bounds, ids, kept);
    require(kept == std::vector<unsigned>{3, 0}, "Host fallback keeps order");
}

// Renderer packets with and without gpuDriven. The GPU set covers the CPU set
// for translated boxes and every box with a visible sample.
void packets() {
    render::Scene scene;
    scene.vertices.resize(3);
    scene.vertices[0].position = {-.5f, -.5f, 0};
    scene.vertices[1].position = {.5f, -.5f, 0};
    scene.vertices[2].position = {0, .5f, 0};
    scene.indices = {0, 1, 2};
    scene.materials.resize(1);
    constexpr unsigned count = 24;
    for (unsigned i = 0; i < count; ++i) {
        const float a = 2 * std::numbers::pi_v<float> * float(i) / count;
        scene.nodes.push_back({"", -1, at({8 * std::sin(a), 0, -8 * std::cos(a)})});
        scene.draws.push_back({i, 0, 0, 3, {-.5f, -.5f, 0}, {.5f, .5f, 0}});
    }
    scene.updateWorld();
    for (const float turn : {0.f, 2.f}) {
        render::ViewInput input{
            .camera =
                render::Perspective{{0, 0, 0}, {std::sin(turn), 0, -std::cos(turn)}, 1.f, 4.f / 3, .1f, 20.f},
            .width = 320,
            .height = 240};
        render::Renderer<> direct(scene), driven(scene);
        const auto& cpu = direct.prepare(input);
        input.gpuDriven = true;
        const auto& gpu = driven.prepare(input);
        require(gpu.gpuDriven && gpu.opaque.size() == count, "Indirect packets carry every eligible ID");
        std::vector<cull::Bounds> bounds;
        cull::refresh(scene.draws, UINT32_MAX, bounds);
        cull::Plan plan;
        require(plan.build(scene.draws, gpu.opaque, scene.instanceRuns, count), "Plan the packet");
        std::vector<uint32_t> args(plan.commands.size() * cull::WEB_STRIDE);
        cull::execute(cull::params(gpu.view.viewProjection, plan.commands.size(), cull::FIRST_INSTANCE_ID,
                                   gpu.instances.size()),
                      gpu.instances, bounds, plan.commands, args);
        std::vector<bool> kept(count);
        unsigned culled = 0;
        for (size_t i = 0; i < plan.commands.size(); ++i) {
            kept[plan.commands[i].id] = args[i * cull::WEB_STRIDE + 1] != 0;
            culled += kept[plan.commands[i].id] ? 0 : 1;
        }
        for (const auto id : cpu.opaque)
            require(kept[id], "GPU culling dropped a draw the CPU baseline kept");
        uint32_t seed = 99;
        for (unsigned id = 0; id < count; ++id)
            require(kept[id] || !seen(gpu.view.viewProjection, gpu.instances[id].world, bounds[id], seed),
                    "GPU culling dropped a visible draw");
        require(culled > count / 2, "Cull draws outside the view");
        // Deformed tails stay resident whatever the camera does.
        cull::refresh(scene.draws, count - 4, bounds);
        cull::execute(cull::params(gpu.view.viewProjection, plan.commands.size(), cull::FIRST_INSTANCE_ID,
                                   gpu.instances.size()),
                      gpu.instances, bounds, plan.commands, args);
        for (size_t i = 0; i < plan.commands.size(); ++i)
            if (plan.commands[i].id >= count - 4)
                require(args[i * cull::WEB_STRIDE + 1] != 0, "Keep deformed draws");
    }
}
} // namespace

int main() {
    try {
        predicate();
        nearPlane();
        sweep();
        table();
        visibleEquivalence();
        planning();
        scheduling();
        recording();
        kernel();
        packets();
    } catch (const std::exception& e) {
        std::fprintf(stderr, "cull tests failed. %s\n", e.what());
        return 1;
    }
    std::puts("cull tests passed");
    return 0;
}
