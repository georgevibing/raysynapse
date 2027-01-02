// The speech model as a separate WebAssembly module. sound.js creates an instance for each file with speech, in the
// worker that read the file. Only a game that calls Mixer::mouth carries it.
#include "../hear.hpp"

#define EXPORT(name) extern "C" __attribute__((export_name(name)))

namespace {
raysynapse::sound::Lips lips;
std::vector<float> samples;
std::vector<std::uint8_t> shapes;
std::uint32_t found[2];
} // namespace

// Input buffer for `count` samples of one channel.
EXPORT("place") float* place(std::uint32_t count) {
    samples.resize(count);
    return samples.data();
}
// Processes the input. Two words: the number of bytes of mouth shapes that are final, and their address.
EXPORT("read") const std::uint32_t* read(std::uint32_t last) {
    shapes.clear();
    lips.read(samples, last != 0, shapes);
    found[0] = std::uint32_t(shapes.size()), found[1] = std::uint32_t(std::uintptr_t(shapes.data()));
    return found;
}
