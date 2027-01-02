// SPDX-License-Identifier: MIT
#pragma once
#include "instrument.hpp"
#include <raysynapse/device/pipeline.hpp>
#include <memory>

class Relay {
    using Pipe = raysynapse::gpu::Pipeline;
    raysynapse::gpu::Config config;
    std::unique_ptr<Instrument> model;
    std::unique_ptr<Pipe> pipe;
    bool high = true, lamp = true, freeLook = false;
    glm::vec2 orbit{-.39f, .565f}, heading{};
    glm::vec3 eye{};
    std::array<bool, 256> held{};
    std::string name, problem;

    static glm::vec3 forward(glm::vec2 a) {
        return {-std::sin(a.x) * std::cos(a.y), -std::sin(a.y), -std::cos(a.x) * std::cos(a.y)};
    }
    glm::vec3 home() const {
        const float span = std::max(.441f, .691f * float(config.height) / float(config.width));
        return glm::vec3{-.004f, .0235f, 0} - span * forward(orbit);
    }

    // Only one swap chain may own the window. Keep CPU state alive until the new
    // upload succeeds.
    bool install(Instrument& target, bool detailed) {
        auto create = [&](Instrument& item, bool fine) {
            raysynapse::gpu::Quality q{.shadowResolution = fine ? 2048u : 1024u,
                                   .sceneSamples = fine ? 4u : 1u,
                                   .photometric = true,
                                   .reversedDepth = true};
#if defined(RAYSYNAPSE_STUDIO_BENCHMARK) && !defined(__EMSCRIPTEN__)
            q.benchmark = !config.window;
#endif
            return std::make_unique<Pipe>(item.scene, config, q);
        };
        pipe.reset();
        try {
            pipe = create(target, detailed);
        } catch (const std::exception& e) {
            problem = e.what();
            if (model)
                pipe = create(*model, high);
            return false;
        }
        high = detailed;
        return true;
    }

  public:
    Relay(std::filesystem::path dir, void* window, unsigned w, unsigned h)
        : config{.width = w, .height = h, .shaderDirectory = std::move(dir), .window = window} {}
    bool load(const std::filesystem::path& file, bool keepPlayback = false) {
        problem.clear();
        std::unique_ptr<Instrument> next;
        std::string label;
        try {
            if (keepPlayback && !model)
                throw std::invalid_argument("Load a key with U before keeping playback");
            label = file.filename().string();
            next = std::make_unique<Instrument>(file);
            if (model)
                next->reuse = model->reuse;
            // Validate and pose the replacement before giving up the current
            // swap chain. A new export may have changed clip order and length.
            if (keepPlayback) {
                if (!model->uniqueActions() || !next->uniqueActions())
                    throw std::invalid_argument("Keep one Call and one Reply per rig. Fix names and press U");
                if (!next->player.resumeFrom(model->player))
                    throw std::invalid_argument(model->paused
                        ? "Press P, let the blend finish and retry Shift+U, or press U to restart Call"
                        : "Let the blend finish and retry Shift+U, or press U to restart Call");
                next->selected = model->selected;
                if (next->player.clip() != next->clips[next->selected])
                    throw std::invalid_argument("Action changed. Check Call and Reply or press U to restart");
                next->paused = model->paused;
                next->pose(true);
            }
        } catch (const std::exception& e) {
            problem = e.what();
            return false;
        }
        if (!install(*next, high))
            return false;
        model = std::move(next);
        name = std::move(label);
        return true;
    }
    std::string status() const {
        if (!problem.empty())
            return problem;
        if (!model || !pipe)
            return "No active instrument";
        return name + " / " + (model->selected ? "Reply" : "Call") + (model->paused ? " paused" : "") +
               (high ? " / High" : " / Low") + (model->reuse ? "" : " / Uncached") +
               (lamp ? "" : " / Lamp off") + (freeLook ? " / Flight" : "");
    }
    uint64_t writes() const { return model->scene.deform.revision; }
    bool flying() const { return freeLook; }
    void blur() { held.fill(false); }
    void look(float dx, float dy) {
        auto& a = freeLook ? heading : orbit;
        a.x -= dx * .004f;
        a.y = std::clamp(a.y + dy * (freeLook ? .004f : -.004f), freeLook ? -1.54f : .04f, 1.54f);
    }
    void key(int code, bool down) {
        if (!model || !pipe || code < 0 || code > 255)
            return;
        held[code] = down;
        if (!down)
            return;
        problem.clear();
        switch (code) {
        case 192:
            if (!freeLook) {
                eye = home();
                heading = orbit;
            }
            freeLook = !freeLook;
            blur();
            break;
        case 'R':
            freeLook = false;
            orbit = {-.39f, .565f};
            blur();
            model->reset();
            break;
        case 'P':
            model->paused = !model->paused;
            break;
        case 'B':
            lamp = !lamp;
            break;
        case 'C':
            model->reuse = !model->reuse;
            model->cache.reset();
            break;
        case 'J':
        case 'L':
            model->seek(model->player.time() + (code == 'L' ? .1 : -.1));
            break;
        case ' ':
            model->change();
            break;
        case '1':
        case '2':
            if (high != (code == '2'))
                install(*model, code == '2');
            break;
        }
    }

