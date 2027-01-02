// The log, the console and its panel. No device required.
#include "console-panel.hpp"
#include "console.hpp"
#include "debug-history.hpp"
#include "time-control.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace {
using namespace raysynapse::render;

void require(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}
void same(const std::string& got, const std::string& wanted) {
    if (got != wanted)
        throw std::runtime_error("got\n" + got + "\ninstead of\n" + wanted);
}

void logs() {
    require(!Log::active(), "none runs by itself");
    writeLog(LogLevel::info, "test", "nobody hears this");
    Log log(3);
    std::vector<std::string> heard;
    log.pass([&](const LogLine& line) { heard.push_back(line.text); });
    log.start();
    require(Log::active() == &log, "it runs");
    writeLog(LogLevel::detail, "gpu", "too small");
    writeLog(LogLevel::info, "gpu", "one");
    writeLog(LogLevel::info, "gpu", "one");
    writeLog(LogLevel::warning, "gpu", "a \"quoted\"\nword");
    auto lines = log.last();
    require(lines.size() == 2 && lines[0].repeats == 2 && lines[1].number == 2, "repeats count, details stay out");
    require(heard.size() == 2, "a repeated line is told once");
    require(log.json(1).find("\"level\":\"warning\",\"topic\":\"gpu\",\"text\":\"a \\\"quoted\\\"\\u000aword\",\"repeats\":1}") != std::string::npos, "as JSON");
    log.show(LogLevel::error, "gpu");
    log.show(LogLevel::detail);
    writeLog(LogLevel::warning, "gpu", "hidden");
    writeLog(LogLevel::detail, "game", "seen");
    writeLog(LogLevel::error, "gpu", "worse");
    lines = log.last();
    require(lines.size() == 3 && lines[0].number == 2 && lines[1].text == "seen", "each topic has its level, the oldest leaves");
    require(log.last(9, LogLevel::warning).size() == 2 && log.last(1)[0].text == "worse", "the newest from a level on");
    {
        Log other;
        other.start();
        writeLog(LogLevel::info, "game", "elsewhere");
        require(other.last().size() == 1, "the newest log hears");
        log.stop();
        require(Log::active() == &other, "one that does not run stops nothing");
    }
    require(!Log::active(), "a log that goes away stops");
}

void threads() {
#ifndef __EMSCRIPTEN__
    Log log(10000);
    log.start();
    std::vector<std::thread> many;
    for (int t = 0; t < 4; ++t)
        many.emplace_back([t] {
            for (int i = 0; i < 500; ++i)
                writeLog(LogLevel::info, "thread", std::to_string(t * 1000 + i));
        });
    for (auto& thread : many)
        thread.join();
    require(log.last().size() == 2000, "every thread is heard");
#endif
}

enum class Weather { clear, rain };

