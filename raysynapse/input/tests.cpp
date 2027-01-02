// Headless tests with synthetic events.
#include "backend.hpp"
#include "hid.hpp"
#include "input.hpp"
#include "table.hpp"
#include "time-keys.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <functional>
#include <limits>
#include <memory>
#include <random>
#include <set>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {
using namespace raysynapse::input;
using glm::ivec2, glm::vec2;

int failures = 0;
void check(bool condition, const std::string& label) {
    if (!condition) {
        std::fprintf(stderr, "FAILED: %s\n", label.c_str());
        ++failures;
    }
}
void near(double value, double expected, double within, const std::string& label) {
    check(std::abs(value - expected) <= within, label + ": " + std::to_string(value) + ", expected " + std::to_string(expected));
}
void refuses(const std::function<void()>& call, const std::string& part, const std::string& label) {
    try {
        call();
    } catch (const std::invalid_argument& error) {
        return check(std::string(error.what()).contains(part), label + " says \"" + error.what() + "\"");
    }
    check(false, label + " is accepted");
}

enum class Do { move, look, jump, fire, zoom, save, step, pause, choose, accept, scroll };
enum class Sets { play, menu, hud };

std::vector<Action> game() {
    return {{Do::move, "move", Type::stick, {wasd, arrows, Pad::leftStick, Touch::stick}},
            {Do::look, "look", Type::look, {Mouse::move, Pad::rightStick, Touch::look}},
            {Do::jump, "jump", Type::button, {Key::space, Pad::south, Touch::tap}},
            {Do::fire, "fire", Type::button, {Mouse::left, Pad::rightTrigger}},
            {Do::zoom, "zoom", Type::axis, {Mouse::wheel, pair(Key::q, Key::e)}},
            {Do::pause, "pause", Type::button, {Key::escape, Pad::start}},
            {Do::choose, "choose", Type::stick, {arrows, dpad, Pad::leftStick}, Sets::menu},
            {Do::accept, "accept", Type::button, {Key::enter, Key::space, Pad::south}, Sets::menu}};
}
struct Bench {
    Devices devices;
    Actions input;
    Device pad;
    explicit Bench(std::vector<Action> actions = game(), const Settings& settings = {})
        : input(devices, std::move(actions), settings), pad(devices.connect({.kind = DeviceKind::pad, .family = Family::xbox, .name = "Pad"})) {
        frame();
    }
    void frame(double seconds = 1. / 60) { devices.advance(seconds), input.update(); }
    void key(Key key, bool down) { devices.post(devices.keyboard(), key, down ? 1.f : 0.f); }
    void set(Control control, vec2 value) { devices.post(pad, control, value); }
};

void names() {
    std::set<std::string> seen;
    std::vector<Control> all;
    for (const auto& key : keys) {
        all.emplace_back(key.key);
        check(keyFromScan(key.scan) == key.key && keyFromCode(key.code) == key.key, "key " + std::string(key.code));
    }
    for (auto i = 1u; i <= unsigned(Mouse::wheel); ++i) all.push_back(Mouse(i));
    for (auto i = 1u; i <= unsigned(Pad::rightStick); ++i) all.push_back(Pad(i));
    for (auto i = 1u; i <= unsigned(Touch::look); ++i) all.push_back(Touch(i));
    for (auto i = 0u; i < 128; ++i) all.push_back(joystickButton(i));
    for (auto i = 0u; i < 32; ++i) all.push_back(joystickAxis(i));
    for (const auto control : all) {
        check(seen.insert(name(control)).second, name(control) + " is there twice");
        check(controlFromName(name(control)) == control, name(control) + " does not come back");
        check(shape(control) != Shape::none, name(control) + " has no shape");
    }
    for (const auto& binding : {Binding(Key::space), wasd, dpad, pair(Key::q, Key::e), chord(Key::leftControl, Key::s),
                                chord(Pad::leftBumper, Pad::rightBumper, Pad::south), chord(Key::leftControl, Mouse::wheel)})
        check(bindingFromName(name(binding)) == binding, name(binding) + " does not come back");
    for (const auto* wrong : {"", "none", "KeyW/", "/KeyW", "KeyW/KeyA/KeyS", "KeyW/KeyA/KeyS/KeyD/KeyE", "ControlLeft+", "+KeyS", "keyw",
                              "Mouse.none", "Mouse.move/KeyW", "Pad.leftStick+KeyS", "Joystick.button128", "Joystick.axis-1", "Joystick.axis",
                              "KeyA+KeyB+KeyC+KeyD", "KeyA+KeyQ/KeyE"})
        check(!bindingFromName(wrong), std::string("\"") + wrong + "\" is read");
    check(keyFromScan(0x54) == Key::printScreen && keyFromScan(0xE046) == Key::pause && keyFromScan(0) == Key::none, "odd scan codes");
}

void sticks() {
    const auto length = [](vec2 v) { return std::hypot(v.x, v.y); };
    check(shapeStick({.05f, .05f}) == vec2(0) && shapeStick({0, 0}) == vec2(0), "a stick at rest");
    near(length(shapeStick({.1201f, 0})), 0, .001, "a stick leaves its dead zone without a jump");
    near(length(shapeStick({.56f, 0})), .55, 1e-5, "halfway");
    near(length(shapeStick({.93f, 0})), 1, 1e-6, "almost at the edge");
    near(length(shapeStick({1, 1})), 1, 1e-6, "a square stick in its corner");
    for (float angle = 0; angle < 6.28f; angle += .1f) {
        const auto v = shapeStick({.6f * std::cos(angle), .6f * std::sin(angle)});
        near(std::remainder(std::atan2(v.y, v.x) - angle, 6.283185307), 0, 1e-5, "the direction stays");
        near(length(v), .6, 1e-5, "and the strength is the same all around");
    }
    near(shapeStick({.56f, 0}, {.curve = 2}).x, .3025, 1e-5, "a curve");
    check(shapeStick({.5f, .5f}, {.invertX = true}).x < 0 && shapeStick({.5f, .5f}, {.invertY = true}).y < 0, "turned around");
    near(shapeStick({.01f, 0}, {.inner = 0, .outer = 0}).x, .01, 1e-7, "no dead zone at all");
    check(shapeStick({std::numeric_limits<float>::quiet_NaN(), 0}) == vec2(0), "a broken number");
    near(zoomScale(.5f, .5f), 1, 1e-6, "no zoom");
    near(zoomScale(.35f, .7f), std::tan(.175) / std::tan(.35), 1e-6, "zoomed in");
}

// A scripted run presses its first key after a level has loaded, which takes a different time on every run. The press
// belongs to the first frame and to its first step all the same.
void firstPressAfterLoading() {
    Devices devices;
    Actions input(devices, game());
    std::this_thread::sleep_for(std::chrono::milliseconds(60));
    devices.post(devices.keyboard(), Key::space, 1);
    devices.advance(1. / 60);
    input.update();
    check(input.pressed(Do::jump), "the first press of a scripted run waits for the computer's clock");
    check(input.step(1.f / 60).pressed(Do::jump), "and its first step does");
    near(input.now(), 1. / 60, 1e-9, "a scripted run starts at zero");
}

// Presses of 1 to 40 ms at random times. The game moves in steps of 1/60 s while the screen draws at its own pace.
void neverLosesAPress() {
    for (const double display : {30., 60., 144., 240.}) {
        Bench b;
        std::mt19937 random(7);
        std::uniform_real_distribution<double> gap(.001, .09), length(.001, .04);
        double at = b.devices.now() + .05;
        unsigned made = 0, seen = 0, ended = 0, inFrames = 0;
        const double until = at + 20;
        for (; at < until; ++made) {
            b.devices.post(b.devices.keyboard(), Key::space, 1, at);
            b.devices.post(b.devices.keyboard(), Key::space, 0, at += length(random));
            at += gap(random);
        }
        b.input.step(1.f / 60);
        for (double rest = 0; b.devices.now() < until + 1;) {
            b.frame(1 / display);
            inFrames += b.input.presses(Do::jump);
            for (rest += 1 / display; rest >= 1. / 60; rest -= 1. / 60) {
                const auto& now = b.input.step(1.f / 60);
                seen += now.presses(Do::jump);
                ended += now.released(Do::jump);
                check(!now.pressed(Do::jump) || now.down(Do::jump), "a press is down in its step");
            }
        }
        const auto rate = std::to_string(int(display)) + " Hz";
        check(seen == made, rate + ": " + std::to_string(seen) + " presses in steps, made " + std::to_string(made));
        check(inFrames == made, rate + ": " + std::to_string(inFrames) + " presses in frames, made " + std::to_string(made));
        check(ended > 0 && !b.input.down(Do::jump), rate + ": it ends");
    }
}

