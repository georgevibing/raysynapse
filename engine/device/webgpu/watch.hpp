#pragma once

#include "../../render/memory.hpp"
#include "../lost-device.hpp"
#include "brief.hpp"
#include "timing.hpp"
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <emscripten.h>
#include <emscripten/heap.h>
#include <optional>
#include <sstream>
#include <string>

// The page may listen to the same device. Each hears everything.
EM_JS_DEPS(engine_gpu_watch, "$stringToNewUTF8");
EM_JS(void, engine_gpu_watch, (), {
  const device = Module['preinitializedWebGPUDevice'];
  if (!device || device['engineWatch']) return;
  const watch = device['engineWatch'] = { 'errors': [], 'lost': null };
  device.addEventListener('uncapturederror', (event) => { if (watch['errors'].length < 32) watch['errors'].push(event.error.message); });
  device.lost.then((info) => { watch['lost'] = [info.reason || 'unknown', info.message || ""]; });
});
// The next error, or null. The caller frees it.
EM_JS(char*, engine_gpu_error, (), {
  const errors = Module['preinitializedWebGPUDevice']?.['engineWatch']?.['errors'];
  return errors?.length ? stringToNewUTF8(errors.shift()) : 0;
});
// 0 is the reason and 1 the message. Null while the device works.
EM_JS(char*, engine_gpu_lost, (int part), {
  const lost = Module['preinitializedWebGPUDevice']?.['engineWatch']?.['lost'];
  return lost ? stringToNewUTF8(lost[part]) : 0;
});
// Follows every buffer and texture that this device makes from now on, by the label it has. One that nobody holds
// any more leaves the list when the page collects its garbage.
EM_JS(void, engine_memory_watch, (), {
  const device = Module['preinitializedWebGPUDevice'];
  if (!device || device['engineMemory']) return;
  const book = device['engineMemory'] = { names: new Map(), bytes: 0, peak: 0 };
  const add = (name, kind, bytes) => {
    const key = kind + name, use = book.names.get(key) ?? { name, kind, bytes: 0, peak: 0, count: 0 };
    book.names.set(key, use);
    ++use.count, use.bytes += bytes, book.bytes += bytes;
    use.peak = Math.max(use.peak, use.bytes), book.peak = Math.max(book.peak, book.bytes);
    let there = true;
    return () => {
      if (!there) return;
      there = false;
      if (!--use.count) book.names.delete(key);
      use.bytes -= bytes, book.bytes -= bytes;
    };
  };
  const gone = new FinalizationRegistry((leave) => leave());
  const follow = (made, name, kind, bytes) => {
    const leave = add(name || 'Without a name', kind, bytes);
    gone.register(made, leave, made);
    made.destroy = function() {
      const result = Object.getPrototypeOf(this).destroy.call(this);
      gone.unregister(this);
      leave();
      return result;
    };
    return made;
  };
  // How wide, how high and how large the smallest piece of a format is.
  const piece = (format) => {
    const astc = /^astc-([0-9]+)x([0-9]+)/.exec(format);
    if (astc) return [+astc[1], +astc[2], 16];
    if (/^(bc|etc2|eac)/.test(format)) return [4, 4, /^(bc[14]-|etc2-rgb8|eac-r11)/.test(format) ? 8 : 16];
    const plain = /^(rgba|bgra|rg|r)(8|16|32)(unorm|snorm|uint|sint|float)/.exec(format);
    if (plain) return [1, 1, plain[1].length * plain[2] / 8];
    return [1, 1, { 'depth16unorm': 2, 'stencil8': 1, 'depth32float-stencil8': 8 }[format] ?? 4];
  };
  const sizeOf = (desc) => {
    const size = desc.size, [w, h, d] = Array.isArray(size) ? size : [size.width, size.height ?? 1, size.depthOrArrayLayers ?? 1];
    const [across, down, bytes] = piece(desc.format), deep = desc.dimension === '3d';
    let sum = 0;
    for (let level = 0; level < (desc.mipLevelCount ?? 1); ++level) {
      const part = (side) => Math.max(1, side >> level);
      sum += Math.ceil(part(w) / across) * Math.ceil(part(h) / down) * bytes * (deep ? part(d ?? 1) : d ?? 1);
    }
    return sum * (desc.sampleCount ?? 1);
  };
  const buffer = device.createBuffer, texture = device.createTexture;
  device.createBuffer = function(desc) { return follow(buffer.call(this, desc), desc.label, desc.usage & 3 ? 2 : 1, desc.size); }; // MAP_READ and MAP_WRITE.
  device.createTexture = function(desc) { return follow(texture.call(this, desc), desc.label, 0, sizeOf(desc)); };
});
// "bytes peak" and then a line for each name: "kind bytes peak count name". The caller frees it.
EM_JS(char*, engine_memory_read, (), {
  const book = Module['preinitializedWebGPUDevice']?.['engineMemory'];
  if (!book) return 0;
  const lines = [`${book.bytes} ${book.peak}`];
  for (const use of book.names.values()) if (use.count) lines.push(`${use.kind} ${use.bytes} ${use.peak} ${use.count} ${use.name}`);
  return stringToNewUTF8(lines.join('\n'));
});
EM_JS(double, engine_memory_bytes, (), { return Module['preinitializedWebGPUDevice']?.['engineMemory']?.bytes ?? 0; });
EM_JS(void, engine_gpu_lose, (), { Module['preinitializedWebGPUDevice']?.destroy(); });

