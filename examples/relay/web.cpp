// SPDX-License-Identifier: MIT
#include "relay.hpp"
#include <emscripten/emscripten.h>

namespace {
std::unique_ptr<Relay> app;
std::string message;
template <class F> int checked(F fn) {
    try {
        message.clear();
        return fn();
    } catch (const std::exception& e) {
        message = e.what();
        return 0;
    }
}
} // namespace
extern "C" {
EMSCRIPTEN_KEEPALIVE int init(unsigned w, unsigned h) {
    return checked([&] {
        app = std::make_unique<Relay>("/shaders", nullptr, w, h);
        return 1;
    });
}
EMSCRIPTEN_KEEPALIVE int loadRig(int which, int keepPlayback) {
    return checked([&] { return app->load(which ? "/spare.rig" : "/relay.rig", keepPlayback != 0); });
}
EMSCRIPTEN_KEEPALIVE int load(int which) {
    return loadRig(which, 0);
}
EMSCRIPTEN_KEEPALIVE int frame(double dt, unsigned w, unsigned h) {
    return checked([&] {
        app->frame(dt, w, h);
        return 1;
    });
}
EMSCRIPTEN_KEEPALIVE const char* status() {
    static std::string label;
    label = message.empty() && app ? app->status() : message;
    return label.c_str();
}
EMSCRIPTEN_KEEPALIVE int key(int code, int down) {
    return checked([&] {
        app->key(code, down != 0);
        return 1;
    });
}
EMSCRIPTEN_KEEPALIVE double writes() {
    return double(app->writes());
}
EMSCRIPTEN_KEEPALIVE int flying() {
    return app->flying();
}
EMSCRIPTEN_KEEPALIVE void look(float dx, float dy) {
    app->look(dx, dy);
}
EMSCRIPTEN_KEEPALIVE void blur() {
    app->blur();
}
}