void settings() {
    Console console;
    bool grass = true;
    float density = .1f;
    int crates = 3;
    std::string title = "Yard";
    Weather weather = Weather::clear;
    int told = 0;
    const auto tell = [&] { ++told; };
    console.add("grass", grass, "Shows the grass", tell);
    console.add("fog.density", density, "Per metre", {0, 1}, tell);
    console.add("crates", crates, "", {0, 100});
    console.add("title", title);
    console.add("weather", weather, {{"clear", Weather::clear}, {"rain", Weather::rain}}, "Of the day", tell);
    console.command("spawn", "Puts something down: spawn WHAT", [&](Console::Words words) -> std::string {
        if (words.empty())
            throw std::runtime_error("Say what");
        return "One " + words[0];
    }, [] { return std::vector<std::string>{"crate", "barrel"}; });

    same(console.run("fog.density"), "fog.density 0.1  (0 to 1)  Per metre");
    same(console.run("weather"), "weather clear  (clear, rain)  Of the day");
    same(console.changes(), "");
    same(console.run("fog.density 0.25; grass off\nweather rain # and a comment; crates 9"), "fog.density 0.25\ngrass off\nweather rain");
    require(density == .25f && !grass && weather == Weather::rain && crates == 3 && told == 3, "it reaches the variables");
    same(console.run("title \"A \\\"new\\\" yard; #2\""), "title A \"new\" yard; #2");
    same(console.run("title two words"), "title two words");
    same(console.run("toggle grass"), "on");
    same(console.changes(), "fog.density 0.25\ntitle \"two words\"\nweather rain\n");
    const auto kept = console.changes();
    same(console.run("reset fog.density"), "fog.density 0.1  (0 to 1)  Per metre");
    console.run("reset all");
    require(console.changes().empty() && title == "Yard", "as at first");
    console.run(kept);
    same(console.changes(), kept);

    bool good = true;
    for (const auto& [line, answer] : std::vector<std::pair<std::string, std::string>>{
             {"fog.densty 1", "There is no setting or command \"fog.densty\". Did you mean \"fog.density\"?"},
             {"qqqqqqq", "There is no setting or command \"qqqqqqq\""},
             {"fog.density thick", "\"thick\" is not a valid number"},
             {"fog.density nan", "\"nan\" is not a valid number"},
             {"fog.density 2", "2 is outside 0 to 1"},
             {"fog.density 1 2", "fog.density takes one value"},
             {"crates 1.5", "\"1.5\" is not a valid whole number"},
             {"grass maybe", "Use on or off, not \"maybe\""},
             {"weather snow", "\"snow\" is not valid. Use one of: clear, rain"},
             {"toggle crates", "\"crates\" is not an on/off setting"},
             {"spawn", "Say what"}}) {
        same(console.run(line, &good), answer);
        require(!good, "it says that this did not work");
    }
    require(density == .25f && crates == 3, "a mistake changes nothing");
    same(console.run("spawn crate", &good), "One crate");
    require(good && console.run("  ;; # nothing", &good).empty() && good, "nothing is fine");

    require(console.suggest("fo") == std::vector<std::string>{"fog.density"}, "a beginning");
    require(console.suggest("dens") == std::vector<std::string>{"fog.density"}, "a part");
    require(console.suggest("weather r").at(0) == "rain" && console.suggest("weather ").size() == 2, "a choice");
    require(console.suggest("spawn b") == std::vector<std::string>{"barrel"}, "of a command");
    require(console.suggest("grass on; cra") == std::vector<std::string>{"crates"}, "after another");
    require(console.suggest("toggle ") == std::vector<std::string>{"grass"}, "only switches");
    require(console.run("help fog").starts_with("fog.density"), "help finds a word");
    require(!Console::active(), "nobody else reaches it");
    console.start();
    require(Console::active() == &console, "until it starts");
    require(console.json().find("\"fog.density\":{\"kind\":\"number\",\"value\":0.25,\"changed\":true,\"low\":0,\"high\":1,\"help\":\"Per metre\"}") != std::string::npos, "as JSON");

    const auto refused = [](auto&& body) {
        try {
            body();
        } catch (const std::invalid_argument&) {
            return true;
        }
        return false;
    };
    require(refused([&] { console.add("grass", grass); }), "a name is taken once");
    require(refused([&] { console.add("two words", grass); }) && refused([&] { console.add("", grass); }), "a name is one word");
    require(refused([&] { console.add("empty", density, "", {2, 1}); }), "a range has room");
    console.remove("grass");
    console.add("grass", grass);
    console.command("leave", "", [&](Console::Words) { console.remove("leave"); return std::string("Gone"); });
    same(console.run("leave"), "Gone");
    require(!console.entries().contains("leave"), "a command may remove itself");
}

void panel() {
    Log log;
    log.start();
    Console console;
    float height = 1;
    console.add("sun.height", height, "", {0, 90});
    ConsolePanel panel(console);
    DebugDraw draws;
    writeLog(LogLevel::warning, "gpu", "before it was open");
    panel.draw(draws, {800, 600});
    require(draws.empty(), "closed, it draws nothing");
    panel.open = true;
    using Key = ConsolePanel::Key;
    panel.type("su");
    panel.press(Key::complete);
    panel.type(" 45x\b");
    panel.draw(draws, {800, 600});
    require(!draws.empty(), "open, it draws");
    panel.type("\n");
    require(height == 45, "Enter runs the line");
    panel.press(Key::up);
    panel.press(Key::left);
    panel.press(Key::left);
    panel.type("1");
    panel.press(Key::remove);
    panel.press(Key::remove);
    panel.type("\n");
    require(height == 1, "an older line comes back and changes in the middle");
    panel.press(Key::up);
    panel.press(Key::up);
    panel.press(Key::up);
    panel.press(Key::down);
    panel.press(Key::down);
    panel.type("sun.height 7\xC3\xA9\b\n");
    require(height == 7, "a letter of two bytes goes as one");
    // Arbitrary key sequences and output sizes are safe.
    unsigned dice = 7;
    for (int i = 0; i < 20000; ++i) {
        dice = dice * 1664525 + 1013904223;
        const auto pick = dice >> 24;
        if (pick < 10)
            panel.press(Key(pick));
        else if (pick < 14)
            panel.type(std::array{"\xC3\xA9", "\xF0\x9F\x98\x80", " ", "\n"}[pick - 10]);
        else if (pick < 120)
            panel.type(std::string(1, char('a' + pick % 26)));
        else if (pick == 120)
            draws.clear(), panel.draw(draws, {float(dice >> 20 & 1023), float(dice >> 10 & 1023)});
    }
}

