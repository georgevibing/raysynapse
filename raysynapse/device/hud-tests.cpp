// CPU contract for display targets and HUD composition. No device required.
#include "device.hpp"
#include "hud.hpp"
#include "passes/hud.hpp"
#include "tests/passes/recorded.hpp"
#include <array>
#include <cstdio>
#include <cstring>
#include <limits>
#include <string>
#include <typeinfo>

namespace {
using namespace raysynapse;
using gpu::Hud;
using gpu::HudQuad;
using gpu::RenderTarget;

int failures = 0;

void check(bool condition, const char* label) {
    if (!condition) {
        std::fprintf(stderr, "FAILED: %s\n", label);
        ++failures;
    }
}

template <class E, class F> void rejects(F&& f, const char* label) {
    try {
        f();
        check(false, label);
    } catch (const std::exception& e) {
        check(typeid(e) == typeid(E), label);
    } catch (...) {
        check(false, label);
    }
}

template <class E, class F>
void rejectsWith(F&& f, std::string_view required, std::string_view forbidden, const char* label) {
    try {
        f();
        check(false, label);
    } catch (const std::exception& e) {
        const std::string_view msg = e.what();
        check(typeid(e) == typeid(E) && msg.find(required) != std::string_view::npos &&
                  (forbidden.empty() || msg.find(forbidden) == std::string_view::npos),
              label);
    } catch (...) {
        check(false, label);
    }
}

void records() {
    Hud hud;
    hud.rect({1, 2, 3, 4}, {.1f, .2f, .3f, .5f});
    hud.sprite(7, {0, 0, 8, 8}, {.25f, .5f, .5f, .25f});
    hud.target(2, {10, 20, 640, 360});
    const auto quads = hud.quads();
    check(hud.size() == 3 && !hud.empty(), "three quads");
    check(quads[0].mode == 0 && quads[0].source == HudQuad::none && quads[0].rect == glm::vec4(1, 2, 3, 4) &&
              quads[0].color == glm::vec4(.1f, .2f, .3f, .5f),
          "solid record");
    check(quads[1].mode == HudQuad::textured && quads[1].source == 7 &&
              quads[1].uv == glm::vec4(.25f, .5f, .5f, .25f) && quads[1].color == glm::vec4(1),
          "sprite record");
    check(quads[2].mode == (HudQuad::textured | HudQuad::opaque) && quads[2].source == (HudQuad::feed | 2) &&
              quads[2].uv == glm::vec4(0, 0, 1, 1),
          "target record");
    hud.rect({5, 5, 0, 9}, glm::vec4(1));
    check(hud.size() == 3, "zero area dropped");
    hud.clear();
    check(hud.empty() && hud.batches() == 0, "clear empties");
}

void text() {
    Hud hud;
    hud.text(3, "A\nB C", {100, 50}, {8, 16});
    const auto quads = hud.quads();
    check(quads.size() == 3, "newline and space emit no quads");
    check(quads[0].rect == glm::vec4(100, 50, 8, 16) &&
              quads[0].uv == glm::vec4(1.f / 16, 4.f / 16, 1.f / 16, 1.f / 16),
          "first glyph cell");
    check(quads[1].rect == glm::vec4(100, 66, 8, 16), "newline returns to origin");
    check(quads[2].rect == glm::vec4(116, 66, 8, 16), "space advances");
    check(hud.batches() == 1, "one atlas batch");
    const std::string overflow(Hud::capacity + 1, 'x');
    rejects<std::length_error>([&] { hud.text(3, overflow, {0, 0}, {1, 1}); }, "text capacity");
    check(hud.size() == 3, "failed text leaves earlier quads");
    rejects<std::invalid_argument>([&] { hud.text(3, "x", {0, 0}, {0, 8}); }, "zero glyph size");
    rejects<std::invalid_argument>([&] { hud.text(3, "x", {0, 0}, {8, 8}, {2, 0, 0, 1}); }, "text colour");
}

void clipping() {
    Hud hud;
    hud.clip({5, 0, 10, 10}).sprite(0, {0, 0, 10, 10});
    check(hud.size() == 1 && hud.quads()[0].rect == glm::vec4(5, 0, 5, 10) &&
              hud.quads()[0].uv == glm::vec4(.5f, 0, .5f, 1),
          "clip trims rect and UV");
    hud.sprite(0, {-20, -20, 10, 10});
    check(hud.size() == 1, "fully clipped quad dropped");
    hud.unclip().sprite(0, {-20, -20, 10, 10});
    check(hud.size() == 2, "unclip restores");
    hud.clip({0, 0, 1, 1});
    hud.clear();
    hud.rect({100, 100, 4, 4}, glm::vec4(1));
    check(hud.size() == 1, "clear resets the clip");
}

// Rotation, angular sweep and rounded corners. The shader evaluates the shape, so the whole box and the
// clip reach it.
void styles() {
    const glm::vec4 box{20, 30, 40, 10}, uv{.25f, .5f, .5f, .25f}, all{0, 0, 1, 1}, white(1);
    Hud hud;
    hud.rect(box, white).sprite(1, box).target(0, box);
    hud.rect(box, white, {}).sprite(1, box, all, white, {}).target(0, box, all, white, {});
    for (int i = 0; i < 3; ++i) {
        const auto &q = hud.quads()[size_t(i)], &same = hud.quads()[size_t(i) + 3];
        check(!(q.mode & HudQuad::shaped) && q.add == 0 && q.turn == 0 && q.sweep == 1 && q.corner == 0, "plain style");
        check(q.rect == same.rect && q.uv == same.uv && q.mode == same.mode && q.source == same.source &&
                  q.add == same.add && q.bounds == same.bounds,
              "the default style changes nothing");
    }
    hud.clear();
    // Additive blending alone keeps the quad on the ordinary path, clipped by the CPU.
    hud.clip({30, 0, 1000, 1000}).sprite(1, box, uv, white, {.add = .25f});
    check(hud.quads()[0].add == .25f && !(hud.quads()[0].mode & HudQuad::shaped) &&
              hud.quads()[0].rect == glm::vec4(30, 30, 30, 10),
          "added light is trimmed like any quad");
    hud.clear();
    hud.clip({30, 32, 12, 100});
    hud.sprite(1, box, uv, white, {.turn = .5f}).rect(box, white, {.sweep = .25f}).rect(box, white, {.corner = 5});
    check(hud.size() == 3, "three shapes");
    for (const auto& q : hud.quads())
        check((q.mode & HudQuad::shaped) && q.rect == box && q.bounds == glm::vec4(30, 32, 42, 132),
              "a shape keeps its box and carries the clip");
    check(hud.quads()[0].uv == uv && hud.quads()[0].turn == .5f && hud.quads()[1].sweep == .25f &&
              hud.quads()[2].corner == 5,
          "style record");
    check(hud.batches() == 1, "a style does not split a batch");
    hud.unclip().rect(box, white, {.corner = 5});
    check(hud.quads()[3].bounds.x < -1e6f && hud.quads()[3].bounds.w > 1e6f, "no clip, no limit");
    hud.clear();
    hud.rect(box, white, {.sweep = 0}).sprite(1, box, uv, white, {.sweep = 0});
    check(hud.empty(), "a sweep of zero draws nothing");
    // The box misses the clip, but its turned corner may not.
    hud.clip({38, 0, 4, 28}).rect(box, white, {.corner = 5}).rect(box, white, {.turn = 1.57f});
    check(hud.size() == 2, "a shape that may reach into the clip is kept");
    hud.clear();
    hud.clip({200, 0, 10, 100}).rect(box, white, {.turn = 1}).rect(box, white, {.corner = 5});
    hud.clip({30, 30, 0, 10}).rect(box, white, {.turn = 1});
    check(hud.empty(), "shapes outside the clip are dropped");
    const float nan = std::numeric_limits<float>::quiet_NaN(), infinity = std::numeric_limits<float>::infinity();
    for (const gpu::HudStyle bad :
         {gpu::HudStyle{.add = -.1f}, {.add = 1.1f}, {.add = nan}, {.turn = nan}, {.turn = infinity}, {.turn = -2e4f},
          {.sweep = -.1f}, {.sweep = 1.1f}, {.sweep = nan}, {.corner = -1}, {.corner = nan}, {.corner = infinity}}) {
        rejectsWith<std::invalid_argument>([&] { hud.rect(box, white, bad); }, "HudStyle", "", "invalid style");
        rejects<std::invalid_argument>([&] { hud.sprite(1, box, uv, white, bad); }, "invalid sprite style");
        rejects<std::invalid_argument>([&] { hud.target(0, box, uv, white, bad); }, "invalid target style");
    }
    check(hud.empty(), "rejected styles add nothing");
}

void invalid() {
    Hud hud;
    const float nan = std::numeric_limits<float>::quiet_NaN();
    rejects<std::invalid_argument>([&] { hud.rect({0, 0, -1, 1}, glm::vec4(1)); }, "negative size");
    rejects<std::invalid_argument>([&] { hud.rect({nan, 0, 1, 1}, glm::vec4(1)); }, "NaN rect");
    rejects<std::invalid_argument>([&] { hud.rect({0, 0, 1, 1}, {0, 0, 0, 1.5f}); }, "alpha above one");
    rejects<std::invalid_argument>([&] { hud.sprite(0, {0, 0, 1, 1}, {0, nan, 1, 1}); }, "NaN UV");
    rejects<std::invalid_argument>([&] { hud.sprite(HudQuad::feed, {0, 0, 1, 1}); }, "texture index range");
    rejects<std::invalid_argument>(
        [&] {
            hud.target(unsigned(gpu::maxTargets), {0, 0, 1, 1});
        },
        "target range");
    rejects<std::invalid_argument>([&] { hud.clip({0, 0, -1, 1}); }, "negative clip");
    // This ID would alias the untextured source key and skip target validation.
    static_assert((HudQuad::feed | 0x7fffffffu) == HudQuad::none);
    rejects<std::invalid_argument>([&] { hud.target(0x7fffffffu, {0, 0, 1, 1}); }, "target ID aliasing none");
    rejects<std::invalid_argument>(
        [&] {
            hud.text(0, "", {0, 0}, {8, 8}, {2, 0, 0, 1});
        },
        "empty text colour");
    check(hud.empty(), "rejected calls add nothing");
}

void extremes() {
    Hud hud;
    hud.rect({0, 0, 1, 1}, glm::vec4(1));
    const float big = std::numeric_limits<float>::max();
    rejects<std::invalid_argument>([&] { hud.rect({big, 0, 1, 1}, glm::vec4(1)); }, "extreme position");
    rejects<std::invalid_argument>([&] { hud.rect({0, 0, 1, big}, glm::vec4(1)); }, "extreme size");
    rejects<std::invalid_argument>([&] { hud.sprite(0, {0, 0, 1, 1}, {0, 0, big, 1}); }, "extreme UV");
    rejects<std::invalid_argument>([&] { hud.text(0, "x", {-big, 0}, {8, 8}); }, "extreme text origin");
    // Each component is in range, but the far edge is not.
    rejects<std::invalid_argument>([&] { hud.rect({6e7f, 0, 6e7f, 1}, glm::vec4(1)); }, "extreme endpoint");
    // The first glyph fits and the second does not, so the whole call rolls back.
    rejects<std::invalid_argument>([&] { hud.text(0, "AB", {0, 0}, {6e7f, 8}); }, "text past the limit");
    check(hud.size() == 1, "extreme coordinates add no quads");
}

void batching() {
    Hud hud;
    const glm::vec4 box{0, 0, 4, 4};
    hud.rect(box, glm::vec4(1)).sprite(0, box).rect(box, glm::vec4(1)).sprite(0, box);
    hud.sprite(1, box).target(0, box).rect(box, glm::vec4(1));
    struct Batch {
        size_t first, count;
        uint32_t source;
    };
    std::vector<Batch> seen;
    Hud::forEachBatch(hud.quads(), [&](size_t first, size_t count, uint32_t source) {
        seen.push_back({first, count, source});
    });
    check(hud.batches() == 3 && seen.size() == 3, "untextured quads join neighbours");
    check(seen[0].first == 0 && seen[0].count == 4 && seen[0].source == 0, "first batch");
    check(seen[1].first == 4 && seen[1].count == 1 && seen[1].source == 1, "second batch");
    check(seen[2].first == 5 && seen[2].count == 2 && seen[2].source == (HudQuad::feed | 0), "feed batch");
    hud.clear();
    hud.rect(box, glm::vec4(1)).rect(box, glm::vec4(1));
    check(hud.batches() == 1, "solid only is one batch");
}

void targets() {
    using gpu::detail::validateTargets;
    const std::vector<RenderTarget> good{{640, 360, 2}, {1280, 720}};
    validateTargets(good, 3, 16384);
    validateTargets({}, 0, 16384);
    check(good[0] == RenderTarget{640, 360, 2} && good[1].material == UINT32_MAX, "target defaults");
    const std::vector<RenderTarget> many(gpu::maxTargets + 1, RenderTarget{8, 8});
    rejects<std::length_error>([&] { validateTargets(many, 1, 16384); }, "target count");
    rejects<std::invalid_argument>(
        [&] {
            validateTargets(std::vector<RenderTarget>{{0, 8}}, 1, 16384);
        },
        "zero extent");
    rejects<std::invalid_argument>(
        [&] {
            validateTargets(std::vector<RenderTarget>{{9000, 8}}, 1, 8192);
        },
        "device extent");
    // The list has no pixel limit of its own. The images are charged in bytes against the memory of the device.
    validateTargets(std::vector<RenderTarget>{{8192, 4096}, {8192, 4096}}, 1, 16384);
    using gpu::detail::requireTargets;
    using gpu::detail::targetBudget;
    requireTargets(targetBudget, {});
    requireTargets(targetBudget, 0);
    requireTargets(targetBudget + 1, targetBudget + 1);
    rejects<std::length_error>([&] { requireTargets(targetBudget + 1, {}); }, "fixed budget without a report");
    rejects<std::length_error>([&] { requireTargets(targetBudget + 2, targetBudget + 1); }, "free memory");
    try {
        requireTargets(targetBudget + 1, {});
    } catch (const std::length_error& error) {
        check(std::string(error.what()).starts_with("The render targets need 769 MiB of GPU memory and 768 MiB are available. "),
              "the refusal names both sizes");
        check(!std::string(error.what()).contains("window"), "the refusal names a window that holds nothing");
    }
    try {
        requireTargets(targetBudget + 1, {}, (633u << 20) - 5);
    } catch (const std::length_error& error) {
        const std::string text = error.what();
        check(text.contains("of the window use 633 MiB") && text.contains("Config::reservedMiB") && text.ends_with("stay in use"),
              "the refusal names the memory of the window and how to free it");
    }
    check(gpu::detail::optionalShare(4096) == 3072 && !gpu::detail::optionalShare(3), "optional images leave a quarter free");
    rejects<std::invalid_argument>(
        [&] {
            validateTargets(std::vector<RenderTarget>{{8, 8, 3}}, 3, 16384);
        },
        "material range");
    rejects<std::invalid_argument>(
        [&] {
            validateTargets(std::vector<RenderTarget>{{8, 8, 1}, {16, 16, 1}}, 3, 16384);
        },
        "material reuse");
}

void clearHints() {
    using gpu::detail::validateTargets;
    const auto validate = [](glm::vec4 hint, unsigned material = UINT32_MAX) {
        validateTargets(std::vector<RenderTarget>{{8, 8, material, hint}}, 1, 16384);
    };
    check(RenderTarget{8, 8}.clearHint == gpu::Lighting{}.clear, "default hint matches Lighting");
    validate(RenderTarget{}.clearHint);
    validate(glm::vec4(0));
    validate(glm::vec4(1));
    validate({1, 0, 0, 1}, 0);
    check(RenderTarget{8, 8, 0, {1, 0, 0, 1}} == RenderTarget{8, 8, 0, {0, 0, 1, 1}},
          "a hint change keeps the target");
    check(RenderTarget{8, 8, 0} != RenderTarget{8, 9, 0} && RenderTarget{8, 8, 0} != RenderTarget{9, 8, 0} &&
              RenderTarget{8, 8, 0} != RenderTarget{8, 8},
          "size and material changes replace the target");
    constexpr float infinity = std::numeric_limits<float>::infinity();
    for (const float bad : {std::numeric_limits<float>::quiet_NaN(), infinity, -infinity, -.001f, 1.001f,
                            std::numeric_limits<float>::max()})
        for (int channel = 0; channel < 4; ++channel) {
            glm::vec4 hint(.5f);
            hint[channel] = bad;
            rejects<std::invalid_argument>([&] { validate(hint); }, "invalid clear hint");
            rejects<std::invalid_argument>([&] { validate(hint, 0); }, "invalid monitor clear hint");
        }
}

void sources() {
    using namespace gpu::detail;
    check(hudMode(render::Format::rgba8) == hudLinear && hudMode(render::Format::srgb8) == hudSrgb &&
              hudMode(render::Format::bc7) == hudLinear && hudMode(render::Format::bc7srgb) == hudSrgb &&
              hudMode(render::Format::astc4x4) == hudLinear && hudMode(render::Format::astc4x4srgb) == hudSrgb &&
              hudMode(render::Format::etc2) == hudLinear && hudMode(render::Format::etc2srgb) == hudSrgb &&
              hudMode(render::Format::rgba16f) == hudUnsupported &&
              hudMode(render::Format::uastc) == hudUnsupported,
          "format modes");
    const std::vector<render::Format> textures{render::Format::rgba8, render::Format::srgb8, render::Format::rgba16f};
    const glm::vec4 box{0, 0, 4, 4};
    const auto draw = [&](auto&& add, std::span<const uint8_t> targets) {
        Hud next;
        add(next);
        checkHud(next.quads(), textures, targets);
    };
    draw([&](Hud& h) { h.sprite(0, box).sprite(1, box); }, {});
    rejectsWith<std::invalid_argument>(
        [&] { draw([&](Hud& h) { h.sprite(2, box); }, {}); },
        "HUD sprite cannot sample texture format rgba16f; HUD sprites need an 8-bit UNORM or block-compressed scene texture", "Stage::sync",
        "unsupported format message");
    rejectsWith<std::invalid_argument>(
        [&] { draw([&](Hud& h) { h.sprite(3, box); }, {}); },
        "HUD sprite references texture 3, which this pipeline has not received yet; call Stage::sync before setHud",
        "8-bit UNORM", "unsynced texture message");
    const std::vector<uint8_t> pending{0}, ready{1};
    rejects<std::logic_error>([&] { draw([&](Hud& h) { h.target(0, box); }, pending); }, "unrendered target");
    rejects<std::invalid_argument>([&] { draw([&](Hud& h) { h.target(1, box); }, ready); }, "missing target");
    draw([&](Hud& h) { h.target(0, box); }, ready);
    rejectsWith<std::invalid_argument>([&] { draw([&](Hud& h) { h.target(3, box); }, ready); }, "render target 3", "",
                                       "missing target is named");
    rejectsWith<std::logic_error>([&] { draw([&](Hud& h) { h.target(0, box); }, pending); }, "render target 0", "",
                                  "unrendered target is named");
}

// Render targets drawn in the same frame as the window, as Pipeline::renderTo, draw and present use them.
void frames() {
    using gpu::detail::Batch;
    const glm::vec4 box{0, 0, 4, 4};
    Hud hud;
    check(Batch::shown(hud.quads()) == 0, "an empty HUD shows no target");
    hud.rect(box, glm::vec4(1)).sprite(2, box).target(1, box).target(15, box).target(1, box);
    check(Batch::shown(hud.quads()) == (1u << 1 | 1u << 15), "targets a HUD shows");

    Batch batch;
    batch.require(0);
    check(!batch && batch.end() == 0, "a window without targets has nothing to end");
    rejectsWith<std::invalid_argument>([&] { batch.require(1); }, "render target 0", "", "no target is declared");

    batch.configure(3);
    rejectsWith<std::logic_error>([&] { batch.require(1u << 1); }, "render target 1", "", "a target without a picture");
    check(!batch, "a rejected HUD opens no batch");
    batch.add(1);
    check(bool(batch), "a drawn view opens the batch");
    batch.require(1u << 1);
    rejectsWith<std::logic_error>([&] { batch.require(1u << 1 | 1u << 2); }, "render target 2", "", "one of two is not drawn");
    rejectsWith<std::invalid_argument>([&] { batch.require(1u << 1 | 1u << 3); }, "render target 3", "", "one of two is missing");
    check(bool(batch), "a rejected HUD keeps the recorded views");
    batch.add(0);
    batch.add(1);
    const auto open = batch.frame();
    check(batch.end() == 3u && !batch, "the targets of this frame go on, the others start again");
    check(batch.frame() != open, "the next view belongs to another window frame");
    batch.add(0);
    const auto refused = batch.frame();
    batch.refused();
    check(batch && batch.drawn(0) && batch.frame() != refused, "a refused window keeps its targets but not their pose");
    check(batch.end() == 1u, "the retry closes the same targets");

    // The menu is closed for a frame and shows its last image again.
    batch.require(1u << 0 | 1u << 1);
    check(batch.end() == 0, "a frame without targets restarts all of them");
    batch.require(1u << 0);

    // A view that is still being prepared holds the window. Omitting a required view remains an error.
    batch.configure(2);
    check(!batch.holds(0) && !batch.holds(1), "nothing waits before renderTo");
    batch.wait(0);
    check(batch.holds(1) && !batch.holds(2) && !batch.holds(3), "only the target that was asked for may wait");
    rejects<std::logic_error>([&] { batch.require(1u << 1); }, "a forgotten target is reported");
    batch.add(1);
    check(batch.holds(3), "one of two is on its way");
    check(batch.end() == 2u && !batch.holds(1), "waiting ends with the frame");
    batch.wait(0);
    batch.add(0);
    check(!batch.holds(3), "its first picture ends the wait");
    (void)batch.end();
    batch.wait(0);
    check(!batch.holds(1), "a target with a picture never holds the window");
    (void)batch.end();

    // Another set has no images, and a smaller one no longer has the target.
    batch.configure(1);
    rejects<std::logic_error>([&] { batch.require(1); }, "a new set starts without pictures");
    rejects<std::invalid_argument>([&] { batch.require(1u << 1); }, "a target that the new set does not have");
    batch.add(0);
    batch.require(1);
    (void)batch.end();
    batch.configure(gpu::maxTargets);
    batch.add(gpu::maxTargets - 1);
    batch.require(1u << (gpu::maxTargets - 1));
    check(batch.end() == 1u << (gpu::maxTargets - 1), "the last target");
}

// The GPU work of the pass, on a device that only records it.
struct Screen {
    using Gpu = gpu::test::Recorded;
    using Work = Gpu::Recorder::Work;
    Gpu card;
    gpu::passes::output::HudPass<Gpu> pass;
    std::vector<render::Format> formats = std::vector<render::Format>(100, render::Format::rgba8);
    int generation = 0; // Generation of the images supplied by the adapter.
    unsigned asked = 0;
    static constexpr int window = -1;

