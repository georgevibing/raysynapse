#pragma once

// Where the time of a frame goes. Put a Zone around a piece of work, call Profiler::frame() once a
// frame, and read the last seconds as numbers, as a table or as a file for a timeline viewer. The
// renderer adds its own zones and the passes of the graphics card. While no profiler records, a Zone
// is one look at a flag. While one records, nothing here allocates after the first frame of a thread.
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace engine::render {
class Profiler;
// The name of a zone or a counter: a literal, or a text the Profiler keeps for you with name().
class ProfileName {
  public:
    template <std::size_t N> consteval ProfileName(const char (&literal)[N]) : text(literal) {}
    [[nodiscard]] constexpr const char* c_str() const noexcept { return text; }

  private:
    friend class Profiler;
    struct Kept {};
    constexpr ProfileName(Kept, const char* kept) noexcept : text(kept) {}
    const char* text;
};

enum class ZoneKind : std::uint8_t {
    work,
    wait, // For the screen, the graphics card or another thread. Not counted as work of the frame.
};

// One finished zone. Times are nanoseconds of std::chrono::steady_clock.
struct ProfileSpan {
    const char* name = "";
    std::int64_t begin = 0, end = 0;
    std::uint16_t track = 0, depth = 0;
    ZoneKind kind = ZoneKind::work;
};

namespace detail {
// Written by its own thread, emptied by the thread that calls Profiler::frame().
class ProfileThread {
  public:
    static constexpr std::size_t capacity = 8192;

    void push(const ProfileSpan& span) noexcept {
        const auto at = head.load(std::memory_order_relaxed);
        if (at - tail.load(std::memory_order_acquire) >= capacity) {
            lost.fetch_add(1, std::memory_order_relaxed);
            return;
        }
        spans[std::size_t(at % capacity)] = span;
        head.store(at + 1, std::memory_order_release);
    }
    template <class F> void drain(F&& take) {
        const auto end = head.load(std::memory_order_acquire);
        for (auto at = tail.load(std::memory_order_relaxed); at < end; ++at)
            take(spans[std::size_t(at % capacity)]);
        tail.store(end, std::memory_order_release);
    }
    std::atomic<std::uint64_t> head{0}, tail{0};
    std::atomic<std::uint32_t> lost{0};
    std::atomic<bool> gone{false};
    std::uint16_t track = 0, depth = 0; // The depth belongs to the writer.
    std::string name;                   // Under the lock of the list.
    std::vector<ProfileSpan> spans = std::vector<ProfileSpan>(capacity);
};
struct ProfileThreads {
    std::mutex guard;
    std::vector<std::shared_ptr<ProfileThread>> all;
    std::uint16_t next = 1; // 0 is the graphics card.
};
inline ProfileThreads& profileThreads() {
    static ProfileThreads threads;
    return threads;
}
inline ProfileThread& profileThread() {
    struct Holder {
        std::shared_ptr<ProfileThread> own = std::make_shared<ProfileThread>();
        Holder() {
            auto& threads = profileThreads();
            const std::lock_guard lock(threads.guard);
            own->track = threads.next++;
            threads.all.push_back(own);
        }
        ~Holder() { own->gone.store(true, std::memory_order_release); }
        Holder(const Holder&) = delete;
        Holder& operator=(const Holder&) = delete;
    };
    thread_local const Holder here;
    return *here.own;
}
inline std::atomic<Profiler*> profiling{nullptr}; // The one that records.
[[nodiscard]] inline std::int64_t profileNow() noexcept {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch())
        .count();
}
} // namespace detail

// Times the rest of its scope, on any thread. Zones nest.
class [[nodiscard]] Zone {
  public:
    explicit Zone(ProfileName name, ZoneKind kind = ZoneKind::work) {
        if (!detail::profiling.load(std::memory_order_relaxed))
            return;
        thread = &detail::profileThread();
        span = {name.c_str(), detail::profileNow(), 0, thread->track, thread->depth++, kind};
    }
    ~Zone() { end(); }
    // Ends before the scope does.
    void end() noexcept {
        if (!thread)
            return;
        --thread->depth;
        span.end = detail::profileNow();
        thread->push(span);
        thread = nullptr;
    }
    Zone(const Zone&) = delete;
    Zone& operator=(const Zone&) = delete;

  private:
    detail::ProfileThread* thread = nullptr;
    ProfileSpan span;
};
// What the current thread is called in tables and files.
inline void nameProfileThread(std::string_view name) {
    auto& own = detail::profileThread();
    const std::lock_guard lock(detail::profileThreads().guard);
    own.name = name;
}

