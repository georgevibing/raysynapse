// The sound of a web page. The mixer is a module of its own on the browser's audio thread. This file starts
// it, sends it one message a frame and reads what comes back. The page needs no other file: the script and the
// module are part of the game.
#include "backend.hpp"

#include <algorithm>
#include <bit>
#include <cstring>

#include <emscripten/em_js.h>

namespace {
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wc++26-extensions"
constexpr unsigned char script[]{
#embed ENGINE_SOUND_SCRIPT
};
constexpr unsigned char module[]{
#embed ENGINE_SOUND_MODULE
};
#pragma clang diagnostic pop
} // namespace

// clang-format off
// What web/sound.js reads or writes has its name in quotes, because --closure 1 renames the others.
EM_JS_DEPS(engine_sound, "$UTF8ToString,$stringToUTF8");
EM_JS(int, engine_sound_open, (const void* script, int scriptBytes, const void* wasm, int wasmBytes, int voices, int sounds, int groups), {
  const all = Module['engineSound'] ||= [];
  const url = URL.createObjectURL(new Blob([HEAPU8.slice(script, script + scriptBytes)], { type: 'text/javascript' }));
  const bytes = HEAPU8.slice(wasm, wasm + wasmBytes).buffer;
  const s = { url, loaded: [], news: [], spare: [], failure: "", ready: false, ran: false, session: 0, tries: 0, seen: 0, moved: 0 };
  const fail = (why) => { s.failure ||= why; };
  s.wake = () => {
    if (s.context && s.context.state !== 'running' && s.context.state !== 'closed') s.context.resume().catch(() => {});
  };
  s.room = () => s.context.destination.maxChannelCount >= 6;
  s.connect = (again) => {
    s.ready = false, ++s.session, s.news.length = 0;
    const old = s.context;
    let context;
    try {
      context = s.context = new AudioContext({ latencyHint: 'interactive' });
    } catch (error) {
      return fail('The browser cannot open its sound: ' + error.message);
    }
    old?.close().catch(() => {});
    s.seen = -1, s.moved = performance.now();
    // 5.1 where the computer has it. The browser has no order for the speakers of 7.1.
    const channels = s.channels = s.room() ? 6 : 2;
    if (channels > 2) context.destination.channelCount = channels, context.destination.channelInterpretation = 'speakers';
    context.audioWorklet.addModule(url).then(() => {
      if (s.context !== context) return;
      const node = s.node = new AudioWorkletNode(context, 'raysynapse-sound', { numberOfInputs: 0, outputChannelCount: [channels], processorOptions: { 'wasm': bytes, 'voices': voices, 'sounds': sounds, 'groups': groups, 'channels': channels } });
      node.onprocessorerror = () => {
        if (s.node !== node) return;
        if (++s.tries > 2) fail('The mixer stopped with an error in this browser');
        else s.connect(true);
      };
      node.port.onmessage = ({ data }) => {
        if (s.node !== node) return;
        if (data === 'ready') s.ready = true;
        else s.news.push(data);
      };
      const { port1, port2 } = new MessageChannel();
      node.port.postMessage({ 'samples': port1 }, [port1]);
      s.worker.postMessage({ 'port': port2, 'again': again }, [port2]);
      node.connect(context.destination);
    }).catch((error) => fail('The browser refused the mixer: ' + error.message));
  };
  // Some browsers say that sound runs while nothing moves, after a call or another app.
  s.watch = () => {
    const { context } = s, now = performance.now();
    if (context.state === 'running' && s.room() !== s.channels > 2) return s.connect(true); // Other speakers.
    if (context.currentTime !== s.seen || context.state !== 'running' || document.hidden) {
      s.seen = context.currentTime, s.moved = now, s.nudged = false;
    } else if (now - s.moved > 2000) {
      s.moved = now;
      if (s.nudged) s.nudged = false, s.connect(true);
      else s.nudged = true, context.suspend().then(() => setTimeout(() => s.wake(), 250));
    }
  };
  s.gestures = ['keydown', 'mousedown', 'pointerup', 'touchend', 'click'];
  if (typeof AudioContext === 'undefined' || typeof AudioWorkletNode === 'undefined') {
    fail(globalThis.isSecureContext === false ? 'Browsers play sound of this kind only on https or localhost' : 'This browser has no AudioWorklet');
  } else {
    try {
      s.worker = new Worker(url);
      s.worker.onmessage = ({ data }) => s.loaded.push(data);
      s.worker.onerror = (event) => fail('The browser refused the worker that reads sounds: ' + (event.message || 'blocked by the page'));
      s.worker.postMessage({ 'wasm': bytes });
      s.connect(false);
      for (const name of s.gestures) addEventListener(name, s.wake, { capture: true, passive: true });
    } catch (error) {
      fail('The browser refused the mixer: ' + error.message);
    }
  }
  return all.push(s) - 1;
});
EM_JS(void, engine_sound_close, (int id), {
  const s = Module['engineSound'][id];
  for (const name of s.gestures) removeEventListener(name, s.wake, { capture: true });
  s.context?.close().catch(() => {});
  s.worker?.terminate();
  s.context = s.node = null;
  URL.revokeObjectURL(s.url);
  Module['engineSound'][id] = null;
});
EM_JS(void, engine_sound_load, (int id, int sound, int version, const void* file, int size, float whole), {
  const s = Module['engineSound'][id], bytes = HEAPU8.slice(file, file + size).buffer;
  if (s.failure) s.loaded.push({ 'sound': sound, 'version': version, 'problem': s.failure });
  else s.worker.postMessage({ 'sound': sound, 'version': version, 'file': bytes, 'whole': whole }, [bytes]);
});
EM_JS(void, engine_sound_forget, (int id, int sound, int version), {
  Module['engineSound'][id].worker?.postMessage({ 'forget': sound, 'version': version });
});
// Copies the next answer of the worker. 0: none. 1: samples. 2: a problem.
EM_JS(int, engine_sound_loaded, (int id, void* numbers, char* text, int room), {
  const l = Module['engineSound'][id].loaded.shift();
  if (!l) return 0;
  const u = numbers >> 2;
  HEAPU32[u] = l['sound'], HEAPU32[u + 1] = l['version'];
  stringToUTF8(l['problem'] || l['format'], text, room);
  if (l['problem']) return 2;
  HEAPU32[u + 2] = l['frames'], HEAPU32[u + 3] = l['channels'], HEAPU32[u + 4] = l['rate'], HEAPU32[u + 5] = l['bytes'];
  HEAPF32[u + 6] = l['loudness'], HEAPF32[u + 7] = l['peak'], HEAPU32[u + 8] = l['head'] ? 1 : 0;
  return 1;
});
EM_JS(int, engine_sound_send, (int id, const void* words, int count), {
  const s = Module['engineSound'][id];
  if (!s.ready) return 0;
  // A buffer that came back, or a new one. The first word is the number of words.
  const size = Math.max(1024, count + 1);
  let buffer = s.spare.pop();
  if (!buffer || buffer.byteLength < size * 4) buffer = new ArrayBuffer(size * 4);
  const view = new Uint32Array(buffer);
  view[0] = count;
  view.set(HEAPU32.subarray(words >> 2, (words >> 2) + count), 1);
  s.node.port.postMessage(buffer, [buffer]);
  return 1;
});
// Copies the next news of the mixer and returns its number of words.
EM_JS(int, engine_sound_news, (int id, void* words, int room), {
  const s = Module['engineSound'][id], buffer = s.news.shift();
  if (!buffer) return 0;
  const view = new Uint32Array(buffer), count = Math.min(view[0], room);
  HEAPU32.set(view.subarray(0, count), words >> 2);
  if (buffer.byteLength === 4096 && s.spare.length < 8) s.spare.push(buffer);
  return count;
});
EM_JS(int, engine_sound_live, (int id), {
  const s = Module['engineSound'][id];
  return s.ready && !s.failure && s.context.state === 'running' ? s.session : 0;
});
EM_JS(void, engine_sound_watch, (int id), {
  const s = Module['engineSound'][id];
  if (s.context && !s.failure) s.watch();
});
EM_JS(int, engine_sound_channels, (int id), { return Module['engineSound'][id].channels || 2; });
EM_JS(int, engine_sound_state, (int id, float* latency, char* reason, int room), {
  const s = Module['engineSound'][id], state = s.context?.state;
  const say = (status, why) => { stringToUTF8(why, reason, room); return status; };
  HEAPF32[latency >> 2] = state === 'running' ? (s.context.baseLatency || 0) + (s.context['outputLatency'] || 0) : 0;
  if (s.failure) return say(5, s.failure);
  if (state === 'running') {
    s.ran = true;
    return s.ready ? say(0, "") : say(1, 'The mixer is starting');
  }
  if (state === 'interrupted' && s.ran) return say(3, 'Another app or a call has the sound');
  if (s.ran) return say(3, 'The browser paused the sound. A click, a tap or a key press brings it back');
  if (navigator['userActivation']?.['isActive']) return say(1, 'The browser is opening its sound');
  return say(2, 'The browser plays sound after the first click, tap or key press');
});
EM_JS(void, engine_sound_restart, (int id), {
  const s = Module['engineSound'][id];
  if (s.worker) s.failure = "", s.tries = 0, s.connect(true), s.wake();
});
// clang-format on

