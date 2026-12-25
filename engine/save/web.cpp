// Saves in a browser. Every game has a database with two tables: "slots" has the head of each save, the head of
// the one before it and a turn, and "pieces" has the rest under [slot, turn, number]. A save is one transaction,
// so it is there completely or not at all. It asks for the strict kind, which waits until the disk has it.
#include "storage.hpp"

#include <algorithm>
#include <cstdlib>
#include <cstring>

#include <emscripten/em_js.h>
#include <emscripten/emscripten.h>

// clang-format off
// Names in quotes stay as they are under --closure 1, which gives all others new ones in every build. So what is
// stored has no names: it is a list in a fixed order.
EM_JS_DEPS(engine_save, "$UTF8ToString");
EM_JS(int, engine_save_open, (const char* name, void* who), {
  const s = { name: UTF8ToString(name), who, db: null, opening: null, slots: new Map(), answer: null, kept: false, stop: new AbortController() };
  s.result = (request) => new Promise((ok, no) => { request.onsuccess = () => ok(request.result); request.onerror = () => no(request.error); });
  // A record: turn, version, size, gone, head, and the first four of the one before without `gone`.
  s.write = (slots, slot, r) => slots.put([r.turn, r.version, r.size, r.gone, r.head, r.before && [r.before.turn, r.before.version, r.before.size, r.before.head]], slot);
  s.read = (list) => list && { turn: list[0], version: list[1], size: list[2], gone: list[3], head: list[4], before: list[5] && { turn: list[5][0], version: list[5][1], size: list[5][2], head: list[5][3] } };
  s.forget = () => { s.db?.close(); s.db = s.opening = null; };
  s.open = () => s.opening ||= new Promise((ok, no) => {
    const request = indexedDB.open(s.name, 1);
    request.onupgradeneeded = () => { request.result.createObjectStore('slots'); request.result.createObjectStore('pieces'); };
    request.onsuccess = async () => {
      const db = request.result;
      await s.adopt(db);
      s.db = db;
      db.onversionchange = db.onclose = s.forget;
      ok(db);
    };
    request.onerror = () => no(request.error);
  }).catch((error) => { s.opening = null; throw error; });
  // Without an await before the first request, so that a page which goes away still gets it out.
  s.run = async (mode, call) => {
    for (let again = false; ; again = true) {
      let tx;
      try {
        tx = (s.db ?? await s.open()).transaction(['slots', 'pieces'], mode, { 'durability': 'strict' });
        const over = new Promise((ok, no) => { tx.oncomplete = ok; tx.onabort = () => no(tx.error ?? new DOMException('Stopped', 'AbortError')); });
        over.catch(() => {});
        const out = await call(tx.objectStore('slots'), tx.objectStore('pieces'), tx);
        await over;
        return out;
      } catch (error) {
        const real = tx?.error ?? error;
        try { tx?.abort(); } catch {}
        // Browsers can lose the connection to their storage, Safari above all.
        if (again || !['InvalidStateError', 'UnknownError'].includes(real?.name)) throw real;
        s.forget();
      }
    }
  };
  // Puts a save in its place. `piece` gives the next megabyte or nothing, `now` does not wait between them.
  s.put = async (slots, store, { slot, old, next, version, backup, damaged, head, piece, now }) => {
    const there = old && !old.gone, small = ({ turn, version, size, head }) => ({ turn, version, size, head });
    let size = head.length;
    for (let number = 0, bytes; (bytes = piece()); ++number) { // One after the other, so that no frame has to copy them all.
      size += bytes.length;
      const put = store.put(bytes, [slot, next, number]);
      if (!now) await s.result(put);
    }
    const before = !backup || !there ? null : damaged ? old.before : small(old);
    const record = { turn: next, version, size, head, before, gone: false };
    s.write(slots, slot, record);
    store.delete(IDBKeyRange.bound([slot], [slot, before?.turn ?? next], false, true)); // Everything older.
    if (old && old.turn !== before?.turn) store.delete(IDBKeyRange.bound([slot, old.turn], [slot, old.turn, []]));
    return record;
  };
  // Safari ends a transaction when the tab is closed, and in every browser a save that waits for another one never
  // begins. Small ones are also written as a text, which stays, and the next start puts them in place, unless
  // somebody saved there since.
  s.late = s.name + '/late/', s.lates = new Map();
  s.adopt = async (db) => {
    let names = [];
    try { names = Object.keys(globalThis['localStorage']).filter((name) => name.startsWith(s.late)); } catch {}
    for (const name of names) try {
      const text = globalThis['localStorage']['getItem'](name), line = text.indexOf('\n'), [slot, next, version, backup, damaged, headLength, was] = JSON.parse(text.slice(0, line));
      const bytes = Uint8Array.from(text.slice(line + 1), (c) => c.charCodeAt(0)), head = bytes.slice(0, headLength);
      const tx = db.transaction(['slots', 'pieces'], 'readwrite', { 'durability': 'strict' }), slots = tx.objectStore('slots');
      const over = new Promise((ok, no) => { tx.oncomplete = ok; tx.onabort = () => no(tx.error); });
      over.catch(() => {});
      const old = s.read(await s.result(slots.get(slot)));
      let rest = bytes.length > head.length ? bytes.slice(head.length) : null;
      if (was.includes(old?.turn ?? 0)) await s.put(slots, tx.objectStore('pieces'), { slot, next, version, backup, damaged, old, head, now: false, piece: () => { const all = rest; rest = null; return all; } });
      await over;
      globalThis['localStorage']['removeItem'](name);
    } catch { try { globalThis['localStorage']['removeItem'](name); } catch {} }
  };
  s.look = (slot) => s.run('readonly', async (slots) => {
    const record = s.read(await s.result(slots.get(slot)));
    record ? s.slots.set(slot, record) : s.slots.delete(slot);
  });
  s.tell = (slot) => s.channel?.postMessage(slot);
  if (typeof BroadcastChannel !== 'undefined' && typeof document !== 'undefined') {
    s.channel = new BroadcastChannel(s.name);
    s.channel.onmessage = ({ data }) => {
      const record = s.slots.get(data);
      if (record) record.stale = true; // Until it is read again, nothing goes over it.
      s.look(data).catch(() => {});
    };
  }
  if (typeof document !== 'undefined') {
    // Firefox stops the script that runs while a tab closes, in the middle, and then tells the next event. So the page
    // is only away once all was handed over, and the next event finishes what was cut off.
    let away = document.hidden;
    const signal = s.stop.signal, leave = () => { if (!away) _engine_save_leave(who), away = true; };
    document.addEventListener('visibilitychange', () => { document.hidden ? leave() : away = false; }, { 'signal': signal });
    addEventListener('pagehide', leave, { 'signal': signal });
    addEventListener('pageshow', () => { away = document.hidden; }, { 'signal': signal });
    navigator['storage']?.['persisted']?.().then((kept) => { s.kept = kept; }, () => {});
  }
  return (Module['engineSave'] ||= []).push(s) - 1;
});
EM_JS(void, engine_save_close, (int id), {
  const s = Module['engineSave'][id];
  s.grab?.(); // What was asked still runs to its end, without the memory of the game.
  s.stop.abort(), s.closed = true;
  Module['engineSave'][id] = null;
});
EM_JS(void, engine_save_persist, (int id), {
  const s = Module['engineSave'][id];
  if (!s.kept) navigator['storage']?.['persist']?.().then((kept) => { s.kept = kept; }, () => {});
});
EM_JS(int, engine_save_persistent, (int id), { return Module['engineSave'][id].kept; });
EM_JS(void, engine_save_ask, (int id, int what, const char* name, int copy, double turn, double seen, double version, int flags, const unsigned* pieces, int count), {
  const GOOD = 0, MISSING = 2, NEWER = 4, CHANGED = 5, NO_SPACE = 7, UNAVAILABLE = 8; // Status in store.hpp.
  const force = flags & 1, backup = flags & 2, damaged = flags & 4, now = flags & 8;
  const s = Module['engineSave'][id], slot = UTF8ToString(name);
  const all = (from, to = from) => IDBKeyRange.bound([slot, from], [slot, to, []]);
  const missing = { status: MISSING, message: `Nothing is saved in "${slot}"` };
  let own = null;
  const memory = (i) => {
    if (own) return own[i];
    const at = HEAPU32[(pieces >> 2) + 2 * i];
    return HEAPU8.subarray(at, at + HEAPU32[(pieces >> 2) + 2 * i + 1]);
  };
  s.grab = () => { own = Array.from({ length: count }, (_, i) => memory(i).slice()); };
  const calls = [
    () => s.run('readonly', async (slots) => { // Scan.
      const names = slot ? [slot] : await s.result(slots.getAllKeys());
      const records = slot ? [await s.result(slots.get(slot))] : await s.result(slots.getAll());
      if (!slot) s.slots.clear();
      const found = [];
      names.forEach((name, i) => {
        const record = s.read(records[i]);
        if (!record) return s.slots.delete(name);
        s.slots.set(name, record);
        if (!record.gone) [record, record.before].forEach((one, copy) => { if (one) found.push({ slot: name, copy, turn: one.turn, size: one.size, head: one.head }); });
      });
      return { status: GOOD, found };
    }),
    () => s.run('readonly', async (slots, store) => { // Read.
      const record = s.read(await s.result(slots.get(slot))), one = copy ? record?.before : record;
      if (!one || record.gone) return missing;
      return { status: GOOD, bytes: [one.head, ...await s.result(store.getAll(all(one.turn)))] };
    }),
    () => s.run('readwrite', async (slots, store, tx) => { // Write.
      const old = now ? s.slots.get(slot) : s.read(await s.result(slots.get(slot))), there = old && !old.gone;
      const start = memory(0);
      if (there && old.turn === turn && old.head.length === start.length && old.head.every((byte, i) => byte === start[i])) return { status: GOOD, turn, record: old }; // Another tab found the copy of this one.
      if (there && !force) {
        if (old.version > version) return { status: NEWER, turn: old.turn, message: `A newer version of the game made the save "${slot}", so it is not overwritten` };
        if (old.stale || (seen >= 0 && old.turn !== seen)) return { status: CHANGED, turn: old.turn, message: `Another tab saved in "${slot}" in the meantime, so it is not overwritten` };
      }
      const next = Math.max(turn, (old?.turn ?? 0) + 1);
      let i = 1;
      const piece = () => {
        if (i >= count) return null;
        let end = i, length = 0;
        while (end < count && length < 1 << 20) length += memory(end++).length;
        const bytes = new Uint8Array(length);
        for (let at = 0; i < end; ++i) bytes.set(memory(i), at), at += memory(i).length;
        return bytes;
      };
      const record = await s.put(slots, store, { slot, next, version, backup, damaged, old, now, piece, head: start.slice() });
      if (now) tx['commit']?.();
      return { status: GOOD, turn: next, record };
    }).then((out) => {
      if (out.record) s.slots.set(slot, out.record), s.tell(slot);
      if (s.lates.get(slot) === turn) try { s.lates.delete(slot), globalThis['localStorage']['removeItem'](s.late + slot); } catch {}
      return out;
    }),
    ...[true, false].map((gone) => () => s.run('readwrite', async (slots) => { // Remove, and restore.
      const record = s.read(await s.result(slots.get(slot)));
      if (!record || record.gone === gone) return gone ? missing : { status: MISSING, message: `There is nothing to bring back in "${slot}"` };
      record.gone = gone;
      s.write(slots, slot, record), s.slots.set(slot, record);
      return { status: GOOD };
    }).then((out) => (s.tell(slot), out))),
    () => s.run('readwrite', async (slots, store) => { // Remove all.
      slots.clear(), store.clear();
      return { status: GOOD };
    }).then((out) => { for (const name of s.slots.keys()) s.tell(name); s.slots.clear(); return out; }),
  ];
  (async () => calls[what]())().catch((error) => ({
    status: error?.name === 'QuotaExceededError' ? NO_SPACE : UNAVAILABLE,
    message: 'The browser does not store the save (' + (error?.name ?? error) + '). In a private window that is normal',
  })).then((answer) => {
    s.grab = null;
    if (s.closed) return s.channel?.close();
    s.answer = answer;
    if (typeof document !== 'undefined' && document.hidden) _engine_save_wake(s.who); // No frames come there.
  });
});
EM_JS(void, engine_save_late, (int id, const char* name, double turn, double other, double seen, double version, int flags, const unsigned* pieces, int count), {
  const s = Module['engineSave'][id], slot = UTF8ToString(name), old = s.slots.get(slot);
  if (old && !old.gone && !(flags & 1) && (old.version > version || old.stale || (seen >= 0 && old.turn !== seen))) return;
  const all = Array.from({ length: count }, (_, i) => HEAPU8.subarray(HEAPU32[(pieces >> 2) + 2 * i], HEAPU32[(pieces >> 2) + 2 * i] + HEAPU32[(pieces >> 2) + 2 * i + 1]));
  if (all.reduce((sum, one) => sum + one.length, 0) > 2 << 20) return; // About what fits.
  let text = JSON.stringify([slot, turn, version, !!(flags & 2), !!(flags & 4), all[0].length, [old?.turn ?? 0, other]]) + '\n';
  for (const one of all) for (let at = 0; at < one.length; at += 8192) text += String.fromCharCode(...one.subarray(at, at + 8192));
  try { globalThis['localStorage']['setItem'](s.late + slot, text), s.lates.set(slot, turn); } catch {}
});
// Five numbers about the answer, five about each head that was found, and then what they count.
EM_JS(double*, engine_save_answer, (int id), {
  const s = Module['engineSave'][id], answer = s.answer;
  if (!answer) return 0;
  s.answer = null;
  const text = (string) => new TextEncoder().encode(string ?? ""), found = answer.found ?? [], bytes = answer.bytes ?? [];
  const sum = (blobs) => blobs.reduce((size, blob) => size + blob.length, 0);
  const message = text(answer.message), slots = found.map((one) => text(one.slot));
  const numbers = [answer.status, answer.turn ?? 0, message.length, found.length, sum(bytes)];
  found.forEach((one, i) => numbers.push(slots[i].length, one.copy, one.turn, one.size, one.head.length));
  const blobs = [message, ...found.flatMap((one, i) => [slots[i], one.head]), ...bytes];
  let start = _engine_save_memory(numbers.length * 8 + sum(blobs));
  if (!start) return -1;
  HEAPF64.set(numbers, start >> 3);
  let at = start + numbers.length * 8;
  for (const blob of blobs) HEAPU8.set(blob, at), at += blob.length;
  return start;
});
EM_JS(char*, engine_save_text, (const char* key), {
  let text = "";
  try { text = globalThis['localStorage']['getItem'](UTF8ToString(key)) ?? ""; } catch {} // The player can turn it off.
  const bytes = new TextEncoder().encode(text), at = _engine_save_memory(bytes.length + 1);
  if (at) HEAPU8.set(bytes, at), HEAPU8[at + bytes.length] = 0;
  return at;
});
EM_JS(int, engine_save_set_text, (const char* key, const char* text), {
  try { globalThis['localStorage']['setItem'](UTF8ToString(key), UTF8ToString(text)); return 1; } catch { return 0; }
});
EM_JS(void, engine_save_offer, (const char* name, const void* bytes, unsigned size), {
  const link = document.createElement('a'), url = URL.createObjectURL(new Blob([HEAPU8.slice(bytes, bytes + size)]));
  link.href = url, link.download = UTF8ToString(name);
  link.click();
  setTimeout(() => URL.revokeObjectURL(url), 60000);
});
EM_JS(void, engine_save_choose, (void* call), {
  const input = document.createElement('input');
  input.type = 'file';
  input['oncancel'] = () => _engine_save_chosen(call, 0, 0);
  input.onchange = async () => {
    const bytes = new Uint8Array(await input.files[0].arrayBuffer()), at = _engine_save_memory(bytes.length || 1);
    if (at) HEAPU8.set(bytes, at);
    _engine_save_chosen(call, at, at ? bytes.length : 0);
  };
  input.click();
});
// clang-format on