// What keeps the frame from being shorter.
enum class FrameLimit {
    unknown, // No frame yet, or no time from the graphics card and a processor with room to spare.
    processor,
    graphics,
    both,
    display, // Both are done early and wait for the screen.
};
[[nodiscard]] constexpr const char* describe(FrameLimit limit) noexcept {
    switch (limit) {
    case FrameLimit::processor:
        return "processor";
    case FrameLimit::graphics:
        return "graphics card";
    case FrameLimit::both:
        return "processor and graphics card";
    case FrameLimit::display:
        return "display";
    case FrameLimit::unknown:
        break;
    }
    return "unknown";
}

// All times are milliseconds.
struct ProfileFrame {
    std::uint64_t number = 0; // Counted from 1.
    double ms = 0;            // From the start of this frame to the start of the next.
    double cpu = 0;           // Without waits and without what follows the last zone of the frame.
    std::optional<double> gpu; // While a pass ran. Empty until it arrives, or where nothing measures it.
    bool hitch = false;
    bool skipped = false; // Marked with skip(). Left out of every summary.
};
struct ProfileSummary {
    std::size_t frames = 0;
    double average = 0, median = 0, p95 = 0, p99 = 0, worst = 0;
    double cpu = 0;            // Average.
    std::optional<double> gpu; // Average of the frames that have one.
    double late = 0;           // Share of the frames that took more than 1.5 times the target.
    std::size_t hitches = 0;
    FrameLimit limit = FrameLimit::unknown;
};
// One line of the table: a zone below the zone that holds it.
struct ProfileRow {
    std::string_view name;
    unsigned depth = 0;
    ZoneKind kind = ZoneKind::work;
    double ms = 0;    // Average of a frame.
    double own = 0;   // Without the zones inside it.
    double worst = 0; // Of a single frame.
    double calls = 0; // Average of a frame.
};
struct ProfileCount {
    std::string_view name;
    double value = 0;
};
struct ProfileHitch {
    std::uint64_t frame = 0;
    double ms = 0, usual = 0; // This frame, and the median of those before.
    struct Cause {
        std::string_view name;
        double ms = 0, usual = 0;
    };
    std::vector<Cause> causes; // What took longer than usual, the longest first. At most 4.
    [[nodiscard]] std::string why() const {
        const auto number = [](double value) {
            char text[32];
            std::snprintf(text, sizeof(text), "%.1f", value);
            return std::string(text);
        };
        std::string text = "Frame " + std::to_string(frame) + " took " + number(ms) + " ms, usually " + number(usual);
        for (std::size_t i = 0; i < causes.size(); ++i)
            text += (i ? ", " : ": ") + std::string(causes[i].name) + " " + number(causes[i].ms) + " ms, usually " +
                    number(causes[i].usual);
        return causes.empty() ? text + ". No zone explains it" : text;
    }
};
enum class ProfileTrack {
    game,    // The thread that calls frame().
    threads, // The others, each below its name.
    graphics,
};

namespace detail {
// Zones by the path that leads to them, with the time of one frame and of all.
struct ProfileTree {
    struct Zone {
        ProfileSpan span;
        std::uint64_t frame = 0;
    };
    struct Node {
        std::string_view name;
        ZoneKind kind = ZoneKind::work;
        std::vector<std::size_t> children;
        double all = 0, now = 0, worst = 0, inside = 0, calls = 0; // Milliseconds. `now` is of one frame.
        std::uint64_t frame = 0;
        void add(double ms, std::uint64_t in) {
            now = in == frame ? now + ms : ms;
            frame = in, all += ms, worst = (std::max)(worst, now);
        }
    };
    std::vector<Node> nodes = std::vector<Node>(1);

