#pragma once

#include "../render/input-file.hpp"
#include "../render/scene.hpp"
#include "tool-revision.hpp"
#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream> // Kept for source compatibility. Not used here.
#include <limits>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

namespace raysynapse::assets {
inline constexpr uint32_t kMinSceneVersion = 1;
inline constexpr uint32_t kMaxSceneVersion = 2;
// A .pages file starts with these eight bytes and its length in words of four bytes, a whole number of 64 bits. It
// belongs to one pack or to all packs of a level.
inline constexpr std::string_view PAGES_MAGIC = "PAGES001";
inline constexpr size_t PAGES_HEADER = 16;

// Feature bits carried in SCENE002 headers. Unknown bits are rejected by name so
// an older reader never silently misinterprets a newer pack.
namespace SceneFeature {
inline constexpr uint32_t none = 0;
// Universal UASTC 4x4 textures (Format::uastc = 9, Format::uastcsrgb = 10).
inline constexpr uint32_t uastcTextures = 1u << 0;
// Native ASTC 4x4 or ETC2 block textures (Format::astc4x4* = 5..6, Format::etc2* = 7..8).
inline constexpr uint32_t mobileBlockTextures = 1u << 1;
inline constexpr uint32_t knownMask = uastcTextures | mobileBlockTextures;
} // namespace SceneFeature

// Flags for trailing tagged extension chunks in v2 packs.
// Chunk wire layout: char tag[4], uint32 version (>= 1), uint32 flags, uint32 byteLength, uint8 payload[byteLength].
namespace ExtensionFlag {
inline constexpr uint32_t none = 0;
// If set, a reader that does not recognize the 4-byte chunk tag must reject the file by name.
inline constexpr uint32_t required = 1u << 0;
inline constexpr uint32_t knownMask = required;
} // namespace ExtensionFlag

struct PackInfo {
    std::string magic;
    uint32_t version = 0;
    uint32_t requiredFeatures = 0;
    uint32_t headerFlags = 0;
    std::string toolRevision;
    uint32_t skippedOptionalExtensions = 0;
};

struct Reserve {
    uint32_t vertices = 0, indices = 0;
};
// A host can wrap the versioned payload in its own file, validate an expected
// vertex count against a preceding record and request capacity for later appends.
struct ReadOptions {
    // A view. Empty accepts standard RaySynapse packs (SCENE001 v1 and SCENE002 v2) and
    // diagnoses newer SCENE### versions by name. Supply an 8-byte custom signature for
    // host-wrapped packs. Its storage must stay valid until the load returns.
    std::string_view magic = {};
    // Optional asset or file label included in error messages. loadScene(path) fills this
    // from path.string() when empty. Its storage must stay valid until the load returns.
    std::string_view sourceName = {};
    // Optional rebuild command hint shown on version/feature/extension mismatch. Empty uses the
    // scene compiler hint; container readers (such as rigs) pass their own command.
    std::string_view rebuildHint = {};
    // 0 selects automatically (v1 for SCENE001, v2 for SCENE002, v2 for custom magic).
    // Set to 1 when reading a legacy v1 pack with a custom magic.
    uint32_t formatVersion = 0;
    float coordinateLimit = std::numeric_limits<float>::max();
    uint32_t minimumTextures = 0;
    uint32_t expectedVertices = 0;
    Reserve reserve{};
    // Validate calibrated metallic-roughness geometry and map semantics.
    // Leave off for custom shaders that reinterpret the vertex channels.
    bool validateSurface = false;
    // Optional output filled with decoded pack header metadata on success.
    PackInfo* info = nullptr;
    // Derive local widths for rigid rods, strips and rectangular emitters after decoding.
    bool deriveThinFeatures = false;
    // The .pages file of a pack that was imported with --stream, from openPages() in pages.hpp. Such a
    // pack does not load without it, and any other ignores it.
    std::shared_ptr<render::clusters::Source> pages = {};
    // How many joints the vertices of the scene can follow. The reader of rigs sets it, and clusters that follow joints
    // are refused without it.
    uint32_t joints = 0;
    // Direct pipeline use only. Leave immutable mip chains at least this large in the
    // pack until upload. Zero, byte input, streaming packs and browsers keep owned bytes.
    std::size_t deferTextureBytes = 0;
    // Keep an encoded 1x1 mip available to CPU lighting for deferred rgba8 and srgb8 images.
    // Requires a full chain. Leave off for the original skip-only load.
    bool keepLastTexel = false;
    // For Stage. Maximum resident bytes kept per eligible material colour, normal or ORM
    // texture from an immutable file pack; whole top mip levels above this target move to
    // Texture::finer backed by one shared async Source over the pack. Keep the file
    // unchanged while Stage may stream from it; missing, changed or corrupt reads fail and
    // retain the resident tail. Zero, byte input, pages, deferTextureBytes, browsers,
    // lobe/coat or unreferenced maps, single-level images and unaligned block tails stay
    // fully resident.
    std::size_t streamTextureBytes = 0;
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
    render::detail::InputFile input;
    std::filesystem::path filename;
    std::span<const std::byte> memory;
    bool inMemory = false;
    uint64_t remaining{};
    // Large payloads are copied in slices so a cancelled load stops promptly.
    static constexpr size_t slice = size_t{8} << 20;

  public:
    explicit Reader(const std::filesystem::path& path) : input(path), filename(path), remaining(input.size()) {
        if (!input)
            throw std::runtime_error("Cannot read asset pack: " + path.string());
    }

    // The span must remain valid and unchanged until the reader is destroyed.
    explicit Reader(std::span<const std::byte> bytes) noexcept
        : memory(bytes), inMemory(true), remaining(bytes.size()) {}

    [[nodiscard]] uint64_t bytesRemaining() const noexcept { return remaining; }
    [[nodiscard]] const std::filesystem::path& path() const noexcept { return filename; }
    [[nodiscard]] uint64_t position() const noexcept { return (inMemory ? memory.size() : input.size()) - remaining; }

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
                require(input.read(out + done, n), "Cannot read asset pack data");
            }
            done += n;
            remaining -= n;
        }
    }

    void skip(size_t count) {
        requireBytes(count);
        for (size_t done = 0; done < count;) {
            CancelScope::check();
            const auto n = std::min(count - done, slice);
            if (!inMemory) {
                require(input.skip(n), "Cannot skip asset pack data");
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

    std::string string(uint32_t limit, uint32_t minimum = 1) {
        std::string result(count(limit, minimum), '\0');
        if (!result.empty())
            read(result.data(), result.size());
        return result;
    }

    std::string name() { return string(4096, 1); }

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
} // namespace raysynapse::assets