namespace engine::save {
namespace detail {
namespace {
std::string keyOf(const std::string& studio, const std::string& game) {
    // Never after the address of the page: a site can give the next version of the game another one.
    return "raysynapse/" + studio + "/" + game;
}
std::string keyOf(const Place& place) {
    return keyOf(place.studio, place.game) + "/" + place.name;
}
class Web final : public Storage {
  public:
    Web(const Store::Options& options, std::function<void()> wake, std::function<void()> leave)
        : awake(std::move(wake)), left(std::move(leave)), id(engine_save_open(keyOf(options.studio, options.game).c_str(), this)) {}
    ~Web() override { engine_save_close(id); }

    void ask(const Ask& ask) override {
        pieces = addresses(ask);
        engine_save_ask(id, int(ask.what), ask.slot.c_str(), int(ask.copy), double(ask.turn), ask.seen ? double(*ask.seen) : -1, ask.version, flags(ask),
                        pieces.data(), int(ask.pieces.size()));
    }
    void late(const Ask& ask, std::uint64_t other) override {
        const auto own = addresses(ask);
        engine_save_late(id, ask.slot.c_str(), double(ask.turn), double(other), ask.seen ? double(*ask.seen) : -1, ask.version, flags(ask), own.data(), int(ask.pieces.size()));
    }
    bool answered(Answer& to) override {
        double* start = engine_save_answer(id);
        if (!start)
            return false;
        to = {};
        if (std::intptr_t(start) == -1) {
            to.status = Status::unavailable, to.message = "There is not enough memory to load the save";
            return true;
        }
        const auto count = std::size_t(start[3]);
        const auto* at = reinterpret_cast<const std::byte*>(start + 5 + 5 * count);
        const auto bytes = [&](double size) {
            const auto* from = at;
            at += std::size_t(size);
            return std::span(from, std::size_t(size));
        };
        const auto text = [&](double size) {
            const auto from = bytes(size);
            return std::string(reinterpret_cast<const char*>(from.data()), from.size());
        };
        to.status = Status(int(start[0])), to.turn = std::uint64_t(start[1]), to.message = text(start[2]);
        for (std::size_t i = 0; i < count; ++i) {
            const double* one = start + 5 + 5 * i;
            auto& found = to.found.emplace_back();
            found.slot = text(one[0]), found.copy = Copy(int(one[1])), found.turn = std::uint64_t(one[2]), found.size = std::uint64_t(one[3]);
            const auto head = bytes(one[4]);
            found.head.assign(head.begin(), head.end());
        }
        const auto file = bytes(start[4]);
        to.bytes.assign(file.begin(), file.end());
        std::free(start);
        return true;
    }
    void persist() override { engine_save_persist(id); }
    bool persistent() const override { return engine_save_persistent(id) != 0; }