    std::size_t child(std::size_t parent, std::string_view name, ZoneKind kind) {
        for (const auto id : nodes[parent].children)
            if (nodes[id].name == name)
                return id;
        nodes[parent].children.push_back(nodes.size());
        auto& made = nodes.emplace_back();
        made.name = name, made.kind = kind;
        return nodes.size() - 1;
    }
    // The zones of one thread over any number of frames, in the order they ended. That order and the depth
    // give the tree exactly: a coarse clock gives several zones the same start, and a zone of a worker may
    // end some frames after those inside it.
    void add(std::span<const Zone> zones, std::size_t root = 0) {
        // From the last to the first, whatever holds a zone comes before it.
        links.assign(zones.size() + 1, {NONE, NONE});
        stack.clear();
        for (auto i = zones.size(); i-- > 0;) {
            while (!stack.empty() && zones[stack.back()].span.depth >= zones[i].span.depth)
                stack.pop_back();
            auto& holder = links[stack.empty() ? zones.size() : stack.back()];
            links[i].next = holder.first;
            holder.first = i;
            stack.push_back(i);
        }
        const auto first = links[zones.size()].first;
        place(zones, first, root);
        if (root)
            for (auto i = first; i != NONE; i = links[i].next)
                nodes[root].add(milliseconds(zones[i].span), zones[i].frame); // The sum of what a thread did.
    }
    std::vector<ProfileRow> rows(std::size_t frames) const {
        std::vector<ProfileRow> result;
        if (frames)
            write(0, 0, double(frames), result);
        return result;
    }

  private:
    static constexpr auto NONE = ~std::size_t(0);
    struct Link {
        std::size_t first, next; // The first zone inside, and the next one beside.
    };
    std::vector<Link> links;
    std::vector<std::size_t> stack;
    [[nodiscard]] static double milliseconds(const ProfileSpan& span) { return double(span.end - span.begin) / 1e6; }
    void place(std::span<const Zone> zones, std::size_t at, std::size_t parent) {
        for (; at != NONE; at = links[at].next) {
            const auto& [span, frame] = zones[at];
            const auto id = child(parent, span.name, span.kind);
            const auto ms = milliseconds(span);
            nodes[id].add(ms, frame);
            nodes[id].calls += 1;
            nodes[parent].inside += ms;
            place(zones, links[at].first, id);
        }
    }
    void write(std::size_t id, unsigned depth, double frames, std::vector<ProfileRow>& out) const {
        for (const auto next : nodes[id].children) {
            const auto& node = nodes[next];
            out.push_back({node.name, depth, node.kind, node.all / frames,
                           (std::max)(0., node.all - node.inside) / frames, node.worst, node.calls / frames});
            write(next, depth + 1, frames, out);
        }
    }
};
} // namespace detail

// Records the last seconds in memory of a fixed size. One profiler records at a time. All calls belong
// to the thread that draws, while zones may come from any.
class Profiler {
  public:
    struct Settings {
        std::size_t spans = 65536; // Zones kept, 32 bytes each. A quarter as many passes of the graphics card.
        std::size_t frames = 1200; // Frames kept.
        double target = 1000. / 60; // Milliseconds a frame should take.
        double hitch = 2;           // A frame this many times the median and the target is a hitch.
        bool holdOnHitch = false;   // Stop recording soon after a hitch, so trace() still has it.
    };
    static constexpr std::size_t maxNames = 1024, maxHitches = 32, maxCounts = 32;

    Profiler() : Profiler(Settings{}) {}
    explicit Profiler(const Settings& chosen) : settings_(chosen) {
        if (chosen.spans < 256 || chosen.spans > (std::size_t(1) << 24) || chosen.frames < 8 ||
            chosen.frames > (std::size_t(1) << 20) || !(chosen.target > 0 && chosen.target <= 1000) ||
            !(chosen.hitch >= 1.1 && chosen.hitch <= 100))
            throw std::invalid_argument("Profiler::Settings needs 256 to 16777216 spans, 8 to 1048576 frames, a target "
                                        "from 0 to 1000 ms and a hitch from 1.1 to 100");
    }
    ~Profiler() { stop(); }
    Profiler(const Profiler&) = delete;
    Profiler& operator=(const Profiler&) = delete;

    // Starts again from nothing. Throws while another profiler records.
    void start() {
        if (running_)
            return;
        Profiler* nobody = nullptr;
        if (!detail::profiling.compare_exchange_strong(nobody, this))
            throw std::logic_error("Another Profiler records. Stop it first");
        spans.assign(settings_.spans, {});
        passes.assign(settings_.spans / 4, {});
        frames.assign(settings_.frames, {});
        counts.assign(settings_.frames * 8, {});
        spanEnd = passEnd = frameEnd = countEnd = 0;
        hitches_.clear();
        lastHitch = -1e30;
        holdAt = 0;
        static std::atomic<std::uint64_t> recordings{0};
        session = ++recordings << 40;
        own = &detail::profileThread();
        tracks.clear();
        collect([](const ProfileSpan&) {}); // What an earlier recording left behind.
        lost_ = 0;
        current = {};
        running_ = true;
    }
    // What was recorded stays readable.
    void stop() noexcept {
        if (running_)
            detail::profiling.store(nullptr);
        running_ = false;
        current = {};
    }
    [[nodiscard]] bool running() const noexcept { return running_; }
    [[nodiscard]] const Settings& settings() const noexcept { return settings_; }

