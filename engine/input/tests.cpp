// Input without a device: every press, stick and mouse here is made up.
#include "backend.hpp"
#include "input.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <limits>
#include <random>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using namespace engine::input;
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
    engine::input::detail::Held held;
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

    // A game that stops its steps while it is paused does not hear of the pause afterwards.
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
    b.frame(.4); // One long frame is no pause.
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
} // namespace

int main() {
    handover(), menuOpensWhileWalking(), chordAcrossSets(), joinWhileHeld(), toggleEndsWithItsSet();
    comingBack();
    names();
    sticks();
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
