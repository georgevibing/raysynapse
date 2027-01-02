// SPDX-License-Identifier: MIT
#pragma once

// Bounded on-disk pipeline blobs. Standard library only, so hosts and CPU
// tests can include this header without a graphics SDK.
#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <optional>
#include <random>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>
#include <utility>
#include <vector>

namespace raysynapse::gpu::pipeline_storage {

using Digest = std::array<std::byte, 32>;

// SHA-256. Integers are widened to 64 bits and variable data carries its length,
// so neighbouring fields cannot run together.
class Hasher {
  public:
    Hasher& raw(std::span<const std::byte> data) {
        for (const auto value : data)
            put(value);
        length += data.size();
        return *this;
    }
    Hasher& sized(const void* data, std::size_t size) {
        add(size);
        return raw({static_cast<const std::byte*>(data), size});
    }
    Hasher& text(std::string_view value) { return sized(value.data(), value.size()); }
    Hasher& add(float value) { return add(std::bit_cast<std::uint32_t>(value)); }
    template <class T>
        requires(std::is_integral_v<T> || std::is_enum_v<T>)
    Hasher& add(T value) {
        const auto wide = static_cast<std::uint64_t>(value);
        std::array<std::byte, 8> bytes;
        for (std::size_t i = 0; i < bytes.size(); ++i)
            bytes[i] = static_cast<std::byte>((wide >> (8 * i)) & 0xff);
        return raw(bytes);
    }
    // Call once. The hasher cannot continue afterwards.
    [[nodiscard]] Digest finish() {
        const std::uint64_t bits = length * 8;
        put(std::byte{0x80});
        while (used != 56)
            put(std::byte{0});
        for (int shift = 56; shift >= 0; shift -= 8)
            put(static_cast<std::byte>((bits >> shift) & 0xff));
        Digest result;
        for (std::size_t i = 0; i < result.size(); ++i)
            result[i] = static_cast<std::byte>((state[i / 4] >> (24 - 8 * (i % 4))) & 0xff);
        return result;
    }

