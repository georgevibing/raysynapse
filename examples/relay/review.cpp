// SPDX-License-Identifier: MIT
#include "relay.hpp"
#include <chrono>
#include <fstream>
#include <iostream>

namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

int main(int argc, char** argv) try {
    const bool proof = argc == 5 && std::string_view(argv[4]) == "--proof";
    if (argc != 4 && !proof)
        throw std::invalid_argument("relay-review PLAYER FRESH-FOLDER capture|on|off|uncached [--proof]");
    const fs::path src = argv[1], out = argv[2];
    const std::string mode = argv[3];
    if (mode != "capture" && mode != "on" && mode != "off" && mode != "uncached")
        throw std::invalid_argument("Use capture, on, off or uncached");
    if (!fs::create_directories(out))
        throw std::runtime_error("Choose a fresh output folder");
    constexpr unsigned w = 1672, h = 941;
    Relay app(src / "shaders", nullptr, w, h);
    auto load = [&](const char* file) {
        if (!app.load(src / file))
            throw std::runtime_error(app.status());
    };
    load("relay.rig");
    std::cout << app.adapter() << " / " << app.status() << "\n";
    auto key = [&](int code) {
        app.key(code, true);
        app.key(code, false);
    };
    auto shot = [&](std::string stem) {
        app.frame(0, w, h);
        app.wait();
        app.capture(out / (stem + ".png"));
        std::cout << stem << " " << app.status() << "\n";
    };
    if (mode == "capture") {
        shot("start");
        key('L');
        key('L');
        shot("pressed");
        key('B');
        shot("dark");
        key('B');
        const auto invalid = out / "truncated.rig";
        std::ofstream(invalid, std::ios::binary) << "SKIN0001";
        if (app.load(invalid))
            throw std::runtime_error("Accepted a truncated rig");
        shot("rejected");
        key('1');
        shot("low");
        key('2');
        shot("returned");
        app.frame(0, 1280, 720);
        app.wait();
        shot("resized");
        key(192);
        app.key('W', true);
        app.frame(.04, w, h);
        app.wait();
        app.key('W', false);
        shot("forward");
        app.look(7, 3);
        shot("flight");
        key(192);
        shot("orbit");
        key(' ');
        shot("transition");
        for (int i = 1; i <= 27; i++) {
            app.frame(1. / 60, w, h);
            app.wait();
            if (i % 3 == 0 || i == 7)
                shot("blend-" + std::to_string(i));
        }
        // Replay the same moving contact with a live replacement partway through the fade.
        key('R');
        key('L');
        key('L');
        key(' ');
        for (int i = 1; i <= 27; ++i) {
            app.frame(1. / 60, w, h);
            app.wait();
            if (i == 6) {
                shot("before-reload");
                const auto start = Clock::now();
                if (!app.load(src / "relay.rig", true))
                    throw std::runtime_error(app.status());
                std::cout << "Reload ms " << std::chrono::duration<double, std::milli>(Clock::now() - start).count()
                          << '\n';
            }
            if (i % 3 == 0 || i == 7)
                shot("reload-" + std::to_string(i));
        }
        key(' ');
        key(' ');
        key('P');
        shot("interrupted");
        if (app.load(src / "relay.rig", true))
            throw std::runtime_error("Accepted a snapshot blend");
        shot("kept");
        load("spare.rig");
        shot("spare");
        load("relay.rig");
        shot("restored");
        return 0;
    }
    if (mode == "off")
        key('B');
    if (mode == "uncached")
        key('C');
    const auto initial = app.writes();
    std::ofstream csv(out / "frames.csv");
    csv.exceptions(std::ios::failbit | std::ios::badbit);
    csv << "tick,cpuMs,wallMs,lightMs,sceneMs,resolveMs,gpuMs,videoBytes,"
           "writes\n";
    for (int tick = 0; tick < 432; ++tick) {
        if (tick == 12)
            key('R');
        auto start = Clock::now();
        app.frame(1. / 60, w, h);
        auto submit = Clock::now();
        app.wait();
        auto end = Clock::now();
        auto gpu = app.sample();
        if (tick == 11) {
            const auto writes = app.writes() - initial;
            std::cout << "12 ticks / " << writes << " vertex updates / " << app.status() << "\n";
            if (!writes || (mode == "uncached" ? writes != 12 : writes >= 12))
                throw std::runtime_error("Wrong update path");
            app.capture(out / "proof.png");
            if (proof)
                return 0;
        }
        if (tick < 72)
            continue;
        using Ms = std::chrono::duration<double, std::milli>;
        csv << tick - 72 << ',' << Ms(submit - start).count() << ',' << Ms(end - start).count() << ','
            << gpu.lightMs << ',' << gpu.sceneMs << ',' << gpu.resolveMs << ',' << gpu.gpuMs << ','
            << gpu.videoBytes << ',' << app.writes() << '\n';
    }
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
