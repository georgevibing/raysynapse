#pragma once
// Long files that are open for the mixer. Used by device.cpp and local.cpp, on the thread that reads files.

#include "core.hpp"
#include "decode.hpp"

#include <array>
#include <memory>
#include <unordered_map>

namespace engine::sound {
class Shelf {
    struct Kept {
        std::uint32_t version = 0;
        std::shared_ptr<Track> track;
    };
    std::unordered_map<std::uint32_t, Kept> files; // By their place in the mixer.
    std::array<std::shared_ptr<Track>, core::STREAMS> last;

  public:
    [[nodiscard]] bool empty() const { return files.empty(); }
    void put(std::uint32_t sound, std::uint32_t version, std::shared_ptr<Track> track) { files[sound] = {version, std::move(track)}; }
    void drop(std::uint32_t sound, std::uint32_t version) {
        const auto it = files.find(sound);
        if (it == files.end() || it->second.version != version)
            return;
        for (auto& t : last)
            if (t == it->second.track)
                t = nullptr;
        files.erase(it);
    }
    // Reads a piece into the pool. False: the file is gone, and so is the voice.
    bool serve(const core::Want& want, std::int16_t* pool) {
        const auto it = files.find(want.sound);
        if (it == files.end() || it->second.version != want.version)
            return false;
        auto& before = last[want.stream];
        if (before && before != it->second.track)
            before->leave(want.stream);
        before = it->second.track;
        before->piece(want.stream, want.frame, want.loop != 0, pool + want.place(), core::PIECE);
        return true;
    }
};
// What the mixer needs to know about a file that was read.
inline core::Attach attachOf(std::uint32_t sound, std::uint32_t version, const Pcm& pcm) {
    const auto at = std::uint64_t(reinterpret_cast<std::uintptr_t>(pcm.samples.data()));
    return {sound, version, pcm.frames, pcm.channels, pcm.loopStart, pcm.loopEnd, {std::uint32_t(at), std::uint32_t(at >> 32)}, pcm.loudness, pcm.peak, pcm.head};
}
inline core::Pool poolAt(const std::int16_t* samples) {
    const auto at = std::uint64_t(reinterpret_cast<std::uintptr_t>(samples));
    return {{std::uint32_t(at), std::uint32_t(at >> 32)}};
}
} // namespace engine::sound
