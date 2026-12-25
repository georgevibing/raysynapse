#pragma once

#include "../render/console.hpp"
#include <algorithm>
#include <cstddef>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace engine::gpu {
// What is known about a graphics card that has stopped. See docs/graphics-failures.md.
struct LostDevice {
    std::string adapter;
    std::string reason;  // "DXGI_ERROR_DEVICE_HUNG" and its like, or "unknown" and "destroyed" in a browser.
    std::string meaning; // The same in words, with what usually helps.
    std::string message; // What the browser said, if anything.
    // The passes of the frame in which it stopped, by the names that the profiler has. `located` tells whether the
    // card could say how far it came. Otherwise all of them are in `waiting`.
    bool located = false;
    std::vector<std::string> finished, running, waiting;
    // Windows with Config::debug: what lies at the address that a shader used wrongly, or lay there until lately.
    std::vector<std::string> memory;

    [[nodiscard]] std::string text() const {
        auto out = "The graphics card stopped: " + meaning + " (" + reason + (adapter.empty() ? "" : ", " + adapter) + ").";
        if (!message.empty())
            out += " " + message + (message.ends_with('.') ? "" : ".");
        const auto list = [&](const char* title, std::span<const std::string> names, std::size_t most) {
            if (names.empty())
                return;
            out += title;
            std::size_t told = 0;
            for (std::size_t i = 0, same = 1; i < names.size(); i += same, ++told, same = 1) {
                while (i + same < names.size() && names[i + same] == names[i])
                    ++same;
                if (told == most) {
                    out += " and " + std::to_string(names.size() - i) + " more";
                    break;
                }
                out += (told ? ", " : "") + names[i] + (same > 1 ? " (" + std::to_string(same) + ")" : "");
            }
            out += ".";
        };
        if (located) {
            list(" It was working on: ", running, 6);
            if (running.empty())
                out += finished.empty() ? " It had not begun the frame." : waiting.empty() ? " It had finished the frame." : " It was between two passes.";
            list(" Just before: ", std::span(finished).last(std::min<std::size_t>(3, finished.size())), 3);
            list(" Still to come: ", waiting, 3);
        } else
            list(" The last frame had: ", waiting, 40);
        list(" Memory at the wrong address: ", memory, 6);
        return out;
    }
    [[nodiscard]] std::string json() const {
        std::string out = "{";
        const auto name = [&](const char* key) { out += out.size() > 1 ? ",\"" : "\"", out += key, out += "\":"; };
        for (const auto& [key, value] : {std::pair("adapter", &adapter), std::pair("reason", &reason), std::pair("meaning", &meaning), std::pair("message", &message)})
            name(key), render::detail::appendQuoted(out, *value);
        name("located"), out += located ? "true" : "false";
        for (const auto& [key, names] : {std::pair("finished", &finished), std::pair("running", &running), std::pair("waiting", &waiting), std::pair("memory", &memory)}) {
            name(key), out += "[";
            for (const auto& each : *names)
                out += out.ends_with('[') ? "" : ",", render::detail::appendQuoted(out, each);
            out += "]";
        }
        return out + "}";
    }
};
// Thrown by the first call that needs the graphics card after it has stopped. Make a new Pipeline to go on.
class DeviceLost : public std::runtime_error {
  public:
    explicit DeviceLost(LostDevice what) : runtime_error(what.text()), about(std::make_shared<const LostDevice>(std::move(what))) {}
    [[nodiscard]] const LostDevice& report() const noexcept { return *about; }

  private:
    std::shared_ptr<const LostDevice> about;
};
} // namespace engine::gpu
