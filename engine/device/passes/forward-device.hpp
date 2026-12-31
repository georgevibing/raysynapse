// SPDX-License-Identifier: MIT
#pragma once

#include "cull.hpp"
#include "forward-draw.hpp"
#include "hud.hpp"
#include "submission.hpp"
#include "../../render/profile.hpp"
#include <optional>
#include <span>
#include <stdexcept>
#include <utility>
#include <vector>

namespace engine::gpu::passes::forward {

// Where the graphics card finds what one view reads.
template<class Gpu>
struct Upload {
    Memory frame, instances;
    typename Gpu::Source table; // The instances again, for the culling.
};

// The frames of a gpu::Device, for every graphics API: which checks come first, the order of the steps, the culling, the HUD,
// the render targets and what the device says about them afterwards. The adapter has the window, the images, the memory, the
// programs and the queue. With `together` the views of a frame go to the queue with its HUD, and each for itself otherwise.
// With `late` the queue can refuse work after the call that sent it. In a frame the adapter gets these calls:
//   turn      Waits until the memory of this turn is free. False without a window to draw to, such as a hidden page.
//   write     Opens the commands and brings what a view reads. `open` does the first alone.
//   recorder  Commands for an effect. The name is for the report on times.
//   pass      Clears a render target, or the window without one, and lends the recorder of the scene's draws.
//   canvas    The window for a HUD, with the colour behind it.
//   send      Submits the commands. It calls back with the serial once the queue has them, even if it then throws. Returns
//             whether the window shows them.
//   failed    A frame of the window ended early. The next turn can draw, or `check` refuses all work from now on.
template<class Adapter>
class Frames {
    using Gpu = typename Adapter::Gpu;
    using Feed = typename Adapter::Feed;

  public:
    Adapter adapter; // Goes last.

    Frames(render::Scene& scene, const Config& config) : adapter(scene, config), effects(adapter.effects()), hint(config.offscreenClear) {
        if (config.gpuCulling) {
            culling.create(effects, scene, Adapter::numbering, adapter.cullLimits());
            if (culling.arguments())
                display.bindArguments(arguments().object, culling.argumentBytes(), culling.stride(Adapter::numbering));
        }
        resize(config.width, config.height, hint);
    }
    ~Frames() { adapter.finish(); } // While all that submitted work reads is alive.
    Frames(const Frames&) = delete;
    Frames& operator=(const Frames&) = delete;

    void resize(unsigned width, unsigned height) { resize(width, height, hint); }
    void resize(unsigned width, unsigned height, glm::vec4 clear) {
        adapter.check();
        validateLighting({.clear = clear});
        if (!adapter.resize(width, height, clear))
            return;
        hint = clear;
        display.resized();
    }

    void render(const render::FramePacket<>& packet, const Lighting& lighting) {
        adapter.check();
        const auto mesh = adapter.mesh();
        auto view = display.window(packet, lighting, adapter.size(), mesh.draws.size(), culling.enabled());
        whole([&] {
            if (!draw(view, mesh, nullptr))
                return;
            (void)send(true, [] {});
            display.rendered();
        });
    }

    void renderTo(unsigned id, const render::FramePacket<>& packet, const Lighting& lighting) {
        adapter.check();
        if (id >= adapter.feeds.size())
            throw std::invalid_argument("Render target out of range");
        auto& feed = adapter.feeds[id];
        const auto mesh = adapter.mesh();
        auto view = display.target(id, feed.identity, packet, lighting, mesh.draws.size());
        (void)draw(view, mesh, &feed);
        if constexpr (Adapter::together)
            display.recorded(view);
        else
            (void)send(false, [&] { display.recorded(view); });
    }

