#pragma once

#include <raysynapse/device/pipeline.hpp>
#include <array>
#include <cstdint>
#include <stdexcept>

class ProbeReadback {
    // Equal low bits catch accidental truncation of the public tag.
    static constexpr uint64_t a = 1, b = 0x100000001ull, c = 3;
    unsigned phase = 0;

    template <class Action> static void reject(Action action, const char* message) {
        try {
            action();
        } catch (const std::invalid_argument&) {
            return;
        }
        throw std::runtime_error(message);
    }

    // Probe lanes 255 and 256 straddle a workgroup boundary. Only lane 256
    // increments W. Powers of two make all accumulated sums exact.
    static bool consume(raysynapse::gpu::Pipeline& pipeline, uint64_t tag, glm::vec4 expected) {
        std::array<glm::vec4, 2> data{};
        if (!pipeline.pollField(tag, data))
            return false;
        if (data[1] != expected || data[0] != glm::vec4(glm::vec3(expected), 0.f))
            throw std::runtime_error("Incorrect field snapshot across lanes 255 and 256");
        reject([&] { pipeline.pollField(tag, data); }, "Field snapshot was consumed twice");
        return true;
    }

  public:
    unsigned draws = 0;
    // The browser must yield between calls for asynchronous maps to finish.
    bool advance(raysynapse::gpu::Pipeline& pipeline, const raysynapse::render::ViewInput& view) {
        const auto draw = [&](uint64_t tag, unsigned steps, float x, bool reset = false,
                              unsigned first = 255) {
            const std::array inputs{glm::vec4(x, 0, 0, 0)};
            pipeline.drawField(view,
                               {.inputs = inputs, .steps = steps, .reset = reset, .copy = {tag, first, 2}},
                               {.clear = {.01f, .02f, .04f, 1}},
                               {.indirect = 0, .feedback = 0, .shadows = false, .samples = 1});
            ++draws;
        };
        switch (phase) {
        case 0:
            reject([&] { pipeline.pollField(0, {}); }, "Accepted a zero field tag");
            reject([&] { draw(a, 1, 0, false, 256); }, "Accepted an out-of-range field copy");
            draw(a, 3, .25f);
            break;
        case 1:
            reject([&] { draw(a, 1, 0); }, "Accepted a duplicate field copy");
            reject([&] { pipeline.pollField(a, {}); }, "Accepted a wrong destination size");
            draw(b, 2, .5f);
            break;
        case 2:
            draw(c, 4, .125f);
            break;
        case 3:
            reject([&] { draw(4, 1, 0); }, "Accepted a fourth outstanding field copy");
            pipeline.resize(view.width / 2, view.height / 2);
            pipeline.resize(view.width, view.height);
            pipeline.drawField(view, {});
            ++draws;
            break;
        case 4:
            if (!consume(pipeline, b, {5, 9, 1.75f, 5}))
                return false;
            draw(b, 0, 1); // Pause after resize and bypass.
            break;
        case 5:
            if (!consume(pipeline, c, {9, 19, 2.25f, 9}))
                return false;
            draw(c, 0, 1, true); // Reset without a dispatch.
            break;
        case 6:
            if (!consume(pipeline, a, {3, 6, .75f, 3}))
                return false;
            draw(a, 1, .25f);
            break;
        case 7:
            if (!consume(pipeline, b, {9, 19, 2.25f, 9}))
                return false;
            break;
        case 8:
            if (!consume(pipeline, c, glm::vec4(0)))
                return false;
            break;
        case 9:
            if (!consume(pipeline, a, {1, 1, .25f, 1}))
                return false;
            // Same picture as a one-tick probe. Destroy with this tag unconsumed.
            draw(a, 3, 0, true);
            return true;
        }
        ++phase;
        return false;
    }
};
