#pragma once
// Where a Mixer sends its work: to the speakers of this computer, to the browser, or into a buffer.
// Games do not need this header. It is for hosts that bring their own output, and for tests.

#include "core.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace engine::sound {
// Why sound comes out of the speakers, or does not.
enum class Status {
    playing,
    starting, // The browser or the driver is still opening. Sounds asked for now are caught up.
    blocked,  // The browser waits for the first click, tap or key press. It opens by itself then.
    paused,   // The page is hidden, or the phone took the sound away for a call.
    silent,   // No device to play on. The mix goes on, and a new device is used when it appears.
    failed,   // Sound cannot work here. State::reason says why.
    offline   // Mixed into a buffer by the host.
};
inline const char* statusName(Status s) noexcept {
    constexpr const char* names[]{"playing", "starting", "blocked", "paused", "silent", "failed", "offline"};
    return names[unsigned(s) < 7 ? unsigned(s) : 5];
}

struct OutputState {
    Status status = Status::starting;
    std::string reason{}; // A sentence for the player or the developer. Empty while playing.
    std::string device{}; // Name of the speakers where the system tells it.
    float latency = 0;  // Seconds from the mixer to the ear, as far as the system knows.
    std::uint32_t gaps = 0; // Times the mix came too late for the speakers.
    std::uint32_t channels = 2; // Speakers that are fed: 2, 6 for 5.1 or 8 for 7.1.
    bool headphones = false;    // The system says that these are headphones. Browsers never tell.
};

// A sound to read: a file, or its bytes when path is empty.
struct Source {
    std::filesystem::path path;
    std::vector<std::byte> bytes;
    float whole = 20; // Seconds. A longer file is read while it plays.
};
// The whole file, or what is wrong.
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

class Backend {
  public:
    virtual ~Backend() = default;
    // Read a file in the background. The answer comes from poll().
    virtual void load(std::uint32_t sound, std::uint32_t version, Source file) = 0;
    virtual void send(std::vector<std::uint32_t>& words) = 0; // Commands of core.hpp. Leaves what did not fit.
    // Not zero while a mixer runs, and another number for each new one. A new one knows nothing: the Mixer sends
    // it everything that plays. While it is zero only drops are sent.
    [[nodiscard]] virtual std::uint32_t live() const = 0;
    virtual void poll(std::vector<Loaded>& loaded, std::vector<core::Event>& events, core::Snapshot& snapshot) = 0;
    [[nodiscard]] virtual OutputState state() const = 0;
    virtual void restart() {} // Open the speakers again.
};

// Speakers of this computer or this page. Every platform has one definition.
std::shared_ptr<Backend> speakers(const core::Limits& limits);

// Mixes when asked and reads files at once, so the same calls give the same samples. Use it for tests, for
// a trailer or to feed a sound device that the host owns.
class Offline : public Backend {
  public:
    // Interleaved for each speaker at 48 kHz.
    virtual void mix(std::span<float> out) = 0;
};
std::shared_ptr<Offline> offline(const core::Limits& limits = {}, unsigned channels = 2);
} // namespace engine::sound