    // At the start of each frame, outside every zone.
    void frame() {
        if (running_)
            frame(std::chrono::steady_clock::now());
    }
    // The same for a loop that knows when its frame began.
    void frame(std::chrono::steady_clock::time_point began) {
        if (!running_)
            return;
        const auto now = std::chrono::duration_cast<std::chrono::nanoseconds>(began.time_since_epoch()).count();
        close(now);
        if (holdAt && frameEnd >= holdAt)
            return stop();
        current = {};
        current.begin = now;
        current.number = frameEnd + 1;
        current.firstSpan = spanEnd;
        current.firstCount = countEnd;
    }
    // This frame does not count: the game was paused, hidden or waited for a debugger.
    void skip() noexcept { current.skipped = true; }

    // A number of this frame, such as bodies awake. The same name again adds up. 32 names a frame.
    void count(ProfileName name, double value) {
        if (!running_ || !current.begin || !std::isfinite(value))
            return;
        for (auto at = current.firstCount; at < countEnd; ++at)
            if (auto& known = counts[std::size_t(at % counts.size())]; std::string_view(known.name) == name.c_str()) {
                known.value += value;
                return;
            }
        if (countEnd - current.firstCount < maxCounts)
            counts[std::size_t(countEnd++ % counts.size())] = {name.c_str(), value};
    }
    // Keeps a text that is made at run time, so that a zone can have it. The same text gives the same name.
    [[nodiscard]] ProfileName name(std::string_view text) {
        const std::lock_guard lock(namesGuard);
        for (const auto& known : names)
            if (known == text)
                return {ProfileName::Kept{}, known.c_str()};
        if (names.size() >= maxNames)
            return "More than 1024 names";
        return {ProfileName::Kept{}, names.emplace_back(text).c_str()};
    }

    // For a renderer: the profiler that records now, a ticket for the frame it records, and the passes of
    // that frame once they are known, some frames later. Several views may each bring theirs. A ticket is 0
    // before the first frame, and passes with a ticket of an earlier recording are left out.
    [[nodiscard]] static Profiler* active() noexcept { return detail::profiling.load(std::memory_order_relaxed); }
    [[nodiscard]] std::uint64_t ticket() const noexcept { return running_ && current.begin ? session + current.number : 0; }
    void addPasses(std::uint64_t ticket, std::span<const ProfileSpan> measured) {
        const auto number = ticket - session;
        if (!running_ || !ticket || ticket <= session || number > frameEnd + 1 || measured.empty())
            return;
        auto* record = number == current.number ? &current : find(number);
        if (!record)
            return;
        // Passes overlap: a graphics card starts the next one while the last still runs, and counts the wait
        // to both. So a pass gets the time it adds after all that ended before it. The sum is the time in
        // which the card was busy.
        const auto first = passEnd;
        for (const auto& pass : measured)
            if (pass.end >= pass.begin && passEnd - first < passes.size())
                passes[std::size_t(passEnd++ % passes.size())] = {pass, number};
        sorted.clear();
        for (auto at = first; at < passEnd; ++at)
            sorted.push_back(passes[std::size_t(at % passes.size())]);
        std::ranges::stable_sort(sorted, {}, [](const Timed& pass) { return pass.span.end; });
        for (std::size_t i = 0; i < sorted.size(); ++i) {
            auto& pass = sorted[i];
            pass.span.begin = (std::min)((std::max)(pass.span.begin, record->gpuEnd), pass.span.end);
            record->gpuEnd = (std::max)(record->gpuEnd, pass.span.end);
            record->gpu += pass.span.end - pass.span.begin;
            passes[std::size_t((first + i) % passes.size())] = pass;
        }
    }

    // The newest finished frame, and those before it with 1, 2 and so on. Empty when it is no longer kept.
    [[nodiscard]] std::optional<ProfileFrame> latest(std::size_t before = 0) const {
        if (before >= kept())
            return std::nullopt;
        return shown(at(frameEnd - 1 - before));
    }
    [[nodiscard]] std::size_t kept() const noexcept { return std::size_t((std::min<std::uint64_t>)(frameEnd, frames.size())); }
    // Zones that did not fit, because a thread ended more than 8192 in one frame.
    [[nodiscard]] std::uint64_t lost() const noexcept { return lost_; }
    [[nodiscard]] std::span<const ProfileHitch> hitches() const noexcept { return hitches_; }

