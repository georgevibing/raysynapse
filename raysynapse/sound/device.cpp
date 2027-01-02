// Output of the Mixer on a computer: one thread reads files and one feeds the speakers.
#include "hear.hpp"
#include "output.hpp"
#include "shelf.hpp"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <iterator>
#include <thread>
#include <unordered_map>
#include <utility>

namespace raysynapse::sound {
void Feed::pull(float* out, std::uint32_t frames, unsigned channels) {
    if (channels != core.channels())
        core.speakers(channels), at = core::BLOCK;
    for (std::uint32_t i = 0; i < frames; ++i, ++at) {
        if (at == core::BLOCK) {
            // Commands are written whole, so the words of each one are available together.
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
    if (reports.room() >= core::reportWords(core.limits().voices))
        reports.push(core.report());
}

namespace {
class Device final : public Backend {
    struct Job {
        std::uint32_t sound = 0, version = 0;
        Source file;
        bool forget = false; // Unloaded.
    };
    struct Done {
        Loaded loaded;
        std::shared_ptr<Track> track;
    };
    const std::uint32_t streams;
    Feed feed;
    std::unordered_map<std::uint32_t, std::shared_ptr<Track>> samples; // By slot. The audio thread reads them.
    std::vector<std::int16_t> pool; // Pool of the streamed pieces. Allocated with the first streamed file.
    std::vector<std::unique_ptr<core::Core::Tables>> tables; // On their way to the audio thread and back.
    std::vector<std::uint32_t> attach, told;
    std::mutex mutex;
    std::condition_variable work;
    std::deque<Job> jobs;
    struct Talk { // A file whose mouth shapes were requested.
        std::uint32_t sound = 0, version = 0;
        std::shared_ptr<Track> track;
        std::unique_ptr<Hearing> hearing;
        std::uint32_t steps = 0;
    };
    std::deque<Talk> talks;
    std::vector<Spoken> parts;
    std::vector<Done> done, taken;
    bool quit = false;
    std::thread reader, player;

    // Loads files in small parts, so that streams are served in between.
    void read() {
        Shelf shelf;
        Done now;
        Talk talk; // Processed while no file has to be loaded.
        const auto listen = [&] {
            Spoken part{talk.sound, talk.version, talk.steps};
            bool more = false;
            try {
                if (!talk.hearing)
                    talk.hearing = std::make_unique<Hearing>();
                more = talk.hearing->step(*talk.track, part.shapes);
            } catch (const std::exception&) { // Out of memory. The mouth stays closed from here on.
            }
            talk.steps += std::uint32_t(part.shapes.size() / Mouth::SHAPES);
            if (!more)
                talk = {};
            const std::scoped_lock lock(mutex);
            if (!part.shapes.empty())
                parts.push_back(std::move(part));
        };
        for (;;) {
            for (core::Want piece; feed.wants.pull({&piece, 1});)
                if (shelf.serve(piece, pool.data()))
                    feed.haves.push({&piece, 1});
            if (!now.track) {
                Job job;
                {
                    std::unique_lock lock(mutex);
                    const auto called = [&] { return quit || !jobs.empty() || !talks.empty(); };
                    if (jobs.empty() && !talk.track && !talks.empty())
                        talk = std::move(talks.front()), talks.pop_front();
                    if (jobs.empty() && talk.track && !quit) {
                        lock.unlock();
                        listen();
                        continue;
                    }
                    if (shelf.empty())
                        work.wait(lock, called);
                    else if (!work.wait_for(lock, std::chrono::milliseconds(20), called)) // Polls, because the audio thread must not signal.
                        continue;
                    if (quit)
                        return;
                    if (jobs.empty())
                        continue; // Mouth shapes are pending.
                    job = std::move(jobs.front());
                    jobs.pop_front();
                }
                if (job.forget) {
                    shelf.drop(job.sound, job.version);
                    continue;
                }
                now.loaded = {job.sound, job.version, {}};
                try {
                    if (!job.file.path.empty())
                        now.loaded.problem = readFile(job.file.path, job.file.bytes);
                    now.track = std::make_shared<Track>(std::move(job.file.bytes), job.file.whole, job.file.most);
                } catch (const std::exception& e) { // Out of memory. An exception that leaves the thread ends the program.
                    now.loaded.problem = std::string("The file could not be read: ") + e.what();
                }
            } else if (const std::scoped_lock lock(mutex); quit)
                return;
            auto& problem = now.loaded.problem;
            try {
                if (problem.empty() && now.track->step())
                    continue;
                if (problem.empty())
                    problem = now.track->problem;
            } catch (const std::exception& e) { // Out of memory.
                problem = std::string("The file could not be read: ") + e.what();
            }
            if (problem.empty() && now.track->pcm.head)
                shelf.put(now.loaded.sound, now.loaded.version, now.track);
            const std::scoped_lock lock(mutex);
            done.push_back(std::exchange(now, {}));
        }
    }

  public:
    explicit Device(const core::Limits& limits) : streams(limits.streams), feed(limits), reader([this] { read(); }), player([this] { play(feed); }) {}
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
    void hear(std::uint32_t sound, std::uint32_t version) override {
        const auto it = samples.find(sound);
        if (it == samples.end())
            return;
        {
            const std::scoped_lock lock(mutex);
            talks.push_back({sound, version, it->second, nullptr});
        }
        work.notify_one();
    }
    void spoken(std::vector<Spoken>& out) override {
        const std::scoped_lock lock(mutex);
        std::ranges::move(parts, std::back_inserter(out));
        parts.clear();
    }
    void send(std::vector<std::uint32_t>& words) override {
        auto count = words.size();
        if (const std::size_t room = feed.commands.room(); count > room) // As many whole commands as fit.
            for (count = 0; count + 1 + (words[count] & 0xFFFF) <= room;)
                count += 1 + (words[count] & 0xFFFF);
        if (feed.commands.push({words.data(), count}))
            words.erase(words.begin(), words.begin() + std::ptrdiff_t(count));
    }
    std::uint32_t live() const override { return 1; }
    core::Grow prepare(core::Grow size) override {
        const auto at = std::uint64_t(reinterpret_cast<std::uintptr_t>(tables.emplace_back(std::make_unique<core::Core::Tables>(size)).get()));
        size.address[0] = std::uint32_t(at), size.address[1] = std::uint32_t(at >> 32);
        return size;
    }
    void poll(std::vector<Loaded>& loaded, std::vector<core::Event>& events, core::Report& report) override {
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
                if (pcm.head && pool.empty()) // The other threads read it only after the command for a streamed file.
                    pool.resize(core::poolSize(streams)), core::put(attach, core::Op::pool, poolAt(pool.data()));
                core::put(attach, core::Op::attach, attachOf(l.sound, l.version, pcm));
                samples[l.sound] = d.track;
            }
            loaded.push_back(std::move(l));
        }
        taken.clear();
        if (!attach.empty())
            send(attach);
        for (core::Event e; feed.events.pull({&e, 1});) {
            if (e.what == core::What::grown) {
                const auto at = std::uintptr_t(std::uint64_t(e.version) << 32 | e.voice);
                std::erase_if(tables, [&](const auto& t) { return reinterpret_cast<std::uintptr_t>(t.get()) == at; });
                continue;
            }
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
        for (std::uint32_t count = 0; feed.reports.pull({&count, 1}); any = true) {
            told.resize(count - 1), feed.reports.pull(told);
            report.read(told);
            peak = std::max(peak, report.peak), reduction = std::min(reduction, report.reduction), cap = std::min(cap, report.cap);
        }
        if (any)
            report.peak = peak, report.reduction = reduction, report.cap = cap;
    }
    OutputState state() const override { return feed.state(); }
    void restart() override { wake(feed); }
};
} // namespace

std::shared_ptr<Backend> speakers(const core::Limits& limits) {
    return std::make_shared<Device>(limits);
}
} // namespace raysynapse::sound
