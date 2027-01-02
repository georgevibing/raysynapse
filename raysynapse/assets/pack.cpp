#include "pack.hpp"
#include "pages.hpp"
#include "../render/mips.hpp"
#include "../render/thin.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <map>
#include <optional>
#include <string_view>
#include <system_error>

#if defined(RAYSYNAPSE_ASSETS_THREADS) && RAYSYNAPSE_ASSETS_THREADS && !defined(__EMSCRIPTEN__)
#define RAYSYNAPSE_PACK_WORKER 1
#include <atomic>
#include <condition_variable>
#include <iterator>
#include <list>
#include <mutex>
#include <thread>
#else
#define RAYSYNAPSE_PACK_WORKER 0
#endif
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#elif !defined(__EMSCRIPTEN__)
#include <cerrno>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace raysynapse::assets {
using namespace raysynapse::render;
namespace {
static_assert(std::endian::native == std::endian::little);
static_assert(sizeof(glm::mat4) == 64 && sizeof(glm::vec3) == 12 && sizeof(Draw) == 40);

constexpr std::string_view kRebuildHint =
    "Rebuild from source with: node raysynapse/assets/compile.mjs <source.glb> <out.pack> (or ./dev build --clean)";

std::string hex32(uint32_t value) {
    char buf[16];
    std::snprintf(buf, sizeof(buf), "0x%08x", value);
    return buf;
}

std::string fileLabel(std::string_view sourceName) {
    return sourceName.empty() ? std::string("scene pack") : std::string(sourceName);
}

bool parseSceneMagicVersion(std::string_view magic, uint32_t& outVersion) {
    if (magic.size() != 8 || magic.substr(0, 5) != "SCENE")
        return false;
    uint32_t v = 0;
    for (size_t i = 5; i < 8; ++i) {
        const char c = magic[i];
        if (c < '0' || c > '9')
            return false;
        v = v * 10u + static_cast<uint32_t>(c - '0');
    }
    outVersion = v;
    return true;
}

// The errors of a pack whose images are read later. They name the file and what to do.
std::string changedPack(const std::string& name) {
    return "The scene pack " + name + " was changed, moved or deleted after it was opened. Load the scene again";
}
std::string outsidePack(const std::string& name) {
    return "The scene pack " + name + " places an image outside of the file. Import the model again";
}
std::string damagedPack(const std::string& name) {
    return "The scene pack " + name + " has an image that does not match its checksum. Import the model again";
}

std::string_view rebuildFor(const ReadOptions& options) {
    return options.rebuildHint.empty() ? kRebuildHint : options.rebuildHint;
}

[[noreturn]] void throwVersionMismatch(std::string_view sourceName, uint32_t fileVersion,
                                       std::string_view rebuild = kRebuildHint) {
    const std::string src = fileLabel(sourceName);
    const std::string rel = fileVersion > kMaxSceneVersion ? "is newer than this reader" : "is not supported by this reader";
    throw std::runtime_error(src + ": scene pack format v" + std::to_string(fileVersion) + " " + rel +
                             " (reader supports v" + std::to_string(kMinSceneVersion) + "..v" +
                             std::to_string(kMaxSceneVersion) + "). " + std::string(rebuild));
}

std::string prefixSource(std::string_view sourceName, const char* message) {
    const std::string text(message ? message : "");
    if (sourceName.empty())
        return text;
    const std::string prefix = std::string(sourceName) + ": ";
    if (text.size() >= prefix.size() && text.compare(0, prefix.size(), prefix) == 0)
        return text;
    return prefix + text;
}

bool bounded(glm::vec3 v, float limit) {
    return glm::all(glm::lessThan(glm::abs(v), glm::vec3(limit)));
}

bool affine(const glm::mat4& m, float limit) {
    for (int i = 0; i < 4; ++i)
        if (!bounded(glm::vec3(m[i]), limit) || m[i].w != (i == 3 ? 1.f : 0.f))
            return false;
    const auto determinant = glm::determinant(m);
    return std::isfinite(determinant) && std::abs(determinant) > 1e-12f;
}

bool unitRange(float x) {
    return x >= 0 && x <= 1;
}

void validateSurface(const Scene& scene) {
    for (const auto& v : scene.vertices) {
        require(std::isfinite(v.uv.x) && std::isfinite(v.uv.y), "Invalid surface UV");
        const auto tangent = glm::vec3(v.tangent);
        require(std::abs(glm::dot(v.normal, v.normal) - 1) < .001f &&
                    std::abs(glm::dot(tangent, tangent) - 1) < .001f &&
                    std::abs(glm::dot(v.normal, tangent)) < .001f && std::abs(v.tangent.w) == 1,
                "Invalid tangent frame");
        require(unitRange(v.color.r) && unitRange(v.color.g) && unitRange(v.color.b) && unitRange(v.color.a),
                "Invalid surface vertex colour");
    }
    for (const auto& draw : scene.draws) {
        CancelScope::check(); // Draws that share triangles can have far more indices than the file.
        require(glm::determinant(scene.nodes[draw.node].world) > 0, "Bake mirrored surface transforms");
        for (auto i = draw.firstIndex; i < draw.firstIndex + draw.indexCount; ++i) {
            const auto p = scene.vertices[scene.indices[i]].position;
            require(glm::all(glm::greaterThanEqual(p, draw.minimum)) &&
                        glm::all(glm::lessThanEqual(p, draw.maximum)),
                    "Vertex outside surface bounds");
        }
    }
    for (const auto& m : scene.materials) {
        require(unitRange(m.base.r) && unitRange(m.base.g) && unitRange(m.base.b) && unitRange(m.base.a) &&
                    unitRange(m.roughness) && unitRange(m.metallic) && m.normalScale >= 0 &&
                    m.normalScale <= 8 && m.cutoff >= 0 &&
                    glm::all(glm::greaterThanEqual(m.emissive, glm::vec3(0))) &&
                    glm::all(glm::lessThanEqual(m.emissive, glm::vec3(65504))),
                "Invalid surface factors");
        auto transfer = [&](int slot, bool colour) {
            if (slot < 0)
                return true;
            const auto format = scene.textures[static_cast<size_t>(slot)].format;
            return isSrgbFormat(format) == colour;
        };
        require(transfer(m.albedo, true) && transfer(m.normal, false) && transfer(m.orm, false),
                "Incorrect surface map colour space");
    }
}

// A file that stays open. For a .pages file the open handle stays valid when the path is replaced or deleted. For
// immutable .pack range streaming, unchanged() verifies that the path and the handle still refer to the original
// unmodified file.
#ifdef _WIN32
class Disk {
    HANDLE file = INVALID_HANDLE_VALUE;
    DWORD volumeSerial = 0;
    DWORD indexHigh = 0;
    DWORD indexLow = 0;
    DWORD writeLow = 0;
    DWORD writeHigh = 0;
    bool hasIdentity = false;