    // Of the newest frames. 0 takes all that are kept.
    [[nodiscard]] ProfileSummary summary(std::size_t newest = 0) const {
        ProfileSummary result;
        std::vector<double> times;
        double graphics = 0;
        std::size_t measured = 0, late = 0;
        each(newest, [&](const Record& record) {
            const auto frame = shown(record);
            times.push_back(frame.ms);
            result.average += frame.ms, result.cpu += frame.cpu;
            result.hitches += frame.hitch;
            late += frame.ms > 1.5 * settings_.target;
            if (frame.gpu)
                graphics += *frame.gpu, ++measured;
        });
        if (times.empty())
            return result;
        const auto size = double(times.size());
        std::ranges::sort(times);
        // The time that this share of the frames stays under.
        const auto under = [&](double share) { return times[std::size_t((std::max)(0., std::ceil(share * size) - 1))]; };
        result.frames = times.size();
        result.average /= size, result.cpu /= size;
        result.median = under(.5), result.p95 = under(.95), result.p99 = under(.99), result.worst = times.back();
        result.late = double(late) / size;
        if (measured)
            result.gpu = graphics / double(measured);
        // Near the whole frame counts as full, because clocks and drivers take a part of their own.
        const auto full = .8 * result.average;
        const bool processor = result.cpu > full, card = result.gpu && *result.gpu > full;
        result.limit = processor && card ? FrameLimit::both
                       : processor       ? FrameLimit::processor
                       : card            ? FrameLimit::graphics
                       : result.gpu      ? FrameLimit::display
                                         : FrameLimit::unknown;
        return result;
    }

    // Average numbers of the newest frames, in the order they were first counted.
    [[nodiscard]] std::vector<ProfileCount> counters(std::size_t newest = 60) const {
        std::vector<ProfileCount> result;
        std::size_t seen = 0;
        each(newest, [&](const Record& record) {
            ++seen;
            for (const auto& [name, value] : countsOf(record)) {
                const auto same = std::ranges::find(result, std::string_view(name), &ProfileCount::name);
                (same == result.end() ? result.emplace_back(ProfileCount{name, 0}) : *same).value += value;
            }
        });
        for (auto& count : result)
            count.value /= double(seen);
        return result;
    }

    // The table of a track: every zone below the one that holds it, in the order they first ran.
    [[nodiscard]] std::vector<ProfileRow> rows(ProfileTrack track = ProfileTrack::game, std::size_t newest = 60) const {
        detail::ProfileTree tree;
        std::size_t seen = 0;
        std::vector<Timed> found;
        if (track == ProfileTrack::graphics) {
            std::uint64_t oldest = ~std::uint64_t(0);
            each(newest, [&](const Record& record) {
                oldest = (std::min)(oldest, record.number);
                seen += record.gpuEnd != 0;
            });
            for (auto at = passEnd > passes.size() ? passEnd - passes.size() : 0; at < passEnd; ++at)
                if (const auto& pass = passes[std::size_t(at % passes.size())]; pass.frame >= oldest && pass.frame <= frameEnd)
                    found.push_back(pass);
            // The passes of one frame may arrive in a few parts.
            std::ranges::stable_sort(found, {}, &Timed::frame);
            tree.add(found);
            return tree.rows(seen);
        }
        const auto gather = [&](std::uint16_t wanted) {
            found.clear();
            each(newest, [&](const Record& record) {
                spansOf(record, [&](const ProfileSpan& span) {
                    if (span.track == wanted)
                        found.push_back({span, record.number});
                });
            });
        };
        each(newest, [&](const Record&) { ++seen; });
        if (track == ProfileTrack::game) {
            if (own)
                gather(own->track);
            tree.add(found);
        } else
            for (const auto& [id, name] : tracks) {
                if (own && id == own->track)
                    continue;
                gather(id);
                if (!found.empty())
                    tree.add(found, tree.child(0, name, ZoneKind::work));
            }
        return tree.rows(seen);
    }

