// The profiler with a clock the test controls, and with real threads.
#include "profile-panel.hpp"

#include <chrono>
#include <iostream>
#include <stdexcept>
#include <limits>
#include <string>
#include <thread>
#include <vector>

using namespace engine::render;

namespace {
void require(bool ok, const char* what) {
    if (!ok)
        throw std::runtime_error(what);
}
bool near(double a, double b) { return std::abs(a - b) < 1e-6; }
template <class F> void rejects(F&& run, const char* what) {
    try {
        run();
    } catch (const std::exception&) {
        return;
    }
    throw std::runtime_error(what);
}

// Frames made of zones with times in milliseconds.
struct Clock {
    Profiler& profiler;
    std::int64_t now = 1'000'000'000'000;
    void frame(double ms) {
        profiler.frame(std::chrono::steady_clock::time_point(
            std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::nanoseconds(now))));
        begun = now;
        now += std::int64_t(ms * 1e6);
    }
    std::int64_t begun = 0;
    void zone(const char* name, double from, double to, unsigned depth = 0, ZoneKind kind = ZoneKind::work) const {
        auto& thread = detail::profileThread();
        thread.push({name, begun + std::int64_t(from * 1e6), begun + std::int64_t(to * 1e6), thread.track,
                     std::uint16_t(depth), kind});
    }
    [[nodiscard]] ProfileSpan pass(const char* name, double from, double to) const {
        return {name, begun + std::int64_t(from * 1e6), begun + std::int64_t(to * 1e6), 0, 0, ZoneKind::work};
    }
};

void numbers() {
    Profiler profiler;
    require(profiler.summary().frames == 0 && !profiler.latest() && profiler.trace().size() > 20, "empty is fine");
    profiler.start();
    Clock clock{profiler};
    for (int i = 0; i < 100; ++i) {
        clock.frame(i == 99 ? 40 : i >= 95 ? 20 : 10);
        clock.zone("inner", 1, 2, 1);
        clock.zone("inner", 2, 3, 1);
        clock.zone("update", 1, 5);
        clock.zone("wait", 5, 6, 0, ZoneKind::wait);
        clock.zone("short", 6, 6); // A coarse clock gives it the start of the next one.
        clock.zone("choose", 6, 6, 1);
        clock.zone("draw", 6, 7);
        profiler.count("bodies", i % 2 ? 10 : 20);
        profiler.count("bodies", 1);
        const std::vector passes{clock.pass("shadows", 6, 7), clock.pass("scene", 6.5, 9)};
        profiler.addPasses(profiler.ticket(), passes);
    }
    clock.frame(10);
    const auto all = profiler.summary();
    require(all.frames == 100 && near(all.average, (95 * 10 + 4 * 20 + 40) / 100.), "the average");
    require(all.median == 10 && all.p95 == 10 && all.p99 == 20 && all.worst == 40, "times that a share stays under");
    require(near(all.late, .01) && all.hitches == 1, "one frame was late, and a hitch");
    require(near(all.cpu, 6), "work ends with the last zone and leaves waits out");
    require(all.gpu && near(*all.gpu, 3), "overlapping passes count once");
    const auto rows = profiler.rows(ProfileTrack::game, 0);
    require(rows.size() == 6 && rows[3].name == "short" && rows[4].name == "draw" && rows[5].name == "choose" && rows[5].depth == 1,
            "the order they ended in decides, not the clock");
    require(rows[0].name == "update" && rows[1].name == "inner" && rows[1].depth == 1 &&
                rows[2].name == "wait" && rows[2].kind == ZoneKind::wait,
            "zones lie below the zone that holds them");
    require(near(rows[0].ms, 4) && near(rows[0].own, 2) && near(rows[1].ms, 2) && near(rows[1].calls, 2), "with their times");
    const auto passes = profiler.rows(ProfileTrack::graphics, 0);
    require(passes.size() == 2 && near(passes[0].ms, 1) && near(passes[1].ms, 2), "a pass has the time it adds to those before");
    require(near(profiler.counters(100).front().value, 16), "a counter adds up in a frame and is averaged");
    require(profiler.latest()->number == 100 && profiler.latest(1)->number == 99 && !profiler.latest(100), "frames by age");
}

