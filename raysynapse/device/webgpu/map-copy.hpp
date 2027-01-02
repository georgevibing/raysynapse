#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace raysynapse::webgpu {
// The pending upload owns a fresh allocation, disjoint from the caller's pixels.
// A single large Wasm copy can stall for particular source/destination spacings.
// Walking backwards in fixed blocks avoids depending on allocator placement.
// Keep byte alignment valid at either end, including short compressed mip tails.
inline void copyMapBytes(std::uint8_t* dest, const std::uint8_t* src, std::size_t n) noexcept {
    constexpr std::size_t block = 16;
    while (n >= block) {
        n -= block;
        std::memcpy(dest + n, src + n, block);
    }
    if (n)
        std::memcpy(dest, src, n);
}
} // namespace raysynapse::webgpu
