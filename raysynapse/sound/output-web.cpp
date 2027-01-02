// Web Audio output. The mixer is a WebAssembly module of its own on the audio thread of the browser. This file starts
// it, sends one message a frame and reads the answers. The script and the module are embedded, so the page serves no
// other file.
#include "backend.hpp"
#include "hear.hpp"

#include <algorithm>
#include <bit>
#include <cstring>
#include <iterator>
#include <span>
#include <stdexcept>
#include <string>
#include <utility>

#include <emscripten/em_js.h>

namespace {
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wc++26-extensions"
constexpr unsigned char script[]{
#embed RAYSYNAPSE_SOUND_SCRIPT
};
constexpr unsigned char module[]{
#embed RAYSYNAPSE_SOUND_MODULE
};
#pragma clang diagnostic pop
} // namespace

// clang-format off
// What web/sound.js reads or writes has its name in quotes, because --closure 1 renames the others.
EM_JS_DEPS(raysynapse_sound, "$UTF8ToString,$stringToUTF8");
EM_JS(int, raysynapse_sound_open, (const void* script, int scriptBytes, const void* wasm, int wasmBytes, int voices, int sounds, int streams, int answer), {
  const all = Module['raysynapseSound'] ||= [];
  const url = URL.createObjectURL(new Blob([HEAPU8.slice(script, script + scriptBytes)], { type: 'text/javascript' }));
  const bytes = HEAPU8.slice(wasm, wasm + wasmBytes).buffer;
  const s = { url, answer, loaded: [], heard: [], news: [], spare: [], failure: "", ready: false, ran: false, session: 0, tries: 0, seen: 0, moved: 0 };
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
      return fail('The browser could not open an AudioContext: ' + error.message);
    }
    old?.close().catch(() => {});
    s.seen = -1, s.moved = performance.now();
    // 5.1 where the device supports it. Web Audio defines no speaker order for 7.1.
    const channels = s.channels = s.room() ? 6 : 2;
    if (channels > 2) context.destination.channelCount = channels, context.destination.channelInterpretation = 'speakers';
    context.audioWorklet.addModule(url).then(() => {
      if (s.context !== context) return;
      const node = s.node = new AudioWorkletNode(context, 'raysynapse-sound', { numberOfInputs: 0, outputChannelCount: [channels], processorOptions: { 'wasm': bytes, 'voices': voices, 'sounds': sounds, 'streams': streams, 'channels': channels } });
      node.onprocessorerror = () => {
        if (s.node !== node) return;
        if (++s.tries > 2) fail('The mixer stopped with an error on the audio thread of the browser');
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
    }).catch((error) => fail('The browser could not start the mixer: ' + error.message));
  };
  // Some browsers keep the state "running" while the clock stands still, after a call or another app.
  s.watch = () => {
    const { context } = s, now = performance.now();
    if (context.state === 'running' && s.room() !== s.channels > 2) return s.connect(true); // The speaker layout changed.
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
    fail(globalThis.isSecureContext === false ? 'The mixer needs a secure page. Serve it over https or from localhost' : 'This browser does not support AudioWorklet');
  } else {
    try {
      s.worker = new Worker(url);
      s.worker.onmessage = ({ data }) => (data['shapes'] ? s.heard : s.loaded).push(data);
      s.worker.onerror = (event) => fail('The browser could not start the worker that reads sounds: ' + (event.message || 'blocked by the page'));
      s.worker.postMessage({ 'wasm': bytes });
      s.connect(false);
      for (const name of s.gestures) addEventListener(name, s.wake, { capture: true, passive: true });
    } catch (error) {
      fail('The browser could not start the mixer: ' + error.message);
    }
  }
  return all.push(s) - 1;
});
EM_JS(void, raysynapse_sound_close, (int id), {
  const s = Module['raysynapseSound'][id];
  for (const name of s.gestures) removeEventListener(name, s.wake, { capture: true });
  s.context?.close().catch(() => {});
  s.worker?.terminate();
  s.context = s.node = null;
  URL.revokeObjectURL(s.url);
  Module['raysynapseSound'][id] = null;
});
EM_JS(void, raysynapse_sound_load, (int id, int sound, int version, const void* file, int size, float whole, double most), {
  const s = Module['raysynapseSound'][id], bytes = HEAPU8.slice(file, file + size).buffer;
  if (s.failure) s.loaded.push({ 'sound': sound, 'version': version, 'problem': s.failure });
  else s.worker.postMessage({ 'sound': sound, 'version': version, 'file': bytes, 'whole': whole, 'most': most }, [bytes]);
});
EM_JS(void, raysynapse_sound_forget, (int id, int sound, int version), {
  Module['raysynapseSound'][id].worker?.postMessage({ 'forget': sound, 'version': version });
});
EM_JS(void, raysynapse_sound_hear, (int id, int sound, int version, const void* mouth, int mouthBytes), {
  const s = Module['raysynapseSound'][id];
  if (s.worker && !s.reads) s.reads = true, s.worker.postMessage({ 'mouth': HEAPU8.slice(mouth, mouth + mouthBytes).buffer });
  s.worker?.postMessage({ 'hear': sound, 'version': version });
});
// Size of the next mouth shapes, or 0. With a destination it copies and removes them.
EM_JS(int, raysynapse_sound_spoken, (int id, unsigned* numbers, unsigned char* shapes), {
  const { heard } = Module['raysynapseSound'][id], part = heard[0];
  if (!part) return 0;
  const bytes = new Uint8Array(part['shapes']);
  if (shapes) HEAPU8.set(bytes, shapes), heard.shift();
  else HEAPU32[numbers >> 2] = part['sound'], HEAPU32[(numbers >> 2) + 1] = part['version'], HEAPU32[(numbers >> 2) + 2] = part['first'];
  return bytes.length;
});
// Copies the next answer of the worker. 0: none. 1: samples. 2: an error.
EM_JS(int, raysynapse_sound_loaded, (int id, void* numbers, char* text, int room), {
  const l = Module['raysynapseSound'][id].loaded.shift();
  if (!l) return 0;
  const u = numbers >> 2;
  HEAPU32[u] = l['sound'], HEAPU32[u + 1] = l['version'];
  stringToUTF8(l['problem'] || l['format'], text, room);
  if (l['problem']) return 2;
  HEAPU32[u + 2] = l['frames'], HEAPU32[u + 3] = l['channels'], HEAPU32[u + 4] = l['rate'], HEAPU32[u + 5] = l['bytes'];
  HEAPF32[u + 6] = l['loudness'], HEAPF32[u + 7] = l['peak'], HEAPU32[u + 8] = l['head'] ? 1 : 0;
  return 1;
});
EM_JS(int, raysynapse_sound_send, (int id, const void* words, int count), {
  const s = Module['raysynapseSound'][id];
  if (!s.ready) return 0;
  // Reuse a returned buffer, or make a new one with room for the answer. Word 0 holds the number of words.
  const size = Math.max(s.answer, count + 1);
  let buffer = s.spare.pop();
  if (!buffer || buffer.byteLength < size * 4) buffer = new ArrayBuffer(size * 4);
  const view = new Uint32Array(buffer);
  view[0] = count;
  view.set(HEAPU32.subarray(words >> 2, (words >> 2) + count), 1);
  s.node.port.postMessage(buffer, [buffer]);
  return 1;
});
// Number of words of the next answer of the mixer, or 0. With a destination it copies and removes them.
EM_JS(int, raysynapse_sound_news, (int id, void* words), {
  const s = Module['raysynapseSound'][id], buffer = s.news[0];
  if (!buffer) return 0;
  const view = new Uint32Array(buffer), count = view[0];
  if (words) {
    HEAPU32.set(view.subarray(0, count), words >> 2), s.news.shift();
    if (buffer.byteLength === s.answer * 4 && s.spare.length < 8) s.spare.push(buffer);
  }
  return count;
});
EM_JS(int, raysynapse_sound_live, (int id), {
  const s = Module['raysynapseSound'][id];
  return s.ready && !s.failure && s.context.state === 'running' ? s.session : 0;
});
EM_JS(void, raysynapse_sound_watch, (int id), {
  const s = Module['raysynapseSound'][id];
  if (s.context && !s.failure) s.watch();
});
EM_JS(int, raysynapse_sound_channels, (int id), { return Module['raysynapseSound'][id].channels || 2; });
EM_JS(int, raysynapse_sound_state, (int id, float* latency, char* reason, int room), {
  const s = Module['raysynapseSound'][id], state = s.context?.state;
  const say = (status, why) => { stringToUTF8(why, reason, room); return status; };
  HEAPF32[latency >> 2] = state === 'running' ? (s.context.baseLatency || 0) + (s.context['outputLatency'] || 0) : 0;
  if (s.failure) return say(5, s.failure);
  if (state === 'running') {
    s.ran = true;
    return s.ready ? say(0, "") : say(1, 'The mixer is starting');
  }
  if (state === 'interrupted' && s.ran) return say(3, 'The system interrupted the sound, for example for a call');
  if (s.ran) return say(3, 'The browser paused the sound. A click, a tap or a key press resumes it');
  if (navigator['userActivation']?.['isActive']) return say(1, 'The browser is opening the audio output');
  return say(2, 'The browser plays sound after the first click, tap or key press');
});
EM_JS(void, raysynapse_sound_restart, (int id), {
  const s = Module['raysynapseSound'][id];
  if (s.worker) s.failure = "", s.tries = 0, s.connect(true), s.wake();
});
// clang-format on

