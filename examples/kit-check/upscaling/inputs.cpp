// Writes the sequences of the replay without a graphics card: the same bytes as replay.mjs exports beside its pictures.
//   upscaling-inputs <new folder>
// Lets AMD's reference (reference.cpp) run on a computer that has no recording. Compare its pictures elsewhere.
#include "recorded.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <fstream>
#include <limits>
#include <stdexcept>

namespace {
using namespace raysynapse::gpu;
using namespace raysynapse::gpu::upscaling;
using namespace upscale_reference;
#include "half.hpp"
#include "replay-fixtures.hpp"

void write(const std::filesystem::path& path, std::span<const std::byte> bytes) {
    std::ofstream file(path, std::ios::binary);
    if (!file.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size())))
        throw std::runtime_error("Cannot write " + path.string());
}
} // namespace

int main(int argc, char** argv) try {
    if (argc != 2 || std::filesystem::exists(argv[1]))
        throw std::runtime_error("Usage: upscaling-inputs <new folder>");
    for (const auto& sequence : sequences) {
        const auto folder = std::filesystem::path(argv[1]) / sequence.name;
        std::filesystem::create_directories(folder);
        for (unsigned frame = 0; frame != sequence.frames; ++frame) {
            char name[8];
            std::snprintf(name, sizeof(name), "%04u", frame + 1);
            write(folder / (std::string(name) + ".rsup"), encodeRecorded(fixture(sequence, frame)));
            const auto exact = exactReference(sequence, frame);
            write(folder / (std::string(name) + ".reference.rgb32f"), std::as_bytes(std::span(exact)));
        }
    }
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr, "%s\n", error.what());
    return 1;
}
