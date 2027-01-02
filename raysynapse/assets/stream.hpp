#pragma once

// Opt-in background loading for scene and actor packs. Link RaySynapse::assets-stream.
// One stream owns at most one running and one queued job. A newer submission
// supersedes older work. Only the owning thread calls stream methods and publishes.

#include "pack.hpp"
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace raysynapse::assets {
namespace detail {
class StreamCore;
}

// One input for a background load. A file is streamed by the parser on a worker.
// Bytes are shared, never copied, and stay alive until the decode returns.
class Source {
  public:
    Source() = default;
    // Throws std::invalid_argument for an empty path.
    [[nodiscard]] static Source file(std::filesystem::path path);
    // Takes ownership without copying. An empty buffer is accepted and fails to decode.
    [[nodiscard]] static Source memory(std::vector<std::byte> bytes);
    // Throws std::invalid_argument for a null buffer. The buffer must not change while queued.
    [[nodiscard]] static Source memory(std::shared_ptr<const std::vector<std::byte>> bytes);

    [[nodiscard]] bool valid() const noexcept { return data || !location.empty(); }
    [[nodiscard]] bool inMemory() const noexcept { return data != nullptr; }
    // The original file path, kept for messages after cooperative staging. Empty for bytes.
    [[nodiscard]] const std::filesystem::path& path() const noexcept { return location; }
    [[nodiscard]] std::span<const std::byte> bytes() const noexcept {
        return data ? std::span<const std::byte>(*data) : std::span<const std::byte>{};
    }

    // Call a loader overload with the bytes when present, otherwise with the path.
    template <class Load> decltype(auto) visit(Load&& load) const {
        if (inMemory())
            return std::forward<Load>(load)(bytes());
        return std::forward<Load>(load)(location);
    }

  private:
    friend class detail::StreamCore;
    std::filesystem::path location;
    std::shared_ptr<const std::vector<std::byte>> data;
};

enum class Schedule : uint8_t {
    automatic,  // Worker thread when the build has one, otherwise cooperative.
    worker,     // Request a worker. Falls back to cooperative and reports fallback().
    cooperative // All work happens inside poll() on the owning thread.
};

enum class LoadStatus : uint8_t { idle, loading, ready, failed, cancelled };

struct StreamOptions {
    Schedule schedule = Schedule::automatic;
    // Reject any source larger than this before reading it. Must be positive.
    uint64_t maxBytes = uint64_t{2} << 30;
    // Cooperative mode reads at most this many file bytes per poll. Must be positive.
    size_t chunkBytes = size_t{4} << 20;
};

namespace detail {
using Decoded = std::shared_ptr<void>;
using Decode = std::function<Decoded(std::span<const Source>)>;

class StreamCore {
  public:
    explicit StreamCore(StreamOptions options);
    ~StreamCore();
    StreamCore(const StreamCore&) = delete;
    StreamCore& operator=(const StreamCore&) = delete;

    uint64_t submit(std::vector<Source> sources, Decode decode);
    void cancel();
    LoadStatus poll();
    Decoded take();
    [[nodiscard]] const std::string& error() const noexcept;
    [[nodiscard]] uint64_t ticket() const noexcept;
    [[nodiscard]] bool threaded() const noexcept;
    [[nodiscard]] const std::string& fallback() const noexcept;

    struct Shared;

  private:
    void advance();
    std::unique_ptr<Shared> state;
};
} // namespace detail

// Decode T from one or more sources away from the frame, then publish it on the owning thread.
//
//   Stream<render::Scene> loads;
//   loads.submit(Source::file("level.pack"), sceneDecoder());
//   // every frame
//   if (loads.poll() == LoadStatus::ready) scene = *loads.take();
//
// The decode callable runs on the worker, or inside poll() without one. It must not touch
// state owned by the render thread. Capture owning values. Copying a view or pointer does not
// extend the life of its target, including the views in ReadOptions. It must be copyable.
// An exception reports LoadStatus::failed with its message in error().
template <class T> class Stream {
    static_assert(std::is_object_v<T> && std::is_move_constructible_v<T>, "Stream results must be movable");

  public:
    // Throws std::invalid_argument for a zero byte limit or chunk size.
    explicit Stream(StreamOptions options = {}) : core(options) {}

    // Queue a decode of one source. Replaces any queued job and cancels the running one.
    // Returns the ticket of this request. Throws std::invalid_argument for an invalid source.
    template <class Decode> uint64_t submit(Source source, Decode decode) {
        std::vector<Source> sources;
        sources.push_back(std::move(source));
        return core.submit(
            std::move(sources),
            [decode = std::move(decode)](std::span<const Source> in) mutable -> detail::Decoded {
                return std::make_shared<T>(std::invoke(decode, in.front()));
            });
    }

    // Queue a decode that needs several inputs, such as a static pack and a rig.
    template <class Decode> uint64_t submitAll(std::vector<Source> sources, Decode decode) {
        return core.submit(
            std::move(sources),
            [decode = std::move(decode)](std::span<const Source> in) mutable -> detail::Decoded {
                return std::make_shared<T>(std::invoke(decode, in));
            });
    }

    // Call once per frame. Advances cooperative work by one bounded step and reports the
    // status of the latest submission. Results of superseded submissions never appear.
    LoadStatus poll() { return core.poll(); }

    // Consume a finished submission. Returns the value when ready, otherwise nothing.
    // After a failed or cancelled load it clears the status. error() stays until the next submit.
    std::optional<T> take() {
        auto value = core.take();
        if (!value)
            return std::nullopt;
        return std::optional<T>(std::move(*std::static_pointer_cast<T>(value)));
    }

    // Drop queued work and stop the running decode at its next read. Never blocks.
    void cancel() { core.cancel(); }

    [[nodiscard]] const std::string& error() const noexcept { return core.error(); }
    [[nodiscard]] uint64_t ticket() const noexcept { return core.ticket(); }
    [[nodiscard]] bool threaded() const noexcept { return core.threaded(); }
    // Why work runs cooperatively. Empty when a worker runs or cooperative was requested.
    [[nodiscard]] const std::string& fallback() const noexcept { return core.fallback(); }

  private:
    detail::StreamCore core;
};

// Decode a scene pack from either a path or bytes. The decoder copies the magic text before this
// call returns, so the caller may change or free it. Copies and moves of the decoder are independent.
[[nodiscard]] inline auto sceneDecoder(ReadOptions options = {}) {
    std::string signature(options.magic);
    std::string sourceLabel(options.sourceName);
    options.magic = {};
    options.sourceName = {};
    return [options, magic = std::move(signature), sourceLabel = std::move(sourceLabel)](const Source& source) {
        // Bind to this closure's strings on each call. A stored view could dangle after a move.
        auto local = options;
        local.magic = magic;
        local.sourceName = sourceLabel;
        return source.visit([&local](const auto& input) { return loadScene(input, local); });
    };
}
} // namespace raysynapse::assets
