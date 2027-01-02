#pragma once
// Reads the MIPS chunk of a pack or a level: images that leave their first mip levels in a file.
// raysynapse/assets/mips.mjs writes it and describes every field.

#include "scene.hpp"
#include <cstring>
#include <span>
#include <stdexcept>
#include <string>

namespace raysynapse::render {
// Attaches the location of the missing mip levels to `images`. Throws std::runtime_error.
inline void readMips(std::span<const std::byte> chunk, std::span<Texture> images, const std::shared_ptr<clusters::Source>& source) {
    const auto need = [](bool ok, const char* what) {
        if (!ok)
            throw std::runtime_error(std::string("Invalid mip levels: ") + what);
    };
    const auto next = [&] {
        need(chunk.size() >= 4, "the chunk is shorter than its counts");
        std::uint32_t word;
        std::memcpy(&word, chunk.data(), 4);
        chunk = chunk.subspan(4);
        return word;
    };
    if (!source)
        throw std::runtime_error("the large mip levels of its images are in the .pages file beside it. Open that with openPages() and "
                                 "pass it to Stage::load, readLevel or ReadOptions::pages");
    std::uint64_t least = 0;
    for (auto count = next(); count; --count) {
        const auto id = next();
        need(id >= least && id < images.size(), "an image that the file does not have");
        least = std::uint64_t(id) + 1;
        auto& image = images[id];
        FinerLevels finer;
        finer.width = next(), finer.height = next(), finer.levels = next(), finer.format = image.format;
        const auto away = next();
        need(finer.width <= 16384 && finer.height <= 16384 && away >= 1 && away < 15 && finer.levels == away + image.levels &&
                 finer.width >> away == image.width && finer.height >> away == image.height,
             "an image of another size");
        const auto kinds = next();
        const bool universal = finer.format == Format::uastc || finer.format == Format::uastcsrgb;
        need(kinds == 1 || (kinds == 2 && universal), "levels of an unknown kind");
        for (std::uint32_t i = 0; i < kinds * away; ++i) {
            const auto level = i % away;
            const auto low = next(), high = next(), words = next(), sum = next();
            const auto w = finer.width >> level, h = finer.height >> level;
            need(!isBlockFormat(finer.format) || (w % 4 == 0 && h % 4 == 0), "a level without whole blocks");
            need(words && std::uint64_t(words) * 4 == mipByteSize(finer.format, w, h) && high < 1u << 29, "a level of another size");
            (i < away ? finer.away : finer.bc7).push_back({std::uint64_t(high) << 32 | low, words, sum, 0});
        }
        finer.source = source;
        image.finer = std::make_shared<const FinerLevels>(std::move(finer));
    }
    need(chunk.empty(), "the chunk length does not match its counts");
}
} // namespace raysynapse::render