// The same second of play gives the same answers at any frame rate and after a hitch.
void sameAtEveryRate() {
    for (const double display : {15., 30., 60., 144., 240., 4.}) {
        Bench b;
        const auto rate = std::to_string(int(display)) + " Hz: ";
        const double t = b.devices.now();
        const auto tap = [&](double from, double to) {
            b.devices.post(b.devices.keyboard(), Key::space, 1, t + from);
            b.devices.post(b.devices.keyboard(), Key::space, 0, t + to);
        };
        tap(.1, .2), tap(.35, .45); // A double tap.
        tap(1, 1.7);                // A long press.
        tap(2.5, 2.8);              // Neither.
        int taps = 0, doubles = 0, longs = 0, releases = 0;
        double longAt = 0;
        while (b.devices.now() < t + 4) {
            b.frame(1 / display);
            taps += b.input.tapped(Do::jump), doubles += b.input.doubleTapped(Do::jump), releases += b.input.released(Do::jump);
            if (b.input.longPressed(Do::jump))
                ++longs, longAt = b.devices.now() - t;
        }
        // Four frames a second put both taps into one frame. They still count.
        check(taps == 2, rate + std::to_string(taps) + " taps");
        check(doubles == 1, rate + std::to_string(doubles) + " double taps");
        check(longs == 1, rate + std::to_string(longs) + " long presses");
        near(longAt, 1.4 + .5 / display, .5 / display + 1e-6, rate + "the long press comes in time");
        check(releases >= 3, rate + "it is let go");
    }
    for (const double display : {30., 60., 240.}) {
        Bench b;
        const double t = b.devices.now();
        b.devices.post(b.devices.keyboard(), Key::space, 1, t + .01);
        int repeats = 0;
        while (b.devices.now() < t + 1.0) {
            b.frame(1 / display);
            repeats += b.input.repeated(Do::jump);
        }
        check(repeats == 1 + 5, std::to_string(int(display)) + " Hz: repeated " + std::to_string(repeats) + " times in a second, expected 6");
        near(b.input.heldFor(Do::jump), .99, .04, "held for");
        check(b.input.longPress(Do::jump) == 1, "the ring is full");
    }
}

void lookingAround() {
    for (const double display : {30., 60., 240.}) {
        Bench b;
        vec2 mouse(0), stick(0);
        const double t = b.devices.now();
        for (int i = 0; i < 1000; ++i)
            b.devices.post(b.devices.mouse(), Mouse::move, {3, -1}, t + .001 * i);
        while (b.devices.now() < t + 1.5)
            b.frame(1 / display), mouse += b.input.look(Do::look);
        near(mouse.x, 3000 * .001, 1e-4, "the mouse turns by the same angle at any frame rate");
        near(mouse.y, -1000 * .001, 1e-4, "and up and down");
        b.set(Pad::rightStick, {1, 0});
        const double from = b.devices.now();
        while (b.devices.now() < from + 1)
            b.frame(1 / display), stick += b.input.look(Do::look);
        near(stick.x, 3 * (b.devices.now() - from), 1e-3, "the stick turns by the same angle at any frame rate");
    }
    Bench b;
    b.set(Pad::rightStick, {1, 0});
    b.devices.post(b.devices.mouse(), Mouse::move, {100, 0});
    b.frame(.01);
    near(b.input.look(Do::look).x, .1 + .03, 1e-5, "mouse and stick add up");
    b.frame(5);
    near(b.input.look(Do::look).x, .3, 1e-5, "a long pause does not spin the camera");
    auto settings = b.input.settings();
    settings.invertLookY = true;
    b.input.settings(settings);
    b.set(Pad::rightStick, {0, 0});
    b.devices.post(b.devices.mouse(), Mouse::move, {0, 100});
    b.frame();
    near(b.input.look(Do::look).y, -.1, 1e-5, "up is down");
    b.frame();
    check(b.input.look(Do::look) == vec2(0), "a mouse at rest");
}

void walking() {
    Bench b;
    b.key(Key::w, true), b.key(Key::d, true);
    b.frame();
    near(b.input.stick(Do::move).x, std::sqrt(.5), 1e-5, "two keys are not faster than one");
    b.key(Key::a, true);
    b.frame();
    check(b.input.stick(Do::move) == vec2(0, 1), "left and right together are nothing");
    b.key(Key::a, false), b.key(Key::d, false);
    b.set(Pad::leftStick, {0, 1});
    b.frame();
    check(b.input.stick(Do::move) == vec2(0, 1), "keys and stick together stay at full speed");
    b.key(Key::w, false);
    b.set(Pad::leftStick, {.56f, 0});
    b.frame();
    near(b.input.stick(Do::move).x, .55, 1e-5, "half a stick is half as fast");
    auto settings = b.input.settings();
    settings.swapSticks = true;
    b.input.settings(settings);
    b.frame();
    check(b.input.stick(Do::move) == vec2(0), "sticks that change places start from the middle");
    b.set(Pad::rightStick, {0, -1});
    b.frame();
    check(b.input.stick(Do::move) == vec2(0, -1), "and the right one walks");
}

void sets() {
    Bench b;
    b.input.disable(Sets::menu);
    b.key(Key::space, true), b.key(Key::w, true), b.set(Pad::rightTrigger, {1, 0});
    b.frame();
    check(b.input.pressed(Do::jump) && b.input.down(Do::fire) && b.input.stick(Do::move).y == 1, "playing");
    // A menu opens while everything is held.
    b.input.enable(Sets::menu, true);
    check(!b.input.released(Do::jump), "opening a menu lets nothing go");
    b.frame();
    check(b.input.cancelled(Do::jump) && b.input.cancelled(Do::fire) && !b.input.released(Do::jump) && !b.input.down(Do::jump), "a menu cancels what is held");
    check(!b.input.down(Do::accept) && !b.input.pressed(Do::accept), "the space bar that jumped does not accept");
    check(b.input.stick(Do::move) == vec2(0), "nobody walks under a menu");
    check(!b.input.take(Do::jump), "a cancelled press does not jump later");
    b.frame();
    check(!b.input.cancelled(Do::jump), "it is told once");
    b.key(Key::space, false);
    b.frame();
    check(!b.input.released(Do::jump) && !b.input.released(Do::accept) && !b.input.tapped(Do::jump), "letting go in the menu is nothing");
    b.key(Key::space, true);
    b.frame();
    check(b.input.pressed(Do::accept) && !b.input.pressed(Do::jump), "a new press accepts");
    // It closes again with the key still down.
    b.input.disable(Sets::menu);
    b.frame();
    check(b.input.cancelled(Do::accept) && !b.input.down(Do::jump) && !b.input.pressed(Do::jump), "closing the menu does not jump");
    check(b.input.stick(Do::move).y == 1, "W was held all the time, so the walk goes on");
    check(!b.input.down(Do::fire), "the trigger that is still held does not fire");
    b.set(Pad::rightTrigger, {0, 0});
    b.frame();
    b.set(Pad::rightTrigger, {1, 0});
    b.frame();
    check(b.input.pressed(Do::fire), "the next pull does");

    // A set above that is not alone takes only what it uses.
    Bench c({{Do::jump, "jump", Type::button, {Key::space}}, {Do::move, "move", Type::stick, {wasd}},
             {Do::step, "step", Type::button, {Key::w}, Sets::hud}});
    c.input.enable(Sets::hud);
    c.key(Key::w, true), c.key(Key::d, true), c.key(Key::space, true);
    c.frame();
    check(c.input.pressed(Do::step) && c.input.pressed(Do::jump) && c.input.stick(Do::move) == vec2(1, 0), "a set shares what it does not use");
    check(c.input.enabled(Sets::hud) && !c.input.enabled(Sets::menu), "which sets are on");
}

