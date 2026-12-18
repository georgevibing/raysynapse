// CPU contract for the pipeline cache files. Needs no GPU or Windows headers.
#include "cache.hpp"
#include <cstdio>
#include <stdexcept>

using namespace engine::gpu::d3d12;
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
} // namespace

int main() {
    try {
        hashing();
        roundTrip();
        corruption();
        bounds();
        errors();
    } catch (const std::exception& e) {
        std::fprintf(stderr, "pipeline-cache: %s\n", e.what());
        return 1;
    }
    if (failures)
        return 1;
    std::puts("pipeline-cache: all checks passed");
    return 0;
}