    // A refused HUD leaves the views, so the caller can correct it and try again.
    void present(const Hud& overlay, const glm::vec4& clear) {
        adapter.check();
        if (adapter.mapped())
            throw std::logic_error("Display targets require Config::materialMaps = false");
        validateLighting({.clear = clear});
        detail::checkHud(overlay.quads(), adapter.formats(), display.drawn());
        whole([&] {
            counted = quads = false; // Views in render targets are not culled.
            if (!adapter.turn(effects, true))
                return display.missed();
            if (!overlay.empty())
                need();
            hud.prepare(effects, 0, overlay, adapter.size(), false, 0, adapter.formats(), [&](std::uint32_t key) {
                return key & HudQuad::feed ? adapter.picture(effects, adapter.feeds.at(key & ~HudQuad::feed)) : adapter.texture(effects, key);
            });
            adapter.open(effects);
            {
                auto recorder = adapter.recorder(effects, overlay.empty() ? render::ProfileName("Clear") : render::ProfileName("HUD"));
                hud.record(effects, recorder, adapter.canvas(clear));
            }
            quads = true;
            std::optional<Display::Presentation> token;
            bool shown = false;
            try {
                shown = send(true, [&] { token = display.submitted(overlay); });
            } catch (...) {
                if (token)
                    display.missed();
                throw;
            }
            if (shown)
                return display.presented(*token);
            display.missed();
            display.rendered(); // A picture is there for a capture, though no window has it.
        });
    }

    // The replacement is complete before anything of the present set goes away.
    void setTargets(std::span<const RenderTarget> list) {
        adapter.check();
        const auto change = display.targets(list, adapter.materialCount(), adapter.limit(), adapter.mapped());
        if (!change.changed)
            return;
        if (!list.empty())
            need(); // Now, so that a browser can compile it before the first picture.
        std::vector<Feed> next;
        next.reserve(list.size());
        for (std::size_t i = 0; i < list.size(); ++i) {
            next.push_back(adapter.feed(list[i]));
            next.back().identity = change.images[i];
        }
        adapter.replace(std::move(next), change.monitors);
        hud.forget();
        display.install(change);
    }

    [[nodiscard]] DisplayStats stats() const {
        if constexpr (Adapter::late)
            adapter.check();
        return display.stats();
    }
    [[nodiscard]] bool canCapture() const { return display.canCapture(); }
    [[nodiscard]] const char* cullingReason() const { return culling.reason(); }

  private:
    [[nodiscard]] Commands arguments() const {
        const auto* const buffer = culling.arguments();
        return buffer ? Commands{Adapter::number(*buffer), culling.selected().commands.size()} : Commands{};
    }

    // One view into a render target, or into the window without one. All checks come before the first byte.
    bool draw(View& view, const Mesh& mesh, Feed* feed) {
        counted = quads = false;
        const auto commands = [this] { return arguments(); };
        view.cull(commands, [&] { return culling.prepare(mesh.draws, view.opaque, adapter.firstSkinned(), mesh.runs); },
                  [&] { return culling.survivors(view.uniforms.viewProjection, view.instances, view.opaque); });
        if (!adapter.turn(effects, !feed))
            return false;
        Batch work(view, mesh, &culling.selected(), [&](bool blended, unsigned slot) { return adapter.material(blended, slot, view.monitors); });
        const Upload<Gpu> sent = adapter.write(effects, view);
        auto& lease = adapter.lease();
        (void)lease.abandon(); // A view that failed can have left it.
        work.bind(lease, sent.frame, sent.instances);
        view.dispatch(commands, [&] {
            auto recorder = adapter.recorder(effects, "Cull");
            culling.record(effects, recorder, view.uniforms.viewProjection, sent.table, view.instances.size());
            counted = true;
        });
        adapter.pass(feed, view, culling.arguments(), [&](typename Adapter::Recorder& to) { work.record(to, commands); });
        return true;
    }

    template<class Accepted>
    bool send(bool window, Accepted accepted) {
        Submission submission(adapter.leases());
        return adapter.send(window, [&](std::uint64_t serial) {
            const auto ticket = submission.accepted(serial);
            passes::submitted(serial, effects, counted ? &culling : nullptr, quads ? &hud : nullptr);
            accepted();
            return ticket;
        });
    }

    template<class Work>
    void whole(Work work) {
        try {
            work();
        } catch (...) {
            adapter.failed();
            throw;
        }
    }
    // A device without a HUD compiles nothing for it.
    void need() {
        if (!hud.ready())
            hud.create(effects, 1);
    }

    Gpu effects;
    CullPass<Gpu> culling; // Config::gpuCulling only.
    output::HudPass<Gpu> hud;
    Display display;
    glm::vec4 hint;
    bool counted = false, quads = false; // What the open commands have of both.
};

} // namespace engine::gpu::passes::forward
