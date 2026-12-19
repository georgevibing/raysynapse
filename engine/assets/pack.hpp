#pragma once

#include "../render/scene.hpp"
#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

namespace engine::assets {
struct Reserve {
    uint32_t vertices = 0, indices = 0;
};
// A host can wrap the versioned payload in its own file, validate an expected
// vertex count against a preceding record and request capacity for later appends.
struct ReadOptions {
    // A view. Copying these options does not copy the text, so its storage must stay valid and
    // unchanged until the load returns. A deferred load must own the text itself.
    std::string_view magic = "SCENE001";
    float coordinateLimit = std::numeric_limits<float>::max();
    uint32_t minimumTextures = 0;
    uint32_t expectedVertices = 0;
    Reserve reserve{};
    // Validate calibrated metallic-roughness geometry and map semantics.
    // Leave off for custom shaders that reinterpret the vertex channels.
    bool validateSurface = false;
};

inline void require(bool valid, const char* message) {
    if (!valid)
        throw std::runtime_error(message);
}

// Thrown by a reader whose load was cancelled through CancelScope. Plain loads never throw it.
class Cancelled : public std::runtime_error {
  public:
    Cancelled() : std::runtime_error("Asset load cancelled") {}
};

// While a scope is alive, every read on its thread stops once the flag is set. This includes
// readers opened before the scope. A reader that leaves the scope no longer observes the flag.
// The innermost scope applies. Keep scopes on the stack and the flag alive until the scope ends.
// Long host decode steps may call check().
class CancelScope {
  public:
    explicit CancelScope(const std::atomic<bool>& flag) noexcept : previous(slot()) { slot() = &flag; }
    ~CancelScope() { slot() = previous; }
    CancelScope(const CancelScope&) = delete;
    CancelScope& operator=(const CancelScope&) = delete;

    static void check() {
        if (const auto* flag = slot(); flag && flag->load(std::memory_order_acquire))
            throw Cancelled();
    }

  private:
    static const std::atomic<bool>*& slot() noexcept {
        thread_local const std::atomic<bool>* flag = nullptr;
        return flag;
    }
    const std::atomic<bool>* previous;
};

// Read the large geometry and texture ranges straight into their final buffers.
// No copy of the complete file on the C++ heap, especially important on wasm.
// A byte reader parses caller memory in place with the same validation and limits.
class Reader {
    std::ifstream input;
    std::span<const std::byte> memory;
    bool inMemory = false;
    uint64_t remaining{};
    // Large payloads are copied in slices so a cancelled load stops promptly.
    static constexpr size_t slice = size_t{8} << 20;

  public:
    explicit Reader(const std::filesystem::path& path) : input(path, std::ios::binary | std::ios::ate) {
        const auto size = input.tellg();
        if (size < 0)
            throw std::runtime_error("Cannot read asset pack");
        remaining = static_cast<uint64_t>(size);
        input.seekg(0);
    }

    // The span must remain valid and unchanged until the reader is destroyed.
    explicit Reader(std::span<const std::byte> bytes) noexcept
        : memory(bytes), inMemory(true), remaining(bytes.size()) {}

    void requireBytes(uint64_t minimum) const { require(minimum <= remaining, "Truncated asset pack"); }

    // Consults the scope active now and never stores its flag. Cancelling before the first slice
    // consumes nothing. Cancelling later leaves the reader after the last complete slice.
    void read(void* data, size_t count) {
        requireBytes(count);
        auto* out = static_cast<char*>(data);
        for (size_t done = 0; done < count;) {
            CancelScope::check();
            const auto n = std::min(count - done, slice);
            if (inMemory) {
                const auto offset = memory.size() - static_cast<size_t>(remaining);
                std::memcpy(out + done, memory.data() + offset, n);
            } else {
                input.read(out + done, static_cast<std::streamsize>(n));
                require(input.good(), "Cannot read asset pack data");
            }
            done += n;
            remaining -= n;
        }
    }

    template <typename T> T scalar() {
        static_assert(std::is_trivially_copyable_v<T>);
        T result;
        read(&result, sizeof(result));
        return result;
    }

    uint32_t count(uint32_t limit, uint32_t minimum = 1) {
        const auto n = scalar<uint32_t>();
        require(n >= minimum && n <= limit, "Invalid asset pack count");
        return n;
    }

    std::string name() {
        std::string result(count(4096), '\0');
        read(result.data(), result.size());
        return result;
    }

    template <typename T> void array(std::vector<T>& dst, size_t count, size_t extra = 0) {
        static_assert(std::is_trivially_copyable_v<T>);
        require(count <= remaining / sizeof(T), "Truncated asset pack array");
        require(count <= dst.max_size() && extra <= dst.max_size() - count, "Oversized asset pack array");
        if (extra)
            dst.reserve(count + extra);
        dst.resize(count);
        read(dst.data(), dst.size() * sizeof(T));
    }

    [[nodiscard]] uint64_t left() const { return remaining; }
    void finish() const { require(remaining == 0, "Trailing data in asset pack"); }
};

[[nodiscard]] render::Scene readScene(Reader& file, ReadOptions options = {});
[[nodiscard]] render::Scene loadScene(const std::filesystem::path& path, ReadOptions options = {});
// Same format, validation and limits as the file overload. Reads the caller's bytes in place
// and keeps no reference after returning. Truncated or trailing bytes throw std::runtime_error.
[[nodiscard]] render::Scene loadScene(std::span<const std::byte> bytes, ReadOptions options = {});
} // namespace engine::assets
