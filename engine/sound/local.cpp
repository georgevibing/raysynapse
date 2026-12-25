// Mixing into a buffer, on every platform.
#include "backend.hpp"
#include "shelf.hpp"

#include <algorithm>
#include <unordered_map>

namespace engine::sound {
namespace {
class Buffer final : public Offline {
    core::Core core;
    std::unordered_map<std::uint32_t, std::shared_ptr<Track>> samples; // By slot.
    Shelf shelf;
    std::vector<std::int16_t> pool;
    std::vector<Loaded> done;
    std::vector<std::uint32_t> attach;
    unsigned at = core::BLOCK; // Samples of the current block that were handed out.
    const float* block = nullptr;
    std::uint32_t opened = 1;

  public:
    Buffer(const core::Limits& limits, unsigned channels) : core(limits) { core.speakers(channels); }
    void load(std::uint32_t sound, std::uint32_t version, Source file) override {
        Loaded l{sound, version, file.path.empty() ? std::string() : readFile(file.path, file.bytes)};
        const auto track = std::make_shared<Track>(std::move(file.bytes), file.whole);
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
                    pool.resize(core::POOL), core::put(attach, core::Op::pool, poolAt(pool.data()));
            }
            core::put(attach, core::Op::attach, attachOf(sound, version, pcm));
            core.take(attach);
            samples[sound] = track;
        }
        done.push_back(std::move(l));
    }
    void send(std::vector<std::uint32_t>& words) override {
        core.take(words);
        words.clear();
    }
    std::uint32_t live() const override { return opened; }
    void restart() override { ++opened; } // The mixer is told everything again, as in a browser that opens its sound.
    void poll(std::vector<Loaded>& loaded, std::vector<core::Event>& events, core::Snapshot& snapshot) override {
        for (auto& l : done)
            loaded.push_back(std::move(l));
        done.clear();
        for (core::Event e; core.events({&e, 1});) {
            if (e.what == core::What::dropped)
                samples.erase(e.voice), shelf.drop(e.voice, e.version);
            events.push_back(e);
        }
        snapshot = core.snapshot();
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
} // namespace engine::sound