    std::function<void()> awake, left;

  private:
    static std::vector<unsigned> addresses(const Ask& ask) {
        std::vector<unsigned> out;
        for (const auto& piece : ask.pieces)
            out.push_back(unsigned(reinterpret_cast<std::uintptr_t>(piece.data()))), out.push_back(unsigned(piece.size()));
        return out;
    }
    static int flags(const Ask& ask) { return (ask.force ? 1 : 0) | (ask.backup ? 2 : 0) | (ask.damaged ? 4 : 0) | (ask.now ? 8 : 0); }
    int id;
    std::vector<unsigned> pieces; // Address and length of each. The page reads them until it answers.
};
} // namespace

std::unique_ptr<Storage> openStorage(const Store::Options& options, std::function<void()> wake, std::function<void()> leave) {
    return std::make_unique<Web>(options, std::move(wake), std::move(leave));
}
std::string readText(const Place& place, bool before) {
    if (before) // The browser replaces the text in one step.
        return {};
    const std::unique_ptr<char, decltype(&std::free)> text(engine_save_text(keyOf(place).c_str()), &std::free);
    return text ? text.get() : "";
}
bool writeText(const Place& place, const std::string& text) {
    return engine_save_set_text(keyOf(place).c_str(), text.c_str()) != 0;
}
} // namespace detail

bool offerFile(std::string_view name, std::span<const std::byte> file) {
    engine_save_offer(std::string(name).c_str(), file.data(), unsigned(file.size()));
    return true;
}
bool askForFile(std::function<void(Bytes)> done) {
    engine_save_choose(new std::function<void(Bytes)>(std::move(done)));
    return true;
}
} // namespace engine::save

extern "C" {
EMSCRIPTEN_KEEPALIVE void* engine_save_memory(unsigned size) {
    return std::malloc(size);
}
EMSCRIPTEN_KEEPALIVE void engine_save_wake(void* who) {
    static_cast<engine::save::detail::Web*>(who)->awake();
}
EMSCRIPTEN_KEEPALIVE void engine_save_leave(void* who) {
    static_cast<engine::save::detail::Web*>(who)->left();
}
EMSCRIPTEN_KEEPALIVE void engine_save_chosen(void* call, void* bytes, unsigned size) { // Without a file when the player chose none.
    const std::unique_ptr<std::function<void(engine::save::Bytes)>> done(static_cast<std::function<void(engine::save::Bytes)>*>(call));
    const std::unique_ptr<void, decltype(&std::free)> file(bytes, &std::free);
    if (const auto* from = static_cast<const std::byte*>(bytes))
        (*done)({from, from + size});
}
}