    // Everything that is kept as a file for https://ui.perfetto.dev, Tracy's import tool or speedscope.
    // The time of the graphics card lines up with the processor on Windows. In a browser its passes
    // start where the frame was sent.
    [[nodiscard]] std::string trace() const {
        std::string out = "{\"displayTimeUnit\":\"ms\",\"traceEvents\":[";
        const auto start = kept() ? at(frameEnd - kept()).begin : 0;
        bool first = true;
        const auto open = [&](char kind, std::string_view name, unsigned track) {
            out += first ? "\n" : ",\n";
            first = false;
            out += "{\"ph\":\"", out += kind, out += "\",\"pid\":1,\"tid\":" + std::to_string(track) + ",\"name\":";
            quote(out, name);
        };
        const auto time = [&](std::int64_t value) { return decimal(double(value) / 1000., 3); };
        const auto title = [&](unsigned track, std::string_view name, unsigned order) {
            open('M', "thread_name", track);
            out += ",\"args\":{\"name\":", quote(out, name), out += "}}";
            open('M', "thread_sort_index", track);
            out += ",\"args\":{\"sort_index\":" + std::to_string(order) + "}}";
        };
        const auto complete = [&](std::string_view name, unsigned track, std::int64_t begin, std::int64_t end) {
            open('X', name, track);
            out += ",\"ts\":" + time(begin - start) + ",\"dur\":" + time(end - begin);
        };
        constexpr unsigned framesTrack = 100000;
        title(framesTrack, "Frames", 0);
        for (const auto& [id, name] : tracks)
            title(id, name, own && id == own->track ? 1 : 3);
        title(0, "Graphics card", 2);
        each(0, [&](const Record& record) {
            complete(record.hitch ? "Hitch" : "Frame", framesTrack, record.begin, record.end);
            out += ",\"args\":{\"number\":" + std::to_string(record.number) + "}}";
            spansOf(record, [&](const ProfileSpan& span) {
                if (span.begin >= start)
                    complete(span.name, span.track, span.begin, span.end), out += "}";
            });
            for (const auto& [name, value] : countsOf(record)) {
                open('C', name, framesTrack);
                out += ",\"ts\":" + time(record.begin - start) + ",\"args\":{\"value\":" + decimal(value, 3) + "}}";
            }
        });
        for (auto at = passEnd > passes.size() ? passEnd - passes.size() : 0; at < passEnd; ++at)
            if (const auto& pass = passes[std::size_t(at % passes.size())]; pass.span.begin >= start)
                complete(pass.span.name, 0, pass.span.begin, pass.span.end), out += "}";
        return out + "\n]}\n";
    }
    // A table with a row for each frame that is kept: its times and its counters.
    [[nodiscard]] std::string csv() const {
        std::vector<std::string_view> columns;
        each(0, [&](const Record& record) {
            for (const auto& count : countsOf(record))
                if (std::ranges::find(columns, std::string_view(count.name)) == columns.end())
                    columns.push_back(count.name);
        });
        std::string out = "frame,ms,cpu_ms,gpu_ms,hitch";
        for (const auto name : columns) {
            out += ",\"";
            for (const char c : name)
                out += c == '"' ? "\"\"" : std::string(1, c);
            out += '"';
        }
        out += '\n';
        each(0, [&](const Record& record) {
            const auto frame = shown(record);
            out += std::to_string(frame.number) + "," + decimal(frame.ms, 3) + "," + decimal(frame.cpu, 3) + "," +
                   (frame.gpu ? decimal(*frame.gpu, 3) : "") + (frame.hitch ? ",1" : ",0");
            for (const auto name : columns) {
                out += ',';
                for (const auto& count : countsOf(record))
                    if (name == count.name)
                        out += decimal(count.value, 3);
            }
            out += '\n';
        });
        return out;
    }
    // The summary, the tables, the counters and the hitches as JSON, for a script or an agent.
    [[nodiscard]] std::string json(std::size_t newest = 0) const {
        const auto total = summary(newest);
        std::string out = "{\"frames\":" + std::to_string(total.frames);
        const auto number = [&](const char* key, double value) { out += ",\"", out += key, out += "\":" + decimal(value, 3); };
        number("averageMs", total.average), number("medianMs", total.median), number("p95Ms", total.p95);
        number("p99Ms", total.p99), number("worstMs", total.worst), number("cpuMs", total.cpu);
        if (total.gpu)
            number("gpuMs", *total.gpu);
        else
            out += ",\"gpuMs\":null";
        number("late", total.late);
        out += ",\"limit\":\"" + std::string(describe(total.limit)) + "\",\"lost\":" + std::to_string(lost_);
        const auto table = [&](const char* key, ProfileTrack track) {
            out += ",\"", out += key, out += "\":[";
            bool first = true;
            for (const auto& row : rows(track, newest ? newest : kept())) {
                out += first ? "{\"name\":" : ",{\"name\":";
                first = false;
                quote(out, row.name);
                out += ",\"depth\":" + std::to_string(row.depth);
                number("ms", row.ms), number("ownMs", row.own), number("worstMs", row.worst), number("calls", row.calls);
                out += row.kind == ZoneKind::wait ? ",\"wait\":true}" : "}";
            }
            out += "]";
        };
        table("game", ProfileTrack::game), table("threads", ProfileTrack::threads), table("graphics", ProfileTrack::graphics);
        out += ",\"counters\":{";
        bool first = true;
        for (const auto& count : counters(newest ? newest : kept())) {
            out += first ? "" : ",";
            first = false;
            quote(out, count.name);
            out += ":" + decimal(count.value, 3);
        }
        out += "},\"hitches\":[";
        for (std::size_t i = 0; i < hitches_.size(); ++i) {
            out += i ? ",{\"frame\":" : "{\"frame\":";
            out += std::to_string(hitches_[i].frame);
            number("ms", hitches_[i].ms), number("usualMs", hitches_[i].usual);
            out += ",\"why\":", quote(out, hitches_[i].why()), out += "}";
        }
        return out + "]}";
    }

