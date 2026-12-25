#include "pages.hpp"
#include "pack.hpp"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <fstream>
#include <map>
#include <stdexcept>
#include <string>
#include <system_error>
#include <vector>

#if defined(ENGINE_ASSETS_THREADS) && ENGINE_ASSETS_THREADS && !defined(__EMSCRIPTEN__)
#define ENGINE_PAGES_WORKER 1
#include <condition_variable>
#include <mutex>
#include <thread>
#else
#define ENGINE_PAGES_WORKER 0
#endif
#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#endif
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace engine::assets {
namespace {
using render::clusters::Source;

#ifdef __EMSCRIPTEN__
// clang-format off
EM_JS_DEPS(raysynapse_pages, "$UTF8ToString,$stringToNewUTF8");
EM_JS(int, raysynapse_pages_open, (const char* where), {
  if (!Module.raysynapsePages) Module.raysynapsePages = { next: 1, files: new Map() };
  const all = Module.raysynapsePages;
  all.files.set(all.next, { url: UTF8ToString(where), reads: new Map(), whole: null, stop: null, error: "" });
  return all.next++;
});
EM_JS(void, raysynapse_pages_close, (int file), {
  const files = Module.raysynapsePages.files, from = files.get(file);
  for (const read of from.reads.values()) read.stop.abort();
  if (from.stop) from.stop.abort();
  files.delete(file);
});
EM_JS(void, raysynapse_pages_ask, (int file, double at, int words), {
  const from = Module.raysynapsePages.files.get(file);
  if (from.reads.has(at)) return;
  const read = { stop: new AbortController(), bytes: null, failed: false };
  from.reads.set(at, read);
  const load = async () => {
    if (!from.whole) {
      const answer = await fetch(from.url, { headers: { "Range": "bytes=" + 4 * at + "-" + (4 * (at + words) - 1) }, signal: read.stop.signal });
      if (answer.status === 206) return answer.arrayBuffer();
      if (answer.status !== 200) throw Error(from.url + ": HTTP " + answer.status);
      // This server sends whole files only. The first answer serves every read, and the others end here.
      if (from.whole) read.stop.abort();
      else {
        from.stop = read.stop;
        read.stop = new AbortController();
        from.whole = answer.blob();
        from.whole.catch(() => { from.whole = null; });
      }
    }
    return (await from.whole).slice(4 * at, 4 * (at + words)).arrayBuffer();
  };
  load().then((buffer) => {
    if (buffer.byteLength !== 4 * words) throw Error(from.url + ": " + buffer.byteLength + " bytes instead of " + 4 * words);
    read.bytes = new Uint8Array(buffer);
  }).catch((error) => {
    read.failed = true;
    if (from.reads.get(at) === read) from.error = String((error && error.message) || error);
  });
});
// 0 for no read, 1 on its way, 2 when `to` has the words, 3 when it failed.
EM_JS(int, raysynapse_pages_take, (int file, double at, void* to, int words), {
  const reads = Module.raysynapsePages.files.get(file).reads, read = reads.get(at);
  if (!read) return 0;
  if (!read.bytes && !read.failed) return 1;
  if (!to && read.bytes) return 2; // Only a question.
  reads.delete(at);
  if (read.failed) return 3;
  HEAPU8.set(read.bytes, to);
  return 2;
});
EM_JS(void, raysynapse_pages_drop, (int file, double at), {
  const reads = Module.raysynapsePages.files.get(file).reads, read = reads.get(at);
  if (read) read.stop.abort();
  reads.delete(at);
});
EM_JS(char*, raysynapse_pages_error, (int file), {
  return stringToNewUTF8(Module.raysynapsePages.files.get(file).error);
});
// clang-format on

class Fetched final : public Source {
    int file;
    std::map<std::uint64_t, std::uint32_t> asked;

  public:
    explicit Fetched(const std::string& where) : file(raysynapse_pages_open(where.c_str())) {}
    ~Fetched() override { raysynapse_pages_close(file); }
    void ask(std::uint64_t at, std::uint32_t words) override {
        if (asked.try_emplace(at, words).second)
            raysynapse_pages_ask(file, double(at), int(words));
    }
    State take(std::uint64_t at, std::vector<std::uint32_t>& out) override {
        const auto read = asked.find(at);
        if (read == asked.end())
            return State::none;
        auto state = raysynapse_pages_take(file, double(at), nullptr, 0);
        if (state == 1)
            return State::reading;
        std::vector<std::uint32_t> words(state == 2 ? read->second : 0);
        if (state == 2)
            state = raysynapse_pages_take(file, double(at), words.data(), int(words.size()));
        asked.erase(read);
        if (state == 2)
            out = std::move(words);
        return state == 2 ? State::ready : state == 3 ? State::failed : State::none;
    }
    void drop(std::uint64_t at) override {
        if (asked.erase(at))
            raysynapse_pages_drop(file, double(at));
    }
    std::string error() const override {
        char* text = raysynapse_pages_error(file);
        std::string out(text);
        std::free(text);
        return out;
    }
};
#endif

// A file that stays open. Someone can replace or delete it meanwhile, as an editor does with a model that is on
// screen, and what is open stays as it was.
#ifdef _WIN32
class Disk {
    HANDLE file;

  public:
    explicit Disk(const std::filesystem::path& where)
        : file(CreateFileW(where.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_RANDOM_ACCESS, nullptr)) {}
    ~Disk() {
        if (file != INVALID_HANDLE_VALUE)
            CloseHandle(file);
    }
    Disk(const Disk&) = delete;
    Disk& operator=(const Disk&) = delete;
    std::uint64_t size() const {
        LARGE_INTEGER bytes{};
        return file != INVALID_HANDLE_VALUE && GetFileSizeEx(file, &bytes) ? std::uint64_t(bytes.QuadPart) : 0;
    }
    bool read(std::uint64_t at, void* to, std::uint32_t bytes) {
        OVERLAPPED from{};
        from.Offset = DWORD(at), from.OffsetHigh = DWORD(at >> 32);
        DWORD got = 0;
        return file != INVALID_HANDLE_VALUE && ReadFile(file, to, bytes, &got, &from) && got == bytes;
    }
};
#else
class Disk {
    std::ifstream file;

  public:
    explicit Disk(const std::filesystem::path& where) : file(where, std::ios::binary) {}
    std::uint64_t size() {
        file.clear();
        file.seekg(0, std::ios::end);
        const auto end = file.tellg();
        return file && end > 0 ? std::uint64_t(end) : 0;
    }
    bool read(std::uint64_t at, void* to, std::uint32_t bytes) {
        file.clear();
        file.seekg(std::streamoff(at));
        return bool(file.read(static_cast<char*>(to), std::streamsize(bytes)));
    }
};
#endif

// Without threads take() reads, one page at a time.
class File final : public Source {
    struct Read {
        std::uint64_t at = 0;
        std::uint32_t words = 0;
        State state = State::reading;
        std::vector<std::uint32_t> got;
    };
    Disk file;
    std::string name;
    std::map<std::uint64_t, Read> reads;
    std::string why;
    void fetch(Read& read) {
        read.got.resize(read.words);
        read.state = file.read(read.at * 4, read.got.data(), read.words * 4) ? State::ready : State::failed;
    }
#if ENGINE_PAGES_WORKER
    mutable std::mutex mutex;
    std::condition_variable wake;
    std::deque<std::uint64_t> queue;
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
            Read read{at, found->second.words, State::reading, {}};
            lock.unlock();
            fetch(read);
            lock.lock();
            if (const auto still = reads.find(at); still != reads.end())
                still->second = std::move(read);
        }
    }
    [[nodiscard]] auto guard() const { return std::unique_lock(mutex); }
#else
    static constexpr bool threaded = false;
    [[nodiscard]] static int guard() { return 0; }
#endif

  public:
    explicit File(const std::filesystem::path& where) : file(where), name(where.string()) {
        std::array<char, PAGES_HEADER> head{};
        std::uint64_t words = 0;
        if (!file.read(0, head.data(), std::uint32_t(head.size())))
            throw std::runtime_error("Cannot read the pages of a model: " + name);
        std::memcpy(&words, head.data() + 8, 8);
        if (std::string_view(head.data(), 8) != PAGES_MAGIC || file.size() != words * 4)
            throw std::runtime_error(name + " is not a whole .pages file. Import the model again with --stream");
#if ENGINE_PAGES_WORKER
        try {
            worker = std::thread([this] { work(); });
            threaded = true;
        } catch (const std::system_error&) { // Then take() reads.
        }
#endif
    }
    ~File() override {
#if ENGINE_PAGES_WORKER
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
        if (!reads.try_emplace(at, Read{at, words, State::reading, {}}).second)
            return;
#if ENGINE_PAGES_WORKER
        queue.push_back(at);
        wake.notify_one();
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
        if (state == State::ready)
            out = std::move(found->second.got);
        else
            why = "Cannot read " + name;
        reads.erase(found);
        return state;
    }
    void drop(std::uint64_t at) override {
        [[maybe_unused]] const auto lock = guard();
        reads.erase(at);
    }
    std::string error() const override {
        [[maybe_unused]] const auto lock = guard();
        return why;
    }
};
} // namespace

std::shared_ptr<Source> openPages(const std::filesystem::path& where) {
    if (where.empty())
        throw std::invalid_argument("The path of the .pages file is empty");
#ifdef __EMSCRIPTEN__
    // A file that the build put into the player's own file system needs no server.
    if (std::error_code none; !std::filesystem::exists(where, none))
        return std::make_shared<Fetched>(where.string());
#endif
    return std::make_shared<File>(where);
}
} // namespace engine::assets