  public:
    explicit Disk(const std::filesystem::path& where)
        : file(CreateFileW(where.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, OPEN_EXISTING, FILE_FLAG_RANDOM_ACCESS, nullptr)) {
        if (file != INVALID_HANDLE_VALUE) {
            BY_HANDLE_FILE_INFORMATION info{};
            if (GetFileInformationByHandle(file, &info)) {
                volumeSerial = info.dwVolumeSerialNumber;
                indexHigh = info.nFileIndexHigh;
                indexLow = info.nFileIndexLow;
                writeLow = info.ftLastWriteTime.dwLowDateTime;
                writeHigh = info.ftLastWriteTime.dwHighDateTime;
                hasIdentity = true;
            }
        }
    }
    ~Disk() {
        if (file != INVALID_HANDLE_VALUE)
            CloseHandle(file);
    }
    Disk(const Disk&) = delete;
    Disk& operator=(const Disk&) = delete;
    [[nodiscard]] bool open() const noexcept { return file != INVALID_HANDLE_VALUE; }
    [[nodiscard]] std::uint64_t size() const noexcept {
        LARGE_INTEGER bytes{};
        return file != INVALID_HANDLE_VALUE && GetFileSizeEx(file, &bytes) && bytes.QuadPart >= 0
                   ? static_cast<std::uint64_t>(bytes.QuadPart)
                   : 0;
    }
    [[nodiscard]] bool read(std::uint64_t at, void* to, std::uint32_t bytes) noexcept {
        OVERLAPPED from{};
        from.Offset = static_cast<DWORD>(at);
        from.OffsetHigh = static_cast<DWORD>(at >> 32);
        DWORD got = 0;
        return file != INVALID_HANDLE_VALUE && ReadFile(file, to, bytes, &got, &from) && got == bytes;
    }
    [[nodiscard]] bool unchanged(const std::filesystem::path& where, std::uint64_t expectedSize,
                                 std::filesystem::file_time_type expectedModified) const noexcept {
        if (file == INVALID_HANDLE_VALUE || !hasIdentity)
            return false;
        BY_HANDLE_FILE_INFORMATION info{};
        if (!GetFileInformationByHandle(file, &info) || info.nNumberOfLinks == 0)
            return false;
        const std::uint64_t handleSize =
            (static_cast<std::uint64_t>(info.nFileSizeHigh) << 32) | static_cast<std::uint64_t>(info.nFileSizeLow);
        if (handleSize != expectedSize || info.dwVolumeSerialNumber != volumeSerial ||
            info.nFileIndexHigh != indexHigh || info.nFileIndexLow != indexLow ||
            info.ftLastWriteTime.dwLowDateTime != writeLow || info.ftLastWriteTime.dwHighDateTime != writeHigh)
            return false;
        // Verify the path still resolves to the exact same file identity (catches rename + same-size/mtime swap).
        HANDLE pathHandle =
            CreateFileW(where.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (pathHandle == INVALID_HANDLE_VALUE)
            return false;
        BY_HANDLE_FILE_INFORMATION pathInfo{};
        const bool pathOk = GetFileInformationByHandle(pathHandle, &pathInfo) != 0;
        CloseHandle(pathHandle);
        if (!pathOk)
            return false;
        const std::uint64_t pathSize = (static_cast<std::uint64_t>(pathInfo.nFileSizeHigh) << 32) |
                                       static_cast<std::uint64_t>(pathInfo.nFileSizeLow);
        if (pathSize != expectedSize || pathInfo.dwVolumeSerialNumber != volumeSerial ||
            pathInfo.nFileIndexHigh != indexHigh || pathInfo.nFileIndexLow != indexLow ||
            pathInfo.ftLastWriteTime.dwLowDateTime != writeLow || pathInfo.ftLastWriteTime.dwHighDateTime != writeHigh)
            return false;
        std::error_code ec;
        if (std::filesystem::last_write_time(where, ec) != expectedModified || ec)
            return false;
        return true;
    }
};
#elif defined(__EMSCRIPTEN__)
class Disk {
    std::FILE* file = nullptr;

  public:
    explicit Disk(const std::filesystem::path& where) {
        std::error_code ec;
        if (!std::filesystem::is_directory(where, ec))
            file = std::fopen(where.c_str(), "rb");
    }
    ~Disk() {
        if (file)
            std::fclose(file);
    }
    Disk(const Disk&) = delete;
    Disk& operator=(const Disk&) = delete;
    [[nodiscard]] std::uint64_t size() noexcept {
        if (!file || fseeko(file, 0, SEEK_END) != 0)
            return 0;
        const auto end = ftello(file);
        return end > 0 ? static_cast<std::uint64_t>(end) : 0;
    }
    [[nodiscard]] bool read(std::uint64_t at, void* to, std::uint32_t bytes) noexcept {
        if (!file || at > static_cast<std::uint64_t>(std::numeric_limits<off_t>::max()))
            return false;
        std::clearerr(file);
        return fseeko(file, static_cast<off_t>(at), SEEK_SET) == 0 && std::fread(to, 1, bytes, file) == bytes;
    }
};
#else
class Disk {
    int fd = -1;
    dev_t dev{};
    ino_t ino{};
    bool hasIdentity = false;

  public:
    explicit Disk(const std::filesystem::path& where) {
        std::error_code ec;
        if (std::filesystem::is_directory(where, ec))
            return;
        fd = ::open(where.c_str(), O_RDONLY);
        if (fd >= 0) {
            struct stat st{};
            if (::fstat(fd, &st) == 0 && S_ISREG(st.st_mode)) {
                dev = st.st_dev;
                ino = st.st_ino;
                hasIdentity = true;
            } else {
                ::close(fd);
                fd = -1;
            }
        }
    }
    ~Disk() {
        if (fd >= 0)
            ::close(fd);
    }
    Disk(const Disk&) = delete;
    Disk& operator=(const Disk&) = delete;
    [[nodiscard]] bool open() const noexcept { return fd >= 0; }
    [[nodiscard]] std::uint64_t size() const noexcept {
        struct stat st{};
        return fd >= 0 && ::fstat(fd, &st) == 0 && st.st_size >= 0 ? static_cast<std::uint64_t>(st.st_size) : 0;
    }
    [[nodiscard]] bool read(std::uint64_t at, void* to, std::uint32_t bytes) const noexcept {
        if (fd < 0 || at > static_cast<std::uint64_t>(std::numeric_limits<off_t>::max()))
            return false;
        if (::lseek(fd, static_cast<off_t>(at), SEEK_SET) == static_cast<off_t>(-1))
            return false;
        auto* out = static_cast<char*>(to);
        std::size_t done = 0;
        while (done < bytes) {
            const auto got = ::read(fd, out + done, bytes - done);
            if (got < 0) {
                if (errno == EINTR)
                    continue;
                return false;
            }
            if (got == 0)
                return false;
            done += static_cast<std::size_t>(got);
        }
        return true;
    }
    [[nodiscard]] bool unchanged(const std::filesystem::path& where, std::uint64_t expectedSize,
                                 std::filesystem::file_time_type expectedModified) const noexcept {
        if (fd < 0 || !hasIdentity)
            return false;
        struct stat openSt{};
        struct stat pathSt{};
        if (::fstat(fd, &openSt) != 0 || ::stat(where.c_str(), &pathSt) != 0)
            return false;
        if (openSt.st_nlink == 0 || openSt.st_dev != dev || openSt.st_ino != ino || pathSt.st_dev != dev ||
            pathSt.st_ino != ino || openSt.st_size < 0 || static_cast<std::uint64_t>(openSt.st_size) != expectedSize ||
            pathSt.st_size < 0 || static_cast<std::uint64_t>(pathSt.st_size) != expectedSize)
            return false;
        std::error_code ec;
        if (std::filesystem::last_write_time(where, ec) != expectedModified || ec)
            return false;
        return true;
    }
};
#endif

#ifndef __EMSCRIPTEN__
// FNV-1a word checksum step matching render::clusters::checksum() for bounded-buffer streaming.
constexpr std::uint32_t kChecksumSeed = 2166136261u;
constexpr std::uint32_t kChecksumPrime = 16777619u;

std::uint32_t checksumStep(std::uint32_t sum, std::span<const std::uint32_t> words) noexcept {
    for (const auto w : words)
        sum = (sum ^ w) * kChecksumPrime;
    return sum;
}

// Maps one virtual word key in clusters::Away::at to an arbitrary byte base inside an immutable .pack.
struct PackRange {
    std::uint64_t at = 0;
    std::uint64_t byteOffset = 0;
    std::uint32_t words = 0;
    std::uint32_t sum = 0;
};
#endif

// Shared async file-backed clusters::Source. Serves both word-addressed .pages files and
// arbitrary byte-base ranges from an immutable .pack on one open handle and at most one worker.
// Without a worker thread take() reads synchronously, one range at a time.
class File final : public render::clusters::Source {
    enum class Failure { none, io, changed, corrupt, bounds };
    struct Read {
        std::uint64_t at = 0;
        std::uint32_t words = 0;
        std::uint64_t generation = 0;
        State state = State::reading;
        Failure failure = Failure::none;
        std::vector<std::uint32_t> got;
#if RAYSYNAPSE_PACK_WORKER
        std::list<std::uint64_t>::iterator queuePos{};
        bool queued = false;
#endif
    };
    static constexpr std::uint32_t kFetchChunkWords = 1u << 20; // 4 MiB slices so ~File() stops promptly.
    Disk file;
    std::string name;
    std::uint64_t pagesWords = 0;
#ifndef __EMSCRIPTEN__
    bool immutable = false;
    std::filesystem::path packPath;
    std::uint64_t packSize = 0;
    std::filesystem::file_time_type packModified{};
    std::vector<PackRange> ranges;
#endif
    std::map<std::uint64_t, Read> reads;
    std::uint64_t nextGeneration = 0;
    std::string why;