void chords() {
    const std::vector<Action> list{{Do::save, "save", Type::button, {chord(Key::leftControl, Key::s)}}, {Do::step, "step", Type::button, {Key::s}},
                                   {Do::move, "move", Type::stick, {wasd}},
                                   {Do::zoom, "zoom", Type::axis, {chord(Key::leftControl, Mouse::wheel)}}, {Do::scroll, "scroll", Type::axis, {Mouse::wheel}}};
    // Every order of pressing and letting go, with Ctrl first.
    for (const bool controlFirst : {true, false}) {
        Bench b(list);
        b.key(Key::leftControl, true);
        b.frame();
        b.key(Key::s, true);
        b.frame();
        check(b.input.pressed(Do::save) && !b.input.pressed(Do::step), "Ctrl and S saves and does not step");
        check(b.input.stick(Do::move) == vec2(0), "nor does it walk");
        b.key(controlFirst ? Key::leftControl : Key::s, false);
        b.frame();
        check(b.input.released(Do::save) && !b.input.down(Do::step) && !b.input.pressed(Do::step), "the chord ends and S starts nothing");
        b.key(controlFirst ? Key::s : Key::leftControl, false);
        b.frame();
        check(!b.input.released(Do::save) && !b.input.released(Do::step), "once");
        b.key(Key::s, true);
        b.frame();
        check(b.input.pressed(Do::step) && !b.input.pressed(Do::save), "S alone steps");
        b.key(Key::leftControl, true);
        b.frame();
        check(!b.input.pressed(Do::save) && b.input.down(Do::step), "Ctrl after S saves nothing");
    }
    Bench b(list);
    b.devices.post(b.devices.mouse(), Mouse::wheel, {0, 2});
    b.frame();
    check(b.input.change(Do::scroll) == 2 && b.input.change(Do::zoom) == 0, "the wheel scrolls");
    b.key(Key::leftControl, true);
    b.devices.post(b.devices.mouse(), Mouse::wheel, {0, -1});
    b.frame();
    check(b.input.change(Do::scroll) == 0 && b.input.change(Do::zoom) == -1, "with Ctrl it zooms and does not scroll");
}

void wheel() {
    Bench b({{Do::step, "next", Type::button, {Mouse::wheelUp}}, {Do::save, "last", Type::button, {Mouse::wheelDown}}});
    const auto turn = [&](float by) { b.devices.post(b.devices.mouse(), Mouse::wheel, {0, by}), b.frame(); };
    turn(3);
    check(b.input.presses(Do::step) == 3 && b.input.tapped(Do::step) && !b.input.pressed(Do::save), "three notches are three presses");
    int presses = 0;
    for (int i = 0; i < 12; ++i)
        turn(.25f), presses += int(b.input.presses(Do::step));
    check(presses == 3, "a fine wheel gives " + std::to_string(presses) + " presses for three notches");
    turn(.75f), turn(-.5f);
    check(!b.input.pressed(Do::save), "half a notch back is no press");
    turn(-.5f);
    check(b.input.presses(Do::save) == 1, "a whole one is");
    turn(1e9f);
    check(b.input.presses(Do::step) <= 32, "a broken wheel does not hang the game");
}

void triggers() {
    Bench b;
    int presses = 0, releases = 0;
    for (const float v : {.1f, .45f, .52f, .45f, .5f, .4f, .51f, .3f, .4f, .49f}) {
        b.set(Pad::rightTrigger, {v, 0});
        b.frame();
        presses += b.input.pressed(Do::fire), releases += b.input.released(Do::fire);
    }
    check(presses == 1 && releases == 1, "a trembling trigger fires once, not " + std::to_string(presses) + " times");
}

void menus() {
    Bench b;
    b.input.enable(Sets::menu, true);
    b.set(Pad::leftStick, {.3f, .9f});
    b.frame();
    check(b.input.navigate(Do::choose) == ivec2(0, 1), "a stick goes one up");
    int steps = 0;
    for (int i = 0; i < 50; ++i)
        b.frame(), steps += b.input.navigate(Do::choose).y;
    check(steps == 4, "and repeats after half a second: " + std::to_string(steps));
    b.set(Pad::leftStick, {0, .45f});
    b.frame();
    b.set(Pad::leftStick, {0, .55f});
    b.frame();
    check(b.input.navigate(Do::choose) == ivec2(0), "a hand that trembles does not move on");
    b.set(Pad::leftStick, {0, 0}), b.set(Pad::left, {1, 0});
    b.frame();
    check(b.input.navigate(Do::choose) == ivec2(-1, 0), "the cross of the pad goes left");
}

void helpers() {
    Bench b;
    b.key(Key::space, true);
    b.frame();
    b.key(Key::space, false);
    for (int i = 0; i < 4; ++i)
        b.frame();
    check(b.input.take(Do::jump) && !b.input.take(Do::jump), "a jump just before landing counts once");
    b.key(Key::space, true);
    for (int i = 0; i < 8; ++i)
        b.frame();
    check(!b.input.take(Do::jump) && b.input.take(Do::jump, .2f), "a jump long before landing does not");

    b.input.toggle(Do::fire, true);
    const auto pull = [&] { b.set(Pad::rightTrigger, {1, 0}), b.frame(), b.set(Pad::rightTrigger, {0, 0}), b.frame(); };
    pull();
    check(b.input.down(Do::fire) && !b.input.released(Do::fire), "a toggled action stays on");
    b.input.enable(Sets::menu, true);
    b.frame();
    b.input.disable(Sets::menu);
    b.frame();
    check(b.input.down(Do::fire), "also through a menu");
    pull();
    check(!b.input.down(Do::fire), "until it is pressed again");
    pull();
    b.input.toggle(Do::fire, false);
    b.frame();
    check(!b.input.down(Do::fire) && b.input.cancelled(Do::fire), "changing the setting ends it");
    b.set(Pad::rightTrigger, {1, 0});
    b.frame();
    check(b.input.pressed(Do::fire), "and then it is held as usual");

    Bench two;
    two.key(Key::space, true);
    two.frame();
    two.set(Pad::south, {1, 0});
    two.frame();
    check(!two.input.pressed(Do::jump), "a second button for the same action is no second press");
    two.key(Key::space, false);
    two.frame();
    check(two.input.down(Do::jump) && !two.input.released(Do::jump), "it lasts until both are up");
    two.set(Pad::south, {0, 0});
    two.frame();
    check(two.input.released(Do::jump), "now");
    const State kept = two.input;
    two.frame();
    check(kept.released(Do::jump) && !two.input.released(Do::jump), "a copied state keeps its moment");
}

void losingDevices() {
    Bench b;
    b.key(Key::w, true), b.key(Key::space, true);
    b.set(Pad::rightTrigger, {1, 0}), b.set(Pad::rightStick, {1, 0});
    b.frame();
    b.devices.disconnect(b.pad);
    b.frame();
    check(b.input.cancelled(Do::fire) && !b.input.released(Do::fire) && b.input.look(Do::look) == vec2(0), "a pad that is gone lets go");
    check(b.input.down(Do::jump) && !b.devices.find(b.pad) && b.devices.list().size() == 3, "the keyboard goes on");
    b.set(Pad::south, {1, 0});
    b.frame();
    check(b.devices.events().empty(), "a device that is gone is silent");
    const auto again = b.devices.connect({.kind = DeviceKind::pad, .family = Family::playstation, .name = "Another"});
    b.devices.post(again, Pad::rightTrigger, 1);
    b.frame();
    check(b.input.pressed(Do::fire) && again != b.pad, "another pad takes over at once");
    b.devices.focusLost();
    b.frame();
    check(b.input.cancelled(Do::jump) && b.input.cancelled(Do::fire) && b.input.stick(Do::move) == vec2(0), "looking at another window lets everything go");
    b.key(Key::space, false);
    b.frame();
    check(!b.input.released(Do::jump), "a key that comes up later is nothing");
    b.devices.disconnect(b.devices.keyboard());
    check(b.devices.list().size() == 4, "the keyboard cannot be unplugged");
}