void limits() {
    const auto of = [](double frame, double cpu, double gpu) {
        Profiler profiler;
        profiler.start();
        Clock clock{profiler};
        for (int i = 0; i < 20; ++i) {
            clock.frame(frame);
            clock.zone("work", 0, cpu);
            if (gpu > 0) {
                const std::vector passes{clock.pass("all", 0, gpu)};
                profiler.addPasses(profiler.ticket(), passes);
            }
        }
        return profiler.summary().limit;
    };
    require(of(16, 15, 3) == FrameLimit::processor && of(16, 3, 15) == FrameLimit::graphics, "one of them");
    require(of(16, 15, 15) == FrameLimit::both && of(16, 3, 3) == FrameLimit::display, "both or none");
    require(of(16, 3, 0) == FrameLimit::unknown && of(16, 15, 0) == FrameLimit::processor, "without the graphics card");
}

void hitches() {
    Profiler profiler({.holdOnHitch = true});
    profiler.start();
    Clock clock{profiler};
    const auto usual = [&](int frames) {
        for (int i = 0; i < frames; ++i) {
            clock.frame(16);
            clock.zone("ai", 1, 4);
            clock.zone("draw", 4, 6);
        }
    };
    usual(30);
    clock.frame(90);
    clock.zone("compile", 5, 65, 1);
    clock.zone("draw", 4, 66);
    clock.zone("ai", 1, 4);
    usual(5);
    require(profiler.hitches().size() == 1, "found once");
    const auto& hitch = profiler.hitches().front();
    require(hitch.frame == 31 && near(hitch.ms, 90) && near(hitch.usual, 16), "with its frame");
    require(hitch.causes.size() == 1 && hitch.causes[0].name == "compile" && near(hitch.causes[0].ms, 60) &&
                hitch.causes[0].usual == 0,
            "and what took so long");
    require(hitch.why() == "Frame 31 took 90.0 ms, usually 16.0: compile 60.0 ms, usually 0.0", "in words");
    usual(20);
    require(!profiler.running() && profiler.trace().find("compile") != std::string::npos, "the recording is held");
    profiler.start();
    require(profiler.running() && profiler.hitches().empty() && profiler.kept() == 0, "and starts again from nothing");

    usual(20);
    clock.frame(4000);
    profiler.skip();
    usual(5);
    require(profiler.hitches().empty() && profiler.summary().worst < 17, "a pause is no hitch");
}

void memory() {
    Profiler profiler({.spans = 256, .frames = 8});
    profiler.start();
    Clock clock{profiler};
    for (int i = 0; i < 1000; ++i) {
        clock.frame(5);
        for (int zone = 0; zone < 50; ++zone)
            clock.zone("z", zone * .05, zone * .05 + .04);
        const std::vector passes{clock.pass("p", 0, 1)};
        profiler.addPasses(profiler.ticket(), passes);
        profiler.addPasses(1, passes);                    // Of no recording.
        profiler.addPasses(profiler.ticket() - 9, passes); // Long gone.
        profiler.addPasses(profiler.ticket() + 5, passes); // Not yet.
    }
    require(profiler.kept() == 8 && profiler.summary().frames == 8, "old frames make room");
    require(profiler.rows(ProfileTrack::game, 0).size() == 1 && !profiler.csv().empty(), "with the zones that are left");
    clock.frame(5);
    for (int zone = 0; zone < 9000; ++zone)
        clock.zone("z", 0, 1);
    clock.frame(5);
    require(profiler.lost() == 9000 - 8192, "what does not fit is counted");
    profiler.count("bad", std::numeric_limits<double>::quiet_NaN()); // Left out.
    for (int i = 0; i < 40; ++i)
        profiler.count(profiler.name("n" + std::to_string(i)), i);
    clock.frame(5);
    require(profiler.counters(1).size() == Profiler::maxCounts, "32 counters a frame");
    require(profiler.name("n3").c_str() == profiler.name("n3").c_str(), "a kept name stays the same");
    rejects([] { Profiler wrong({.spans = 1}); }, "too few spans");
    rejects([] { Profiler wrong({.target = 0}); }, "no target");
}

// A browser build has threads only when it asks for them.
#if defined(__EMSCRIPTEN__) && !defined(__EMSCRIPTEN_PTHREADS__)
constexpr int WORKERS = 0;
#else
constexpr int WORKERS = 4;
#endif

