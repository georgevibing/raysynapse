#pragma once
// Inside the library: a save as one file, and who keeps it. files.cpp has disks and web.cpp has browsers.
//
// A file is "RSSAVE1\n", the length of its head (4 bytes), the fingerprint of the head (8 bytes), the head as a
// pack of fields.hpp, and then the blocks of all parts. Every block has its own fingerprint in the head.

#include "store.hpp"

#include <array>
#include <mutex>

namespace engine::save::detail {
constexpr std::size_t blockSize = 256 * 1024, headStart = 20;
constexpr std::size_t largestHead = 64 << 20;
constexpr std::uint64_t largestLate = 32 << 20; // Before compression. A page that goes away has no time for more.

struct Block {
    Bytes bytes;          // As they are stored.
    bool pressed = false; // In the LZ4 format, or as they are.
};
// One part of a save. It arrives as bytes and becomes blocks, one after the other.
struct Part {
    std::string name;
    std::uint64_t size = 0;
    std::uint64_t sum = 0; // Of the bytes as they came. 0 for one that was loaded.

    bool press();                                // The next block. True when all are done.
    [[nodiscard]] std::optional<Bytes> bytes() const;
    [[nodiscard]] static std::size_t count(std::uint64_t size) { return std::size_t((size + blockSize - 1) / blockSize); }

    mutable std::mutex lock;
    Bytes raw; // Until all of it is in blocks.
    bool done = false;
    std::vector<Block> blocks;
};

struct Head {
    struct Stored {
        std::string name;
        std::uint64_t size = 0;
        std::vector<std::uint32_t> bytes; // Of each block.
        std::vector<std::uint64_t> sums;
        std::vector<std::uint8_t> pressed;
    };
    Entry entry;
    std::uint64_t turn = 0; // Grows with every save in a slot. The time in milliseconds, or one more than before.
    std::vector<Stored> parts;
    std::size_t end = 0; // Where the blocks begin. Not stored.
};
[[nodiscard]] Bytes writeHead(const Head& head);
// Nothing when it is damaged or when the file does not have the length that the head tells.
[[nodiscard]] std::optional<Head> readHead(std::span<const std::byte> bytes, std::uint64_t fileSize);
[[nodiscard]] std::uint32_t headLength(std::span<const std::byte> start); // From the first bytes. 0 for something else.

// One of the copies of a save: the current one, the one before, or on a disk one that was not put in place yet.
enum class Copy : std::uint8_t { current, before, fresh };
struct Found {
    std::string slot;
    Copy copy = Copy::current;
    std::uint64_t turn = 0; // 0 when only the head knows.
    std::uint64_t size = 0; // Of the whole file.
    Bytes head;             // The file up to the first block.
};
struct Ask {
    enum class What : std::uint8_t { scan, read, write, remove, restore, removeAll } what = What::scan;
    std::string slot = {};                  // Empty for a scan of all.
    Copy copy = Copy::current;              // To read.
    std::uint64_t turn = 0;                 // To write.
    std::optional<std::uint64_t> seen = {}; // Write only over this turn.
    unsigned version = 0;                   // Write only over saves up to this version.
    bool force = false, backup = true;
    bool damaged = false; // The current copy is of no use, so do not keep it in place of the one before.
    bool now = false;     // The page may be gone in a moment.
    std::vector<std::span<const std::byte>> pieces = {}; // The head first. They stay until the answer is there.
};
struct Answer {
    Status status = Status::good;
    std::string message;
    std::uint64_t turn = 0; // Of what was written, or of what is in the way.
    std::vector<Found> found;
    Bytes bytes;
};
// Takes one question at a time. A disk answers at once, a browser later.
struct Storage {
    virtual ~Storage() = default;
    virtual void ask(const Ask& ask) = 0;
    virtual bool answered(Answer& answer) = 0;
    // The page goes away, and this write may never get its turn. Keep a small one where that needs no answer. The next
    // start puts it in place if the slot is still as it is now, or as the write of turn `other` before it leaves it.
    virtual void late(const Ask& write, std::uint64_t other) { (void)write, (void)other; }
    virtual void persist() {}
    [[nodiscard]] virtual bool persistent() const { return true; }
    [[nodiscard]] virtual std::filesystem::path folder() const { return {}; }
};
// `wake` is called when an answer came while the page is hidden, `leave` when it gets hidden.
[[nodiscard]] std::unique_ptr<Storage> openStorage(const Store::Options& options, std::function<void()> wake, std::function<void()> leave);

[[nodiscard]] std::unique_ptr<Storage> openMemory();

// ---- The small text of the settings ----
struct Place {
    std::string game, studio, name;
    std::filesystem::path folder;
    bool device = false, memory = false;
};
[[nodiscard]] std::string readText(const Place& place, bool before); // Empty when there is none. `before` is the last one.
bool writeText(const Place& place, const std::string& text);

[[nodiscard]] bool goodName(std::string_view name); // 1 to 64 small letters, digits, - and _.
#ifndef __EMSCRIPTEN__
// For tests: the program ends after so many steps on the disk. Everything after that does nothing.
extern int stepsLeft;
#endif
} // namespace engine::save::detail