void prompts() {
    Bench b;
    check(b.input.source() == Source::keyboard && b.input.prompt(Do::jump).text == "Space", "the space bar at first");
    check(b.input.prompt(Do::move).text == "WASD" && b.input.prompt(Do::fire).text == "Left mouse button", "keys in the order of the hand");
    // A pad on the table drifts while the mouse plays.
    std::mt19937 random(3);
    std::uniform_real_distribution<float> drift(-.15f, .15f);
    for (int i = 0; i < 600; ++i) {
        b.set(Pad::leftStick, {drift(random), drift(random)}), b.set(Pad::rightTrigger, {std::abs(drift(random)), 0});
        b.devices.post(b.devices.mouse(), Mouse::move, {5, 1});
        b.frame();
        check(b.input.source() == Source::keyboard, "drift changes the prompts");
    }
    b.set(Pad::leftStick, {0, 0}), b.set(Pad::south, {1, 0});
    b.frame();
    check(b.input.source() == Source::pad && b.input.prompt(Do::jump).text == "A" && b.input.prompt(Do::fire).text == "RT", "a press on the pad does");
    b.devices.post(b.devices.mouse(), Mouse::move, {400, 0});
    b.frame();
    check(b.input.source() == Source::pad, "a bumped mouse does not");
    b.devices.post(b.devices.mouse(), Mouse::left, 1);
    b.frame();
    check(b.input.source() == Source::pad, "not twice within a quarter of a second");
    for (int i = 0; i < 20; ++i)
        b.frame();
    check(b.input.source() == Source::keyboard, "then a click does");
    const auto other = b.devices.connect({.kind = DeviceKind::pad, .family = Family::nintendo, .name = "Other"});
    b.devices.post(other, Pad::east, 1);
    b.frame(.5);
    check(b.input.prompt(Do::jump).text == "B" && b.input.prompt(Do::jump).binding == Binding(Pad::south), "the bottom button is B on this pad");
    check(b.input.prompt(Do::accept, Source::keyboard).text == "Enter" && b.input.prompt(Do::look, Source::touch).text == "Drag", "asked for one source");
    check(b.input.prompt(Do::choose, Source::pad).text == "D-pad" && b.input.prompt(Do::zoom, Source::pad).text.empty(), "and for one that has none");
    check(b.input.action("jump") == Id(Do::jump) && !b.input.action("jmp"), "actions by name");
    check(b.input.prompt(Do::zoom).source == Source::keyboard && !b.input.prompt(Do::zoom).text.empty(), "a player with a pad still learns how to zoom");
    // A steering wheel or a flight stick at rest is no pad.
    const auto throttle = b.devices.connect({.kind = DeviceKind::joystick, .name = "Throttle"});
    b.devices.post(throttle, joystickAxis(2), -1);
    b.frame(.5);
    check(b.input.source() == Source::pad && b.input.stick(Do::move) == vec2(0), "a parked throttle does nothing");
}

void players() {
    Devices devices;
    Actions one(devices, game()), two(devices, game());
    const auto first = devices.connect({.name = "First"}), second = devices.connect({.name = "Second"});
    one.own(devices.keyboard()), one.own(first), two.own(second);
    const auto frame = [&] { devices.advance(.1), one.update(), two.update(); };
    devices.post(first, Pad::south, 1);
    frame();
    check(one.pressed(Do::jump) && !two.pressed(Do::jump), "each player has a pad");
    devices.post(second, Pad::south, 1), devices.post(devices.keyboard(), Key::escape, 1);
    frame();
    check(!one.pressed(Do::jump) && two.pressed(Do::jump) && one.pressed(Do::pause) && !two.pressed(Do::pause), "and one the keyboard");
    two.disown(second);
    frame();
    check(two.cancelled(Do::jump), "a pad that is taken away lets go");
    one.own(second);
    devices.post(second, Pad::start, 1);
    frame();
    check(one.pressed(Do::pause) || one.down(Do::pause), "two pads for one player");
}

void mistakes() {
    Devices devices;
    const auto make = [&](std::vector<Action> list) { return [&devices, list] { Actions actions(devices, list); }; };
    refuses(make({{Do::jump, "jump", Type::button, {Key::space}}, {Do::fire, "jump", Type::button, {}}}), "called \"jump\"", "one name twice");
    refuses(make({{Do::jump, "jump", Type::button, {}}, {Do::jump, "hop", Type::button, {}}}), "\"jump\" and \"hop\"", "one number twice");
    refuses(make({{Do::jump, "", Type::button, {}}}), "name", "no name");
    refuses(make({{Do::jump, "a=b", Type::button, {}}}), "a=b", "a name that cannot be saved");
    refuses(make({{Do::jump, "jump", Type::button, {Pad::leftStick}}}), "\"jump\" cannot use Pad.leftStick", "a stick for a button");
    refuses(make({{Do::move, "move", Type::stick, {Key::w}}}), "KeyW", "a key for a stick");
    refuses(make({{Do::move, "move", Type::stick, {Mouse::move}}}), "Mouse.move", "a mouse for a stick");
    refuses(make({{Do::look, "look", Type::look, {Mouse::wheel}}}), "Mouse.wheel", "a wheel for a look");
    refuses(make({{Do::save, "save", Type::button, {chord(Pad::leftStick, Key::s)}}}), "cannot be held", "a chord with a stick");
    refuses(make({{Do::zoom, "zoom", Type::axis, {pair(Key::q, Mouse::move)}}}), "is not a button", "a pair with a mouse");
    refuses(make({{Do::jump, "jump", Type::button, {Key::none}}}), "empty", "an empty binding");
    Bench b;
    check(!b.input.pressed(Do::move) && !b.input.down(Do::scroll) && b.input.stick(Do::jump) == vec2(0), "wrong questions get nothing");
    check(!b.input.pressed(Do::move), "each is told once");
    const auto problems = b.input.problems();
    check(problems.size() == 3 && problems[0].contains("\"move\", which is a stick") && problems[1].contains("not in the list"), "and are told");
    b.devices.post(b.pad, Pad::south, std::numeric_limits<float>::infinity());
    b.devices.post({}, Key::space, 1);
    b.devices.advance(std::numeric_limits<double>::quiet_NaN());
    b.input.update();
    check(!b.input.down(Do::jump), "broken events are nothing");
}

