// The mixer and the decoders as a separate WebAssembly module. sound.js runs an instance on the audio thread of the
// browser and one in a worker that reads files. The module of the game contains neither.
#include "../core.hpp"
#include "../decode.hpp"
#include "../hear.hpp"

#include <array>
#include <cstdlib>
#include <memory>

#define EXPORT(name) extern "C" __attribute__((export_name(name)))

namespace {
using namespace raysynapse::sound;
static_assert(sizeof(core::Want) == 7 * 4 && core::PIECE == 8192); // sound.js depends on both values.
struct Mix {
    core::Core core;
    core::Outlet outlet;
    std::vector<void*> samples;
    std::vector<std::uint32_t> words; // Commands on input, reports on output.
    std::vector<float> out;
    std::int16_t* pool = nullptr; // Pool of the streamed pieces. Allocated with the first streamed file.
    std::array<core::Want, 8> wanted{};
    std::array<core::Want, 1> arrived{};
    Mix(const core::Limits& limits, double rate) : core(limits), outlet(rate), samples(limits.sounds) {}
};
std::unique_ptr<Mix> mix;
std::vector<std::byte> file;
std::unique_ptr<Track> track;
std::vector<std::int16_t> pieces;
std::uint32_t words14[14];
Mono single;
std::vector<float> singles;
std::uint32_t part[3];
} // namespace

// Exports for the audio thread.
EXPORT("open") void open(std::uint32_t voices, std::uint32_t sounds, std::uint32_t streams, double rate, std::uint32_t speakers) {
    mix = std::make_unique<Mix>(core::Limits{voices, sounds, streams}, rate);
    mix->core.speakers(speakers);
    mix->out.resize(mix->core.channels() * 8192);
}
// Command buffer for `count` words. Grows on demand.
EXPORT("words") std::uint32_t* words(std::uint32_t count) {
    if (mix->words.size() < count)
        mix->words.resize(count);
    return mix->words.data();
}
// Takes the commands, then overwrites them with the answer: the number of words, the report and as many events as fit.
// `room` is at least core::reportWords().
EXPORT("exchange") void exchange(std::uint32_t count, std::uint32_t room) {
    auto& words = mix->words;
    mix->core.take({words.data(), count});
    const auto now = mix->core.report();
    std::ranges::copy(now, words.begin());
    constexpr std::uint32_t one = sizeof(core::Event) / 4;
    auto used = std::uint32_t(now.size());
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
// 0: there is no memory for the pool of the streamed pieces.
EXPORT("attach") std::uint32_t attach(std::uint32_t sound, std::uint32_t version, void* samples, std::uint32_t frames, std::uint32_t channels,
                                      std::uint32_t loopStart, std::uint32_t loopEnd, float loudness, float peak, std::uint32_t head) {
    const bool first = head && !mix->pool;
    if (first && !(mix->pool = static_cast<std::int16_t*>(std::calloc(core::poolSize(mix->core.limits().streams), sizeof(std::int16_t))))) {
        std::free(samples);
        return 0;
    }
    std::free(std::exchange(mix->samples[sound], samples)); // Empty, unless the previous samples were not dropped.
    const auto address = [](const void* p) { return std::uint32_t(std::uintptr_t(p)); };
    std::vector<std::uint32_t> command;
    if (first)
        core::put(command, core::Op::pool, core::Pool{{address(mix->pool), 0}});
    core::put(command, core::Op::attach, core::Attach{sound, version, frames, channels, loopStart, loopEnd, {address(samples), 0}, loudness, peak, head});
    mix->core.take(command);
    return 1;
}
EXPORT("pull") float* pull(std::uint32_t frames) {
    if (const auto size = mix->core.channels() * std::size_t(frames); mix->out.size() < size)
        mix->out.resize(size);
    mix->outlet.pull(mix->core, mix->out.data(), frames);
    return mix->out.data();
}

// Requests for streamed pieces: their number, and the words of core::Want for each.
EXPORT("wants") std::uint32_t wants() {
    return mix->core.wants(mix->wanted);
}
EXPORT("wanted") core::Want* wanted() {
    return mix->wanted.data();
}
// Destination of the piece. have() confirms it.
EXPORT("place") std::int16_t* place(std::uint32_t index) {
    return mix->pool + mix->arrived[index].place();
}
EXPORT("arrived") core::Want* arrived() {
    return mix->arrived.data();
}
EXPORT("have") void have() {
    mix->core.have(mix->arrived[0]);
}

// Exports for the worker, which has an instance for each file.
EXPORT("input") std::byte* input(std::uint32_t bytes) {
    file.resize(bytes);
    return file.data();
}
// `most` is a limit in bytes. A double holds it, because JavaScript passes no 64-bit integers here.
EXPORT("read") void readFile(float whole, double most) {
    track = std::make_unique<Track>(std::move(file), whole, most < 0x1p63 ? std::uint64_t(most) : UINT64_MAX);
}
// A small part of the work. 0: finished.
EXPORT("step") std::uint32_t step() {
    return track->step();
}
// Fourteen words: length and address of the error, address and size of the samples, then their format.
EXPORT("about") std::uint32_t* aboutFile() {
    const auto& pcm = track->pcm;
    const auto& why = track->problem;
    const auto at = [](const auto* p) { return std::uint32_t(std::uintptr_t(p)); };
    const std::uint32_t now[14]{std::uint32_t(why.size()), at(why.data()), at(pcm.samples.data()), std::uint32_t(pcm.samples.size() * 2),
                                pcm.frames, pcm.channels, pcm.loopStart, pcm.loopEnd, pcm.rate, std::bit_cast<std::uint32_t>(pcm.loudness),
                                std::bit_cast<std::uint32_t>(pcm.peak), std::uint32_t(!std::strcmp(pcm.format, "WAV") ? 0 : !std::strcmp(pcm.format, "MP3") ? 2 : 1),
                                pcm.head, std::uint32_t(track->bytes())};
    std::copy_n(now, 14, words14);
    return words14;
}
// The next part of the file as one channel, for the speech model. Three words: the number of samples, their address,
// and whether more follow.
EXPORT("mono") const std::uint32_t* mono() {
    part[2] = single.step(*track, singles);
    part[0] = std::uint32_t(singles.size()), part[1] = std::uint32_t(std::uintptr_t(singles.data()));
    if (!part[2])
        single = {};
    return part;
}
EXPORT("piece") std::int16_t* piece(std::uint32_t copy, std::uint32_t frame, std::uint32_t loop) {
    pieces.resize(core::PIECE * 2);
    track->piece(Track::STREAM + copy, frame, loop != 0, pieces.data(), core::PIECE);
    return pieces.data();
}
EXPORT("leave") void leave(std::uint32_t copy) {
    track->leave(Track::STREAM + copy);
}
