#pragma once
// Internal: the file format of a save and its storage. files.cpp implements disks, web.cpp browsers.
//
// Layout of a file: "RSSAVE1\n", the length of the header (4 bytes), the hash of the header (8 bytes), the header as a
// pack of fields.hpp, and the blocks of all parts. The header contains a hash of each block.

#include "store.hpp"

#include <array>
#include <mutex>

namespace raysynapse::save::detail {
constexpr std::size_t blockSize = 256 * 1024, headStart = 20;
constexpr std::size_t largestHead = 64 << 20;
constexpr std::uint64_t largestLate = 32 << 20; // Maximum uncompressed size of a save that is written synchronously while a page closes.

struct Block {
    Bytes bytes;          // As stored.
    bool pressed = false; // Compressed with LZ4.
};
// One part of a save. The raw bytes are converted to blocks step by step.
struct Part {
    std::string name;
    std::uint64_t size = 0;
    std::uint64_t sum = 0; // Hash of the raw bytes. 0 for a loaded part.

    bool press();                                // Creates the next block. Returns true when all are done.
    [[nodiscard]] std::optional<Bytes> bytes() const;
    [[nodiscard]] static std::size_t count(std::uint64_t size) { return std::size_t((size + blockSize - 1) / blockSize); }

    mutable std::mutex lock;
    Bytes raw; // Released when all blocks are done.
    bool done = false;
    std::vector<Block> blocks;
};

struct Head {
    struct Stored {
        std::string name;
        std::uint64_t size = 0;
        std::vector<std::uint32_t> bytes; // Size of each block.
        std::vector<std::uint64_t> sums;
        std::vector<std::uint8_t> pressed;
    };
    Entry entry;
    std::uint64_t turn = 0; // Increases with every save in a slot: the time in milliseconds, or the previous value plus 1.
    std::vector<Stored> parts;
    std::size_t end = 0; // Offset of the first block. Not stored.
};
[[nodiscard]] Bytes writeHead(const Head& head);
// Empty when the header is damaged or the size of the file differs from the size in the header.
[[nodiscard]] std::optional<Head> readHead(std::span<const std::byte> bytes, std::uint64_t fileSize);
[[nodiscard]] std::uint32_t headLength(std::span<const std::byte> start); // Length from the first bytes of a file, or 0 for another format.

// The copies of a save: the current one, the previous one, and on a disk a new one that was not renamed yet.
enum class Copy : std::uint8_t { current, before, fresh };
struct Found {
    std::string slot;
    Copy copy = Copy::current;
    std::uint64_t turn = 0; // 0 when it is only known from the header.
    std::uint64_t size = 0; // Size of the whole file.
    Bytes head;             // The file up to the first block.
};
struct Ask {
    enum class What : std::uint8_t { scan, read, write, remove, restore, removeAll } what = What::scan;
    std::string slot = {};                  // Empty to list all slots.
    Copy copy = Copy::current;              // Copy to read.
    std::uint64_t turn = 0;                 // Turn to write.
    std::optional<std::uint64_t> seen = {}; // Write only when the stored turn is this one.
    unsigned version = 0;                   // Write only over saves with at most this version.
    bool force = false, backup = true;
    bool damaged = false; // The current copy is damaged and must not replace the previous one.
    bool now = false;     // The page may be closing.
    std::vector<std::span<const std::byte>> pieces = {}; // The header first. They have to stay valid until the answer.
};
struct Answer {
    Status status = Status::good;
    std::string message;
    std::uint64_t turn = 0; // The turn that was written, or the one that prevented the write.
    std::vector<Found> found;
    Bytes bytes;
};
// Handles one request at a time. Disks answer immediately, browsers later.
struct Storage {
    virtual ~Storage() = default;
    virtual void ask(const Ask& ask) = 0;
    virtual bool answered(Answer& answer) = 0;
    // The page is closing and this write may not complete. Stores a small copy synchronously where possible. The next
    // start applies it when the slot still has its current turn, or the turn `other` of an earlier pending write.
    virtual void late(const Ask& write, std::uint64_t other) { (void)write, (void)other; }
    virtual void persist() {}
    [[nodiscard]] virtual bool persistent() const { return true; }
    [[nodiscard]] virtual std::filesystem::path folder() const { return {}; }
};
// `wake` is called for an answer that arrives while the page is hidden, `leave` when the page is hidden.
[[nodiscard]] std::unique_ptr<Storage> openStorage(const Store::Options& options, std::function<void()> wake, std::function<void()> leave);

[[nodiscard]] std::unique_ptr<Storage> openMemory();

// ---- Settings storage ----
struct Place {
    std::string game, studio, name;
    std::filesystem::path folder;
    bool device = false, memory = false;
};
[[nodiscard]] std::string readText(const Place& place, bool before); // Empty when it does not exist. `before` selects the previous version.
bool writeText(const Place& place, const std::string& text);

[[nodiscard]] bool goodName(std::string_view name); // 1 to 64 lowercase letters, digits, - and _.
#ifndef __EMSCRIPTEN__
// For tests: simulates a crash after this number of disk operations. Later operations have no effect.
extern int stepsLeft;
#endif
} // namespace raysynapse::save::detail