void time() {
    TimeControl time;
    require(time.advance(.5f) == .5f && time.advance(-1) == 0 && time.advance(NAN) == 0, "it runs with the clock");
    time.speed(.2f);
    require(std::abs(time.advance(.5f) - .1f) < 1e-6f, "slow motion");
    time.pause();
    require(time.paused() && time.advance(.5f) == 0, "it stands still");
    time.step(2);
    require(time.advance(.5f) == time.stepSeconds && time.advance(0) == time.stepSeconds && time.advance(.5f) == 0, "two frames, each with the same length");
    require(std::abs(time.seconds() - (.6 + 2. / 60)) < 1e-6, "all of it together");
    time.step(5), time.pause(false);
    require(std::abs(time.advance(.5f) - .1f) < 1e-6f, "it goes on, without the steps that were left");
    time.speed(1e6f); // Any finite scale is valid.
    require(time.advance(.5f) == 5e5f && std::isfinite(time.advance(std::numeric_limits<float>::max())), "a large scale");
    for (const float bad : {-1.f, INFINITY, NAN})
        try {
            time.speed(bad);
            require(false, "a speed that makes no sense must be refused");
        } catch (const std::invalid_argument&) {
        }
    Console console;
    addCommands(console, time);
    same(console.run("speed 2"), "speed is 2");
    same(console.run("speed fast"), "speed needs a finite number from 0, not fast");
    same(console.run("speed 2x"), "speed needs a finite number from 0, not 2x");
    same(console.run("step 3"), "3 frames");
    require(time.paused(), "step pauses");
    same(console.run("step -1"), "step needs a whole number from 1, not -1");
    same(console.run("step 0"), "step needs a whole number from 1, not 0");
    same(console.run("pause"), "The game is running");
    same(console.run("pause"), "The game is paused. step advances it by one frame");
}