  private:
    void put(std::byte value) {
        block[used++] = value;
        if (used == block.size()) {
            compress();
            used = 0;
        }
    }
    void compress() {
        static constexpr std::array<std::uint32_t, 64> K{
            0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
            0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
            0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
            0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
            0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
            0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
            0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
            0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
        std::array<std::uint32_t, 64> w;
        for (std::size_t i = 0; i < 16; ++i)
            w[i] = std::to_integer<std::uint32_t>(block[4 * i]) << 24 |
                   std::to_integer<std::uint32_t>(block[4 * i + 1]) << 16 |
                   std::to_integer<std::uint32_t>(block[4 * i + 2]) << 8 |
                   std::to_integer<std::uint32_t>(block[4 * i + 3]);
        for (std::size_t i = 16; i < 64; ++i) {
            const auto a = w[i - 15], b = w[i - 2];
            w[i] = w[i - 16] + (std::rotr(a, 7) ^ std::rotr(a, 18) ^ (a >> 3)) + w[i - 7] +
                   (std::rotr(b, 17) ^ std::rotr(b, 19) ^ (b >> 10));
        }
        auto s = state;
        for (std::size_t i = 0; i < 64; ++i) {
            const auto t1 = s[7] + (std::rotr(s[4], 6) ^ std::rotr(s[4], 11) ^ std::rotr(s[4], 25)) +
                            ((s[4] & s[5]) ^ (~s[4] & s[6])) + K[i] + w[i];
            const auto t2 = (std::rotr(s[0], 2) ^ std::rotr(s[0], 13) ^ std::rotr(s[0], 22)) +
                            ((s[0] & s[1]) ^ (s[0] & s[2]) ^ (s[1] & s[2]));
            s = {t1 + t2, s[0], s[1], s[2], s[3] + t1, s[4], s[5], s[6]};
        }
        for (std::size_t i = 0; i < state.size(); ++i)
            state[i] += s[i];
    }
    std::array<std::uint32_t, 8> state{0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                                       0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    std::array<std::byte, 64> block{};
    std::size_t used = 0;
    std::uint64_t length = 0;
};

inline Digest digest(std::span<const std::byte> data) {
    return Hasher{}.raw(data).finish();
}

struct Limits {
    std::uint64_t entryBytes = 16ull << 20;  // One driver blob.
    std::uint64_t totalBytes = 256ull << 20; // All entry files, headers included.
    std::size_t entries = 1024;
};

// Magic and version, payload size, key, payload checksum, payload. Little endian.
inline constexpr std::string_view MAGIC = "RSPSO001";
inline constexpr std::size_t HEADER = 8 + 8 + 32 + 32;

inline std::string fileName(const Digest& key) {
    constexpr std::string_view digits = "0123456789abcdef";
    std::string result;
    result.reserve(68);
    for (const auto value : key) {
        result += digits[std::to_integer<std::size_t>(value >> 4)];
        result += digits[std::to_integer<std::size_t>(value & std::byte{15})];
    }
    return result + ".pso";
}

namespace detail {
inline constexpr std::uint64_t MAX_PAYLOAD = std::min<std::uint64_t>(
    static_cast<std::uint64_t>(std::numeric_limits<std::size_t>::max()),
    static_cast<std::uint64_t>(std::numeric_limits<std::streamsize>::max()));

struct ParsedHeader {
    std::uint64_t payloadSize = 0;
    Digest checksum{};
};

inline std::array<std::byte, HEADER> makeHeader(const Digest& key, std::span<const std::byte> payload) {
    std::array<std::byte, HEADER> header{};
    for (std::size_t i = 0; i < MAGIC.size(); ++i)
        header[i] = static_cast<std::byte>(MAGIC[i]);
    const auto payloadSize = static_cast<std::uint64_t>(payload.size());
    for (std::size_t i = 0; i < 8; ++i)
        header[8 + i] = static_cast<std::byte>((payloadSize >> (8 * i)) & 0xffu);
    std::ranges::copy(key, header.begin() + 16);
    const auto sum = digest(payload);
    std::ranges::copy(sum, header.begin() + 48);
    return header;
}

inline std::optional<ParsedHeader> parseHeader(const Digest& key, std::span<const std::byte, HEADER> header) {
    for (std::size_t i = 0; i < MAGIC.size(); ++i)
        if (header[i] != static_cast<std::byte>(MAGIC[i]))
            return std::nullopt;
    std::uint64_t size = 0;
    for (std::size_t i = 0; i < 8; ++i)
        size |= std::to_integer<std::uint64_t>(header[8 + i]) << (8 * i);
    if (size == 0 || !std::ranges::equal(header.subspan<16, 32>(), key))
        return std::nullopt;
    ParsedHeader parsed{size, {}};
    std::ranges::copy(header.subspan<48, 32>(), parsed.checksum.begin());
    return parsed;
}
} // namespace detail

inline std::vector<std::byte> encode(const Digest& key, std::span<const std::byte> payload) {
    const auto header = detail::makeHeader(key, payload);
    std::vector<std::byte> file;
    file.reserve(header.size() + payload.size());
    file.insert(file.end(), header.begin(), header.end());
    file.insert(file.end(), payload.begin(), payload.end());
    return file;
}

// Empty for anything except a complete, intact entry for this exact key.
inline std::optional<std::vector<std::byte>> decode(const Digest& key, std::span<const std::byte> file) {
    if (file.size() <= HEADER)
        return std::nullopt;
    const auto header = detail::parseHeader(key, file.first<HEADER>());
    const auto payload = file.subspan(HEADER);
    if (!header || header->payloadSize != payload.size() || !std::ranges::equal(header->checksum, digest(payload)))
        return std::nullopt;
    return std::vector<std::byte>(payload.begin(), payload.end());
}

enum class Load { hit, missing, corrupt, failed };
struct Loaded {
    Load status = Load::missing;
    std::vector<std::byte> blob;
};

// The optional checksum lets a mutable driver cache skip rewriting unchanged data.
inline Loaded loadChecked(const std::filesystem::path& directory, const Digest& key, const Limits& limits,
                          Digest* checksum) {
    std::error_code error;
    const auto path = directory / fileName(key);
    const auto status = std::filesystem::status(path, error);
    if (status.type() == std::filesystem::file_type::not_found)
        return {Load::missing, {}};
    if (error || !std::filesystem::is_regular_file(status))
        return {Load::failed, {}};
    const auto size = std::filesystem::file_size(path, error);
    if (error)
        return {Load::failed, {}};
    if (size <= HEADER)
        return {Load::corrupt, {}};
    const auto expectedPayload = size - HEADER;
    if (expectedPayload > limits.entryBytes || expectedPayload > detail::MAX_PAYLOAD)
        return {Load::corrupt, {}};
    std::ifstream file(path, std::ios::binary);
    if (!file)
        return {Load::failed, {}};
    std::array<std::byte, HEADER> rawHeader{};
    if (!file.read(reinterpret_cast<char*>(rawHeader.data()), static_cast<std::streamsize>(rawHeader.size())))
        return {Load::failed, {}};
    const auto header = detail::parseHeader(key, rawHeader);
    if (!header || header->payloadSize > limits.entryBytes || header->payloadSize != expectedPayload)
        return {Load::corrupt, {}};
    std::vector<std::byte> blob(static_cast<std::size_t>(header->payloadSize));
    if (!file.read(reinterpret_cast<char*>(blob.data()), static_cast<std::streamsize>(blob.size())))
        return {Load::failed, {}};
    if (file.peek() != std::ifstream::traits_type::eof())
        return {Load::corrupt, {}};
    if (file.bad())
        return {Load::failed, {}};
    if (!std::ranges::equal(header->checksum, digest(blob)))
        return {Load::corrupt, {}};
    if (checksum)
        *checksum = header->checksum;
    return {Load::hit, std::move(blob)};
}

inline Loaded load(const std::filesystem::path& directory, const Digest& key, const Limits& limits = {}) {
    return loadChecked(directory, key, limits, nullptr);
}

// Best effort. A missing file already has the wanted result.
inline bool discard(const std::filesystem::path& directory, const Digest& key) {
    std::error_code error;
    std::filesystem::remove(directory / fileName(key), error);
    return !error;
}

namespace detail {
inline bool ownedName(std::basic_string_view<std::filesystem::path::value_type> text, std::size_t size,
                      std::string_view suffix) noexcept {
    if (text.size() != size || (size != 64 + suffix.size() && size != 81 + suffix.size()))
        return false;
    for (std::size_t i = 0; i < size - suffix.size(); ++i) {
        if (i == 64) {
            if (text[i] != '.')
                return false;
        } else if (!((text[i] >= '0' && text[i] <= '9') || (text[i] >= 'a' && text[i] <= 'f')))
            return false;
    }
    for (std::size_t i = 0; i < suffix.size(); ++i)
        if (text[size - suffix.size() + i] != suffix[i])
            return false;
    return true;
}

inline std::basic_string_view<std::filesystem::path::value_type>
entryName(const std::filesystem::path& path) noexcept {
    const std::basic_string_view<std::filesystem::path::value_type> text = path.native();
#ifdef _WIN32
    const auto sep = text.find_last_of(L"\\/:");
#else
    const auto sep = text.find_last_of('/');
#endif
    return sep == text.npos ? text : text.substr(sep + 1);
}

// Only names this cache creates. Other files in the directory are never touched.
inline bool owned(const std::filesystem::path& path, std::size_t size, std::string_view suffix) {
    const auto name = path.filename();
    return ownedName(name.native(), size, suffix);
}
inline constexpr std::size_t ENTRY_NAME = 64 + 4;         // key.pso
inline constexpr std::size_t TEMP_NAME = 64 + 1 + 16 + 4; // key.random.tmp
} // namespace detail

struct Trimmed {
    unsigned evicted = 0;
    bool complete = true; // False when the directory could not be read or brought within limits.
};

// Remove the oldest entries beyond the limits and temporary files left by a crash.
inline Trimmed trim(const std::filesystem::path& directory, const Digest& keep, const Limits& limits = {}) {
    namespace fs = std::filesystem;
    Trimmed result;
    std::optional<fs::file_time_type> now;
    const auto cleanTemporary = [&](const fs::directory_entry& entry) {
        std::error_code gone;
        const auto time = entry.last_write_time(gone);
        if (gone)
            return;
        if (!now)
            now = fs::file_time_type::clock::now();
        if (*now - time > std::chrono::hours(1))
            fs::remove(entry.path(), gone);
    };

    // Fast path: check counts, byte budget and abandoned temporary files using
    // cached directory_entry metadata without collecting paths, querying entry
    // ages or sorting unless eviction is actually required.
    std::size_t count = 0;
    std::uint64_t total = 0;
    bool overBudget = false;
    {
        std::error_code error;
        fs::directory_iterator it(directory, error);
        for (const fs::directory_iterator end; !error && it != end; it.increment(error)) {
            const auto& entry = *it;
            const auto name = detail::entryName(entry.path());
            const bool isEntry =
                name.size() == detail::ENTRY_NAME && detail::ownedName(name, detail::ENTRY_NAME, ".pso");
            if (!isEntry &&
                (name.size() != detail::TEMP_NAME || !detail::ownedName(name, detail::TEMP_NAME, ".tmp")))
                continue;
            // Another process may remove a file during the scan. Skip it.
            std::error_code gone;
            if (!fs::is_regular_file(entry.symlink_status(gone)) || gone)
                continue;
            if (!isEntry) {
                cleanTemporary(entry);
                continue;
            }
            const auto size = entry.file_size(gone);
            if (gone)
                continue;
            ++count;
            total += size;
            if (count > limits.entries || total > limits.totalBytes) {
                overBudget = true;
                break;
            }
        }
        if (error)
            result.complete = false;
    }
    if (!overBudget)
        return result;

    // Over budget: collect evictable entries with timestamps and evict oldest first.
    struct Item {
        fs::path path;
        std::uint64_t size;
        fs::file_time_type time;
    };
    std::vector<Item> items;
    items.reserve(count);
    const fs::path kept(fileName(keep));
    const std::basic_string_view<fs::path::value_type> keptName = kept.native();
    count = 0;
    total = 0;
    {
        std::error_code error;
        fs::directory_iterator it(directory, error);
        for (const fs::directory_iterator end; !error && it != end; it.increment(error)) {
            const auto& entry = *it;
            const auto& path = entry.path();
            const auto name = detail::entryName(path);
            const bool isEntry =
                name.size() == detail::ENTRY_NAME && detail::ownedName(name, detail::ENTRY_NAME, ".pso");
            if (!isEntry &&
                (name.size() != detail::TEMP_NAME || !detail::ownedName(name, detail::TEMP_NAME, ".tmp")))
                continue;
            // Another process may remove a file during the scan. Skip it.
            std::error_code gone;
            if (!fs::is_regular_file(entry.symlink_status(gone)) || gone)
                continue;
            if (!isEntry) {
                cleanTemporary(entry);
                continue;
            }
            const auto size = entry.file_size(gone);
            if (gone)
                continue;
            if (name == keptName) {
                ++count;
                total += size;
                continue;
            }
            const auto time = entry.last_write_time(gone);
            if (gone)
                continue;
            ++count;
            total += size;
            items.push_back({path, size, time});
        }
        if (error)
            result.complete = false;
    }
    if (count > limits.entries || total > limits.totalBytes) {
        std::ranges::sort(items, [](const Item& a, const Item& b) {
            return a.time != b.time ? a.time < b.time : a.path < b.path;
        });
        for (const auto& item : items) {
            if (count <= limits.entries && total <= limits.totalBytes)
                break;
            std::error_code busy;
            const bool removed = fs::remove(item.path, busy);
            if (busy)
                continue;
            --count;
            total -= item.size;
            result.evicted += removed ? 1u : 0u;
        }
    }
    if (count > limits.entries || total > limits.totalBytes)
        result.complete = false;
    return result;
}

enum class Store {
    written,
    shared,  // Another process holds a valid entry for the same key.
    skipped, // Empty or beyond the limits. Nothing was written.
    failed
};
struct Stored {
    Store status = Store::failed;
    Trimmed trimmed;
};

// Readers see the previous state or the whole entry, never a partial write.
inline Stored store(const std::filesystem::path& directory, const Digest& key,
                    std::span<const std::byte> payload, const Limits& limits = {}) {
    namespace fs = std::filesystem;
    if (payload.empty() || payload.size() > limits.entryBytes || !limits.entries ||
        limits.totalBytes <= HEADER || payload.size() > limits.totalBytes - HEADER)
        return {Store::skipped, {}};
    std::error_code error;
    fs::create_directories(directory, error);
    if (error)
        return {Store::failed, {}};
    const auto name = fileName(key);
    const auto path = directory / name;
    const auto header = detail::makeHeader(key, payload);
    std::random_device random;
    Digest unique{};
    for (std::size_t i = 0; i < 8; ++i)
        unique[i] = static_cast<std::byte>(random() & 0xffu);
    const auto suffix = fileName(unique);
    const auto temporary = directory / (name.substr(0, 64) + "." + suffix.substr(0, 16) + ".tmp");
    {
        std::ofstream file(temporary, std::ios::binary | std::ios::trunc);
        if (file) {
            file.write(reinterpret_cast<const char*>(header.data()), static_cast<std::streamsize>(header.size()));
            file.write(reinterpret_cast<const char*>(payload.data()), static_cast<std::streamsize>(payload.size()));
        }
        file.close();
        if (!file) {
            std::error_code ignored;
            fs::remove(temporary, ignored);
            return {Store::failed, {}};
        }
    }
    fs::rename(temporary, path, error);
    if (error) {
        std::error_code ignored;
        fs::remove(temporary, ignored);
        // Replacement fails on Windows while another process reads the same entry.
        return {load(directory, key, limits).status == Load::hit ? Store::shared : Store::failed, {}};
    }
    return {Store::written, trim(directory, key, limits)};
}

} // namespace raysynapse::gpu::pipeline_storage