    void startWorker([[maybe_unused]] bool useWorker) {
#if RAYSYNAPSE_PACK_WORKER
        if (!useWorker)
            return;
        try {
            worker = std::thread([this] { work(); });
            threaded = true;
        } catch (const std::system_error&) { // No thread: take() reads instead.
        }
#endif
    }

    bool readWordsChunked(std::uint64_t byteOffset, std::uint32_t words, std::vector<std::uint32_t>& dst,
                          [[maybe_unused]] std::uint32_t* outSum) {
        dst.resize(words);
#ifndef __EMSCRIPTEN__
        std::uint32_t sum = kChecksumSeed;
#endif
        for (std::uint32_t done = 0; done < words;) {
#if RAYSYNAPSE_PACK_WORKER
            if (stopRequested.load(std::memory_order_acquire))
                return false;
#endif
            const std::uint32_t n = std::min<std::uint32_t>(words - done, kFetchChunkWords);
            if (!file.read(byteOffset + static_cast<std::uint64_t>(done) * 4u, dst.data() + done, n * 4u))
                return false;
#ifndef __EMSCRIPTEN__
            if (outSum)
                sum = checksumStep(sum, std::span<const std::uint32_t>(dst.data() + done, n));
#endif
            done += n;
        }
#ifndef __EMSCRIPTEN__
        if (outSum)
            *outSum = sum;
#endif
        return true;
    }

    void fetch(Read& read) noexcept {
        try {
            if (read.words == 0 || read.words > UINT32_MAX / 4) {
                read.state = State::failed;
#ifndef __EMSCRIPTEN__
                read.failure = immutable ? Failure::bounds : Failure::io;
#else
                read.failure = Failure::io;
#endif
                return;
            }
#ifndef __EMSCRIPTEN__
            if (immutable) {
                const auto it = std::ranges::lower_bound(ranges, read.at, {}, &PackRange::at);
                if (it == ranges.end() || it->at != read.at || it->words != read.words) {
                    read.state = State::failed;
                    read.failure = Failure::bounds;
                    return;
                }
                if (!file.unchanged(packPath, packSize, packModified)) {
                    read.state = State::failed;
                    read.failure = Failure::changed;
                    return;
                }
                std::uint32_t sum = 0;
                if (!readWordsChunked(it->byteOffset, read.words, read.got, &sum)) {
                    read.got.clear();
                    read.state = State::failed;
#if RAYSYNAPSE_PACK_WORKER
                    const bool stopped = stopRequested.load(std::memory_order_acquire);
#else
                    constexpr bool stopped = false;
#endif
                    read.failure =
                        (stopped || file.unchanged(packPath, packSize, packModified)) ? Failure::io : Failure::changed;
                    return;
                }
                if (sum != it->sum) {
                    read.got.clear();
                    read.state = State::failed;
                    read.failure = Failure::corrupt;
                    return;
                }
                if (!file.unchanged(packPath, packSize, packModified)) {
                    read.got.clear();
                    read.state = State::failed;
                    read.failure = Failure::changed;
                    return;
                }
                read.state = State::ready;
                return;
            }
#endif
            if (read.at > pagesWords || read.words > pagesWords - read.at) {
                read.state = State::failed;
                read.failure = Failure::io;
                return;
            }
            if (!readWordsChunked(read.at * 4u, read.words, read.got, nullptr)) {
                read.got.clear();
                read.state = State::failed;
                read.failure = Failure::io;
                return;
            }
            read.state = State::ready;
        } catch (...) {
            read.got.clear();
            read.state = State::failed;
            read.failure = Failure::io;
        }
    }
#if RAYSYNAPSE_PACK_WORKER
    mutable std::mutex mutex;
    std::condition_variable wake;
    std::list<std::uint64_t> queue;
    std::atomic<bool> stopRequested{false};
    bool stopping = false, threaded = false;
    std::thread worker;
    void work() {
        std::unique_lock lock(mutex);
        while (true) {
            wake.wait(lock, [&] { return stopping || !queue.empty(); });
            if (stopping)
                return;
            const auto at = queue.front();
            queue.pop_front();
            const auto found = reads.find(at);
            if (found == reads.end() || found->second.state != State::reading)
                continue;
            found->second.queued = false;
            found->second.queuePos = queue.end();
            Read read;
            read.at = at;
            read.words = found->second.words;
            read.generation = found->second.generation;
            lock.unlock();
            fetch(read);
            lock.lock();
            if (const auto still = reads.find(at);
                still != reads.end() && still->second.generation == read.generation)
                still->second = std::move(read);
        }
    }
    [[nodiscard]] auto guard() const { return std::unique_lock(mutex); }
#else
    static constexpr bool threaded = false;
    [[nodiscard]] static int guard() noexcept { return 0; }
#endif

  public:
    File(const std::filesystem::path& where, bool useWorker) : file(where), name(where.string()) {
        std::array<char, PAGES_HEADER> head{};
        std::uint64_t words = 0;
        if (!file.read(0, head.data(), static_cast<std::uint32_t>(head.size())))
            throw std::runtime_error("Cannot read the pages of a model: " + name);
        std::memcpy(&words, head.data() + 8, 8);
        if (std::string_view(head.data(), 8) != PAGES_MAGIC || words > UINT64_MAX / 4 || file.size() != words * 4u)
            throw std::runtime_error(name + " is not a whole .pages file. Import the model again with --stream");
        pagesWords = words;
        startWorker(useWorker);
    }
#ifndef __EMSCRIPTEN__
    File(const std::filesystem::path& where, std::uint64_t expectedSize,
         std::filesystem::file_time_type expectedModified, std::vector<PackRange> mapped, bool useWorker)
        : file(where), name(where.string()), immutable(true), packPath(where), packSize(expectedSize),
          packModified(expectedModified), ranges(std::move(mapped)) {
        if (!file.open() || !file.unchanged(packPath, packSize, packModified))
            throw std::runtime_error(changedPack(name));
        if (ranges.empty())
            throw std::runtime_error(outsidePack(name));
        for (std::size_t i = 0; i < ranges.size(); ++i) {
            const auto& r = ranges[i];
            const bool ordered = i == 0 || r.at > ranges[i - 1].at;
            const bool sized = r.words > 0 && r.words <= UINT32_MAX / 4;
            const bool inBounds = sized && r.byteOffset <= packSize &&
                                  static_cast<std::uint64_t>(r.words) * 4u <= packSize - r.byteOffset;
            if (!ordered || !inBounds)
                throw std::runtime_error(outsidePack(name));
        }
        startWorker(useWorker);
    }
#endif
    ~File() override {
#if RAYSYNAPSE_PACK_WORKER
        stopRequested.store(true, std::memory_order_release);
        {
            const auto lock = guard();
            stopping = true;
        }
        wake.notify_all();
        if (worker.joinable())
            worker.join();
#endif
    }
    void ask(std::uint64_t at, std::uint32_t words) override {
        [[maybe_unused]] const auto lock = guard();
        Read entry;
        entry.at = at;
        entry.words = words;
        entry.generation = ++nextGeneration;
        const auto placed = reads.try_emplace(at, std::move(entry));
        if (!placed.second)
            return;
#if RAYSYNAPSE_PACK_WORKER
        if (threaded) {
            try {
                queue.push_back(at);
            } catch (...) {
                reads.erase(placed.first);
                throw;
            }
            placed.first->second.queuePos = std::prev(queue.end());
            placed.first->second.queued = true;
            wake.notify_one();
        }
#endif
    }
    State take(std::uint64_t at, std::vector<std::uint32_t>& out) override {
        [[maybe_unused]] const auto lock = guard();
        const auto found = reads.find(at);
        if (found == reads.end())
            return State::none;
        if (!threaded && found->second.state == State::reading)
            fetch(found->second);
        const auto state = found->second.state;
        if (state == State::reading)
            return state;
        if (state == State::ready) {
            out = std::move(found->second.got);
        } else {
            switch (found->second.failure) {
            case Failure::changed:
                why = changedPack(name);
                break;
            case Failure::corrupt:
                why = damagedPack(name);
                break;
            case Failure::bounds:
                why = outsidePack(name);
                break;
            case Failure::none:
            case Failure::io:
                why = "Cannot read " + name;
                break;
            }
        }
        reads.erase(found);
        return state;
    }
    void drop(std::uint64_t at) override {
        [[maybe_unused]] const auto lock = guard();
        const auto found = reads.find(at);
        if (found == reads.end())
            return;
#if RAYSYNAPSE_PACK_WORKER
        if (found->second.queued)
            queue.erase(found->second.queuePos);
#endif
        reads.erase(found);
    }
    std::string error() const override {
        [[maybe_unused]] const auto lock = guard();
        return why;
    }
};

#ifndef __EMSCRIPTEN__
// Per-read handles let multiple workers resolve images from one pack independently.
// The file belongs to the caller. Never keep a borrowed stream, path view or file lock.
class PackImage final : public TextureSource {
    std::filesystem::path path;
    std::filesystem::file_time_type modified;
    std::uint64_t length, offset;
    std::size_t count;