  private:
    struct Record {
        std::uint64_t number = 0;
        std::int64_t begin = 0, end = 0, cpu = 0, gpu = 0, gpuEnd = 0;
        std::uint64_t firstSpan = 0, lastSpan = 0, firstCount = 0, lastCount = 0;
        bool hitch = false, skipped = false;
    };
    using Timed = detail::ProfileTree::Zone;
    struct Count {
        const char* name = "";
        double value = 0;
    };
    template <class F> void collect(F&& take) {
        auto& threads = detail::profileThreads();
        const std::lock_guard lock(threads.guard);
        for (const auto& thread : threads.all) {
            const bool gone = thread->gone.load(std::memory_order_acquire);
            thread->drain(take);
            lost_ += thread->lost.exchange(0, std::memory_order_relaxed);
            // The names stay after a thread has ended.
            const auto known = std::ranges::find(tracks, thread->track, &Track::first);
            auto& name = known == tracks.end() ? tracks.emplace_back(thread->track, "").second : known->second;
            if (!thread->name.empty())
                name = thread->name;
            else if (name.empty())
                name = thread.get() == own ? "Game" : "Thread " + std::to_string(thread->track);
            if (gone)
                thread->track = 0; // Its last zones are out.
        }
        std::erase_if(threads.all, [](const auto& thread) { return !thread->track; });
    }
    void close(std::int64_t now) {
        if (!current.begin) {
            collect([](const ProfileSpan&) {}); // Before the first frame.
            return;
        }
        std::int64_t waited = 0, last = current.begin;
        collect([&](const ProfileSpan& span) {
            spans[std::size_t(spanEnd++ % spans.size())] = span;
            if (span.track != own->track)
                return;
            last = (std::max)(last, span.end);
            if (span.kind == ZoneKind::wait)
                waited += span.end - (std::max)(span.begin, current.begin);
        });
        current.end = now;
        current.lastSpan = spanEnd, current.lastCount = countEnd;
        // A browser calls back later, and a loop sleeps: what follows the last zone is no work of the frame.
        current.cpu = (std::max<std::int64_t>)(0, last - current.begin - waited);
        judge();
        frames[std::size_t(frameEnd++ % frames.size())] = current;
    }
    void judge() {
        if (current.skipped)
            return;
        std::array<double, 61> before{};
        std::size_t size = 0;
        each(before.size(), [&](const Record& record) { before[size++] = double(record.end - record.begin) / 1e6; });
        const auto ms = double(current.end - current.begin) / 1e6, when = double(current.end) / 1e6;
        if (size < 8)
            return;
        std::nth_element(before.begin(), before.begin() + std::ptrdiff_t(size / 2), before.begin() + std::ptrdiff_t(size));
        const auto usual = before[size / 2];
        if (ms < settings_.hitch * (std::max)(usual, settings_.target) || when - lastHitch < 200)
            return;
        lastHitch = when;
        current.hitch = true;
        if (hitches_.size() == maxHitches)
            hitches_.erase(hitches_.begin());
        auto& hitch = hitches_.emplace_back(ProfileHitch{current.number, ms, usual, {}});
        // The own time of every zone in this frame, next to its average in those before.
        using Times = std::vector<std::pair<std::string_view, double>>;
        const auto of = [&](const Record& record, Times& times) {
            std::vector<Timed> found;
            spansOf(record, [&](const ProfileSpan& span) {
                if (span.track == own->track)
                    found.push_back({span, record.number});
            });
            detail::ProfileTree tree;
            tree.add(found);
            for (const auto& row : tree.rows(1))
                if (row.kind == ZoneKind::work) {
                    const auto same = std::ranges::find(times, row.name, &std::pair<std::string_view, double>::first);
                    (same == times.end() ? times.emplace_back(row.name, 0) : *same).second += row.own;
                }
        };
        Times now, earlier;
        of(current, now);
        each(before.size(), [&](const Record& record) { of(record, earlier); });
        for (const auto& [name, time] : now) {
            const auto same = std::ranges::find(earlier, name, &std::pair<std::string_view, double>::first);
            const auto normal = same == earlier.end() ? 0 : same->second / double(size);
            if (time - normal > .1 * (ms - usual))
                hitch.causes.push_back({name, time, normal});
        }
        std::ranges::sort(hitch.causes, [](const auto& a, const auto& b) { return a.ms - a.usual > b.ms - b.usual; });
        if (hitch.causes.size() > 4)
            hitch.causes.resize(4);
        if (settings_.holdOnHitch && !holdAt)
            holdAt = frameEnd + 11;
    }

