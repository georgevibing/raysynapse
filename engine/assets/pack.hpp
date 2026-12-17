#pragma once

#include "../render/scene.hpp"
#include <filesystem>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <string_view>
#include <type_traits>

namespace engine::assets {
struct Reserve {
    uint32_t vertices = 0, indices = 0;
};
// A host can wrap the versioned payload in its own file, validate an expected
// vertex count against a preceding record and request capacity for later appends.
struct ReadOptions {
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

// Read the large geometry and texture ranges straight into their final buffers.
// No copy of the complete file on the C++ heap, especially important on wasm.
class Reader {
    std::ifstream input;
    uint64_t remaining{};

  public:
    explicit Reader(const std::filesystem::path& path) : input(path, std::ios::binary | std::ios::ate) {
        const auto size = input.tellg();
        if (size < 0)
            throw std::runtime_error("Cannot read asset pack");
        remaining = static_cast<uint64_t>(size);
        input.seekg(0);
    }

    void requireBytes(uint64_t minimum) const { require(minimum <= remaining, "Truncated asset pack"); }

    void read(void* data, size_t count) {
        requireBytes(count);
        input.read(static_cast<char*>(data), static_cast<std::streamsize>(count));
        require(input.good(), "Cannot read asset pack data");
        remaining -= count;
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

    void finish() const { require(remaining == 0, "Trailing data in asset pack"); }
};

[[nodiscard]] render::Scene readScene(Reader& file, ReadOptions options = {});
[[nodiscard]] render::Scene loadScene(const std::filesystem::path& path, ReadOptions options = {});
} // namespace engine::assets
