// Mixing into a buffer, on every platform.
#include "backend.hpp"
#include "hear.hpp"
#include "shelf.hpp"

#include <algorithm>
#include <iterator>
#include <unordered_map>

namespace raysynapse::sound {
namespace {
class Buffer final : public Offline {
    core::Core core;
    std::unordered_map<std::uint32_t, std::shared_ptr<Track>> samples; // By slot.
    Shelf shelf;
    std::vector<std::int16_t> pool;
    std::vector<Loaded> done;
    std::vector<Spoken> parts;
    std::vector<std::uint32_t> attach;
    unsigned at = core::BLOCK; // Samples of the current block that were returned.
    const float* block = nullptr;
    std::uint32_t opened = 1;

  public:
    Buffer(const core::Limits& limits, unsigned channels) : core(limits) { core.speakers(channels); }
    void load(std::uint32_t sound, std::uint32_t version, Source file) override {
        Loaded l{sound, version, file.path.empty() ? std::string() : readFile(file.path, file.bytes)};
        const auto track = std::make_shared<Track>(std::move(file.bytes), file.whole, file.most);
        if (l.problem.empty()) {
            while (track->step()) {
            }
            l.problem = track->problem;
        }
        if (l.problem.empty()) {
            const auto& pcm = track->pcm;
            l.frames = pcm.frames, l.channels = pcm.channels, l.rate = pcm.rate, l.loudness = pcm.loudness, l.peak = pcm.peak;
            l.bytes = track->bytes(), l.format = pcm.format, l.streamed = pcm.head != 0;
            attach.clear();
            if (pcm.head) {
                shelf.put(sound, version, track);
                if (pool.empty())
                    pool.resize(core::poolSize(core.limits().streams)), core::put(attach, core::Op::pool, poolAt(pool.data()));
            }
            core::put(attach, core::Op::attach, attachOf(sound, version, pcm));
            core.take(attach);
            samples[sound] = track;
        }
        done.push_back(std::move(l));
    }
    void hear(std::uint32_t sound, std::uint32_t version) override {
        const auto it = samples.find(sound);
        if (it == samples.end())
            return;
        Spoken all{sound, version};
        for (Hearing hearing; hearing.step(*it->second, all.shapes);) {
        }
        parts.push_back(std::move(all));
    }
    void spoken(std::vector<Spoken>& out) override {
        std::ranges::move(parts, std::back_inserter(out));
        parts.clear();
    }
    void send(std::vector<std::uint32_t>& words) override {
        core.take(words);
        words.clear();
    }
    std::uint32_t live() const override { return opened; }
    void restart() override { ++opened; } // Starts a new session: the Mixer sends its full state again.
    void poll(std::vector<Loaded>& loaded, std::vector<core::Event>& events, core::Report& report) override {
        for (auto& l : done)
            loaded.push_back(std::move(l));
        done.clear();
        for (core::Event e; core.events({&e, 1});) {
            if (e.what == core::What::dropped)
                samples.erase(e.voice), shelf.drop(e.voice, e.version);
            events.push_back(e);
        }
        report.read(core.report().subspan(1));
    }
    OutputState state() const override { return {.status = Status::offline, .reason = "The host mixes into a buffer", .channels = core.channels()}; }
    void mix(std::span<float> out) override {
        const std::size_t channels = core.channels();
        for (std::size_t i = 0; i + channels <= out.size(); i += channels, ++at) {
            if (at == core::BLOCK) {
                block = core.mix(), at = 0;
                for (core::Want want; core.wants({&want, 1});)
                    if (shelf.serve(want, pool.data()))
                        core.have(want);
            }
            for (std::size_t c = 0; c < channels; ++c)
                out[i + c] = block[c * core::BLOCK + at];
        }
    }
};
} // namespace

std::shared_ptr<Offline> offline(const core::Limits& limits, unsigned channels) {
    return std::make_shared<Buffer>(limits, channels);
}
} // namespace raysynapse::sound
