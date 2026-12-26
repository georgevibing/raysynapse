// The Mixer's own output on a computer: one thread reads files, one feeds the speakers.
#include "output.hpp"
#include "shelf.hpp"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <thread>
#include <unordered_map>
#include <utility>

namespace engine::sound {
void Feed::pull(float* out, std::uint32_t frames, unsigned channels) {
    if (channels != core.channels())
        core.speakers(channels), at = core::BLOCK;
    for (std::uint32_t i = 0; i < frames; ++i, ++at) {
        if (at == core::BLOCK) {
            // The game writes a frame's commands at once, so they are all here or none is.
            std::array<std::uint32_t, 32> command;
            while (commands.pull({command.data(), 1})) {
                const auto count = std::min<std::uint32_t>(command[0] & 0xFFFF, std::uint32_t(command.size()) - 1);
                commands.pull({command.data() + 1, count});
                core.take({command.data(), count + 1});
            }
            for (core::Want piece; haves.pull({&piece, 1});)
                core.have(piece);
            block = core.mix(), at = 0;
            for (core::Want piece; wants.room() && core.wants({&piece, 1});)
                wants.push({&piece, 1});
        }
        for (unsigned c = 0; c < channels; ++c)
            out[i * channels + c] = block[c * core::BLOCK + at];
    }
    std::array<core::Event, 64> happened;
    while (const auto count = core.events({happened.data(), std::min<std::size_t>(happened.size(), events.room())}))
        events.push({happened.data(), count});
    if (snapshots.room()) {
        const auto now = core.snapshot();
        snapshots.push({&now, 1});
    }
}

namespace {
class Device final : public Backend {
    struct Job {
        std::uint32_t sound = 0, version = 0;
        Source file;
        bool forget = false; // It is not needed any more.
    };
    struct Done {
        Loaded loaded;
        std::shared_ptr<Track> track;
    };
    Feed feed;
    std::unordered_map<std::uint32_t, std::shared_ptr<Track>> samples; // By slot. The audio thread reads them.
    std::vector<std::int16_t> pool; // Of the pieces of long files. Made when the first one is loaded.
    std::vector<std::uint32_t> attach;
    std::mutex mutex;
    std::condition_variable work;
    std::deque<Job> jobs;
    std::vector<Done> done, taken;
    bool quit = false;
    std::thread reader, player;

    // Loads a file in small parts, so that long files that play never wait for it.
    void read() {
        Shelf shelf;
        Done now;
        for (;;) {
            for (core::Want piece; feed.wants.pull({&piece, 1});)
                if (shelf.serve(piece, pool.data()))
                    feed.haves.push({&piece, 1});
            if (!now.track) {
                Job job;
                {
                    std::unique_lock lock(mutex);
                    const auto called = [&] { return quit || !jobs.empty(); };
                    if (shelf.empty())
                        work.wait(lock, called);
                    else if (!work.wait_for(lock, std::chrono::milliseconds(20), called)) // The audio thread cannot call.
                        continue;
                    if (quit)
                        return;
                    job = std::move(jobs.front());
                    jobs.pop_front();
                }
                if (job.forget) {
                    shelf.drop(job.sound, job.version);
                    continue;
                }
                now.loaded = {job.sound, job.version, job.file.path.empty() ? std::string() : readFile(job.file.path, job.file.bytes)};
                now.track = std::make_shared<Track>(std::move(job.file.bytes), job.file.whole);
            } else if (const std::scoped_lock lock(mutex); quit)
                return;
            auto& problem = now.loaded.problem;
            try {
                if (problem.empty() && now.track->step())
                    continue;
                if (problem.empty())
                    problem = now.track->problem;
            } catch (const std::exception& e) { // Out of memory.
                problem = std::string("It could not be read: ") + e.what();
            }
            if (problem.empty() && now.track->pcm.head)
                shelf.put(now.loaded.sound, now.loaded.version, now.track);
            const std::scoped_lock lock(mutex);
            done.push_back(std::exchange(now, {}));
        }
    }

  public:
    explicit Device(const core::Limits& limits) : feed(limits), reader([this] { read(); }), player([this] { play(feed); }) {}
    ~Device() override {
        {
            const std::scoped_lock lock(mutex);
            quit = true;
        }
        work.notify_all();
        feed.quit = true;
        wake(feed);
        reader.join();
        player.join();
        forget(feed);
    }
    void load(std::uint32_t sound, std::uint32_t version, Source file) override {
        {
            const std::scoped_lock lock(mutex);
            jobs.push_back({sound, version, std::move(file), false});
        }
        work.notify_one();
    }
    void send(std::vector<std::uint32_t>& words) override {
        if (feed.commands.push(words))
            words.clear();
    }
    std::uint32_t live() const override { return 1; }
    void poll(std::vector<Loaded>& loaded, std::vector<core::Event>& events, core::Snapshot& snapshot) override {
        {
            const std::scoped_lock lock(mutex);
            taken.swap(done);
        }
        for (auto& d : taken) {
            auto& l = d.loaded;
            if (l.problem.empty()) {
                const auto& pcm = d.track->pcm;
                l.frames = pcm.frames, l.channels = pcm.channels, l.rate = pcm.rate, l.loudness = pcm.loudness, l.peak = pcm.peak;
                l.bytes = d.track->bytes(), l.format = pcm.format, l.streamed = pcm.head != 0;
                if (pcm.head && pool.empty()) // The other threads see it after they were told of a long file.
                    pool.resize(core::POOL), core::put(attach, core::Op::pool, poolAt(pool.data()));
                core::put(attach, core::Op::attach, attachOf(l.sound, l.version, pcm));
                samples[l.sound] = d.track;
            }
            loaded.push_back(std::move(l));
        }
        taken.clear();
        if (!attach.empty())
            send(attach);
        for (core::Event e; feed.events.pull({&e, 1});) {
            if (e.what == core::What::dropped) {
                samples.erase(e.voice);
                {
                    const std::scoped_lock lock(mutex);
                    jobs.push_back({e.voice, e.version, {}, true});
                }
                work.notify_one();
            }
            events.push_back(e);
        }
        float peak = 0, reduction = 1, cap = 1;
        bool any = false;
        for (core::Snapshot s; feed.snapshots.pull({&s, 1}); any = true) {
            snapshot = s;
            peak = std::max(peak, s.peak), reduction = std::min(reduction, s.reduction), cap = std::min(cap, s.cap);
        }
        if (any)
            snapshot.peak = peak, snapshot.reduction = reduction, snapshot.cap = cap;
    }
    OutputState state() const override { return feed.state(); }
    void restart() override { wake(feed); }
};
} // namespace

std::shared_ptr<Backend> speakers(const core::Limits& limits) {
    return std::make_shared<Device>(limits);
}
} // namespace engine::sound
