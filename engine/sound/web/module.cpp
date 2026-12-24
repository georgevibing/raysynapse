// The mixer and the decoders as a small WebAssembly module of their own. sound.js runs one copy on the audio
// thread of the browser and one in a worker that reads files. The game is a third module and holds neither.
#include "../core.hpp"
#include "../decode.hpp"

#include <cstdlib>
#include <memory>

#define EXPORT(name) extern "C" __attribute__((export_name(name)))

namespace {
using namespace engine::sound;
struct Mix {
    core::Core core;
    core::Outlet outlet;
    std::vector<void*> samples;
    std::vector<std::uint32_t> words; // Commands in, news out.
    std::vector<float> out;
    Mix(const core::Limits& limits, double rate) : core(limits), outlet(rate), samples(limits.sounds) {}
};
std::unique_ptr<Mix> mix;
std::vector<std::byte> file;
Pcm pcm;
std::string why;
std::uint32_t about[12];
} // namespace

// The audio thread.
EXPORT("open") void open(std::uint32_t voices, std::uint32_t sounds, std::uint32_t groups, double rate, std::uint32_t words,
                         std::uint32_t speakers) {
    mix = std::make_unique<Mix>(core::Limits{voices, sounds, groups}, rate);
    mix->words.resize(words);
    mix->core.speakers(speakers);
    mix->out.resize(mix->core.channels() * 8192);
}
// A place for `count` words of commands, as large as asked for.
EXPORT("words") std::uint32_t* words(std::uint32_t count) {
    if (mix->words.size() < count)
        mix->words.resize(count);
    return mix->words.data();
}
// Take commands, then write the news over them: the number of words, a snapshot and events that fit.
EXPORT("exchange") void exchange(std::uint32_t count, std::uint32_t room) {
    auto& words = mix->words;
    mix->core.take({words.data(), count});
    const auto now = mix->core.snapshot();
    constexpr auto head = 1 + sizeof(core::Snapshot) / 4, one = sizeof(core::Event) / 4;
    std::memcpy(words.data() + 1, &now, sizeof now);
    std::uint32_t used = head;
    for (core::Event e; used + one <= room && mix->core.events({&e, 1}); used += one) {
        if (e.what == core::What::dropped)
            std::free(std::exchange(mix->samples[e.voice], nullptr));
        std::memcpy(words.data() + used, &e, sizeof e);
    }
    words[0] = used;
}
EXPORT("reserve") void* reserve(std::uint32_t bytes) {
    return std::malloc(bytes);
}
EXPORT("attach") void attach(std::uint32_t sound, std::uint32_t version, void* samples, std::uint32_t frames, std::uint32_t channels,
                             std::uint32_t loopStart, std::uint32_t loopEnd, float loudness, float peak) {
    std::free(std::exchange(mix->samples[sound], samples)); // Empty, unless the game said nothing about the last one.
    std::vector<std::uint32_t> command;
    core::put(command, core::Op::attach, core::Attach{sound, version, frames, channels, loopStart, loopEnd, {std::uint32_t(std::uintptr_t(samples)), 0}, loudness, peak});
    mix->core.take(command);
}
EXPORT("pull") float* pull(std::uint32_t frames) {
    if (const auto size = mix->core.channels() * std::size_t(frames); mix->out.size() < size)
        mix->out.resize(size);
    mix->outlet.pull(mix->core, mix->out.data(), frames);
    return mix->out.data();
}

// The worker.
EXPORT("input") std::byte* input(std::uint32_t bytes) {
    file.resize(bytes);
    return file.data();
}
// Twelve words: length and place of what is wrong, place and size of the samples, then what they are.
EXPORT("decode") std::uint32_t* decodeFile() {
    why = decode(file, pcm);
    const auto place = [](const auto* p) { return std::uint32_t(std::uintptr_t(p)); };
    const std::uint32_t now[12]{std::uint32_t(why.size()), place(why.data()), place(pcm.samples.data()), std::uint32_t(pcm.samples.size() * 2),
                                pcm.frames, pcm.channels, pcm.loopStart, pcm.loopEnd, pcm.rate, std::bit_cast<std::uint32_t>(pcm.loudness),
                                std::bit_cast<std::uint32_t>(pcm.peak), std::uint32_t(!std::strcmp(pcm.format, "WAV") ? 0 : !std::strcmp(pcm.format, "MP3") ? 2 : 1)};
    std::copy_n(now, 12, about);
    return about;
}
