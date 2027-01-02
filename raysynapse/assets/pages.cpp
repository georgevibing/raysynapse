#include "pages.hpp"

#include <stdexcept>

#ifdef __EMSCRIPTEN__
#include <cstdlib>
#include <emscripten.h>
#include <map>
#include <string>
#include <system_error>
#include <vector>
#endif

namespace raysynapse::assets {
namespace {
using render::clusters::Source;

#if defined(RAYSYNAPSE_ASSETS_THREADS) && RAYSYNAPSE_ASSETS_THREADS && !defined(__EMSCRIPTEN__)
constexpr bool kPagesThreaded = true;
#else
constexpr bool kPagesThreaded = false;
#endif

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
      // This server ignores ranges. The first response serves every read, so the other requests are aborted.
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
  if (!to && read.bytes) return 2; // Query without a destination.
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
} // namespace

std::shared_ptr<Source> openPages(const std::filesystem::path& where) {
    if (where.empty())
        throw std::invalid_argument("The path of the .pages file is empty");
#ifdef __EMSCRIPTEN__
    // A file in the virtual file system of Emscripten needs no request.
    if (std::error_code none; !std::filesystem::exists(where, none))
        return std::make_shared<Fetched>(where.string());
#endif
    return detail::openPagesFile(where, kPagesThreaded);
}
} // namespace raysynapse::assets