namespace engine::sound {
namespace {
class Page final : public Backend {
    int id;
    std::vector<std::uint32_t> news = std::vector<std::uint32_t>(16384);

  public:
    explicit Page(const core::Limits& limits)
        : id(engine_sound_open(script, sizeof script, module, sizeof module, int(limits.voices), int(limits.sounds), int(limits.groups))) {}
    ~Page() override { engine_sound_close(id); }
    void load(std::uint32_t sound, std::uint32_t version, Source file) override {
        if (!file.path.empty())
            if (auto why = readFile(file.path, file.bytes); !why.empty())
                file.bytes.clear(); // The worker says that it is empty.
        engine_sound_load(id, int(sound), int(version), file.bytes.data(), int(file.bytes.size()), file.whole);
    }
    void send(std::vector<std::uint32_t>& words) override {
        if (engine_sound_send(id, words.data(), int(words.size())))
            words.clear();
    }
    std::uint32_t live() const override { return std::uint32_t(engine_sound_live(id)); }
    void poll(std::vector<Loaded>& loaded, std::vector<core::Event>& events, core::Snapshot& snapshot) override {
        engine_sound_watch(id);
        std::uint32_t n[9]{};
        char text[512];
        while (const int kind = engine_sound_loaded(id, n, text, sizeof text)) {
            Loaded l;
            l.sound = n[0], l.version = n[1];
            if (kind == 2)
                l.problem = text;
            else {
                l.frames = n[2], l.channels = n[3], l.rate = n[4], l.bytes = n[5];
                l.loudness = std::bit_cast<float>(n[6]), l.peak = std::bit_cast<float>(n[7]), l.streamed = n[8] != 0;
                l.format = !std::strcmp(text, "WAV") ? "WAV" : !std::strcmp(text, "MP3") ? "MP3" : "Ogg Vorbis";
            }
            loaded.push_back(std::move(l));
        }
        float peak = 0, reduction = 1, cap = 1;
        bool any = false;
        while (const auto count = std::uint32_t(engine_sound_news(id, news.data(), int(news.size())))) {
            std::memcpy(&snapshot, news.data() + 1, sizeof snapshot);
            peak = std::max(peak, snapshot.peak), reduction = std::min(reduction, snapshot.reduction), cap = std::min(cap, snapshot.cap), any = true;
            for (std::uint32_t at = 1 + sizeof(core::Snapshot) / 4; at + 3 <= count; at += 3) {
                core::Event e;
                std::memcpy(&e, news.data() + at, sizeof e);
                if (e.what == core::What::dropped)
                    engine_sound_forget(id, int(e.voice), int(e.version));
                events.push_back(e);
            }
        }
        if (any)
            snapshot.peak = peak, snapshot.reduction = reduction, snapshot.cap = cap;
    }
    OutputState state() const override {
        OutputState s;
        char reason[512];
        s.status = Status(engine_sound_state(id, &s.latency, reason, sizeof reason));
        s.reason = reason;
        s.channels = std::uint32_t(engine_sound_channels(id));
        return s;
    }
    void restart() override { engine_sound_restart(id); }
};
} // namespace

std::shared_ptr<Backend> speakers(const core::Limits& limits) {
    return std::make_shared<Page>(limits);
}
} // namespace engine::sound
