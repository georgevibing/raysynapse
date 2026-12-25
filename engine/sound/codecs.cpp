// The Ogg Vorbis and MP3 decoders, in a file of their own because of the short macros they define. Both are
// kept in third-party/ as published, so that every build and package reads files the same way. See NOTICES.md.
#include "decode.hpp"

#include <algorithm>
#include <cstring>

#if defined(_MSC_VER)
#pragma warning(push, 0)
#pragma warning(disable : 4100 4244 4245 4456 4457 4701 4702 4703)
#elif defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Weverything"
#elif defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wall"
#pragma GCC diagnostic ignored "-Wextra"
#pragma GCC diagnostic ignored "-Wpedantic"
#pragma GCC diagnostic ignored "-Wmaybe-uninitialized"
#endif
#define STB_VORBIS_NO_STDIO
#define STB_VORBIS_NO_PUSHDATA_API
#define STB_VORBIS_NO_INTEGER_CONVERSION
#include "third-party/stb_vorbis.c"
#undef L
#undef C
#undef R
#define DR_MP3_IMPLEMENTATION
#define DR_MP3_NO_STDIO
#define DR_MP3_NO_WCHAR
#include "third-party/dr_mp3.h"
#if defined(_MSC_VER)
#pragma warning(pop)
#elif defined(__clang__)
#pragma clang diagnostic pop
#elif defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

namespace engine::sound::codecs {
namespace {
class Vorbis final : public Reader {
    stb_vorbis* file;

  public:
    explicit Vorbis(stb_vorbis* f) : file(f) {
        const auto i = stb_vorbis_get_info(file);
        info_ = {i.sample_rate, std::uint32_t(std::clamp(i.channels, 1, 2)), std::uint64_t(stb_vorbis_stream_length_in_samples(file)),
                 0, 0, "Ogg Vorbis"};
        // LOOPSTART with LOOPLENGTH or LOOPEND, as several game tools write them.
        std::uint64_t length = 0;
        const auto tags = stb_vorbis_get_comment(file);
        for (int t = 0; t < tags.comment_list_length; ++t) {
            const char* text = tags.comment_list[t];
            const auto number = [&](const char* key, std::uint64_t& out) {
                const auto n = std::strlen(key);
                if (std::strncmp(text, key, n))
                    return;
                std::uint64_t value = 0;
                for (const char* c = text + n; *c >= '0' && *c <= '9' && value < UINT32_MAX; ++c)
                    value = value * 10 + std::uint64_t(*c - '0');
                out = value;
            };
            number("LOOPSTART=", info_.loopStart);
            number("LOOPLENGTH=", length);
            number("LOOPEND=", info_.loopEnd);
        }
        if (length)
            info_.loopEnd = info_.loopStart + length;
    }
    Vorbis(const Vorbis&) = delete;
    Vorbis& operator=(const Vorbis&) = delete;
    ~Vorbis() override { stb_vorbis_close(file); }
    std::uint32_t read(float* out, std::uint32_t frames) override {
        std::uint32_t done = 0;
        while (done < frames) { // One call gives what is left of a packet at most.
            const int channels = int(info_.channels);
            const int got = stb_vorbis_get_samples_float_interleaved(file, channels, out + std::size_t(done) * info_.channels,
                                                                     int(std::min(frames - done, 65536u)) * channels);
            if (got <= 0)
                break;
            done += std::uint32_t(got);
        }
        return done;
    }
    bool seek(std::uint64_t frame) override { return (frame ? stb_vorbis_seek(file, unsigned(frame)) : stb_vorbis_seek_start(file)) != 0; }
};

class Mp3 final : public Reader {
    drmp3 file{};
    std::vector<float> wide;

  public:
    static std::unique_ptr<Mp3> open(std::span<const std::byte> bytes) {
        std::unique_ptr<Mp3> out(new Mp3);
        if (!drmp3_init_memory(&out->file, bytes.data(), bytes.size(), nullptr)) {
            out->file = {};
            return nullptr;
        }
        // The encoder's silence at both ends is left out where the file says how long it is.
        out->info_ = {out->file.sampleRate, std::clamp(out->file.channels, 1u, 2u), drmp3_get_pcm_frame_count(&out->file), 0, 0, "MP3"};
        return out;
    }
    ~Mp3() override {
        if (info_.rate)
            drmp3_uninit(&file);
    }
    std::uint32_t read(float* out, std::uint32_t frames) override {
        return std::uint32_t(drmp3_read_pcm_frames_f32(&file, frames, out));
    }
    bool seek(std::uint64_t frame) override { return drmp3_seek_to_pcm_frame(&file, frame) != 0; }
};
} // namespace

std::unique_ptr<Reader> vorbis(std::span<const std::byte> file, std::string& why) {
    int error = 0;
    auto* open = file.size() > INT32_MAX ? nullptr
                 : stb_vorbis_open_memory(reinterpret_cast<const unsigned char*>(file.data()), int(file.size()), &error, nullptr);
    if (!open) {
        why = "The Ogg file has no Vorbis sound that can be read. Opus files are not supported. Export it as Ogg Vorbis";
        return nullptr;
    }
    return std::make_unique<Vorbis>(open);
}
std::unique_ptr<Reader> mp3(std::span<const std::byte> file, std::string& why) {
    auto open = Mp3::open(file);
    if (!open)
        why = "The MP3 file has no sound that can be read";
    return open;
}
} // namespace engine::sound::codecs