    [[nodiscard]] const Record& at(std::uint64_t index) const { return frames[std::size_t(index % frames.size())]; }
    [[nodiscard]] Record* find(std::uint64_t number) {
        if (number > frameEnd || number + frames.size() <= frameEnd)
            return nullptr;
        return &frames[std::size_t((number - 1) % frames.size())];
    }
    // The newest frames that count, the oldest of them first.
    template <class F> void each(std::size_t newest, F&& take) const {
        const auto size = newest ? (std::min)(newest, kept()) : kept();
        for (auto index = frameEnd - size; index < frameEnd; ++index)
            if (!at(index).skipped)
                take(at(index));
    }
    template <class F> void spansOf(const Record& record, F&& take) const {
        const auto oldest = spanEnd > spans.size() ? spanEnd - spans.size() : 0;
        for (auto index = (std::max)(record.firstSpan, oldest); index < record.lastSpan; ++index)
            take(spans[std::size_t(index % spans.size())]);
    }
    [[nodiscard]] std::vector<Count> countsOf(const Record& record) const {
        std::vector<Count> result;
        const auto oldest = countEnd > counts.size() ? countEnd - counts.size() : 0;
        for (auto index = (std::max)(record.firstCount, oldest); index < record.lastCount; ++index)
            result.push_back(counts[std::size_t(index % counts.size())]);
        return result;
    }
    [[nodiscard]] static ProfileFrame shown(const Record& record) {
        ProfileFrame frame{record.number, double(record.end - record.begin) / 1e6, double(record.cpu) / 1e6, {},
                           record.hitch, record.skipped};
        if (record.gpuEnd)
            frame.gpu = double(record.gpu) / 1e6;
        return frame;
    }
    [[nodiscard]] static std::string decimal(double value, int digits) {
        char text[64];
        std::snprintf(text, sizeof(text), "%.*f", digits, std::abs(value) < 1e15 ? value : 0);
        return text;
    }
    static void quote(std::string& out, std::string_view text) {
        out += '"';
        for (const char c : text) {
            if (c == '"' || c == '\\')
                out += '\\', out += c;
            else if (static_cast<unsigned char>(c) < 32)
                out += ' ';
            else
                out += c;
        }
        out += '"';
    }

    Settings settings_;
    std::vector<ProfileSpan> spans;
    std::vector<Timed> passes, sorted;
    std::vector<Record> frames;
    std::vector<Count> counts;
    std::uint64_t spanEnd = 0, passEnd = 0, frameEnd = 0, countEnd = 0, holdAt = 0, lost_ = 0, session = 0;
    Record current;
    std::vector<ProfileHitch> hitches_;
    using Track = std::pair<std::uint16_t, std::string>;
    std::deque<Track> tracks; // A deque, because rows point to the names.
    double lastHitch = -1e30;
    detail::ProfileThread* own = nullptr;
    bool running_ = false;
    std::mutex namesGuard;
    std::deque<std::string> names; // A deque, because zones point into it.
};
} // namespace engine::render
