#pragma once
// Inside the library: how bytes are read, pressed and named. Not installed.

#include "value.hpp"

#include <cstring>

namespace engine::save::detail {
// Little endian, as on every machine that this runs on.
template <class T> T load(const std::byte* from) {
    T out;
    std::memcpy(&out, from, sizeof(T));
    return out;
}
template <class F> void eachNumber(Number type, F call) {
    switch (type) {
    case Number::u8: return call(std::uint8_t());
    case Number::i8: return call(std::int8_t());
    case Number::u16: return call(std::uint16_t());
    case Number::i16: return call(std::int16_t());
    case Number::u32: return call(std::uint32_t());
    case Number::i32: return call(std::int32_t());
    case Number::u64: return call(std::uint64_t());
    case Number::i64: return call(std::int64_t());
    case Number::f32: return call(float());
    case Number::f64: return call(double());
    }
}
// Blocks in the LZ4 format. press gives nothing when the result would not be smaller. unpress is given the
// size that comes out and returns false for anything that does not end there exactly.
Bytes press(std::span<const std::byte> from);
bool unpress(std::span<const std::byte> from, std::span<std::byte> to);
} // namespace engine::save::detail