    void check() const {
        std::error_code ec;
        if (std::filesystem::last_write_time(path, ec) != modified || ec)
            throw std::runtime_error(changedPack(path.string()));
    }
  public:
    std::optional<std::array<std::uint8_t, 4>> texel;

    PackImage(const Reader& reader, std::size_t bytes)
        : path(std::filesystem::absolute(reader.path())), modified(std::filesystem::last_write_time(path)),
          length(reader.position() + reader.left()), offset(reader.position()), count(bytes) {}

    std::size_t size() const noexcept override { return count; }
    std::span<const std::uint8_t> lastTexel() const noexcept override {
        if (texel)
            return *texel;
        return {};
    }
    void read(std::span<std::uint8_t> destination) const override {
        check();
        Reader input(path);
        if (input.left() != length)
            throw std::runtime_error(changedPack(path.string()));
        if (destination.size() != count || offset > SIZE_MAX)
            throw std::runtime_error(outsidePack(path.string()));
        input.skip(static_cast<std::size_t>(offset));
        input.read(destination.data(), count);
        check();
    }
};

struct PendingStream {
    std::size_t textureIndex = 0;
    std::uint32_t width = 0, height = 0, levels = 0;
    std::uint64_t byteBase = 0;
    std::vector<std::uint32_t> levelWords;
    std::vector<std::uint32_t> levelSums;
};

struct StreamReadContext {
    std::size_t targetBytes = 0;
    std::vector<bool> eligible;
    std::vector<std::uint32_t> checksumScratch;
    std::vector<PendingStream> pending;
};

// Whole top mip levels to release into FinerLevels so resident bytes fit targetBytes where
// layout and 4x4 block-alignment rules allow. Returns 0 when the image must stay fully resident.
std::uint32_t streamAwayLevels(const Texture& t, std::uint64_t totalBytes, std::size_t targetBytes) noexcept {
    if (targetBytes == 0 || totalBytes <= targetBytes || t.levels < 2)
        return 0;
    const bool block = isBlockFormat(t.format);
    std::uint32_t away = 0;
    std::uint64_t resident = totalBytes;
    while (resident > targetBytes && away + 1 < t.levels) {
        const std::uint32_t next = away + 1;
        const std::uint32_t nw = t.width >> next;
        const std::uint32_t nh = t.height >> next;
        if (nw == 0 || nh == 0)
            break;
        if (block && (nw % 4 != 0 || nh % 4 != 0))
            break;
        const std::uint64_t levelBytes = mipByteSize(t.format, t.width >> away, t.height >> away);
        if (levelBytes == 0 || (levelBytes % 4) != 0 || levelBytes / 4 > UINT32_MAX / 4)
            break;
        resident -= levelBytes;
        away = next;
    }
    return away;
}

// Stream-compute render::clusters::checksum() directly into uint32_t storage without keeping
// the released mip level in memory or reinterpreting byte pointers.
std::uint32_t readChecksum(Reader& file, std::uint32_t words, std::vector<std::uint32_t>& scratch) {
    constexpr std::size_t kChunkWords = 16384; // 64 KiB
    const std::size_t need = std::min<std::size_t>(words, kChunkWords);
    if (scratch.size() < need)
        scratch.resize(need);
    std::uint32_t sum = kChecksumSeed;
    for (std::uint32_t left = words; left > 0;) {
        const std::uint32_t n = std::min<std::uint32_t>(left, static_cast<std::uint32_t>(need));
        file.read(scratch.data(), static_cast<std::size_t>(n) * sizeof(std::uint32_t));
        sum = checksumStep(sum, std::span<const std::uint32_t>(scratch.data(), n));
        left -= n;
    }
    return sum;
}

// Restore a texture whose top levels were released before a later LOBE/COAT chunk referenced it.
// Streams in bounded 64 KiB chunks so peak memory stays near the final texture size.
void restoreStreamedTexture(const std::filesystem::path& packPath, std::uint64_t packLength,
                            std::filesystem::file_time_type packModified, const PendingStream& pending,
                            Texture& tex, std::vector<std::uint32_t>& scratch) {
    const auto checkUnchanged = [&] {
        std::error_code ec;
        if (std::filesystem::last_write_time(packPath, ec) != packModified || ec)
            throw std::runtime_error(changedPack(packPath.string()));
        if (std::filesystem::file_size(packPath, ec) != packLength || ec)
            throw std::runtime_error(changedPack(packPath.string()));
    };
    checkUnchanged();
    Reader input(packPath);
    if (input.left() != packLength)
        throw std::runtime_error(changedPack(packPath.string()));
    for (std::uint64_t left = pending.byteBase; left > 0;) {
        const auto step = static_cast<std::size_t>(std::min<std::uint64_t>(left, SIZE_MAX));
        input.skip(step);
        left -= step;
    }
    std::uint64_t topBytes = 0;
    for (const std::uint32_t words : pending.levelWords)
        topBytes += static_cast<std::uint64_t>(words) * 4u;
    std::vector<std::uint8_t> restored(static_cast<std::size_t>(topBytes) + tex.bytes.size());
    constexpr std::size_t kChunkWords = 16384; // 64 KiB
    std::size_t writePos = 0;
    for (std::size_t k = 0; k < pending.levelWords.size(); ++k) {
        const std::uint32_t words = pending.levelWords[k];
        const std::size_t need = std::min<std::size_t>(words, kChunkWords);
        if (scratch.size() < need)
            scratch.resize(need);
        std::uint32_t sum = kChecksumSeed;
        for (std::uint32_t left = words; left > 0;) {
            const std::uint32_t n = std::min<std::uint32_t>(left, static_cast<std::uint32_t>(need));
            input.read(scratch.data(), static_cast<std::size_t>(n) * sizeof(std::uint32_t));
            sum = checksumStep(sum, std::span<const std::uint32_t>(scratch.data(), n));
            const auto raw = std::as_bytes(std::span<const std::uint32_t>(scratch.data(), n));
            std::memcpy(restored.data() + writePos, raw.data(), raw.size());
            writePos += raw.size();
            left -= n;
        }
        if (sum != pending.levelSums[k])
            throw std::runtime_error(damagedPack(packPath.string()));
    }
    checkUnchanged();
    if (!tex.bytes.empty())
        std::memcpy(restored.data() + writePos, tex.bytes.data(), tex.bytes.size());
    tex.bytes = std::move(restored);
    tex.width = pending.width;
    tex.height = pending.height;
    tex.levels = pending.levels;
}
#else
struct StreamReadContext {};
#endif

Texture readTexture(Reader& file, [[maybe_unused]] std::size_t defer, [[maybe_unused]] bool keepLastTexel,
                    [[maybe_unused]] std::size_t textureIndex, [[maybe_unused]] StreamReadContext* stream) {
    Texture t;
    t.name = file.name();
    // The largest side of a 2D texture in Direct3D 12.
    t.width = file.count(16384);
    t.height = file.count(16384);
    t.format = file.scalar<Format>();
    if (!isKnownFormat(t.format))
        throw std::runtime_error("Unsupported texture format " + formatName(t.format) + " in " + t.name);
    const uint32_t full = std::bit_width(std::max(t.width, t.height));
    t.levels = file.count(full);
    const bool block = isBlockFormat(t.format);
    if (block && (t.width % 4 != 0 || t.height % 4 != 0))
        throw std::runtime_error("Misaligned " + formatName(t.format) + " image: " + t.name);
    const uint64_t bytes = textureByteSize(t.format, t.width, t.height, t.levels);
    file.requireBytes(bytes); // Before any allocation.
#ifndef __EMSCRIPTEN__
    if (defer && bytes >= defer && !file.path().empty()) {
        auto source = std::make_shared<PackImage>(file, static_cast<std::size_t>(bytes));
        if (keepLastTexel && t.levels == full && (t.format == Format::srgb8 || t.format == Format::rgba8)) {
            auto& texel = source->texel.emplace();
            file.skip(source->size() - texel.size());
            file.read(texel.data(), texel.size());
        } else {
            file.skip(source->size());
        }
        t.source = std::move(source);
        return t;
    }
    if (stream && stream->targetBytes && textureIndex < stream->eligible.size() && stream->eligible[textureIndex] &&
        !file.path().empty()) {
        if (const uint32_t away = streamAwayLevels(t, bytes, stream->targetBytes); away > 0) {
            PendingStream pending;
            pending.textureIndex = textureIndex;
            pending.width = t.width;
            pending.height = t.height;
            pending.levels = t.levels;
            pending.byteBase = file.position();
            pending.levelWords.reserve(away);
            pending.levelSums.reserve(away);
            uint64_t releasedBytes = 0;
            for (uint32_t level = 0; level < away; ++level) {
                const uint64_t levelBytes = mipByteSize(t.format, t.width >> level, t.height >> level);
                const uint32_t words = static_cast<uint32_t>(levelBytes / 4u);
                pending.levelWords.push_back(words);
                pending.levelSums.push_back(readChecksum(file, words, stream->checksumScratch));
                releasedBytes += levelBytes;
            }
            const uint64_t tailBytes = bytes - releasedBytes;
            file.array(t.bytes, static_cast<size_t>(tailBytes));
            t.width >>= away;
            t.height >>= away;
            t.levels -= away;
            stream->pending.push_back(std::move(pending));
            return t;
        }
    }
#endif
    file.array(t.bytes, static_cast<size_t>(bytes));
    return t;
}

// The LODS chunk: simpler versions of the draws. raysynapse/assets/levels.mjs writes it.
void readLevels(Reader& file, uint32_t byteLength, render::Scene& scene) {
    static_assert(sizeof(render::DrawLevel) == 16);
    require(byteLength >= 8, "the chunk is shorter than its counts");
    const auto levels = file.scalar<uint32_t>();
    require(levels >= 1 && uint64_t(levels) * 16 <= byteLength - 8, "invalid level count");
    file.array(scene.levels, levels);
    const auto indices = file.scalar<uint32_t>();
    require(uint64_t(byteLength) == 8 + uint64_t(levels) * 16 + uint64_t(indices) * 4,
            "the chunk length does not match its counts");
    file.array(scene.levelIndices, indices);
    render::checkLevels(scene);
}

// The CLUS chunk: clusters of the draws. raysynapse/assets/cluster-pack.mjs writes it and describes the layout. Version 2
// keeps the pages with the AWAY bit in the .pages file. Version 3 is one of the two for skinned meshes.
constexpr uint32_t AWAY = 0x80000000u;
void readClusters(Reader& file, uint32_t byteLength, uint32_t version, const std::shared_ptr<render::clusters::Source>& source,
                  uint32_t body, render::Scene& scene) {
    auto& set = scene.clusters;
    uint64_t left = byteLength;
    const auto count = [&](uint64_t each, const char* what) {
        require(left >= 4, "the chunk is shorter than its counts");
        const auto n = file.scalar<uint32_t>();
        left -= 4;
        require(n >= 1 && uint64_t(n) * each <= left, what);
        left -= uint64_t(n) * each;
        return n;
    };
    const bool skinned = version == 3;
    if (skinned) {
        require(body, "clusters that follow joints in a model without any");
        require(left >= 4, "the chunk is shorter than its counts");
        version = file.scalar<uint32_t>();
        left -= 4;
        require(version == 1 || version == 2, "invalid layout of the clusters");
    }
    const auto draws = count(4, "invalid draw count");
    require(draws == scene.draws.size(), "the draw count does not match the scene");
    file.array(set.draws, draws);
    std::vector<render::clusters::Mesh> heads;
    std::vector<render::clusters::Record> records;
    std::vector<uint32_t> sizes, joints;
    file.array(heads, count(sizeof(render::clusters::Mesh), "invalid mesh count"));
    file.array(records, count(sizeof(render::clusters::Record), "invalid record count"));
    if (skinned)
        file.array(joints, count(4, "invalid joint count"));
    file.array(sizes, count(4, "invalid page count"));
    uint64_t place = 0, link = 0; // Word offset in the .pages file, and index in `above`.
    // For each page: its checksum, the number of pages with its coarser versions, and those pages.
    std::vector<uint32_t> sums, counts, above;
    if (version == 2) {
        if (!source)
            throw std::runtime_error("the detail of this model is in the .pages file beside it. Open that with openPages() and pass it to "
                                     "Stage::load, readLevel or ReadOptions::pages");
        require(left >= 8 + uint64_t(sizes.size()) * 8, "the chunk is shorter than its counts");
        left -= 8 + uint64_t(sizes.size()) * 8;
        place = file.scalar<uint64_t>();
        require(place >= PAGES_HEADER / 4 && place <= UINT64_MAX / 8, "invalid start of the pages");
        file.array(sums, sizes.size());
        file.array(counts, sizes.size());
        uint64_t total = 0;
        for (const auto n : counts)
            total += n;
        require(total * 4 <= left, "invalid coarser pages");
        left -= total * 4;
        file.array(above, size_t(total));
    }
    uint64_t words = 0;
    for (const auto size : sizes)
        words += version == 2 && size & AWAY ? 0 : size;
    require(words * 4 == left, "the chunk length does not match its counts");
    size_t joint = 0; // Start of the joints of the next skinned mesh.
    // The ranges of the meshes are contiguous in every list.
    for (size_t i = 0, record = 0, page = 0; i < heads.size(); ++i) {
        const auto last = i + 1 == heads.size();
        const size_t nextRecord = last ? records.size() : heads[i + 1].record, nextPage = last ? sizes.size() : heads[i + 1].page;
        require(heads[i].record == record && heads[i].page == page && nextRecord > record && nextRecord <= records.size() &&
                    nextPage > page && nextPage <= sizes.size(),
                "a mesh outside the lists");
        auto mesh = std::make_shared<render::clusters::Data>();
        mesh->head = heads[i];
        mesh->head.record = mesh->head.page = mesh->head.joints = 0;
        if (skinned && heads[i].joints != render::clusters::NONE) {
            size_t end = joints.size();
            for (size_t k = i + 1; k < heads.size() && end == joints.size(); ++k)
                if (heads[k].joints != render::clusters::NONE)
                    end = heads[k].joints;
            require(heads[i].joints == joint && end > joint && end <= joints.size(), "the joints of a mesh outside the list");
            mesh->body = body;
            mesh->joints.assign(joints.begin() + std::ptrdiff_t(joint), joints.begin() + std::ptrdiff_t(end));
            joint = end;
        }
        mesh->records.assign(records.begin() + std::ptrdiff_t(record), records.begin() + std::ptrdiff_t(nextRecord));
        uint64_t total = 0;
        for (; page < nextPage; ++page) {
            const bool away = version == 2 && sizes[page] & AWAY;
            const uint32_t size = away ? sizes[page] & ~AWAY : sizes[page];
            require(size >= 1 && size <= render::clusters::PAGE_WORDS, "invalid page size");
            mesh->pages.push_back(uint32_t(total += away ? 0 : size));
            if (version != 2)
                continue;
            mesh->away.push_back({away ? place : 0, size, sums[page], 0});
            place += away ? size : 0;
            mesh->above.pages.insert(mesh->above.pages.end(), above.begin() + std::ptrdiff_t(link), above.begin() + std::ptrdiff_t(link + counts[page]));
            mesh->above.first.push_back(uint32_t(mesh->above.pages.size()));
            link += counts[page];
        }
        if (version == 2) {
            mesh->source = source;
            for (const auto& r : mesh->records)
                if (r.group() && r.to < mesh->away.size())
                    mesh->away[r.to].clusters = std::max(mesh->away[r.to].clusters, uint32_t(std::min<uint64_t>(uint64_t(r.at) + (r.count & ~render::clusters::GROUP), UINT32_MAX)));
        }
        file.array(mesh->words, size_t(total));
        render::clusters::check(*mesh);
        set.meshes.push_back(std::move(mesh));
        record = nextRecord;
    }
    require(joint == joints.size(), "joints without a mesh");
    render::clusters::check(set, scene.draws.size());
}

// The LOBE chunk, version 1 (raysynapse/assets/lobes.mjs lobeSection): a record count, then per material with lobes its
// index, 17 floats (attenuationDistance 0 means infinite) and six int32 texture indices, -1 for none. Reads exactly
// byteLength bytes.
void readLobes(Reader& file, uint32_t byteLength, std::vector<render::Material>& materials, uint32_t textures) {
    constexpr uint32_t record = 4 + 17 * 4 + 6 * 4;
    require(byteLength >= 4, "the chunk is shorter than its record count");
    const auto records = file.scalar<uint32_t>();
    require(records >= 1 && records <= materials.size(), "invalid record count");
    require(uint64_t(byteLength) == 4 + uint64_t(records) * record, "the chunk length does not match its records");
    std::vector<bool> seen(materials.size());
    for (uint32_t r = 0; r < records; ++r) {
        const auto index = file.scalar<uint32_t>();
        require(index < materials.size(), "material index past the material count");
        require(!seen[index], "repeated material");
        seen[index] = true;
        render::MaterialLobes l;
        l.transmission = file.scalar<float>();
        l.ior = file.scalar<float>();
        l.thickness = file.scalar<float>();
        l.attenuationColour = file.scalar<glm::vec3>();
        l.attenuationDistance = file.scalar<float>();
        if (l.attenuationDistance == 0)
            l.attenuationDistance = std::numeric_limits<float>::infinity();
        l.sheenColour = file.scalar<glm::vec3>();
        l.sheenRoughness = file.scalar<float>();
        l.specular = file.scalar<float>();
        l.specularColour = file.scalar<glm::vec3>();
        l.anisotropy = file.scalar<float>();
        l.anisotropyRotation = file.scalar<float>();
        for (int* map : {&l.transmissionMap, &l.sheenColourMap, &l.sheenRoughnessMap, &l.anisotropyMap,
                         &l.specularMap, &l.specularColourMap}) {
            *map = file.scalar<int32_t>();
            require(*map >= -1 && *map < int64_t(textures), "lobe map index past the texture count");
        }
        // The COAT chunk may precede this one.
        const auto& kept = materials[index].lobes;
        l.coatRoughness = kept.coatRoughness;
        l.coatNormalScale = kept.coatNormalScale;
        l.coatMap = kept.coatMap;
        l.coatRoughnessMap = kept.coatRoughnessMap;
        l.coatNormalMap = kept.coatNormalMap;
        try {
            render::lobes::validate(l, materials[index].name);
        } catch (const std::invalid_argument& e) {
            throw std::runtime_error(e.what());
        }
        materials[index].lobes = l;
    }
}

// The COAT chunk, version 1 (raysynapse/assets/lobes.mjs coatSection): a record count, then per
// record the material index, the strength, roughness and normal scale of its clear coat and three
// texture indices.
void readCoats(Reader& file, uint32_t byteLength, std::vector<render::Material>& materials, uint32_t textures) {
    constexpr uint32_t record = 4 + 3 * 4 + 3 * 4;
    require(byteLength >= 4, "the chunk is shorter than its record count");
    const auto records = file.scalar<uint32_t>();
    require(records >= 1 && records <= materials.size(), "invalid record count");
    require(uint64_t(byteLength) == 4 + uint64_t(records) * record, "the chunk length does not match its records");
    std::vector<bool> seen(materials.size());
    for (uint32_t r = 0; r < records; ++r) {
        const auto index = file.scalar<uint32_t>();
        require(index < materials.size(), "material index past the material count");
        require(!seen[index], "repeated material");
        seen[index] = true;
        auto& material = materials[index];
        const auto strength = file.scalar<float>();
        require(strength > 0 && strength <= 1, "invalid Material::coat");
        auto l = material.lobes;
        l.coatRoughness = file.scalar<float>();
        require(l.coatRoughness >= 0, "invalid MaterialLobes::coatRoughness");
        l.coatNormalScale = file.scalar<float>();
        for (int* map : {&l.coatMap, &l.coatRoughnessMap, &l.coatNormalMap}) {
            *map = file.scalar<int32_t>();
            require(*map >= -1 && *map < int64_t(textures), "coat map index past the texture count");
        }
        try {
            render::lobes::validate(l, material.name);
        } catch (const std::invalid_argument& e) {
            throw std::runtime_error(e.what());
        }
        material.coat = strength;
        material.lobes = l;
    }
}

// The WETS chunk, version 1 (raysynapse/assets/lobes.mjs wettingSection): a record count, then per record the material
// index and its render::Wetting. The other materials stay automatic.
void readWettings(Reader& file, uint32_t byteLength, std::vector<render::Material>& materials) {
    require(byteLength >= 4, "the chunk is shorter than its record count");
    const auto records = file.scalar<uint32_t>();
    require(records >= 1 && records <= materials.size(), "invalid record count");
    require(uint64_t(byteLength) == 4 + uint64_t(records) * 8, "the chunk length does not match its records");
    for (uint32_t r = 0; r < records; ++r) {
        const auto index = file.scalar<uint32_t>(), wetting = file.scalar<uint32_t>();
        require(index < materials.size(), "material index past the material count");
        require(materials[index].wetting == render::Wetting::automatic, "repeated material");
        require(wetting >= 1 && wetting <= uint32_t(render::Wetting::foliage), "invalid Material::wetting");
        materials[index].wetting = render::Wetting(wetting);
    }
}

// Reads the chunks it knows (LOBE, COAT, WETS, LODS and MIPS, version 1, and CLUS, version 1 to 3), skips and counts any
// other optional chunk, and refuses a required one by name. A LOBE chunk of another version is optional data this reader
// cannot draw: it is skipped and counted, and the materials keep their base surface.
uint32_t readExtensions(Reader& file, std::string_view sourceName, uint32_t version, std::string_view rebuild,
                        render::Scene& scene, uint32_t textures, const ReadOptions& options) {
    bool lobes = false, coats = false, wettings = false, levels = false, clusters = false, mips = false;
    const uint32_t extCount = file.count(std::numeric_limits<uint32_t>::max(), 0);
    file.requireBytes(static_cast<uint64_t>(extCount) * 16ULL);
    uint32_t skippedOptional = 0;
    for (uint32_t i = 0; i < extCount; ++i) {
        const auto tag = file.scalar<std::array<char, 4>>();
        for (char c : tag)
            require(c >= 0x21 && c <= 0x7e, "Invalid extension tag in scene pack");
        const uint32_t chunkVersion = file.scalar<uint32_t>();
        const uint32_t flags = file.scalar<uint32_t>();
        const uint32_t byteLength = file.scalar<uint32_t>();
        const std::string tagStr(tag.data(), tag.size());
        if (chunkVersion == 0) {
            throw std::runtime_error(fileLabel(sourceName) + ": scene pack v" + std::to_string(version) +
                                     " extension '" + tagStr + "' has invalid chunk version 0. " +
                                     std::string(rebuild));
        }
        const uint32_t unknownFlags = flags & ~ExtensionFlag::knownMask;
        if (unknownFlags != 0) {
            throw std::runtime_error(fileLabel(sourceName) + ": scene pack v" + std::to_string(version) +
                                     " extension '" + tagStr + "' has unsupported extension flags " +
                                     hex32(unknownFlags) + " (reader supports v" +
                                     std::to_string(kMinSceneVersion) + "..v" + std::to_string(kMaxSceneVersion) +
                                     ", flag mask " + hex32(ExtensionFlag::knownMask) + "). " + std::string(rebuild));
        }
        if (byteLength > file.bytesRemaining())
            throw std::runtime_error(fileLabel(sourceName) + ": scene pack v" + std::to_string(version) +
                                     " extension '" + tagStr + "' v" + std::to_string(chunkVersion) +
                                     " is longer than the file (Truncated asset pack). " + std::string(rebuild));
        if ((tagStr == "LOBE" || tagStr == "COAT" || tagStr == "WETS" || tagStr == "LODS" || tagStr == "CLUS" || tagStr == "MIPS") && (chunkVersion == 1 || (chunkVersion <= 3 && tagStr == "CLUS"))) {
            const std::string where = fileLabel(sourceName) + ": scene pack v" + std::to_string(version) +
                                      " extension '" + tagStr + "' v" + std::to_string(chunkVersion) + ": ";
            auto& read = tagStr == "LOBE" ? lobes : tagStr == "COAT" ? coats : tagStr == "WETS" ? wettings : tagStr == "LODS" ? levels : tagStr == "MIPS" ? mips : clusters;
            if (read)
                throw std::runtime_error(where + "repeated chunk. " + std::string(rebuild));
            read = true;
            try {
                if (tagStr == "LOBE")
                    readLobes(file, byteLength, scene.materials, textures);
                else if (tagStr == "COAT")
                    readCoats(file, byteLength, scene.materials, textures);
                else if (tagStr == "WETS")
                    readWettings(file, byteLength, scene.materials);
                else if (tagStr == "LODS")
                    readLevels(file, byteLength, scene);
                else if (tagStr == "MIPS") {
                    std::vector<std::byte> chunk;
                    file.array(chunk, byteLength);
                    render::readMips(chunk, scene.textures, options.pages);
                } else
                    readClusters(file, byteLength, chunkVersion, options.pages, options.joints, scene);
            } catch (const Cancelled&) {
                throw;
            } catch (const std::runtime_error& error) {
                throw std::runtime_error(where + error.what() + ". " + std::string(rebuild));
            }
            continue;
        }
        if ((flags & ExtensionFlag::required) != 0) {
            throw std::runtime_error(fileLabel(sourceName) + ": scene pack v" + std::to_string(version) +
                                     " requires unsupported extension '" + tagStr + "' v" +
                                     std::to_string(chunkVersion) + " (reader supports v" +
                                     std::to_string(kMinSceneVersion) + "..v" + std::to_string(kMaxSceneVersion) +
                                     "). " + std::string(rebuild));
        }
        file.skip(byteLength);
        ++skippedOptional;
    }
    return skippedOptional;
}
} // namespace

Scene loadScene(const std::filesystem::path& path, ReadOptions options) {
    const std::string pathLabel = path.string();
    if (options.sourceName.empty())
        options.sourceName = pathLabel;
    Reader file(path);
    return readScene(file, options);
}

Scene loadScene(std::span<const std::byte> bytes, ReadOptions options) {
    Reader file(bytes);
    return readScene(file, options);
}

static Scene readSceneImpl(Reader& file, ReadOptions options) {
    const std::string_view rebuild = rebuildFor(options);
    const auto header = file.scalar<std::array<char, 8>>();
    const std::string_view magic(header.data(), header.size());
    PackInfo info;
    info.magic.assign(magic);

    uint32_t version = 0;
    if (options.magic.empty()) {
        uint32_t parsed = 0;
        if (!parseSceneMagicVersion(magic, parsed))
            throw std::runtime_error("Unsupported scene pack");
        if (parsed < kMinSceneVersion || parsed > kMaxSceneVersion)
            throwVersionMismatch(options.sourceName, parsed, rebuild);
        version = parsed;
    } else {
        if (magic != options.magic) {
            uint32_t parsed = 0;
            uint32_t wanted = 0;
            if (parseSceneMagicVersion(options.magic, wanted) && parseSceneMagicVersion(magic, parsed) &&
                parsed > kMaxSceneVersion)
                throwVersionMismatch(options.sourceName, parsed, rebuild);
            throw std::runtime_error("Unsupported scene pack");
        }
        if (options.formatVersion != 0) {
            if (options.formatVersion < kMinSceneVersion || options.formatVersion > kMaxSceneVersion)
                throwVersionMismatch(options.sourceName, options.formatVersion, rebuild);
            version = options.formatVersion;
        } else {
            uint32_t parsed = 0;
            if (parseSceneMagicVersion(magic, parsed)) {
                if (parsed < kMinSceneVersion || parsed > kMaxSceneVersion)
                    throwVersionMismatch(options.sourceName, parsed, rebuild);
                version = parsed;
            } else {
                version = kMaxSceneVersion;
            }
        }
    }

    info.version = version;
    if (version >= 2) {
        const uint32_t headerVersion = file.scalar<uint32_t>();
        if (headerVersion != version)
            throwVersionMismatch(options.sourceName, headerVersion, rebuild);
        info.requiredFeatures = file.scalar<uint32_t>();
        const uint32_t unknownFeatures = info.requiredFeatures & ~SceneFeature::knownMask;
        if (unknownFeatures != 0) {
            throw std::runtime_error(fileLabel(options.sourceName) + ": scene pack v" + std::to_string(version) +
                                     " requires unsupported feature bits " + hex32(unknownFeatures) +
                                     " (reader supports v" + std::to_string(kMinSceneVersion) + "..v" +
                                     std::to_string(kMaxSceneVersion) + ", feature mask " +
                                     hex32(SceneFeature::knownMask) + "). " + std::string(rebuild));
        }
        info.headerFlags = file.scalar<uint32_t>();
        if (info.headerFlags != 0) {
            throw std::runtime_error(fileLabel(options.sourceName) + ": scene pack v" + std::to_string(version) +
                                     " has unsupported headerFlags " + hex32(info.headerFlags) +
                                     " (reader supports v" + std::to_string(kMinSceneVersion) + "..v" +
                                     std::to_string(kMaxSceneVersion) + ", headerFlags 0x00000000). " +
                                     std::string(rebuild));
        }
        info.toolRevision = file.string(128, 0);
        require(info.toolRevision.find('\0') == std::string::npos, "Invalid tool revision in scene pack");
    }

    const auto limit = options.coordinateLimit;
    require(std::isfinite(limit) && limit > 0, "Invalid coordinate limit");
    Scene scene;
    // The fields that refer to a record limit its count: node parents and material maps are int32, all others uint32.
    // The length of the file limits them further, below and before any allocation.
    constexpr uint32_t signedIndex = std::numeric_limits<int32_t>::max(), anyIndex = std::numeric_limits<uint32_t>::max();
    const auto nodes = file.count(signedIndex);
    const auto drawCount = file.count(anyIndex);
    const auto materials = file.count(anyIndex);
    const auto textures = file.count(signedIndex, options.minimumTextures);
    const auto vertices = file.count(anyIndex);
    require(options.expectedVertices == 0 || options.expectedVertices == vertices, "Unexpected vertex count");
    const auto indices = file.count(anyIndex);

    // Require space for all fixed fields, one-byte names and at least one
    // RGBA8 texel per image before any count can drive a vector allocation.
    constexpr uint64_t name = 4 + 1;
    file.requireBytes(static_cast<uint64_t>(nodes) * (name + 4 + 64) +
                      static_cast<uint64_t>(drawCount) * 40ULL +
                      static_cast<uint64_t>(materials) * (name + 11 * 4 + 5 * 4) +
                      static_cast<uint64_t>(textures) * (name + 16 + 4) +
                      static_cast<uint64_t>(vertices) * 64ULL + static_cast<uint64_t>(indices) * 4ULL +
                      (version >= 2 ? 4ULL : 0ULL));
    scene.nodes.resize(nodes);
    scene.materials.resize(materials);

    for (size_t i = 0; i < scene.nodes.size(); ++i) {
        auto& node = scene.nodes[i];
        node.name = file.name();
        node.parent = file.scalar<int32_t>();
        require(node.parent >= -1 && node.parent < static_cast<int>(i), "Invalid node hierarchy");
        node.local = file.scalar<glm::mat4>();
        require(affine(node.local, limit), "Invalid local transform");
    }
    scene.updateWorld();
    for (const auto& node : scene.nodes)
        require(affine(node.world, limit), "Invalid world transform");
    uint64_t drawn = 0;
    file.array(scene.draws, drawCount);
    for (const auto& draw : scene.draws) {
        require(draw.node < scene.nodes.size() && draw.material < scene.materials.size(),
                "Invalid draw binding");
        require(draw.indexCount % 3 == 0 && draw.indexCount > 0 && draw.firstIndex < indices &&
                    draw.indexCount <= indices - draw.firstIndex,
                "Invalid triangle range");
        require(bounded(draw.minimum, limit) && bounded(draw.maximum, limit) &&
                    glm::all(glm::lessThanEqual(draw.minimum, draw.maximum)),
                "Invalid mesh bounds");
        // Draws may share triangles. Totals over all draws are counted in 32 bits.
        drawn += draw.indexCount;
        require(drawn <= anyIndex, "The draws of the scene have more than 4294967295 indices together");
    }
    for (auto& m : scene.materials) {
        m.name = file.name();
        m.base = file.scalar<glm::vec4>();
        m.emissive = file.scalar<glm::vec3>();
        m.roughness = file.scalar<float>();
        m.metallic = file.scalar<float>();
        m.normalScale = file.scalar<float>();
        m.cutoff = file.scalar<float>();
        require(std::isfinite(m.base.a) && bounded(glm::vec3(m.base), std::numeric_limits<float>::max()) &&
                    bounded(m.emissive, std::numeric_limits<float>::max()) && std::isfinite(m.roughness) &&
                    std::isfinite(m.metallic) && std::isfinite(m.normalScale) && std::isfinite(m.cutoff),
                "Invalid material factors");
        for (auto* slot : {&m.albedo, &m.normal, &m.orm}) {
            *slot = file.scalar<int32_t>();
            require(*slot >= -1 && *slot < static_cast<int>(textures), "Invalid material map");
        }
        m.blend = file.count(1, 0) != 0;
        m.doubleSided = file.count(1, 0) != 0;
    }

    file.array(scene.vertices, vertices, options.reserve.vertices);
    for (const auto& vertex : scene.vertices)
        require(bounded(vertex.position, limit), "Invalid vertex position");
    file.array(scene.indices, indices, options.reserve.indices);
    for (const auto i : scene.indices)
        require(i < vertices, "Vertex index outside scene mesh");
    const std::size_t deferBytes = options.pages ? 0 : options.deferTextureBytes;
#ifndef __EMSCRIPTEN__
    const bool streamPack =
        options.streamTextureBytes != 0 && deferBytes == 0 && !options.pages && !file.path().empty() && textures > 0;
    std::filesystem::path packPath;
    std::uint64_t packLength = 0;
    std::filesystem::file_time_type packModified{};
    StreamReadContext streamCtx;
    if (streamPack) {
        packPath = std::filesystem::absolute(file.path());
        packLength = file.position() + file.left();
        std::error_code ecTime, ecSize;
        packModified = std::filesystem::last_write_time(packPath, ecTime);
        const auto diskSize = std::filesystem::file_size(packPath, ecSize);
        if (ecTime || ecSize || diskSize != packLength)
            throw std::runtime_error(changedPack(packPath.string()));
        streamCtx.targetBytes = options.streamTextureBytes;
        streamCtx.eligible.assign(textures, false);
        for (const auto& m : scene.materials)
            for (const int slot : {m.albedo, m.normal, m.orm})
                if (slot >= 0)
                    streamCtx.eligible[static_cast<size_t>(slot)] = true;
    }
#endif
    scene.textures.reserve(textures);
    for (uint32_t i = 0; i < textures; ++i)
        scene.textures.push_back(readTexture(file, deferBytes, options.keepLastTexel, i,
#ifndef __EMSCRIPTEN__
                                             streamPack ? &streamCtx : nullptr
#else
                                             nullptr
#endif
                                             ));
    if (version >= 2)
        info.skippedOptionalExtensions =
            readExtensions(file, options.sourceName, version, rebuild, scene, textures, options);
    file.finish();
    if (options.validateSurface)
        validateSurface(scene);
#ifdef RAYSYNAPSE_ASSETS_NO_THIN_FEATURES
    require(!options.deriveThinFeatures, "This build cannot derive thin features. Set RAYSYNAPSE_ASSETS_THIN_FEATURES=ON");
#else
    if (options.deriveThinFeatures)
        deriveThinFeatures(scene);
#endif
#ifndef __EMSCRIPTEN__
    if (!streamCtx.pending.empty()) {
        CancelScope::check();
        std::vector<bool> lobeReferenced(textures, false);
        for (const auto& m : scene.materials)
            for (const int slot : m.lobes.maps())
                if (slot >= 0 && static_cast<size_t>(slot) < lobeReferenced.size())
                    lobeReferenced[static_cast<size_t>(slot)] = true;

        std::vector<PendingStream> activeStreams;
        activeStreams.reserve(streamCtx.pending.size());
        for (auto& pending : streamCtx.pending) {
            auto& tex = scene.textures[pending.textureIndex];
            if (tex.finer)
                continue;
            if (lobeReferenced[pending.textureIndex]) {
                restoreStreamedTexture(packPath, packLength, packModified, pending, tex, streamCtx.checksumScratch);
                continue;
            }
            activeStreams.push_back(std::move(pending));
        }

        if (!activeStreams.empty()) {
            std::vector<PackRange> ranges;
            std::vector<FinerLevels> finers;
            finers.reserve(activeStreams.size());
            std::uint64_t nextWord = PAGES_HEADER / 4;
            for (const auto& pending : activeStreams) {
                const auto& tex = scene.textures[pending.textureIndex];
                FinerLevels finer;
                finer.width = pending.width;
                finer.height = pending.height;
                finer.levels = pending.levels;
                finer.format = tex.format;
                finer.away.reserve(pending.levelWords.size());
                std::uint64_t byteOffset = pending.byteBase;
                for (std::size_t k = 0; k < pending.levelWords.size(); ++k) {
                    const std::uint32_t words = pending.levelWords[k];
                    const std::uint32_t sum = pending.levelSums[k];
                    ranges.push_back({nextWord, byteOffset, words, sum});
                    finer.away.push_back({nextWord, words, sum, 0});
                    nextWord += words;
                    byteOffset += static_cast<std::uint64_t>(words) * 4u;
                }
                finers.push_back(std::move(finer));
            }
            auto sharedSource = std::make_shared<File>(packPath, packLength, packModified, std::move(ranges),
                                                       RAYSYNAPSE_PACK_WORKER != 0);
            for (std::size_t i = 0; i < activeStreams.size(); ++i) {
                finers[i].source = sharedSource;
                scene.textures[activeStreams[i].textureIndex].finer =
                    std::make_shared<const FinerLevels>(std::move(finers[i]));
            }
        }
    }
#endif
    if (options.info)
        *options.info = std::move(info);
    return scene;
}

namespace detail {
std::shared_ptr<render::clusters::Source> openPagesFile(const std::filesystem::path& where, bool threaded) {
    return std::make_shared<File>(where, threaded);
}
} // namespace detail

Scene readScene(Reader& file, ReadOptions options) {
    try {
        return readSceneImpl(file, options);
    } catch (const Cancelled&) {
        throw;
    } catch (const std::runtime_error& error) {
        if (options.sourceName.empty())
            throw;
        throw std::runtime_error(prefixSource(options.sourceName, error.what()));
    }
}
} // namespace raysynapse::assets
