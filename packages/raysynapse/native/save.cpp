// The save module as the npm package calls it. ../src/save.ts owns the public API, and ../src/values.ts turns the
// values of a script into the bytes of raysynapse/save/fields.hpp and back.

#include <raysynapse/save/save.hpp>

#include <emscripten/bind.h>

#include <cstdint>
#include <string>
#include <utility>

// See desk.hpp.
extern "C" char* __cxa_demangle(const char*, char*, std::size_t*, int* status) {
    if (status)
        *status = -2;
    return nullptr;
}

namespace {
using namespace emscripten;
using namespace raysynapse::save;
using Text = const std::string&;

Bytes bytes(unsigned at, unsigned size) {
    const auto* from = reinterpret_cast<const std::byte*>(std::uintptr_t(at));
    return {from, from + size};
}
val array(const void* from, std::size_t size) { // A copy, which outlives the memory here.
    return val::global("Uint8Array").new_(typed_memory_view(size, static_cast<const unsigned char*>(from)));
}
val array(const Bytes& from) { return array(from.data(), from.size()); }
val texts(const std::vector<std::string>& list) {
    auto out = val::array();
    for (const auto& one : list)
        out.call<void>("push", one);
    return out;
}

val shown(const Entry& entry) {
    static constexpr const char* kinds[]{"manual", "automatic", "quick"};
    auto out = val::object();
    out.set("slot", entry.slot), out.set("status", std::string(name(entry.status)));
    out.set("title", entry.title), out.set("place", entry.place), out.set("played", entry.played);
    out.set("kind", std::string(kinds[std::min<std::size_t>(std::size_t(entry.kind), 2)]));
    out.set("at", double(entry.at)), out.set("version", entry.version), out.set("bytes", double(entry.bytes));
    auto picture = val::null();
    if (const auto& [width, height, pixels] = entry.picture; !pixels.empty()) {
        picture = val::object();
        picture.set("width", width), picture.set("height", height), picture.set("pixels", array(pixels.data(), pixels.size()));
    }
    out.set("picture", picture);
    out.set("more", array(pack(entry.more)));
    return out;
}

class Saves {
    Facts facts; // Of the next save.
    val answers = val::array();
    Store store;

    static Store::Options options(const val& from) {
        Store::Options out{.game = from["game"].as<std::string>(), .studio = from["studio"].as<std::string>()};
        out.memory = from["memory"].as<bool>(), out.version = from["version"].as<unsigned>(), out.autosaves = from["autosaves"].as<unsigned>();
        out.backup = from["backup"].as<bool>(), out.persist = from["persist"].as<bool>();
        out.leaving = [call = from["leaving"]] { call(); };
        return out;
    }
    void answer(unsigned id, const Result& result, const char* what = nullptr, val more = val::undefined()) {
        auto out = val::object();
        out.set("id", id), out.set("status", std::string(name(result.status))), out.set("message", result.message);
        if (what)
            out.set(what, std::move(more));
        answers.call<void>("push", out);
    }
    Store::Done done(unsigned id) {
        return [this, id](const Result& result) { answer(id, result); };
    }

  public:
    explicit Saves(val from) : store(options(from)) {}

    void describe(Text title, Text place, double played, bool quick, unsigned width, unsigned height, unsigned pixels, unsigned more, unsigned size) {
        facts = {.title = title, .place = place, .played = played, .kind = quick ? Kind::quick : Kind::manual};
        if (pixels) {
            const auto* from = reinterpret_cast<const std::uint8_t*>(std::uintptr_t(pixels));
            facts.picture = {.width = width, .height = height, .pixels = {from, from + std::size_t(width) * height * 4}};
        }
        if (more)
            (void)unpack(bytes(more, size), facts.more);
    }
    void save(unsigned id, Text slot, const Parts& parts, bool force) { store.save(slot, parts, std::exchange(facts, {}), done(id), force); }
    void autosave(unsigned id, const Parts& parts) { store.autosave(parts, std::exchange(facts, {}), done(id)); }
    void load(unsigned id, Text slot) {
        store.load(slot, [this, id](Loaded& loaded) {
            if (!loaded)
                return answer(id, loaded);
            auto out = val::object();
            out.set("entry", shown(loaded.entry)), out.set("parts", loaded.parts);
            answer(id, loaded, "loaded", std::move(out));
        });
    }
    void list(unsigned id) {
        store.list([this, id](const Result& result, std::span<const Entry> all) {
            auto out = val::array();
            for (const auto& entry : all)
                out.call<void>("push", shown(entry));
            answer(id, result, "entries", std::move(out));
        });
    }
    void remove(unsigned id, Text slot) { store.remove(slot, done(id)); }
    void restore(unsigned id, Text slot) { store.restore(slot, done(id)); }
    void removeAll(unsigned id) { store.removeAll(done(id)); }
    void take(unsigned id, Text slot) {
        store.take(slot, [this, id](const Result& result, Bytes file) { answer(id, result, "file", array(file)); });
    }
    void give(unsigned id, Text slot, unsigned at, unsigned size) { store.give(slot, bytes(at, size), done(id)); }

    val update() { // What is finished since the last call.
        store.update();
        return std::exchange(answers, val::array());
    }
    bool busy() const { return store.busy(); }
    double sinceSave() const { return store.sinceSave(); }
    bool persistent() const { return store.persistent(); }
};

class Chosen {
    Settings settings;

  public:
    Chosen(Text game, Text studio, Text name, bool memory) : settings({.game = game, .studio = studio, .name = name, .memory = memory}) {}
    val get(Text name) const { return settings.has(name) ? array(pack(settings.get(name, Value()))) : val::undefined(); }
    void set(Text name, unsigned at, unsigned size) {
        if (Value value; unpack(bytes(at, size), value))
            settings.set(name, value);
    }
    bool has(Text name) const { return settings.has(name); }
    bool remove(Text name) { return settings.remove(name); }
    void clear() { settings.clear(); }
    val names() const { return texts(settings.names()); }
    bool write() { return settings.write(); }
    std::string json() const { return settings.json(); }
    bool replace(Text text) { return settings.json(text); }
    val problems() const { return texts(settings.problems()); }
};
} // namespace

EMSCRIPTEN_BINDINGS(raysynapse_save) {
    class_<Parts>("Parts")
        .constructor<>()
        .function("put", +[](Parts& parts, Text name, unsigned at, unsigned size) { parts.packed(name, bytes(at, size)); })
        .function("get", +[](const Parts& parts, Text name) {
            const auto found = parts.packed(name);
            return found ? array(*found) : val::undefined();
        })
        .function("has", +[](const Parts& parts, Text name) { return parts.has(name); })
        .function("remove", +[](Parts& parts, Text name) { return parts.remove(name); })
        .function("names", +[](const Parts& parts) { return texts(parts.names()); });
#define METHOD(name) .function(#name, &Saves::name)
    class_<Saves>("Saves").constructor<val>()
        METHOD(describe) METHOD(save) METHOD(autosave) METHOD(load) METHOD(list) METHOD(remove) METHOD(restore) METHOD(removeAll)
        METHOD(take) METHOD(give) METHOD(update) METHOD(busy) METHOD(sinceSave) METHOD(persistent);
#undef METHOD
#define METHOD(name) .function(#name, &Chosen::name)
    class_<Chosen>("Settings").constructor<std::string, std::string, std::string, bool>()
        METHOD(get) METHOD(set) METHOD(has) METHOD(remove) METHOD(clear) METHOD(names) METHOD(write) METHOD(json) METHOD(replace) METHOD(problems);
#undef METHOD
}
