// The Mixer's own output on a computer: one thread reads files, one feeds the speakers.
#include "decode.hpp"
#include "output.hpp"

#include <algorithm>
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
            block = core.mix(), at = 0;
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
    };
    struct Done {
        Loaded loaded;
        Pcm pcm;
    };
    Feed feed;
    std::unordered_map<std::uint32_t, Pcm> samples; // By slot. The audio thread reads them.
    std::vector<std::uint32_t> attach;
    std::mutex mutex;
    std::condition_variable work;
    std::deque<Job> jobs;
    std::vector<Done> done, taken;
    bool quit = false;
    std::thread reader, player;

    void read() {
        for (;;) {
            Job job;
            {
                std::unique_lock lock(mutex);
                work.wait(lock, [&] { return quit || !jobs.empty(); });
                if (quit)
                    return;
                job = std::move(jobs.front());
                jobs.pop_front();
            }
            Done d;
            d.loaded.sound = job.sound, d.loaded.version = job.version;
            try {
                d.loaded.problem = job.file.path.empty() ? std::string() : readFile(job.file.path, job.file.bytes);
                if (d.loaded.problem.empty())
                    d.loaded.problem = decode(job.file.bytes, d.pcm);
            } catch (const std::exception& e) { // Out of memory.
                d.loaded.problem = std::string("It could not be read: ") + e.what();
            }
            const std::scoped_lock lock(mutex);
            done.push_back(std::move(d));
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
            jobs.push_back({sound, version, std::move(file)});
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
                l.frames = d.pcm.frames, l.channels = d.pcm.channels, l.rate = d.pcm.rate, l.loudness = d.pcm.loudness, l.peak = d.pcm.peak;
                l.bytes = d.pcm.samples.size() * 2, l.format = d.pcm.format;
                const auto& kept = samples[l.sound] = std::move(d.pcm);
                const auto address = std::uint64_t(reinterpret_cast<std::uintptr_t>(kept.samples.data()));
                core::put(attach, core::Op::attach,
                          core::Attach{l.sound, l.version, kept.frames, kept.channels, kept.loopStart, kept.loopEnd,
                                       {std::uint32_t(address), std::uint32_t(address >> 32)}, kept.loudness, kept.peak});
            }
            loaded.push_back(std::move(l));
        }
        taken.clear();
        if (!attach.empty())
            send(attach);
        for (core::Event e; feed.events.pull({&e, 1});) {
            if (e.what == core::What::dropped)
                samples.erase(e.voice);
            events.push_back(e);
        }
        float peak = 0, reduction = 1;
        bool any = false;
        for (core::Snapshot s; feed.snapshots.pull({&s, 1}); any = true) {
            snapshot = s;
            peak = std::max(peak, s.peak), reduction = std::min(reduction, s.reduction);
        }
        if (any)
            snapshot.peak = peak, snapshot.reduction = reduction;
    }
    OutputState state() const override { return feed.state(); }
    void restart() override { wake(feed); }
};
} // namespace

std::shared_ptr<Backend> speakers(const core::Limits& limits) {
    return std::make_shared<Device>(limits);
}
} // namespace engine::sound