namespace engine::webgpu {
// Hears what the browser says about the graphics device, from any call before it.
class Watch {
  public:
    Watch() {
        engine_gpu_brief();
        engine_gpu_watch();
    }

    // Once a frame. Errors go to the log. The first one of a kind is told, and a repeated one counted.
    void errors() {
        while (auto text = take(engine_gpu_error()))
            render::writeLog(render::LogLevel::error, "gpu", *text);
    }
    [[nodiscard]] const std::optional<gpu::LostDevice>& lost(const std::string& adapter) {
        if (about)
            return about;
        const auto reason = take(engine_gpu_lost(0));
        if (!reason)
            return about;
        errors(); // They may tell why.
        about.emplace();
        about->adapter = adapter;
        about->reason = *reason;
        about->message = take(engine_gpu_lost(1)).value_or("");
        about->meaning = *reason == "destroyed" ? "the page or the game ended it"
                                                : "the browser took it away. One piece of work may have taken too long, the driver may have started again, or the computer slept";
        for (const auto* const pass : PassTimer::last())
            about->waiting.emplace_back(pass);
        render::writeLog(render::LogLevel::error, "gpu", about->text());
        return about;
    }

    // Whether somebody has heard that already. This does not ask the page.
    [[nodiscard]] bool stopped() const noexcept { return about.has_value(); }

    // Before anything is made.
    static void followMemory() { engine_memory_watch(); }
    [[nodiscard]] static double bytes() { return engine_memory_bytes(); } // 0 without Config::trackMemory.
    [[nodiscard]] static render::MemoryReport memory() {
        render::MemoryReport report;
        report.program = emscripten_get_heap_size();
        const auto text = take(engine_memory_read());
        if (!text)
            return report;
        report.tracked = true;
        std::istringstream in(*text);
        // Numbers come from JavaScript and may be larger than 32 bits.
        double bytes = 0, peak = 0;
        in >> bytes >> peak;
        report.bytes = std::uint64_t(bytes), report.peak = std::uint64_t(peak);
        for (render::MemoryUse use; true; report.uses.push_back(use)) {
            unsigned kind = 0;
            if (!(in >> kind >> bytes >> peak >> use.count))
                break;
            in.get();
            std::getline(in, use.name);
            use.kind = render::MemoryKind(kind), use.bytes = std::uint64_t(bytes), use.peak = std::uint64_t(peak);
        }
        std::ranges::stable_sort(report.uses, std::ranges::greater{}, &render::MemoryUse::bytes);
        return report;
    }

  private:
    static std::optional<std::string> take(char* text) {
        if (!text)
            return {};
        std::optional<std::string> out(text);
        std::free(text);
        return out;
    }
    std::optional<gpu::LostDevice> about;
};
} // namespace engine::webgpu