void history() {
    DebugHistory past(100, 1 << 20);
    DebugDraw draws;
    const auto wall = [&] { // Always the same.
        for (int i = 0; i < 2000; ++i)
            draws.line({float(i), 0, 0}, {float(i), 1, 0});
    };
    double seconds = 0;
    for (int i = 0; i < 150; ++i) {
        draws.frame(.1f);
        for (int one = 0; one <= i % 3; ++one) // Comes first and changes, so that all others move in the list.
            draws.line({0, float(i), 0}, {1, float(one), 0}, {.channel = draws.channel("moving")});
        wall();
        draws.text({0, 2, 0}, "wall");
        past.value("height", i);
        if (i % 50 == 0)
            past.value("rare", i), past.note("Jump " + std::to_string(i));
        require(&past.show(draws, seconds += .1, {640, 360}) == &draws, "while the game runs, its own shapes are drawn");
    }
    require(past.frames() == 100 && std::abs(past.seconds() - 9.9) < 1e-6, "the oldest frames go");
    // 100 frames of 2,000 lines would need 10 MB.
    require(past.bytes() < 700000 && past.bytes() > 50000, "what stays the same is kept once");
    past.look(-50);
    draws.frame(.1f), wall();
    auto& then = past.show(draws, seconds, {640, 360});
    require(&then != &draws && past.looking() && past.frames() == 100, "it stands still, so nothing new is kept");
    require(then.labelCount() > 3 && then.size() > 2001, "the older shapes with the values and graphs");
    same(past.text(), "5.00 s ago, frame 50 of 100\nheight 99");
    past.look(1);
    same(past.text(), "4.90 s ago, frame 51 of 100\nheight 100\nrare 100\nJump 100");
    past.look(-1000);
    require(past.text().starts_with("9.90 s ago, frame 1 of 100"), "not before the first");
    past.look(1000);
    require(!past.looking(), "the newest is now");
    past.wind(-1);
    for (int i = 0; i < 30; ++i)
        (void)past.show(draws, seconds, {640, 360});
    require(past.text().starts_with("1.10 s ago"), "a held key goes one frame, waits and then goes on");
    require(&past.show(draws, seconds + .1, {640, 360}) == &draws && !past.looking(), "when the game goes on, it is now again");
    const auto table = past.csv();
    require(table.starts_with("seconds,\"height\",\"rare\",notes\n") && table.find(",100,100,\"Jump 100\"\n") != std::string::npos && table.find(",101,,\n") != std::string::npos, "as a table");

    // Every kind of shape is restored exactly.
    DebugHistory exact;
    DebugDraw all;
    all.sphere({1, 2, 3}, .7f, {.fill = .3f}).box({0, 0, 0}, {1, 2, 3}, glm::mat4(1), {.color = {1, 0, 0, .5f}, .width = 3, .depth = DebugDepth::always});
    all.arrow({0, 0, 0}, {0, 3, 0}).line({5, 5, 5}, {6, 6, 6}, {.width = 1, .channel = all.channel("other one")}).line({6, 6, 6}, {7, 7, 7}, {.width = 1});
    all.text({0, 1, 0}, "words"), all.screenBox({10, 10}, {90, 40}, {.fill = 1}), all.screenText({12, 12}, "on the screen");
    const Perspective camera{.eye = {0, 2, 12}, .forward = {0, 0, -1}, .fovY = 1, .aspect = 1.7f, .nearClip = .1f, .farClip = 100};
    std::vector<DebugRecord> wanted, got;
    (void)all.build(camera, 360, wanted);
    (void)exact.show(all, 1, {640, 360});
    all.clear();
    (void)exact.show(all, 2, {640, 360});
    exact.look(-1);
    (void)exact.show(all, 2, {640, 360}).build(camera, 360, got);
    std::size_t next = 0; // The panel draws more between them, and changes none.
    for (const auto& record : got)
        next += next < wanted.size() && record == wanted[next];
    require(wanted.size() > 200 && next == wanted.size(), "each shape is as it was");

    // Channels beyond 256 and long notes are kept whole.
    DebugHistory many;
    DebugDraw rich;
    for (int i = 0; i < 300; ++i)
        (void)rich.channel("channel " + std::to_string(i));
    rich.line({1, 2, 3}, {2, 3, 3}, {.channel = rich.channel("channel 299")});
    std::vector<DebugRecord> single, with, without;
    (void)rich.build(camera, 360, single);
    const auto report = std::string(300, 'x') + " end";
    many.note(report);
    (void)many.show(rich, 1, {640, 360});
    rich.clear();
    (void)many.show(rich, 2, {640, 360});
    many.look(-1);
    auto& old = many.show(rich, 2, {640, 360});
    (void)old.build(camera, 360, with);
    require(old.show(old.channel("channel 299"), false), "the channel is known");
    (void)old.build(camera, 360, without);
    require(single.size() == 1 && std::ranges::count(with, single[0]) == 1 && std::ranges::count(without, single[0]) == 0, "a shape keeps its channel");
    require(many.text().ends_with("\n" + report) && many.csv().find(report) != std::string::npos, "a long note is complete");

    // Many shapes that all change exhaust the memory limit. The remaining frames are restored exactly.
    DebugHistory full(1000, 1 << 20);
    for (int i = 0; i < 60; ++i) {
        draws.frame(.1f);
        for (int line = 0; line < 1000; ++line)
            draws.line({float(i), float(line), 0}, {0, 0, 1});
        (void)full.show(draws, i + 1., {640, 360});
        require(full.bytes() <= 1 << 20, "never more than the limit");
    }
    require(full.frames() == 60, "all frames stay, and older ones lose their shapes");
    std::vector<double> gaps; // From the newest to the oldest.
    for (int i = 1; i < 59; ++i) {
        full.look(-1);
        const auto words = full.text();
        constexpr std::string_view before = "Shapes from ";
        const auto at = words.find(before);
        gaps.push_back(at == std::string::npos ? 0 : std::strtod(words.c_str() + at + before.size(), nullptr));
    }
    require(std::ranges::count(gaps, 0.) > 25 && *std::max_element(gaps.begin(), gaps.begin() + 8) == 0 && *std::ranges::max_element(gaps) <= 6, "the newest have all, and no gap is long");
    full.now();
    for (int i = 0; i < 1000; ++i) {
        draws.frame(.1f);
        (void)full.show(draws, 100. + i, {640, 360});
    }
    require(full.bytes() < 400000 && full.frames() == 1000, "empty frames need little, and the memory of the others is free again");
    TimeControl time;
    Console console;
    addCommands(console, full, time);
    require(console.run("back 10").starts_with("10.00 s ago") && time.paused(), "back pauses");
    require(console.run("forward 4").starts_with("6.00 s ago"), "forward");
    same(console.run("back up"), "back needs a whole number of frames from 1, not up");
    same(console.run("forward 0"), "forward needs a whole number of frames from 1, not 0");
    same(console.run("now"), "The game is running");
    require(!time.paused() && !full.looking(), "it goes on");
}
} // namespace

int main() {
    try {
        settings();
        require(!Console::active(), "one that goes away stops");
        logs();
        threads();
        panel();
        time();
        history();
    } catch (const std::exception& problem) {
        std::fprintf(stderr, "Console: %s\n", problem.what());
        return 1;
    }
    std::puts("The log and the console pass");
}