void threads() {
    { const Zone nothing("nobody records"); }
    Profiler profiler;
    profiler.start();
    rejects([] { Profiler other; other.start(); }, "one at a time");
    require(Profiler::active() == &profiler, "which the renderer finds");
    std::vector<std::thread> workers;
    std::atomic<bool> go = true;
    for (int i = 0; i < WORKERS; ++i)
        workers.emplace_back([&, i] {
            nameProfileThread("worker " + std::to_string(i));
            while (go) {
                const Zone outer("job");
                Zone inner("part");
                inner.end();
                inner.end(); // Once is enough.
                std::this_thread::sleep_for(std::chrono::microseconds(20));
            }
        });
    for (int i = 0; i < 200; ++i) {
        profiler.frame();
        const Zone zone("game");
        std::this_thread::sleep_for(std::chrono::microseconds(200));
    }
    go = false;
    for (auto& worker : workers)
        worker.join();
    profiler.frame();
    profiler.frame();
    const auto rows = profiler.rows(ProfileTrack::threads, 0);
    require(profiler.lost() == 0, "all of it arrived");
    if (WORKERS) {
        require(rows.size() == 12 && rows[1].name == "job" && rows[2].name == "part" && rows[2].depth == 2,
                "each thread has its table, also after it ended");
        require(rows[0].name.starts_with("worker") && rows[0].ms >= rows[1].ms * .999, "below its name");
        require(profiler.trace().find("worker 2") != std::string::npos, "the file has the names");
    }
    require(profiler.rows().size() == 1 && profiler.rows()[0].name == "game", "apart from the game");
    profiler.stop();
    { const Zone nothing("after the end"); }
    Profiler next;
    next.start();
    next.frame(), next.frame();
    require(next.rows().empty(), "nothing is left over");
}

void files() {
    Profiler profiler;
    profiler.start();
    Clock clock{profiler};
    for (int i = 0; i < 3; ++i) {
        clock.frame(8);
        clock.zone("say \"hi\"\\", 1, 2);
        profiler.count("a, b", 1.5);
        const std::vector passes{clock.pass("scene", 2, 3)};
        profiler.addPasses(profiler.ticket(), passes);
    }
    clock.frame(8);
    const auto trace = profiler.trace(), csv = profiler.csv(), json = profiler.json();
    require(trace.find("{\"ph\":\"X\",\"pid\":1,\"tid\":0,\"name\":\"scene\",\"ts\":2000.000,\"dur\":1000.000}") != std::string::npos,
            "a pass in microseconds");
    require(trace.find("say \\\"hi\\\"\\\\") != std::string::npos, "names are escaped");
    require(csv == "frame,ms,cpu_ms,gpu_ms,hitch,\"a, b\"\n1,8.000,2.000,1.000,0,1.500\n2,8.000,2.000,1.000,0,1.500\n"
                   "3,8.000,2.000,1.000,0,1.500\n",
            "a row for each frame");
    require(json.starts_with("{\"frames\":3,\"averageMs\":8.000") && json.ends_with("\"hitches\":[]}"), "a report");
    std::cout << json << '\n';
}
void panel() {
    Profiler profiler;
    DebugDraw draws;
    ProfilePanel waiting, view;
    std::vector<DebugRecord> out;
    const Perspective camera{.eye = {0, 0, 5}, .forward = {0, 0, -1}, .fovY = 1, .aspect = 16.f / 9, .nearClip = .1f, .farClip = 100};
    waiting.draw(draws, profiler);
    require(draws.build(camera, 720, out).labels == 2, "it says that nothing records");
    profiler.start();
    Clock clock{profiler};
    for (int i = 0; i < 90; ++i) {
        clock.frame(i == 80 ? 80 : 16);
        clock.zone("Update the game", 0, i == 80 ? 70 : 4);
        profiler.count("Draws", 1234), profiler.count("Triangles", 2345678);
        const std::vector passes{clock.pass("Scene", 4, 9), clock.pass("Shadow page", 9, 10)};
        profiler.addPasses(profiler.ticket(), passes);
    }
    clock.frame(16);
    draws.frame(0);
    view.draw(draws, profiler);
    const auto stats = draws.build(camera, 720, out);
    require(stats.labels >= 10 && stats.dropped == 0 && stats.refused == 0 && stats.triangles > 100, "bars and lines");
}
} // namespace

int main() {
    try {
        numbers();
        limits();
        hitches();
        memory();
        threads();
        files();
        panel();
    } catch (const std::exception& error) {
        std::cerr << "profile: " << error.what() << '\n';
        return 1;
    }
}
