// A page that saves and loads, for page.test.mjs. Every answer is a line of JSON.
#include "../save.hpp"

#include <emscripten.h>

#include <chrono>
#include <random>

namespace {
using namespace engine::save;
struct World {
    int day = 0;
    std::vector<std::uint32_t> cells;
};
void fields(Fields& f, World& w) { f("day", w.day), f("cells", w.cells); }
World world(int day, unsigned cells) {
    World out{day, std::vector<std::uint32_t>(cells)};
    std::mt19937 random(unsigned(day) + 1);
    for (unsigned i = 0; i < cells; ++i)
        out.cells[i] = i % 8 ? 7 : random();
    return out;
}
std::unique_ptr<Store> saves;
std::unique_ptr<Settings> settings;
Parts parts;
Bytes file;
Value answers = Value::of(Value::List());
int leaving = 0, today = 0;

void answer(const char* what, const Result& result, Value more = {}) {
    Value out;
    out["what"] = what, out["status"] = name(result.status), out["message"] = result.message;
    if (more)
        out["more"] = std::move(more);
    answers.list().push_back(std::move(out));
}
Value shown(const Entry& entry) {
    Value out;
    out["slot"] = entry.slot, out["title"] = entry.title, out["kind"] = int(entry.kind), out["status"] = name(entry.status);
    out["pixels"] = entry.picture.pixels.size(), out["bytes"] = entry.bytes, out["at"] = entry.at;
    return out;
}
Value contents(const Loaded& loaded) {
    World w;
    Value out = shown(loaded.entry);
    if (loaded.parts.get("world", w)) // -1 when it is not what was saved.
        out["day"] = w.cells == world(w.day, unsigned(w.cells.size())).cells ? w.day : -1;
    return out;
}
Facts facts(const char* title) {
    Facts out;
    out.title = title, out.picture = {.width = 64, .height = 36, .pixels = std::vector<std::uint8_t>(64 * 36 * 4, 128)};
    return out;
}
} // namespace

extern "C" {
EMSCRIPTEN_KEEPALIVE void start(int version) {
    saves.reset();
    Store::Options options;
    options.game = "Test", options.studio = "Pier", options.version = unsigned(version);
    options.leaving = [] {
        ++leaving;
        if (today)
            parts.put("world", world(today, 200000)), saves->autosave(parts, facts("leaving"));
    };
    saves = std::make_unique<Store>(std::move(options));
    settings.reset();
    settings = std::make_unique<Settings>(Settings::Options{.game = "Test", .studio = "Pier"});
}
EMSCRIPTEN_KEEPALIVE void stop() { saves.reset(); }
EMSCRIPTEN_KEEPALIVE double frame() { // Milliseconds.
    const auto begin = std::chrono::steady_clock::now();
    saves->update(), settings->update();
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begin).count();
}
EMSCRIPTEN_KEEPALIVE const char* poll() {
    static std::string text;
    text = json(answers, 0), answers = Value::of(Value::List());
    return text.c_str();
}
EMSCRIPTEN_KEEPALIVE void put(int day, int cells) { parts.put("world", world(day, unsigned(cells))); }
EMSCRIPTEN_KEEPALIVE void save(const char* slot, int force) {
    saves->save(slot, parts, facts("by hand"), [](const Result& r) { answer("save", r); }, force != 0);
}
EMSCRIPTEN_KEEPALIVE void autosave() { saves->autosave(parts, facts("by itself"), [](const Result& r) { answer("autosave", r); }); }
EMSCRIPTEN_KEEPALIVE void load(const char* slot) { saves->load(slot, [](Loaded& loaded) { answer("load", loaded, contents(loaded)); }); }
EMSCRIPTEN_KEEPALIVE void list() {
    saves->list([](const Result& result, std::span<const Entry> all) {
        Value more = Value::of(Value::List());
        for (const auto& entry : all)
            more.list().push_back(shown(entry));
        answer("list", result, std::move(more));
    });
}
EMSCRIPTEN_KEEPALIVE void removeSave(const char* slot) { saves->remove(slot, [](const Result& r) { answer("remove", r); }); }
EMSCRIPTEN_KEEPALIVE void restoreSave(const char* slot) { saves->restore(slot, [](const Result& r) { answer("restore", r); }); }
EMSCRIPTEN_KEEPALIVE void removeAll() { saves->removeAll([](const Result& r) { answer("removeAll", r); }); }
EMSCRIPTEN_KEEPALIVE void offer(const char* slot) {
    saves->take(slot, [](const Result& r, Bytes bytes) { file = std::move(bytes), offerFile("pier.save", file), answer("offer", r); });
}
EMSCRIPTEN_KEEPALIVE void choose(const char* slot) {
    askForFile([to = std::string(slot)](Bytes bytes) { saves->give(to, std::move(bytes), [](const Result& r) { answer("choose", r); }); });
}
EMSCRIPTEN_KEEPALIVE void leaveWith(int day) { today = day; }
EMSCRIPTEN_KEEPALIVE int left() { return leaving; }
EMSCRIPTEN_KEEPALIVE int busy() { return saves->busy(); }
EMSCRIPTEN_KEEPALIVE int persistent() { return saves->persistent(); }
EMSCRIPTEN_KEEPALIVE int setting(const char* key, int value) { // Sets it, or reads it with -1.
    if (value >= 0)
        settings->set(key, value);
    return settings->get(key, -1);
}
}
int main() { start(1); }