void comingBack() {
    Bench b;
    raysynapse::input::detail::Held held;
    const auto say = [&](Pad control, glm::vec2 value) { held.say(b.devices, b.pad, control, value, b.devices.now()); };
    const auto frame = [&](float south, float trigger, glm::vec2 stick) {
        say(Pad::south, {south, 0}), say(Pad::rightTrigger, {trigger, 0}), say(Pad::leftStick, stick), held.back();
        b.frame();
    };
    frame(1, 0, {0, 0});
    check(b.input.pressed(Do::jump), "a pad presses");
    b.input.update();
    check(!b.input.pressed(Do::jump) && b.input.down(Do::jump), "an update without a new poll repeats nothing");
    frame(1, 0, {0, 0});
    check(b.input.down(Do::jump) && b.devices.events().empty(), "and says it once");
    held.away(), b.devices.focusLost();
    b.frame();
    frame(1, 1, {0, 1});
    check(!b.input.down(Do::jump) && !b.input.down(Do::fire) && b.input.stick(Do::move).y > .9f, "what was held elsewhere starts nothing, but a stick goes on");
    frame(0, 0, {0, 1});
    frame(1, 1, {0, 1});
    check(b.input.pressed(Do::jump) && b.input.pressed(Do::fire), "until it has been let go");
}
// Mistakes that a player would feel.
void handover() {
    // A menu closes with the button that also jumps. The fixed step hears of it after the menu is gone.
    Bench b;
    (void)b.input.step(1.f / 60);
    b.input.enable(Sets::menu, true);
    b.frame();
    (void)b.input.step(1.f / 60);
    b.set(Pad::south, {1, 0});
    b.frame();
    check(b.input.pressed(Do::accept), "the menu hears the button");
    b.input.disable(Sets::menu);
    check(!b.input.step(1.f / 60).pressed(Do::jump), "the button that closes a menu does not jump in a step");
    b.set(Pad::south, {0, 0});
    b.frame();
    const auto& later = b.input.step(1.f / 60);
    check(!later.pressed(Do::jump) && !later.released(Do::jump), "nor when it is let go");

    // Events during a pause of the fixed steps are not delivered afterwards.
    for (int i = 0; i < 120; ++i) {
        b.key(Key::space, i % 20 == 0);
        b.frame();
    }
    b.key(Key::d, true);
    for (int i = 0; i < 40; ++i)
        b.frame();
    const auto& back = b.input.step(1.f / 60);
    check(back.presses(Do::jump) == 0, "presses from a long pause are over");
    near(back.stick(Do::move).x, 1, 1e-6, "but what is held still counts");
    b.key(Key::space, true);
    b.frame(.4); // A single long frame is not a pause.
    check(b.input.step(1.f / 60).pressed(Do::jump), "a press in a slow frame counts");
}
void menuOpensWhileWalking() {
    Bench b;
    b.set(Pad::leftStick, {0, 1});
    b.frame();
    b.input.enable(Sets::menu, true);
    int moves = 0;
    for (int i = 0; i < 90; ++i)
        b.frame(), moves += std::abs(b.input.navigate(Do::choose).y);
    check(moves == 0, "a stick that is pushed while a menu opens does not move its cursor");
    b.set(Pad::leftStick, {0, 0});
    b.frame();
    b.set(Pad::leftStick, {0, 1});
    b.frame();
    check(b.input.navigate(Do::choose) == ivec2(0, 1), "the next push does");
}
void chordAcrossSets() {
    auto actions = game();
    actions.push_back({Do::save, "save", Type::button, {chord(Key::leftControl, Key::s)}, Sets::hud});
    Bench b(actions);
    b.input.enable(Sets::hud);
    b.key(Key::s, true);
    b.frame();
    near(b.input.stick(Do::move).y, -1, 1e-6, "S walks while Ctrl+S belongs to a set above");
    b.key(Key::s, false), b.key(Key::leftControl, true), b.key(Key::s, true);
    b.frame();
    check(b.input.pressed(Do::save), "Ctrl+S saves");
    near(b.input.stick(Do::move).y, 0, 1e-6, "and does not walk");
}
void joinWhileHeld() {
    Bench b;
    const auto other = b.devices.connect({.kind = DeviceKind::pad, .name = "Second"});
    b.devices.post(other, Pad::south, 1);
    b.devices.post(other, Pad::leftStick, vec2(1, 0));
    b.frame();
    b.input.own(b.pad);
    b.frame();
    check(b.input.cancelled(Do::jump) && !b.input.down(Do::jump), "a button of someone else ends when a player owns a pad");
    near(b.input.stick(Do::move).x, 0, 1e-6, "and so does their stick");
}
void toggleEndsWithItsSet() {
    auto actions = game();
    actions.push_back({Do::step, "crouch", Type::button, {Key::c}, Sets::hud, true});
    Bench b(actions);
    b.input.enable(Sets::hud);
    b.key(Key::c, true), b.key(Key::c, false);
    b.frame();
    b.input.enable(Sets::menu, true);
    b.frame();
    check(b.input.down(Do::step), "a toggle stays on under a menu");
    b.input.disable(Sets::menu), b.input.disable(Sets::hud);
    b.frame();
    check(b.input.cancelled(Do::step) && !b.input.down(Do::step), "and ends with its own set");
}

