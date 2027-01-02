#pragma once
// Interface between a Mixer and its output: the speakers, the browser or a buffer. Games do not need this header. It is
// for hosts that bring their own output, and for tests.

#include "core.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace raysynapse::sound {
// State of the output.
enum class Status {
    playing,
    starting, // The browser or the driver is still opening. Sounds played now keep time and are heard once it is open.
    blocked,  // The browser requires a click, tap or key press. Sound starts by itself then.
    paused,   // The page is hidden, or the system interrupted the sound, for example for a call.
    silent,   // No output device. The mix advances, and a new device is used when it appears.
    failed,   // Sound is not available. State::reason says why.
    offline   // Mixed into a buffer by the host.
};
inline const char* statusName(Status s) noexcept {
    constexpr const char* names[]{"playing", "starting", "blocked", "paused", "silent", "failed", "offline"};
    return names[unsigned(s) < 7 ? unsigned(s) : 5];
}

struct OutputState {
    Status status = Status::starting;
    std::string reason{}; // Message for the player or the developer. Empty while playing.
    std::string device{}; // Name of the output device, where the system provides it.
    float latency = 0;  // Seconds from the mixer to the ear, as reported by the system.
    std::uint32_t gaps = 0; // Buffer underruns of the output.
    std::uint32_t channels = 2; // Speakers of the output: 2, 6 for 5.1 or 8 for 7.1.
    bool headphones = false;    // The system reports headphones. Browsers do not.
};

// A sound to read: a file, or its bytes when path is empty.
struct Source {
    std::filesystem::path path;
    std::vector<std::byte> bytes;
    float whole = 20; // Seconds. A longer file is read while it plays.
    std::uint64_t most = UINT64_MAX; // Bytes of samples. A file that needs more is refused before it is decoded.
};
// Reads the whole file. Returns an empty string or the error, also when the file does not fit in memory.
std::string readFile(const std::filesystem::path& path, std::vector<std::byte>& out);

// A file that was read, or could not be.
struct Loaded {
    std::uint32_t sound = 0, version = 0;
    std::string problem; // Empty: it is ready.
    std::uint32_t frames = 0, channels = 0, rate = 0;
    float loudness = -70, peak = 0;
    std::uint64_t bytes = 0; // In memory, ready to mix.
    bool streamed = false;   // It is read while it plays.
    const char* format = "";
};

// Mouth shapes of a part of a file, from step `first` on. A step is Mouth::STEP seconds and has Mouth::SHAPES bytes,
// where 255 is the full weight. The parts of a file arrive in order.
struct Spoken {
    std::uint32_t sound = 0, version = 0, first = 0;
    std::vector<std::uint8_t> shapes{};
};

class Backend {
  public:
    virtual ~Backend() = default;
    // Read a file in the background. poll() returns the result.
    virtual void load(std::uint32_t sound, std::uint32_t version, Source file) = 0;
    // Find the mouth shapes of a loaded file in the background. Optional: without it Mixer::mouth returns silence.
    virtual void hear(std::uint32_t /*sound*/, std::uint32_t /*version*/) {}
    virtual void spoken(std::vector<Spoken>& /*parts*/) {} // Results since the last call.
    virtual void send(std::vector<std::uint32_t>& words) = 0; // Commands of core.hpp. Leaves what did not fit.
    // Session of the running mixer, or zero. A new mixer has a new number and no state, so the Mixer sends its full
    // state. While it is zero only drops are sent.
    [[nodiscard]] virtual std::uint32_t live() const = 0;
    // Called with the sizes of each Op::grow before it is sent. An output whose audio callback takes the commands
    // allocates core::Core::Tables here, adds their address and frees them after What::grown. Otherwise the mixer
    // allocates them when it takes the command.
    virtual core::Grow prepare(core::Grow size) { return size; }
    virtual void poll(std::vector<Loaded>& loaded, std::vector<core::Event>& events, core::Report& report) = 0;
    [[nodiscard]] virtual OutputState state() const = 0;
    virtual void restart() {} // Open the output again.
};

// The output of this computer or this page. Each platform has one definition.
std::shared_ptr<Backend> speakers(const core::Limits& limits);

// Mixes on request and reads files synchronously, so the same calls give the same samples. For tests, for rendering to
// a file or for an audio device owned by the host.
class Offline : public Backend {
  public:
    // Interleaved for each speaker at 48 kHz.
    virtual void mix(std::span<float> out) = 0;
};
// The limits need at least the voices and the streams of the Config that it is given to.
std::shared_ptr<Offline> offline(const core::Limits& limits = {}, unsigned channels = 2);
} // namespace raysynapse::sound