    Screen() {
        pass.create(card, 2);
        formats[1] = render::Format::srgb8;
        check(frame({}, 0, 0, true)[0].kernel == "zero" && frame({})[0].kernel == "zero" && frame({}).size() == 1, "the empty picture holds zeros once");
    }
    [[nodiscard]] int picture(uint32_t key) const { return -1000 - 1000 * generation - int(key & HudQuad::feed ? 500 + (key & 31) : key); }
    void prepare(const Hud& hud, unsigned view, float white) {
        pass.prepare(card, view, hud, {200, 100}, white > 0, white, formats, [&](uint32_t key) {
            ++asked;
            if (key == 99)
                throw std::runtime_error("No such picture");
            return Gpu::Source{.id = picture(key)};
        });
    }
    std::vector<Work> frame(const Hud& hud, unsigned view = 0, float white = 0, bool lost = false) {
        prepare(hud, view, white);
        Gpu::Recorder recorder(card);
        pass.record(card, recorder, {.id = window, .format = white > 0 ? gpu::rhi::Format::rgba16f : gpu::rhi::Format::display});
        recorder.done();
        if (lost)
            card.abandon();
        else
            pass.submitted(), card.next();
        return recorder.work;
    }
    [[nodiscard]] static gpu::passes::output::HudFrame constants(const Work& work) {
        gpu::passes::output::HudFrame out{};
        std::memcpy(&out, work.constants.data(), sizeof(out));
        return out;
    }
};
std::shared_ptr<render::GlyphSheet> glyphSheet(unsigned size) {
    auto sheet = std::make_shared<render::GlyphSheet>();
    sheet->size = size;
    sheet->coverage.assign(size_t(size) * size, 7);
    sheet->writes.push_back({0, 0, 8, 8});
    return sheet;
}

void draws() {
    const glm::vec4 box{0, 0, 4, 4};
    const std::array letter{render::GlyphQuad{{0, 0, 8, 8}, {0, 0, .1f, .1f}}};
    Screen screen;
    auto& card = screen.card;
    const auto sheet = glyphSheet(256);
    Hud hud;
    hud.rect(box, glm::vec4(1)).sprite(0, box).sprite(0, box).sprite(1, box).target(2, box).glyphs(sheet, letter, {0, 0}).sprite(0, box);
    const auto first = screen.frame(hud);
    check(first.size() == 8 && first[0].kernel == "zero" && first[1].kernel == "strokes" && first[2].kernel == "open" &&
              first[2].writes == std::vector{Screen::window} && !first[2].cleared, "the glyphs arrive before the one pass opens");
    check(first[1].areas.size() == 1 && first[1].areas[0] == gpu::rhi::Area{0, 0, 256, 256}, "a new sheet comes whole");
    const std::array<unsigned, 5> starts{0, 3, 4, 5, 6}, counts{3, 1, 1, 1, 1};
    const std::array<int, 5> pictures{screen.picture(0), screen.picture(1), screen.picture(HudQuad::feed | 2), first[1].writes[0], screen.picture(0)};
    for (unsigned i = 0; i < 5 && first.size() == 8; ++i) {
        const auto& work = first[3 + i];
        const auto seen = Screen::constants(work);
        check(work.kernel == "hud-ps" && work.vertices.each == 6 && work.vertices.first == starts[i] && work.vertices.many == counts[i] &&
                  work.reads.size() == 2 && work.reads[1] == pictures[i], "one draw takes the quads with one source");
        check(seen.inverseSize == glm::vec2(1.f / 200, 1.f / 100) && seen.first == 0 && seen.white == 0 &&
                  seen.mode == (i == 1 ? HudQuad::encoded : 0), "only sRGB textures are encoded again");
    }
    const auto& held = card.world->items.at(first[3].reads[0]).constants;
    check(held.size() >= hud.quads().size_bytes() && std::ranges::equal(std::span(held).first(hud.quads().size_bytes()), std::as_bytes(hud.quads())),
          "the quads go there as they are");

    // An unchanged HUD uploads only its quads and draws, and looks up each source once.
    for (unsigned i = 0; i < Screen::Gpu::flights; ++i)
        (void)screen.frame(hud);
    const auto fills = card.fills, alive = int(card.alive());
    screen.asked = 0;
    const auto steady = screen.frame(hud);
    check(steady.size() == 6 && steady[0].kernel == "open" && card.fills == fills && int(card.alive()) == alive && screen.asked == 3, "a steady HUD fills nothing");
    // Another order of the same sources, and a rectangle without a source.
    Hud turned;
    turned.target(2, box).sprite(0, box);
    check(screen.frame(turned).size() == 3 && card.fills == fills, "a source keeps its place");
    Hud plain;
    plain.rect(box, glm::vec4(1));
    const auto lone = screen.frame(plain);
    check(lone.size() == 2 && lone[1].reads[1] != first[1].writes[0] && lone[1].reads[1] > 0, "quads without a picture need no sheet");

    // An HDR window requires linear output. A second view that shows a HUD has separate quads and tables.
    const auto bright = screen.frame(plain, 1, 2.5f);
    check(bright.size() == 2 && Screen::constants(bright[1]).white == 2.5f && bright[1].reads[0] != lone[1].reads[0], "an HDR window has its white");
    check(!card.waits, "a HUD waits for the graphics card");
}

void glyphRows() {
    const std::array letter{render::GlyphQuad{{0, 0, 8, 8}, {0, 0, .1f, .1f}}};
    Screen screen;
    auto& card = screen.card;
    const auto sheet = glyphSheet(256);
    Hud hud;
    hud.glyphs(sheet, letter, {0, 0});
    // Nothing from a command list that was not executed is valid, including the image.
    check(screen.frame(hud, 0, 0, true)[0].kernel == "zero" && screen.frame(hud)[0].kernel == "zero", "a lost first frame comes again");
    check(screen.frame(hud).size() == 2, "a steady sheet sends nothing");
    sheet->writes.push_back({0, 40, 8, 8});
    const auto rows = [&](const std::vector<Screen::Work>& work) { return work[0].kernel == "strokes" ? work[0].areas.at(0) : gpu::rhi::Area{}; };
    check(rows(screen.frame(hud, 0, 0, true)) == gpu::rhi::Area{0, 39, 256, 10}, "only new rows arrive");
    sheet->writes.push_back({0, 60, 8, 8});
    check(rows(screen.frame(hud)) == gpu::rhi::Area{0, 39, 256, 30}, "the rows of a lost frame come again with the next ones");
    check(screen.frame(hud).size() == 2, "rows arrive once");

    const auto old = card.alive();
    const auto larger = glyphSheet(512);
    Hud grown;
    grown.glyphs(larger, letter, {0, 0});
    const auto work = screen.frame(grown, 1);
    check(work.size() == 4 && work[0].kernel == "zero" && work[1].areas.at(0) == gpu::rhi::Area{0, 0, 512, 512}, "a larger sheet has a picture of its own");
    // The first sheet again. Its image was released, so it is uploaded again.
    check(screen.frame(hud)[1].areas.at(0) == gpu::rhi::Area{0, 0, 256, 256}, "a sheet that returns comes whole");
    const auto other = glyphSheet(256);
    Hud same;
    same.glyphs(other, letter, {0, 0});
    check(rows(screen.frame(same)) == gpu::rhi::Area{0, 0, 256, 256}, "another sheet of the same size comes whole");
    screen.pass.forget();
    for (unsigned i = 0; i <= Screen::Gpu::flights; ++i)
        card.next();
    check(card.alive() == old + 1 && !card.waits, "the pictures of older sheets stay"); // The second view has its own quads.
}

void growth() {
    const glm::vec4 box{0, 0, 4, 4};
    Screen screen;
    auto& card = screen.card;
    Hud hud;
    hud.sprite(0, box);
    const auto small = screen.frame(hud).back().reads[0];
    for (unsigned i = 0; i < 90; ++i) // More sources than one table block holds, and more quads than the first buffer.
        hud.sprite(i, box);
    const auto many = screen.frame(hud);
    check(many.size() == 91 && many.back().reads[0] != small && many.back().reads[1] == screen.picture(89), "many sources and quads");
    check(!card.waits && screen.frame(hud).size() == 91, "a larger HUD waits for the graphics card");
    // Changing sources reuse the existing tables.
    const auto made = card.places;
    for (unsigned i = 0; i < 300; ++i) {
        Hud one;
        one.sprite(i % 98, box).sprite((i + 1) % 98, box);
        const auto work = screen.frame(one);
        check(work.size() == 3 && work[1].reads[1] == screen.picture(i % 98) && work[2].reads[1] == screen.picture((i + 1) % 98), "a source gets the table of another");
    }
    check(card.places == made, "tables grow with all that a HUD ever showed");
    // Other images, as after a scene edit. The old ones are not retained.
    ++screen.generation;
    screen.pass.forget();
    check(screen.frame(hud).back().reads[1] == screen.picture(89), "a HUD shows pictures that are gone");
    check(gpu::test::comesBack(card, [&](Screen::Gpu::Source lent) {
        lent.id = -7;
        Hud one;
        one.sprite(3, box);
        screen.pass.prepare(card, 0, one, {200, 100}, false, 0.f, screen.formats, [&](uint32_t) { return lent; });
    }, [&] { screen.pass.forget(); }), "a HUD holds a picture that its owner gave up");

    // An empty HUD does no work. A present without a HUD still opens its target for the background and
    // needs no program.
    Screen::Gpu bare;
    gpu::passes::output::HudPass<Screen::Gpu> none;
    none.prepare(bare, 0, Hud{}, {200, 100}, false, 0.f, screen.formats, [](uint32_t) { return Screen::Gpu::Source{}; });
    Screen::Gpu::Recorder recorder(bare);
    none.record(bare, recorder, {.id = Screen::window, .format = gpu::rhi::Format::display});
    none.submitted();
    check(!none.ready() && recorder.work.size() == 1 && recorder.work[0].kernel == "open" && !bare.kernels && !bare.alive(), "an empty HUD makes something");
}

// A frame can fail while it prepares or records its HUD. The next one uploads everything again.
void refusals() {
    const glm::vec4 box{0, 0, 4, 4};
    const std::array letter{render::GlyphQuad{{0, 0, 8, 8}, {0, 0, .1f, .1f}}};
    Screen screen;
    auto& card = screen.card;
    const auto sheet = glyphSheet(256);
    Hud hud, broken;
    hud.sprite(0, box).glyphs(sheet, letter, {0, 0});
    broken.sprite(4, box).glyphs(sheet, letter, {0, 0}).sprite(99, box);
    rejects<std::runtime_error>([&] { screen.prepare(broken, 0, 0); }, "a missing picture");
    card.abandon();
    const auto whole = screen.frame(hud);
    check(whole.size() == 5 && whole[1].areas.at(0) == gpu::rhi::Area{0, 0, 256, 256} && whole[3].reads[1] == screen.picture(0), "the glyphs of a frame that failed come again");

    for (unsigned i = 5; i < 98; ++i)
        hud.sprite(i, box);
    card.refuse = 1;
    rejects<std::runtime_error>([&] { screen.prepare(hud, 0, 0); }, "no memory for the quads");
    card.abandon();
    card.full = true;
    rejects<std::length_error>([&] { screen.prepare(hud, 0, 0); }, "no room for the tables");
    card.full = false;
    card.abandon();
    const auto after = screen.frame(hud);
    check(after.size() == 1 + 2 + 93 && after.back().reads[1] == screen.picture(97), "a HUD recovers from every refusal");

    // The command list fails between the pass and its submission, for example in a panel of the host.
    sheet->writes.push_back({0, 100, 8, 8});
    (void)screen.frame(hud, 0, 0, true);
    check(screen.frame(hud)[0].areas.at(0) == gpu::rhi::Area{0, 99, 256, 10}, "the rows of an abandoned list come again");
}
} // namespace

int main() {
    records();
    text();
    clipping();
    styles();
    invalid();
    extremes();
    batching();
    targets();
    clearHints();
    sources();
    frames();
    try {
        draws();
        glyphRows();
        growth();
        refusals();
    } catch (const std::exception& e) {
        check(false, e.what());
    }
    if (failures)
        std::fprintf(stderr, "%d HUD checks failed\n", failures);
    else
        std::printf("HUD checks passed\n");
    return failures ? 1 : 0;
}