// Players choose their own controls.
void remapping() {
    Bench b;
    const auto press = [&](Key key) { b.key(key, true), b.frame(), b.key(key, false), b.frame(); };
    b.key(Key::d, true);
    b.frame();
    b.input.listen(Do::jump, Source::keyboard);
    check(b.input.listening() > 7.9f, "it listens");
    b.frame();
    check(b.input.stick(Do::move) == vec2(0) && !b.input.heard(), "what was held neither goes on nor counts");
    b.key(Key::d, false);
    b.set(Pad::south, {1, 0}), b.set(Pad::south, {0, 0});
    b.frame();
    check(!b.input.heard() && !b.input.pressed(Do::jump), "another device is not meant");
    b.key(Key::f, true);
    b.frame();
    auto change = b.input.heard();
    check(change && !b.input.heard() && !b.input.listening(), "one answer, once");
    check(change && change->from == Control(Key::space) && change->to == Control(Key::f) && change->others.empty(), "F for Space");
    check(!b.input.pressed(Do::jump) && b.input.bind(*change), "it does nothing before it is bound");
    b.key(Key::f, false);
    b.frame();
    press(Key::space);
    check(!b.input.tapped(Do::jump), "Space is free");
    b.key(Key::f, true);
    b.frame();
    check(b.input.pressed(Do::jump) && b.input.prompt(Do::jump, Source::keyboard).text == "F", "F jumps, and the prompt says so");
    b.key(Key::f, false);
    b.set(Pad::south, {1, 0});
    b.frame();
    check(b.input.pressed(Do::jump), "the pad stays as it was");
    b.set(Pad::south, {0, 0});
    check(!b.input.bind(*change), "a change that is out of date is refused");

    // One direction of four, and a key that is in use.
    b.input.listen(Do::move, Source::keyboard, 0, 0);
    b.key(Key::s, true), b.key(Key::s, false);
    b.frame();
    change = b.input.heard();
    check(change && change->after == cross(Key::s, Key::a, Key::w, Key::d), "two directions change places");
    b.input.listen(Do::pause, Source::keyboard);
    b.key(Key::f, true), b.key(Key::f, false);
    b.frame();
    change = b.input.heard();
    check(change && change->others.size() == 1 && change->others[0] == Id(Do::jump), "F jumps already");
    check(change && b.input.bind(*change) && b.input.prompt(Do::jump, Source::keyboard).text == "Esc" && b.input.prompt(Do::pause, Source::keyboard).text == "F", "they swap");
    b.input.reset();
    check(b.input.prompt(Do::jump, Source::keyboard).text == "Space" && b.input.save() == "controls 1\n", "back to the start");

    // Cancellation, and controls of the wrong type.
    b.input.listen(Do::jump, Source::keyboard);
    press(Key::escape);
    check(!b.input.listening() && !b.input.heard() && !b.input.pressed(Do::pause), "Escape leaves");
    b.input.listen(Do::pause, Source::keyboard);
    press(Key::escape);
    check(b.input.heard().has_value(), "but it can be chosen for what it does");
    b.input.listen(Do::jump, Source::keyboard, 0, 0, 1);
    for (int i = 0; i < 70; ++i) b.frame();
    check(!b.input.listening(), "the time ends");
    b.input.listen(Do::jump, Source::pad);
    b.set(Pad::rightTrigger, {.3f, 0}), b.frame();
    b.set(Pad::leftStick, {1, 0}), b.frame();
    check(b.input.listening() > 0, "neither half a trigger nor a stick is a button");
    b.set(Pad::rightTrigger, {.9f, 0}), b.frame();
    change = b.input.heard();
    check(change && change->to == Control(Pad::rightTrigger), "a trigger is");
    b.input.listen(Do::move, Source::pad);
    b.set(Pad::rightStick, {0, .9f}), b.frame();
    change = b.input.heard();
    check(change && change->after == Binding(Pad::rightStick), "the other stick walks");
    b.input.listen(Do::fire, Source::keyboard, 1);
    b.devices.post(b.devices.mouse(), Mouse::wheel, vec2(0, 1)), b.frame();
    change = b.input.heard();
    check(change && !change->from && change->to == Control(Mouse::wheelUp) && b.input.bind(*change), "a notch of the wheel, as one more");
    check(b.input.save() == "controls 1\nbind fire: Mouse.left, Pad.rightTrigger, Mouse.wheelUp\n", b.input.save());
    b.input.bind(Do::fire, {Mouse::left});
    const auto missing = b.input.without(Source::pad);
    check(std::ranges::find(missing, Id(Do::fire)) != missing.end() && std::ranges::find(missing, Id(Do::jump)) == missing.end(), "fire cannot be reached with a pad");
    refuses([&] { b.input.bind(Do::jump, {Pad::leftStick}); }, "does not work as a button", "a stick for a button");
}
void savedControls() {
    Bench a, b;
    a.input.bind(Do::jump, {Key::f, chord(Key::leftControl, Key::j), Pad::west});
    a.input.bind(Do::move, {cross(Key::up, Key::left, Key::down, Key::right), Pad::rightStick});
    a.input.toggle(Do::fire, true);
    auto settings = a.input.settings();
    settings.mouseTurn = .00137f, settings.invertLookY = true, settings.leftStick.inner = .2f, settings.stickTurn.y = 1.1f;
    a.input.settings(settings);
    const auto text = a.input.save();
    check(b.input.load(text).empty() && b.input.save() == text && b.input.settings() == settings, "saved and loaded:\n" + b.input.save());
    b.key(Key::f, true), b.frame();
    check(b.input.pressed(Do::jump), "the loaded key works");
    check(b.input.load("controls 1\r\n  bind jump :  KeyG \r\n").empty() && b.input.prompt(Do::jump, Source::keyboard).text == "G" && b.input.settings() == Settings(), "by hand, and without the rest");

    const auto before = b.input.save();
    for (const auto* damaged : {"", "x", "controls", "controls x\nbind jump: KeyH", "{\"jump\": 1}"})
        check(b.input.load(damaged) == std::vector<std::string>{"The text is not a saved control set. The controls are unchanged"} && b.input.save() == before, "a damaged file changes nothing");
    const auto said = b.input.load("controls 7\nbind jump: KeyH, Pad.leftStick\nbind fly: KeyV\nset rumble: loud\nset hold: 99\nset gyro: 2\ntoggle move: on\n");
    check(said.size() == 3 && said[0] == "\"bind jump: KeyH, Pad.leftStick\" is not valid here. The default is kept" && b.input.prompt(Do::jump, Source::keyboard).text == "Space" && b.input.settings().hold == 10, "what fits is used");
    check(b.input.save() == "controls 1\nset hold: 10\nbind fly: KeyV\nset gyro: 2\n", "and what is not known is kept:\n" + b.input.save());

    // Damaged text: no crash, and the actions stay usable.
    std::mt19937 random(7);
    for (int i = 0; i < 4000; ++i) {
        auto broken = text;
        for (int n = 0; n < 1 + i % 6; ++n)
            broken[random() % broken.size()] = char(random() % 3 ? 32 + random() % 95 : random() % 256);
        (void)b.input.load(broken);
        b.key(Key(4 + random() % 30), random() % 2), b.set(Pad::leftStick, {float(random() % 200) / 100 - 1, 0});
        b.frame(), (void)b.input.step(1.f / 60);
        check(b.input.load(b.input.save()).empty(), "what was saved can be loaded");
    }
}
void recordings() {
    const auto digest = [](Actions& input, const State& step) {
        std::string out;
        for (const State* s : {static_cast<const State*>(&input), &step})
            for (const auto id : {Do::jump, Do::fire, Do::pause})
                out += std::to_string(s->presses(id)) + (s->down(id) ? "d" : "") + (s->tapped(id) ? "t" : "") + (s->longPressed(id) ? "l" : "") + (s->cancelled(id) ? "c" : "") + ' ';
        const auto way = input.stick(Do::move), turn = input.look(Do::look);
        return out + std::to_string(way.x) + ' ' + std::to_string(way.y) + ' ' + std::to_string(turn.x) + ' ' + std::to_string(turn.y);
    };
    std::vector<std::string> first, second;
    std::string tape;
    {
        Bench b;
        std::mt19937 random(3);
        b.devices.record(true);
        auto late = Device{};
        for (int i = 0; i < 900; ++i) {
            if (random() % 9 == 0) b.key(random() % 2 ? Key::space : Key::w, random() % 2);
            if (random() % 40 == 0) b.key(Key::p, random() % 2); // Not used by an action, so it is not recorded.
            if (random() % 7 == 0) b.set(Pad::leftStick, {float(random() % 2001) / 1000 - 1, float(random() % 2001) / 1000 - 1});
            if (random() % 11 == 0) b.set(Pad::rightTrigger, {float(random() % 256) / 255, 0});
            b.devices.post(b.devices.mouse(), Mouse::move, vec2(float(random() % 21) - 10, float(random() % 21) - 10));
            if (i == 200) late = b.devices.connect({.kind = DeviceKind::pad, .name = "Late one"});
            if (i > 200 && i < 400 && random() % 5 == 0) b.devices.post(late, Pad::south, float(random() % 2));
            if (i == 400) b.devices.disconnect(late);
            if (i == 600) b.devices.focusLost();
            b.frame();
            first.push_back(digest(b.input, b.input.step(1.f / 60)));
        }
        const auto soFar = b.devices.recording();
        b.devices.record(false);
        tape = b.devices.recording();
        check(tape == soFar, "a recording that ended is still there");
        b.frame();
        check(b.devices.recording() == tape, "and nothing is added");
    }
    for (const auto& [value, text] : {std::pair(.1, "0.1"), {0., "0"}, {-2.5, "-2.5"}, {1. / 3, "0.3333333333333333"}, {123456.789, "123456.789"}})
        check(detail::shortest(value) == text, "a number has the same text everywhere: " + detail::shortest(value));
    for (const auto& [value, text] : {std::pair(.1f, "0.1"), {1.f, "1"}, {-.70710678f, "-0.70710677"}, {.25f, "0.25"}, {.12345679f, "0.12345679"}})
        check(detail::shortest(value) == text, "and so has a short one: " + detail::shortest(value));
    check(!tape.contains("KeyP") && tape.contains("Late one"), "only the keys of the game are written");
    Bench b;
    const auto there = b.devices.list().size();
    check(b.devices.play(tape) && b.devices.playing(), "it plays");
    for (int i = 0; i < 900; ++i) {
        b.key(Key::space, i % 3 == 0), b.set(Pad::rightTrigger, {1, 0}); // No query in between.
        b.frame();
        second.push_back(digest(b.input, b.input.step(1.f / 60)));
    }
    const auto [one, two] = std::ranges::mismatch(first, second);
    check(one == first.end(), "the same in every step, but at " + std::to_string(one - first.begin()) + (one == first.end() ? "" : ": " + *one + " / " + *two));
    b.frame();
    check(!b.devices.playing() && b.devices.list().size() == there, "and leaves nothing behind");
    b.key(Key::space, false), b.key(Key::space, true), b.frame();
    check(b.input.pressed(Do::jump), "then the player is heard again");
    for (const std::string& bad : {std::string(), std::string("input 1\n"), tape.substr(0, tape.size() / 2), "x" + tape})
        check(!b.devices.play(bad) && !b.devices.playing(), "a damaged recording is refused");
    check(b.devices.pressed() == b.devices.keyboard(), "who pressed");

    // A demo that the player ends, and a second recording over the first.
    b.key(Key::space, false), b.frame();
    check(b.devices.play(tape), "again");
    for (int i = 0; i < 250; ++i) b.frame();
    check(b.devices.list().size() > there && !b.devices.interrupted(), "its gamepads are there");
    b.key(Key::space, true), b.frame();
    check(b.devices.interrupted() == b.devices.keyboard() && !b.input.pressed(Do::jump), "a real key is told, but does nothing");
    check(b.devices.play(tape) && b.devices.list().size() == there, "the second starts without the gamepads of the first");
    for (int i = 0; i < 250; ++i) b.frame();
    b.devices.stop();
    b.frame();
    check(!b.devices.playing() && !b.devices.interrupted() && b.devices.list().size() == there && !b.input.down(Do::jump) && b.input.stick(Do::move) == vec2(0), "stopped, and all is let go");
    b.key(Key::space, false), b.key(Key::space, true), b.frame();
    check(b.input.pressed(Do::jump), "and the player plays");
}

// A recording ends at its limit, says so and can be played.
void recordingLimit() {
    Bench b;
    const auto press = [&](int frames) {
        for (int i = 0; i < frames; ++i)
            b.key(Key::space, i % 2 == 0), b.frame();
    };
    b.devices.record(true, 400);
    press(4);
    check(!b.devices.recordingFull(), "a short recording is complete");
    press(200);
    const auto tape = b.devices.recording();
    check(b.devices.recordingFull() && tape.size() > 400 && tape.size() < 600, "a recording ends at its limit: " + std::to_string(tape.size()));
    press(20);
    check(b.devices.recording() == tape && b.devices.recordingFull(), "nothing is added after the limit");
    check(b.devices.play(tape) && b.devices.playing(), "what was recorded plays");
    b.devices.stop();
    b.devices.record(true);
    check(!b.devices.recordingFull(), "a new recording starts without the mark");
    b.devices.record(false);
}