    void frame(double dt, unsigned w, unsigned h) {
        if (!pipe || !model)
            throw std::runtime_error("Restart Relay with a working instrument and GPU");
        if (!w || !h)
            return;
        if (w != config.width || h != config.height) {
            pipe->resize(w, h);
            config.width = w;
            config.height = h;
        }
        dt = std::clamp(dt, 0., .1);
        model->step(dt);
        auto dir = forward(freeLook ? heading : orbit);
        if (freeLook) {
            glm::vec3 up{0, 1, 0};
            auto side = glm::normalize(glm::cross(dir, up));
            eye +=
                float(.24 * dt) * (dir * float(held['W'] - held['S']) + side * float(held['D'] - held['A']) +
                                   up * float(held['E'] - held['Q']));
        }
        raysynapse::render::ViewInput view{
            .camera = {freeLook ? eye : home(), dir, glm::radians(32.f), float(w) / float(h), .001f, 4.f},
            .width = w,
            .height = h,
            .time = float(model->player.time()),
            .jitter = false};
        raysynapse::gpu::Lighting light;
        light.direction = glm::normalize(glm::vec3(-.72f, 1.f, .42f));
        light.radiance = {2.73f, 2.38f, 1.98f};
        light.ambient = {.24f, .28f, .37f};
        raysynapse::gpu::Effects fx;
        fx.center = {0, .045f, 0};
        fx.extent = .31f;
        fx.bias = high ? .00019f : .00038f;
        fx.indirect = fx.bounceRadius = fx.reflections = fx.feedback = 0;
        fx.samples = 1;
        fx.finish = {.filmic = true, .bloom = .10f};
        using Light = raysynapse::render::lights::Light;
        std::array<Light, 3> lights{
            Light{.position = {.075f, .145f, -.175f}, .intensity = {.067f, .116f, .19f}, .radius = .036f},
            Light{.position = {.153f, .16f, .19f}, .intensity = {.116f, .084f, .057f}, .radius = .04f},
            Light{.position = model->tip() + glm::vec3(.001f, 0, .012f),
                  .range = .083f,
                  .intensity = {.005f, .0015f, .00017f},
                  .radius = .004f}};
        pipe->setLights(std::span(lights).first(lamp && model->closed() ? 3 : 2));
        pipe->draw(view, light, fx);
    }
#ifndef __EMSCRIPTEN__
#ifdef RAYSYNAPSE_STUDIO_BENCHMARK
    auto sample() { return pipe->benchmarkSample(); }
    void wait() { pipe->benchmarkWait(); }
#endif
    void capture(const std::filesystem::path& path) const { pipe->capture(path); }
    std::string adapter() const { return pipe->adapter(); }
#endif
};
