// SPDX-License-Identifier: MIT
#include "modes.hpp"
#include "offscreen.hpp"

#include <iostream>
#ifdef __EMSCRIPTEN__
#include "../../../raysynapse/device/webgpu/depth-shaders.hpp"
#include <emscripten/emscripten.h>
#else
#include "programs.hpp"
#include <chrono>
#include <thread>
#endif

namespace {
using namespace raysynapse::gpu::rhi;
using namespace hardware;

constexpr std::array cases{
    Case{{127, 73}, true, "odd.rgba"},
    Case{{127, 73}, false, "clear.rgba"},
    Case{{64, 64}, true, "even.rgba"},
    Case{{127, 73}, true, "repeat.rgba"},
};

class Example {
    Offscreen device;
    Ticket ticket{};
    std::size_t index = 0;
    std::vector<std::byte> pixels, initial;

    void start(Case test) {
        const Offscreen::Frame frame{device.target(test.size), device.output(test.size), device.corners(std::as_bytes(std::span(geometry))),
                                     device.order(order), test.draw};
        pixels.assign(std::size_t(4) * test.size.width * test.size.height, std::byte{0x5a});
        ticket = device.submit(frame);
        device.release(frame.target);
        for (const auto buffer : {frame.output, frame.corners, frame.order}) device.release(buffer);
    }

  public:
    explicit Example(Fault fault = Fault::none) : device(fault) {
        std::cout << "Hardware adapter " << device.name() << '\n';
    }

    bool step() {
        if (index == cases.size()) return true;
        const auto test = cases[index];
        if (!ticket.serial) start(test);
        if (!device.poll(ticket, pixels)) {
            if (!std::all_of(pixels.begin(), pixels.end(), [](auto c){ return c == std::byte{0x5a}; }))
                throw std::runtime_error("Pending readback modified the destination");
            return false;
        }
        ticket = {};
        compare(test, pixels);
        if (!index) initial = pixels;
        if (index + 1 == cases.size() && initial != pixels) throw std::runtime_error("Repeat image changed");
        save(test.file, pixels);
        std::cout << test.file << " checked " << test.size.width << " x " << test.size.height << '\n';
        return ++index == cases.size();
    }

#ifdef RHI_TEST_FAILURES
    void confirmQuarantine() {
        if (device.state() != QueueState::uncertain) throw std::logic_error("Lost pending work");
        device.abandon();
        if (device.state() != QueueState::uncertain) throw std::logic_error("Recycled uncertain work");
        try {
            (void)device.submit({});
        } catch (const std::logic_error&) {
            return;
        }
        throw std::runtime_error("Accepted a new recording on a lost queue");
    }
#endif
};

#ifdef RHI_TEST_FAILURES
void exerciseFailures() {
    bool partial = false;
    try {
        Example creation(Fault::partialCreation);
    } catch (const std::runtime_error& error) {
        if (!std::string_view(error.what()).starts_with("Injected ")) throw;
        partial = true;
    }
    if (!partial) throw std::runtime_error("Missing failure at partial creation");
    const auto inject = [](Fault fault) {
        Example recording(fault);
        try {
            (void)recording.step();
        } catch (const std::runtime_error& error) {
            if (!std::string_view(error.what()).starts_with("Injected ")) throw;
            recording.confirmQuarantine();
            return;
        }
        throw std::runtime_error("Missing failure after submission");
    };
    inject(Fault::lostSignal);
#ifdef __EMSCRIPTEN__
    inject(Fault::afterUpload);
#endif
    std::cout << "Injected failures recovered\n";
}
#endif
} // namespace

#ifdef __EMSCRIPTEN__
extern "C" EMSCRIPTEN_KEEPALIVE int hardware_step() {
    static std::unique_ptr<Example> app;
    try {
        if (!app) {
#ifdef RHI_TEST_FAILURES
            exerciseFailures();
#endif
            app = std::make_unique<Example>();
        }
        if (!app->step()) return 0;
        app.reset();
        return 1;
    } catch (const std::exception& error) {
        app.reset();
        std::cerr << error.what() << '\n';
        return -1;
    }
}
// The programs that the library holds as text, one after another, and null behind the last.
extern "C" EMSCRIPTEN_KEEPALIVE const char* hardware_text(int index) {
    using namespace raysynapse::webgpu::depthShaders;
    const char* texts[]{opaque.data(), cutouts<false>.data(), cutouts<true>.data(), nullptr};
    return texts[index];
}

extern "C" EMSCRIPTEN_KEEPALIVE int hardware_mode(const char* name, int control) {
    static Task task;
    try {
        if (!task) task = begin(name, control != 0);
        if (!task.step()) return 0;
        task = {};
        return 1;
    } catch (const std::exception& error) {
        task = {};
        std::cout << "Refused " << error.what() << '\n';
        return -1;
    }
}
#else
template<class Step> void finish(Step step) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
    while (!step()) {
        if (std::chrono::steady_clock::now() > deadline) throw std::runtime_error("Readback timed out");
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
}
int main(int count, char** arguments) try {
    if (count > 3 && std::string_view(arguments[1]) == "programs") {
        programs::createAll(arguments[2], arguments[3], count > 4 ? arguments[4] : "");
        return 0;
    }
    if (count > 1) {
        auto task = begin(arguments[1], count > 2 && std::string_view(arguments[2]) == "control");
        finish([&] { return task.step(); });
        return 0;
    }
#ifdef RHI_TEST_FAILURES
    exerciseFailures();
#endif
    Example app;
    finish([&] { return app.step(); });
    return 0;
} catch (const std::exception& error) {
    std::cout.flush();
    std::cerr << error.what() << '\n';
    return 1;
}
#endif