// A backend that reports lifted fingers and keeps what the motors are told.
struct Fake final : detail::Backend {
    std::vector<Rumble> sent;
    using Backend::Backend;
    void poll() override {}
    void rumble(Device, const Rumble& effect) override { sent.push_back(effect); }
    void lift(double seconds, float moved) { lifted(seconds, moved, devices.now()); }
    static Fake& in(Devices& devices) {
        auto made = std::make_unique<Fake>(devices);
        auto& out = *made;
        attach(devices, std::move(made));
        return out;
    }
};
void taps() {
    Bench b;
    auto& fake = Fake::in(b.devices);
    const auto tapped = [&](double seconds, float moved) {
        b.frame();
        fake.lift(seconds, moved), b.frame();
        return b.input.pressed(Do::jump);
    };
    check(tapped(.1, 3) && tapped(.25, 8), "a short touch is a tap");
    check(!tapped(.5, 3) && !tapped(.1, 20), "a long touch and a drag are none");
    auto settings = b.input.settings();
    settings.touchTap = .6f, settings.touchMove = 30;
    b.input.settings(settings);
    check(tapped(.5, 3) && tapped(.1, 20) && !tapped(.7, 3) && !tapped(.1, 40), "the settings decide what a tap is");
    const auto text = b.input.save();
    check(text.contains("set touchTap: 0.6") && text.contains("set touchMove: 30"), "and are saved:\n" + text);
    Actions other(b.devices, game()); // A second player without the touchscreen leaves the limits alone.
    other.own(b.pad);
    b.frame(), other.update();
    fake.lift(.5, 3), b.frame();
    check(b.input.pressed(Do::jump), "the player who has the touchscreen decides");
}
void rumbles() {
    Bench b;
    auto& fake = Fake::in(b.devices);
    const auto shaking = b.devices.connect({.kind = DeviceKind::pad, .name = "Shaking", .rumble = true});
    b.devices.rumble(shaking, {.low = .2f, .seconds = 90});
    for (int i = 0; i < 31; ++i)
        b.devices.rumble(shaking, {.low = .1f, .seconds = 1});
    b.devices.rumble(shaking, {.low = .9f, .seconds = .5f});
    b.frame();
    check(!fake.sent.empty() && fake.sent.back().low == .9f, "a strong effect is felt beside 32 others");
    for (int i = 0; i < 75; ++i) b.frame(1);
    check(fake.sent.back().low == .2f && fake.sent.back().seconds > 0, "a long effect lasts for its whole duration");
    for (int i = 0; i < 20; ++i) b.frame(1);
    check(fake.sent.back().seconds == 0, "and ends");
}

