// CPU contract for the pipeline cache files. Needs no GPU or Windows headers.
#include "cache.hpp"
#include <cstdio>
#include <stdexcept>

using namespace raysynapse::gpu::d3d12;
namespace fs = std::filesystem;

namespace {
int failures = 0;
void expect(bool ok, const char* what) {
    if (!ok) {
        std::fprintf(stderr, "pipeline-cache: FAILED %s\n", what);
        ++failures;
    }
}

std::span<const std::byte> bytes(std::string_view text) {
    return std::as_bytes(std::span(text.data(), text.size()));
}
cache::Digest key(int value) {
    return cache::Hasher{}.add(value).finish();
}
std::string hex(const cache::Digest& value) {
    return cache::fileName(value).substr(0, 64);
}

struct Directory {
    fs::path path;
    Directory() {
        std::random_device random;
        path = fs::temp_directory_path() /
               ("raysynapse-cache-" + std::to_string(random()) + "-" + std::to_string(random()));
        if (!fs::create_directory(path))
            throw std::runtime_error("The test directory already exists");
    }
    ~Directory() {
        std::error_code ignored;
        fs::remove_all(path, ignored);
    }
    Directory(const Directory&) = delete;
    Directory& operator=(const Directory&) = delete;
};

void write(const fs::path& path, std::span<const std::byte> data) {
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    file.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
}

void hashing() {
    expect(hex(cache::digest({})) == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855",
           "SHA-256 of nothing");
    expect(hex(cache::digest(bytes("abc"))) ==
               "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad",
           "SHA-256 of one block");
    expect(hex(cache::digest(bytes("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq"))) ==
               "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1",
           "SHA-256 across a block boundary");
    const auto join = [](std::string_view a, std::string_view b) {
        return cache::Hasher{}.text(a).text(b).finish();
    };
    expect(join("ab", "c") != join("a", "bc"), "field boundaries change the key");
    expect(cache::Hasher{}.add(0.f).finish() != cache::Hasher{}.add(-0.f).finish(),
           "floats are keyed by their bits");
    expect(cache::Hasher{}.add(-1).finish() != cache::Hasher{}.add(1).finish(), "signs change the key");
}

void roundTrip() {
    const Directory root;
    const auto nested = root.path / "new" / "cache";
    expect(cache::load(nested, key(1)).status == cache::Load::missing, "an absent directory is a miss");
    expect(cache::store(nested, key(1), bytes("first")).status == cache::Store::written, "first write");
    const auto loaded = cache::load(nested, key(1));
    expect(loaded.status == cache::Load::hit && std::ranges::equal(loaded.blob, bytes("first")),
           "the payload survives");
    expect(cache::load(nested, key(2)).status == cache::Load::missing, "another key misses");
    expect(cache::store(nested, key(1), bytes("second")).status == cache::Store::written, "replacement");
    expect(std::ranges::equal(cache::load(nested, key(1)).blob, bytes("second")), "the new payload wins");
    std::size_t files = 0;
    for (const auto& entry : fs::directory_iterator(nested)) {
        expect(entry.path().extension() == ".pso", "no temporary file remains");
        ++files;
    }
    expect(files == 1, "one file per key");
    expect(cache::discard(nested, key(1)) && cache::discard(nested, key(1)), "discard is repeatable");
    expect(cache::load(nested, key(1)).status == cache::Load::missing, "a discarded entry misses");
}

void corruption() {
    const Directory root;
    const auto path = root.path / cache::fileName(key(1));
    const auto good = cache::encode(key(1), bytes("payload"));
    const auto corrupt = [&](std::span<const std::byte> data) {
        write(path, data);
        return cache::load(root.path, key(1)).status == cache::Load::corrupt;
    };
    bool every = true;
    for (std::size_t i = 0; i < good.size(); ++i) {
        auto bad = good;
        bad[i] ^= std::byte{1};
        every = corrupt(bad) && every;
    }
    expect(every, "every flipped byte is detected");
    for (std::size_t size = 0; size < good.size(); ++size)
        every = corrupt(std::span(good).first(size)) && every;
    expect(every, "every truncation is detected");
    auto longer = good;
    longer.push_back(std::byte{0});
    expect(corrupt(longer), "trailing data is detected");
    expect(corrupt(cache::encode(key(2), bytes("payload"))), "a renamed entry is detected");
    expect(cache::store(root.path, key(1), bytes("payload")).status == cache::Store::written &&
               cache::load(root.path, key(1)).status == cache::Load::hit,
           "a corrupt entry can be replaced");
    cache::Limits limits;
    limits.entryBytes = 6;
    expect(cache::load(root.path, key(1), limits).status == cache::Load::corrupt,
           "an oversized file is refused before reading");
}

void bounds() {
    const Directory root;
    cache::Limits limits{.entryBytes = 8, .totalBytes = 3 * (cache::HEADER + 8), .entries = 2};
    expect(cache::store(root.path, key(0), {}, limits).status == cache::Store::skipped, "empty payload");
    expect(cache::store(root.path, key(0), bytes("123456789"), limits).status == cache::Store::skipped,
           "oversized payload");
    expect(fs::is_empty(root.path), "a skipped payload writes nothing");

    const auto now = fs::file_time_type::clock::now();
    const auto age = [&](const fs::path& path, int hours) {
        fs::last_write_time(path, now - std::chrono::hours(hours));
    };
    write(root.path / "notes.pso", bytes("host file"));
    const auto abandoned = root.path / (hex(key(8)) + ".0123456789abcdef.tmp");
    const auto active = root.path / (hex(key(9)) + ".0123456789abcdef.tmp");
    const auto unrelated = root.path / (hex(key(8)) + ".0123456789abcdeg.tmp");
    const auto joined = root.path / (hex(key(8)) + "-0123456789abcdef.tmp");
    write(unrelated, bytes("host file"));
    write(joined, bytes("host file"));
    age(unrelated, 2);
    age(joined, 2);
    write(abandoned, bytes("crash"));
    write(active, bytes("other process"));
    age(root.path / "notes.pso", 100);
    age(abandoned, 2);

    (void)cache::store(root.path, key(1), bytes("12345678"), limits);
    age(root.path / cache::fileName(key(1)), 1);
    (void)cache::store(root.path, key(2), bytes("12345678"), limits);
    age(root.path / cache::fileName(key(2)), 3);
    const auto third = cache::store(root.path, key(3), bytes("12345678"), limits);
    expect(third.trimmed.evicted == 1 && third.trimmed.complete, "the entry limit evicts one");
    expect(cache::load(root.path, key(2)).status == cache::Load::missing, "the oldest entry goes first");
    expect(cache::load(root.path, key(1)).status == cache::Load::hit &&
               cache::load(root.path, key(3)).status == cache::Load::hit,
           "newer entries stay");
    expect(fs::exists(root.path / "notes.pso"), "unrelated files are kept");
    expect(fs::exists(unrelated) && fs::exists(joined), "only exact temporary names belong to the cache");
    expect(!fs::exists(abandoned) && fs::exists(active), "only abandoned temporary files are removed");

    limits.entries = 10;
    limits.totalBytes = cache::HEADER + 8;
    // Even a wrong clock cannot evict the entry that was just written.
    age(root.path / cache::fileName(key(3)), 50);
    const auto trimmed = cache::trim(root.path, key(3), limits);
    expect(trimmed.evicted == 1 && trimmed.complete &&
               cache::load(root.path, key(3)).status == cache::Load::hit,
           "the byte limit keeps the current entry");
}

void errors() {
    const Directory root;
    const auto file = root.path / "file";
    write(file, bytes("not a directory"));
    expect(cache::store(file, key(1), bytes("x")).status == cache::Store::failed,
           "a file in place of the directory is reported");
    fs::create_directory(root.path / cache::fileName(key(1)));
    expect(cache::load(root.path, key(1)).status == cache::Load::failed,
           "a directory in place of an entry is reported");
    expect(!cache::trim(root.path / "absent", key(1)).complete, "an unreadable directory is reported");
}

void payloadLengths() {
    const Directory root;

    // Exact payloads: 1-byte minimum, exact entryBytes limit, and multi-block crossing stream buffers.
    expect(cache::store(root.path, key(10), bytes("x")).status == cache::Store::written, "1-byte write");
    const auto one = cache::load(root.path, key(10));
    expect(one.status == cache::Load::hit && std::ranges::equal(one.blob, bytes("x")),
           "1-byte exact payload hits");
    const auto oneDecoded = cache::decode(key(10), cache::encode(key(10), bytes("x")));
    expect(oneDecoded && std::ranges::equal(*oneDecoded, bytes("x")), "1-byte encode/decode matches");

    cache::Limits tight{.entryBytes = 16, .totalBytes = cache::HEADER + 16, .entries = 1};
    const auto exact16 = bytes("0123456789abcdef");
    expect(cache::store(root.path, key(11), exact16, tight).status == cache::Store::written,
           "exact limit write");
    const auto hit16 = cache::load(root.path, key(11), tight);
    expect(hit16.status == cache::Load::hit && std::ranges::equal(hit16.blob, exact16),
           "exact limit payload hits");
    tight.entryBytes = 15;
    const auto over15 = cache::load(root.path, key(11), tight);
    expect(over15.status == cache::Load::corrupt && over15.blob.empty(),
           "payload one byte over limit is corrupt");

    std::vector<std::byte> medium(8229);
    for (std::size_t i = 0; i < medium.size(); ++i)
        medium[i] = static_cast<std::byte>((i * 131u + 17u) & 0xffu);
    expect(cache::store(root.path, key(12), medium).status == cache::Store::written, "multi-block write");
    const auto hitMedium = cache::load(root.path, key(12));
    expect(hitMedium.status == cache::Load::hit && std::ranges::equal(hitMedium.blob, medium),
           "multi-block exact payload survives");
    const auto decodedMedium = cache::decode(key(12), cache::encode(key(12), medium));
    expect(decodedMedium && std::ranges::equal(*decodedMedium, medium),
           "multi-block encode/decode matches");

    // Truncated payloads at header boundary, mid-payload, and one byte short.
    const auto payload32 = bytes("0123456789abcdef0123456789abcdef");
    const auto good = cache::encode(key(13), payload32);
    const auto path = root.path / cache::fileName(key(13));
    for (const std::size_t truncatedSize : {cache::HEADER, cache::HEADER + 1, cache::HEADER + 16, good.size() - 1}) {
        const auto slice = std::span(good).first(truncatedSize);
        expect(!cache::decode(key(13), slice).has_value(), "truncated payload rejected by decode");
        write(path, slice);
        const auto loaded = cache::load(root.path, key(13));
        expect(loaded.status == cache::Load::corrupt && loaded.blob.empty(),
               "truncated payload rejected by load");
    }

    // Malformed header lengths (zero, mismatched, over limit, signed overflow, UINT64_MAX) and bad version.
    const cache::Limits capped{.entryBytes = 64, .totalBytes = 1024, .entries = 4};
    const auto setLength = [](std::vector<std::byte>& entry, std::uint64_t length) {
        for (std::size_t i = 0; i < 8; ++i)
            entry[8 + i] = static_cast<std::byte>((length >> (8 * i)) & 0xffu);
    };
    const std::array<std::uint64_t, 6> badLengths{
        0ull,
        payload32.size() - 1,
        payload32.size() + 1,
        capped.entryBytes + 1,
        1ull << 63,
        ~std::uint64_t{0},
    };
    for (const auto badLength : badLengths) {
        auto malformed = good;
        setLength(malformed, badLength);
        expect(!cache::decode(key(13), malformed).has_value(), "malformed length rejected by decode");
        write(path, malformed);
        const auto loaded = cache::load(root.path, key(13), capped);
        expect(loaded.status == cache::Load::corrupt && loaded.blob.empty(),
               "malformed length rejected by load");
    }

    auto badVersion = good;
    badVersion[7] = static_cast<std::byte>('2');
    expect(!cache::decode(key(13), badVersion).has_value(), "bad version rejected by decode");
    write(path, badVersion);
    const auto loadedVersion = cache::load(root.path, key(13), capped);
    expect(loadedVersion.status == cache::Load::corrupt && loadedVersion.blob.empty(),
           "bad version rejected by load");
}

void trimContracts() {
    const Directory root;
    const auto now = fs::file_time_type::clock::now();
    const auto age = [&](const fs::path& path, int hours) {
        fs::last_write_time(path, now - std::chrono::hours(hours));
    };

    // Under-budget fast path still cleans abandoned temporary files and ignores non-regular entries.
    const auto k1 = key(101);
    const auto k2 = key(102);
    const auto k3 = key(103);
    const auto k4 = key(104);
    write(root.path / cache::fileName(k1), cache::encode(k1, bytes("12345678")));
    write(root.path / cache::fileName(k2), cache::encode(k2, bytes("12345678")));
    const auto abandoned = root.path / (hex(key(105)) + ".0123456789abcdef.tmp");
    const auto active = root.path / (hex(key(106)) + ".0123456789abcdef.tmp");
    const auto fakeEntryDir = root.path / cache::fileName(key(107));
    const auto fakeTempDir = root.path / (hex(key(108)) + ".0123456789abcdef.tmp");
    write(abandoned, bytes("crash"));
    write(active, bytes("live"));
    age(abandoned, 2);
    fs::create_directory(fakeEntryDir);
    fs::create_directory(fakeTempDir);
    age(fakeTempDir, 2);

    const auto symlinkTarget = root.path / "target.bin";
    write(symlinkTarget, bytes("external target payload"));
    age(symlinkTarget, 2);
    std::error_code linkError;
    const auto entryLink = root.path / cache::fileName(key(109));
    const auto tempLink = root.path / (hex(key(110)) + ".0123456789abcdef.tmp");
    fs::create_symlink(symlinkTarget, entryLink, linkError);
    const bool hasSymlinks = !linkError;
    if (hasSymlinks)
        fs::create_symlink(symlinkTarget, tempLink, linkError);

    cache::Limits under{.entryBytes = 64, .totalBytes = 1024, .entries = 2};
    const auto underTrim = cache::trim(root.path, k2, under);
    expect(underTrim.evicted == 0 && underTrim.complete,
           "under-budget trim ignores non-regular entries and evicts nothing");
    expect(!fs::exists(abandoned) && fs::exists(active),
           "under-budget trim cleans only abandoned regular temporary files");
    expect(fs::is_directory(fakeEntryDir) && fs::is_directory(fakeTempDir),
           "owned-name directories are never counted or removed");
    if (hasSymlinks && !linkError) {
        expect(fs::is_symlink(fs::symlink_status(entryLink)) && fs::is_symlink(fs::symlink_status(tempLink)) &&
                   fs::exists(symlinkTarget),
               "owned-name symlinks and their targets are never counted or removed");
    }

    // Equal-timestamp tie-breaking stays deterministic by ascending path order.
    write(root.path / cache::fileName(k3), cache::encode(k3, bytes("12345678")));
    std::array<cache::Digest, 3> tied{k1, k2, k3};
    std::ranges::sort(tied, [](const cache::Digest& a, const cache::Digest& b) {
        return cache::fileName(a) < cache::fileName(b);
    });
    const auto sharedTime = now - std::chrono::minutes(10);
    for (const auto& id : tied)
        fs::last_write_time(root.path / cache::fileName(id), sharedTime);
    const auto tieTrim = cache::trim(root.path, tied[2], under);
    expect(tieTrim.evicted == 1 && tieTrim.complete, "equal-timestamp trim evicts one");
    expect(cache::load(root.path, tied[0]).status == cache::Load::missing &&
               cache::load(root.path, tied[1]).status == cache::Load::hit &&
               cache::load(root.path, tied[2]).status == cache::Load::hit,
           "equal timestamps evict lexicographically smallest path first");

    // Over-budget byte cap with unbounded entry cap cleans abandoned temps and avoids over-reserving.
    write(root.path / cache::fileName(tied[0]), cache::encode(tied[0], bytes("12345678")));
    write(root.path / cache::fileName(k4), cache::encode(k4, bytes("12345678")));
    const auto abandonedOver = root.path / (hex(key(111)) + ".fedcba9876543210.tmp");
    write(abandonedOver, bytes("crash2"));
    age(abandonedOver, 2);
    age(root.path / cache::fileName(tied[0]), 4);
    age(root.path / cache::fileName(tied[1]), 3);
    age(root.path / cache::fileName(tied[2]), 2);
    age(root.path / cache::fileName(k4), 1);

    const cache::Limits bytesOnly{
        .entryBytes = 64,
        .totalBytes = 2 * (cache::HEADER + 8),
        .entries = std::numeric_limits<std::size_t>::max(),
    };
    const auto byteTrim = cache::trim(root.path, k4, bytesOnly);
    expect(byteTrim.evicted == 2 && byteTrim.complete, "byte-only cap evicts two oldest entries");
    expect(!fs::exists(abandonedOver), "over-budget trim still removes abandoned temporary files");
    expect(cache::load(root.path, tied[0]).status == cache::Load::missing &&
               cache::load(root.path, tied[1]).status == cache::Load::missing &&
               cache::load(root.path, tied[2]).status == cache::Load::hit &&
               cache::load(root.path, k4).status == cache::Load::hit,
           "byte-only cap keeps the two newest entries");

    // Impossible cap still evicts all non-kept entries, preserves keep, and reports incomplete.
    const cache::Limits impossible{.entryBytes = 64, .totalBytes = cache::HEADER + 4, .entries = 1};
    const auto incompleteTrim = cache::trim(root.path, k4, impossible);
    expect(incompleteTrim.evicted == 1 && !incompleteTrim.complete &&
               cache::load(root.path, k4).status == cache::Load::hit,
           "impossible cap preserves keep and reports incomplete");
}
} // namespace

int main() {
    try {
        hashing();
        roundTrip();
        corruption();
        bounds();
        errors();
        payloadLengths();
        trimContracts();
    } catch (const std::exception& e) {
        std::fprintf(stderr, "pipeline-cache: %s\n", e.what());
        return 1;
    }
    if (failures)
        return 1;
    std::puts("pipeline-cache: all checks passed");
    return 0;
}