namespace raysynapse::sound {
namespace {
class Page final : public Backend {
    int id;
    std::vector<std::uint32_t> news;
    std::vector<Loaded> unread; // Files that could not be read. The worker does not get them.

  public:
    explicit Page(const core::Limits& limits)
        : id(raysynapse_sound_open(script, sizeof script, module, sizeof module, int(limits.voices), int(limits.sounds), int(limits.streams),
                               int(core::reportWords(limits.voices) + 256 * sizeof(core::Event) / 4))) {} // With room for 256 events.
    ~Page() override { raysynapse_sound_close(id); }
    void load(std::uint32_t sound, std::uint32_t version, Source file) override {
        if (!file.path.empty())
            if (auto why = readFile(file.path, file.bytes); !why.empty()) {
                unread.push_back({sound, version, std::move(why)});
                return;
            }
        raysynapse_sound_load(id, int(sound), int(version), file.bytes.data(), int(file.bytes.size()), file.whole, double(file.most));
    }
    void hear(std::uint32_t sound, std::uint32_t version) override {
        raysynapse_sound_hear(id, int(sound), int(version), speaking.module.data(), int(speaking.module.size()));
    }
    void spoken(std::vector<Spoken>& out) override {
        unsigned n[3]{};
        while (const int bytes = raysynapse_sound_spoken(id, n, nullptr)) {
            out.push_back({n[0], n[1], n[2], std::vector<std::uint8_t>(std::size_t(bytes))});
            raysynapse_sound_spoken(id, n, out.back().shapes.data());
        }
    }
    void send(std::vector<std::uint32_t>& words) override {
        if (raysynapse_sound_send(id, words.data(), int(words.size())))
            words.clear();
    }
    std::uint32_t live() const override { return std::uint32_t(raysynapse_sound_live(id)); }
    void poll(std::vector<Loaded>& loaded, std::vector<core::Event>& events, core::Report& report) override {
        raysynapse_sound_watch(id);
        std::ranges::move(unread, std::back_inserter(loaded));
        unread.clear();
        std::uint32_t n[9]{};
        char text[512];
        while (const int kind = raysynapse_sound_loaded(id, n, text, sizeof text)) {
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
        while (const int count = raysynapse_sound_news(id, nullptr)) {
            news.resize(std::size_t(count));
            raysynapse_sound_news(id, news.data());
            const auto words = std::span(std::as_const(news)).subspan(1);
            auto at = 1 + report.read(words);
            peak = std::max(peak, report.peak), reduction = std::min(reduction, report.reduction), cap = std::min(cap, report.cap), any = true;
            for (; at + 3 <= news.size(); at += 3) {
                core::Event e;
                std::memcpy(&e, news.data() + at, sizeof e);
                if (e.what == core::What::dropped)
                    raysynapse_sound_forget(id, int(e.voice), int(e.version));
                events.push_back(e);
            }
        }
        if (any)
            report.peak = peak, report.reduction = reduction, report.cap = cap;
    }
    OutputState state() const override {
        OutputState s;
        char reason[512];
        s.status = Status(raysynapse_sound_state(id, &s.latency, reason, sizeof reason));
        s.reason = reason;
        s.channels = std::uint32_t(raysynapse_sound_channels(id));
        return s;
    }
    void restart() override { raysynapse_sound_restart(id); }
};

// Throws when the voices and the streams do not fit into half of the memory of the sound module. The other half is for
// the samples of files. Without the check the module would end on the audio thread, where no error can be caught.
void fit(const core::Limits& limits) {
    constexpr std::uint64_t room = (std::uint64_t(RAYSYNAPSE_SOUND_MEMORY) << 20) / 2;
    if (core::Core::memory(limits) <= room)
        return;
    const auto most = [](core::Limits l, std::uint32_t core::Limits::*field) {
        l.*field = 0;
        const auto others = core::Core::memory(l);
        l.*field = 1;
        return std::to_string((room - others) / (core::Core::memory(l) - others));
    };
    const auto text = [](const char* name, std::uint32_t value) {
        return std::string(name) + " is " + std::to_string(value) + ". In a browser the voices and the streamed files can take " +
               std::to_string(room >> 20) + " MB. ";
    };
    auto few = limits;
    few.streams = std::min(few.streams, core::Limits{}.streams);
    if (core::Core::memory(few) > room)
        throw std::invalid_argument(text("Config::voices", limits.voices) + "With " + std::to_string(few.streams) + " streams that is up to " +
                                    most(few, &core::Limits::voices) + " voices");
    throw std::invalid_argument(text("Config::streams", limits.streams) + "With " + std::to_string(limits.voices) + " voices that is up to " +
                                most(limits, &core::Limits::streams) + " streams");
}
} // namespace

std::shared_ptr<Backend> speakers(const core::Limits& limits) {
    fit(limits);
    return std::make_shared<Page>(limits);
}
} // namespace raysynapse::sound