// Gamepads that are read without XInput, with synthetic reports.
void pads() {
    namespace hid = detail::hid;
    using hid::Model;
    using Report = std::vector<std::uint8_t>;
    const auto has = [](const hid::Reading& r, std::initializer_list<Pad> wanted) {
        std::uint32_t bits = 0;
        for (const auto pad : wanted)
            bits |= 1u << unsigned(pad);
        return r.buttons == bits;
    };
    const auto near = [](float a, float b) { return std::abs(a - b) < .01f; };
    const auto sealed = [](Report report) { // As the pad does it, by Bluetooth.
        const auto sum = hid::checksum(0xA1, hid::Bytes(report).first(74));
        for (unsigned i = 0; i < 4; ++i)
            report[74 + i] = std::uint8_t(sum >> 8 * i);
        return report;
    };
    const Report digits{'2', '3', '4', '5', '6', '7', '8', '9'};
    check(hid::checksum('1', digits) == 0xCBF43926, "the sum that every CRC-32 has");

    // Identification.
    using Numbers = std::pair<std::uint16_t, std::uint16_t>;
    check(hid::numbers(R"(\\?\HID#VID_054C&PID_0CE6&MI_03#7&1b2c&0&0000#{4d1e55b2-f16f-11cf-88cb-001111000030})") == Numbers(0x054C, 0x0CE6), "by cable");
    check(hid::numbers(R"(\\?\hid#{00001124-0000-1000-8000-00805f9b34fb}_vid&0002054c_pid&09cc#8&2f&0&0000#{4d1e55b2})") == Numbers(0x054C, 0x09CC), "by Bluetooth");
    for (const auto* other : {"", "vid", "vid_", "vid_12&pid_0ce6", "HID#CONVERTEDDEVICE", "vid_054c", "pid_0ce6&vid"})
        check(!hid::numbers(other), other);
    check(hid::find(0x054C, 0x0CE6) && hid::find(0x057E, 0x2009) && !hid::find(0x3434, 0xD030) && !hid::find(0x045E, 0x0B12), "only those it can read");
    check(hid::listed("0x054c/0x0ce6, 0x057E/0x2009", 0x057E, 0x2009) && hid::listed("054c/0ce6", 0x054C, 0x0CE6), "Steam has it");
    check(!hid::listed("0x054c/0x0ce6", 0x054C, 0x09CC) && !hid::listed("", 1, 1) && !hid::listed("/,x/y,0x/0x,054c", 0x054C, 0x0CE6), "or not");
    const auto real = hid::steamPad("[slot 0]\r\nname=Xbox\r\nVID=0x045e\r\nPID=0x0b12\r\n[slot 1]\nname = DualSense Wireless Controller\nVID=0x054c\nPID=3302\n", 1);
    check(real && real->vendor == 0x054C && real->product == 0x0CE6 && real->name == "DualSense Wireless Controller", "the pad behind Steam's");
    check(!hid::steamPad("[slot 0]\nname=x\n", 0) && !hid::steamPad("VID=0x054c", 0) && !hid::steamPad("", 0), "or nothing");

    // DualSense by cable, by Bluetooth, and by Bluetooth before it is awake.
    Report sense(64);
    sense[0] = 1, sense[1] = 255, sense[2] = 0, sense[3] = 128, sense[4] = 127, sense[5] = 255, sense[6] = 51;
    sense[8] = 0x20 | 1, sense[9] = 0x01 | 0x20, sense[10] = 0x02 | 0x40, sense[53] = 0x17;
    auto r = hid::read(Model::dualSense, true, sense);
    check(r && has(*r, {Pad::south, Pad::up, Pad::right, Pad::leftBumper, Pad::start, Pad::touchpad}), "the buttons of a DualSense");
    check(r && r->left == vec2(1, 1) && near(r->right.x, 0) && near(r->right.y, 0) && r->leftTrigger == 1 && near(r->rightTrigger, .2f) && near(r->battery, .7f), "its sticks, triggers and battery");
    const auto edge = hid::read(Model::dualSenseEdge, true, sense);
    check(edge && has(*edge, {Pad::south, Pad::up, Pad::right, Pad::leftBumper, Pad::start, Pad::touchpad, Pad::paddle2}), "an Edge has more");
    Report air(78);
    air[0] = 0x31, air[1] = 0x10;
    std::copy(sense.begin() + 1, sense.end(), air.begin() + 2);
    check(hid::read(Model::dualSense, false, sealed(air)) == r, "the same by Bluetooth");
    auto broken = sealed(air);
    broken[10] ^= 0x80;
    check(!hid::read(Model::dualSense, false, broken), "a damaged one is dropped");
    Report brief(78);
    brief[0] = 1, brief[1] = 0, brief[2] = 255, brief[3] = brief[4] = 128, brief[5] = 0x80 | 8, brief[6] = 0x08, brief[7] = 1, brief[9] = 255;
    r = hid::read(Model::dualSense, false, brief);
    check(r && has(*r, {Pad::north, Pad::guide}) && r->left == vec2(-1, -1) && r->rightTrigger == 1 && r->leftTrigger == 0 && r->battery == -1, "a brief one");

    // DualShock 4.
    Report shock(64);
    shock[0] = 1, shock[1] = shock[2] = shock[3] = shock[4] = 128, shock[5] = 0x10 | 5, shock[6] = 0x10 | 0x80, shock[7] = 0xFC | 1, shock[8] = 128, shock[30] = 0x1B;
    r = hid::read(Model::dualShock4, true, shock);
    check(r && has(*r, {Pad::west, Pad::down, Pad::left, Pad::select, Pad::rightStickPress, Pad::guide}) && near(r->leftTrigger, .5f) && r->battery == 1, "a DualShock 4");
    Report wide(547);
    wide[0] = 0x11, wide[1] = 0xC0;
    std::copy(shock.begin() + 1, shock.end(), wide.begin() + 3);
    check(hid::read(Model::dualShock4, false, sealed(wide)) == r, "by Bluetooth");
    wide[1] = 0;
    check(!hid::read(Model::dualShock4, false, sealed(wide)), "one about sound");

    // Switch Pro, whose sticks have to be asked where they rest.
    const auto pack = [](unsigned x, unsigned y) { return std::array{std::uint8_t(x), std::uint8_t(x >> 8 | (y & 15) << 4), std::uint8_t(y >> 4)}; };
    const auto memory = [&](std::initializer_list<std::pair<unsigned, unsigned>> values, bool own) {
        Report out;
        if (own)
            out = {0xB2, 0xA1};
        for (const auto& [x, y] : values)
            for (const auto byte : pack(x, y))
                out.push_back(byte);
        return out;
    };
    hid::Calibration calibration;
    check(hid::calibrate(calibration, hid::leftStickMade, memory({{1400, 1300}, {2000, 2100}, {1200, 1100}}, false)), "the left stick");
    check(hid::calibrate(calibration, hid::rightStickMade, memory({{2050, 1950}, {1250, 1150}, {1450, 1350}}, false)), "the right one, in another order");
    check(!hid::calibrate(calibration, hid::leftStickOwn, Report(11, 0xFF)) && !hid::calibrate(calibration, hid::leftStickMade, Report(9, 0xFF)) &&
          !hid::calibrate(calibration, hid::leftStickMade, {}) && !hid::calibrate(calibration, 0x1234, Report(11)), "empty memory changes nothing");
    Report nintendo(64);
    nintendo[0] = 0x30, nintendo[2] = 0x60, nintendo[3] = 0x04 | 0x80, nintendo[4] = 0x20 | 0x02, nintendo[5] = 0x02 | 0x40;
    std::ranges::copy(pack(3400, 2100), nintendo.begin() + 6), std::ranges::copy(pack(2050 - 1250, 1950 + 675), nintendo.begin() + 9);
    r = hid::read(Model::switchPro, true, nintendo, calibration);
    check(r && has(*r, {Pad::south, Pad::share, Pad::start, Pad::up, Pad::leftBumper}) && r->rightTrigger == 1 && r->leftTrigger == 0 && near(r->battery, .75f), "a Switch pad");
    check(r && near(r->left.x, 1) && near(r->left.y, 0) && near(r->right.x, -1) && near(r->right.y, .5f), "and its sticks");
    check(hid::calibrate(calibration, hid::rightStickOwn, memory({{2150, 1950}, {1250, 1150}, {1450, 1350}}, true)) && near(calibration.axes[2].middle, 2150), "the player's own goes first");
    nintendo[0] = 0x3F;
    check(!hid::read(Model::switchPro, true, nintendo) && !hid::read(Model::switchPro, true, Report{0x30, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}), "not awake yet");

    // Motor reports.
    auto out = hid::motors(Model::dualShock4, true, 0, 1, .5f, false);
    check(out.size() == 32 && out[0] == 5 && out[1] == 1 && out[4] == 128 && out[5] == 255, "a DualShock 4 shakes");
    out = hid::motors(Model::dualSense, true, 0, 1, .5f, true);
    check(out.size() == 48 && out[0] == 2 && out[1] == 2 && out[3] == 128 && out[4] == 255 && out[39] == 4, "a DualSense shakes");
    out = hid::motors(Model::dualSense, false, 18, 1, 0, false);
    check(out.size() == 78 && out[0] == 0x31 && out[1] == 0x20 && out[2] == 0x10 && out[3] == 3 && out[5] == 0 && out[6] == 128 && out[41] == 0, "an older one, by Bluetooth");
    const auto sum = hid::checksum(0xA2, hid::Bytes(out).first(74));
    check(out[74] == std::uint8_t(sum) && out[77] == std::uint8_t(sum >> 24), "with a sum");
    check(hid::motors(Model::switchPro, true, 17, 0, 0, false) == Report{0x10, 1, 0, 1, 0x40, 0x40, 0, 1, 0x40, 0x40}, "a Switch pad at rest");
    check(hid::motors(Model::switchPro, true, 0, 1, 1, false) == Report{0x10, 0, 0, 0xC9, 0x40, 0x72, 0, 0xC9, 0x40, 0x72}, "and at full strength");
    check(hid::order(3, 0x03, Report{0x30}) == Report{1, 3, 0, 1, 0x40, 0x40, 0, 1, 0x40, 0x40, 3, 0x30}, "an order");

    // Arbitrary bytes: no crash, and sticks stay within the unit circle.
    std::mt19937 random(11);
    for (int i = 0; i < 40000; ++i) {
        Report any(random() % 4 ? 64 + random() % 20 : random() % 600);
        for (auto& byte : any)
            byte = std::uint8_t(random());
        if (!any.empty())
            any[0] = std::array<std::uint8_t, 6>{0x01, 0x11, 0x31, 0x30, 0x21, std::uint8_t(random())}[random() % 6];
        if (any.size() >= 78 && random() % 2)
            any = sealed(any);
        hid::Calibration odd;
        (void)hid::calibrate(odd, std::array{hid::leftStickMade, hid::rightStickMade, hid::leftStickOwn, hid::rightStickOwn}[random() % 4], any);
        if (const auto got = hid::read(Model(random() % 4), random() % 2, any, odd))
            for (const float v : {got->left.x, got->left.y, got->right.x, got->right.y, got->leftTrigger, got->rightTrigger})
                check(v >= -1 && v <= 1, "within its way");
    }
}
} // namespace

void pausing() {
    Devices devices;
    raysynapse::render::TimeControl time;
    const auto frame = [&](Key key, bool down) {
        devices.post(devices.keyboard(), key, down ? 1.f : 0.f);
        devices.advance(1. / 60);
        drive(time, devices);
        return time.advance(.5f);
    };
    check(frame(Key::w, true) == .5f && !time.paused(), "another key does nothing");
    check(frame(Key::p, true) == 0 && time.paused(), "P stops the game");
    check(frame(Key::none, false) == 0 && time.paused(), "a held key counts once");
    check(frame(Key::p, false) == 0 && frame(Key::n, true) == time.stepSeconds, "N moves it by one frame");
    check(frame(Key::n, false) == 0 && frame(Key::p, true) == .5f && !time.paused(), "P lets it go on");
    (void)frame(Key::p, false);
    raysynapse::render::DebugHistory past;
    raysynapse::render::DebugDraw draws;
    for (int i = 0; i < 5; ++i)
        (void)past.show(draws, i, {640, 360});
    const auto look = [&](Key key, bool down) {
        devices.post(devices.keyboard(), key, down ? 1.f : 0.f);
        devices.advance(1. / 60);
        drive(past, time, devices);
        (void)past.show(draws, 4, {640, 360});
    };
    look(Key::comma, true), look(Key::none, false);
    check(past.looking() && time.paused() && past.text().starts_with("1.00 s ago"), "comma pauses and shows the frame before");
    look(Key::comma, false), look(Key::period, true);
    check(!past.looking() && time.paused(), "period goes forward again");
    look(Key::period, false), time.pause(false);
    devices.write(true);
    check(frame(Key::p, true) == .5f && !time.paused(), "who writes a p stops nothing");
}

int main() {
    pausing();
    pads();
    remapping(), savedControls(), recordings(), recordingLimit(), taps(), rumbles();
    handover(), menuOpensWhileWalking(), chordAcrossSets(), joinWhileHeld(), toggleEndsWithItsSet();
    comingBack();
    names();
    sticks();
    firstPressAfterLoading();
    neverLosesAPress();
    sameAtEveryRate();
    lookingAround();
    walking();
    sets();
    chords();
    wheel();
    triggers();
    menus();
    helpers();
    losingDevices();
    prompts();
    players();
    mistakes();
    if (failures)
        return std::fprintf(stderr, "%d input checks failed\n", failures), 1;
    std::puts("Input checks passed");
}
