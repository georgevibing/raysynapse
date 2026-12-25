#pragma once

#include "../lost-device.hpp"
#include "timing.hpp"
#include <cstdlib>
#include <emscripten.h>
#include <optional>
#include <string>

// The page may listen to the same device. Each hears everything.
EM_JS_DEPS(engine_gpu_watch, "$stringToNewUTF8");
EM_JS(void, engine_gpu_watch, (), {
  const device = Module['preinitializedWebGPUDevice'];
  if (!device || device['engineWatch']) return;
  const watch = device['engineWatch'] = { 'errors': [], 'lost': null };
  device.addEventListener('uncapturederror', (event) => { if (watch['errors'].length < 32) watch['errors'].push(event.error.message); });
  device.lost.then((info) => { watch['lost'] = [info.reason || 'unknown', info.message || '']; });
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
EM_JS(void, engine_gpu_lose, (), { Module['preinitializedWebGPUDevice']?.destroy(); });

namespace engine::webgpu {
// Hears what the browser says about the graphics device, from any call before it.
class Watch {
  public:
    Watch() { engine_gpu_watch(); }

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
