// Mixing into a buffer, on every platform.
#include "backend.hpp"
#include "decode.hpp"

#include <algorithm>
#include <unordered_map>

namespace engine::sound {
namespace {
class Buffer final : public Offline {
    core::Core core;
    std::unordered_map<std::uint32_t, Pcm> samples; // By slot.
    std::vector<Loaded> done;
    std::vector<std::uint32_t> attach;
    unsigned at = core::BLOCK; // Samples of the current block that were handed out.
    const float* block = nullptr;

  public:
    Buffer(const core::Limits& limits, unsigned channels) : core(limits) { core.speakers(channels); }
    void load(std::uint32_t sound, std::uint32_t version, Source file) override {
        Pcm pcm;
        Loaded l{sound, version, file.path.empty() ? std::string() : readFile(file.path, file.bytes)};
        if (l.problem.empty())
            l.problem = decode(file.bytes, pcm);
        if (l.problem.empty()) {
            l.frames = pcm.frames, l.channels = pcm.channels, l.rate = pcm.rate, l.loudness = pcm.loudness, l.peak = pcm.peak;
            l.bytes = pcm.samples.size() * 2, l.format = pcm.format;
            auto& kept = samples[sound] = std::move(pcm);
            const auto address = std::uint64_t(reinterpret_cast<std::uintptr_t>(kept.samples.data()));
            attach.clear();
            core::put(attach, core::Op::attach,
                      core::Attach{sound, version, kept.frames, kept.channels, kept.loopStart, kept.loopEnd,
                                   {std::uint32_t(address), std::uint32_t(address >> 32)}, kept.loudness, kept.peak});
            core.take(attach);
        }
        done.push_back(std::move(l));
    }
    void send(std::vector<std::uint32_t>& words) override {
        core.take(words);
        words.clear();
    }
    std::uint32_t live() const override { return 1; }
    void poll(std::vector<Loaded>& loaded, std::vector<core::Event>& events, core::Snapshot& snapshot) override {
        for (auto& l : done)
            loaded.push_back(std::move(l));
        done.clear();
        for (core::Event e; core.events({&e, 1});) {
            if (e.what == core::What::dropped)
                samples.erase(e.voice);
            events.push_back(e);
        }
        snapshot = core.snapshot();
    }
    OutputState state() const override { return {.status = Status::offline, .reason = "The host mixes into a buffer", .channels = core.channels()}; }
    void mix(std::span<float> out) override {
        const std::size_t channels = core.channels();
        for (std::size_t i = 0; i + channels <= out.size(); i += channels, ++at) {
            if (at == core::BLOCK)
                block = core.mix(), at = 0;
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
