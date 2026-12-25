#pragma once

#include "../render/console.hpp"
#include "../render/profile.hpp"
#include "capture-tool.hpp"
#include "pipeline.hpp"
#include <charconv>
#include <chrono>
#include <filesystem>
#include <functional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace engine::gpu {
// What the renderer can show and do from a console. Everything named here must outlive the console.
struct ConsoleParts {
    std::function<Pipeline&()> pipeline;  // Asked each time, because a game may make a new one.
    PictureLayer* layer = nullptr;        // Adds `layer`. Give it to Finish::layer in each frame.
    render::Profiler* profiler = nullptr; // Adds `profiler`.
};
// Adds `graphics`, `memory`, `capture` and `lose-device`, and what the parts allow. See docs/console.md.
inline void addCommands(render::Console& console, ConsoleParts parts) {
    using Words = render::Console::Words;
    if (!parts.pipeline)
        throw std::invalid_argument("ConsoleParts::pipeline is empty");
    const auto pipeline = parts.pipeline;
    console.command("graphics", "Shows the graphics card, what it draws and what it could not", [pipeline](Words) {
        auto& p = pipeline();
        const auto textures = p.textureStats();
        std::string out = p.adapter() + "\nTextures " + std::to_string(textures.count) + ", " + render::describeBytes(textures.gpuBytes) + ", " + textures.uploadedFormats();
        if (const auto waiting = p.compiling())
            out += "\nStill compiling " + std::to_string(waiting) + " programs";
        if (const auto lost = p.lost())
            out += "\n" + lost->text();
        return out;
    });
    console.command("memory", "Shows what lies in memory. memory 30 shows more names", [pipeline](Words words) {
        unsigned most = 12;
        if (!words.empty())
            (void)std::from_chars(words[0].data(), words[0].data() + words[0].size(), most);
        return pipeline().memory().text(most);
    });
    console.command("capture", "Lets RenderDoc or PIX record the next frame. capture 3 takes three", [](Words words) {
        unsigned frames = 1;
        if (!words.empty())
            (void)std::from_chars(words[0].data(), words[0].data() + words[0].size(), frames);
        // Beside those that RenderDoc makes by itself. The time keeps them apart.
        const auto now = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
        return captureTool() == CaptureTool::none ? captureFrames("none").text
                                                  : captureFrames(std::filesystem::temp_directory_path() / "RaySynapse" / ("capture-" + std::to_string(now)), frames).text;
    });
    console.command("lose-device", "Ends the graphics card, to see what the game says then", [pipeline](Words) {
        pipeline().loseDevice();
        return std::string("It is gone");
    });
    if (parts.layer) {
        std::vector<std::pair<std::string, PictureLayer>> layers;
        for (const auto& each : pictureLayers())
            layers.emplace_back(each.name, each.layer);
        console.add("layer", *parts.layer, std::move(layers), "One part of the picture");
    }
    if (parts.profiler)
        console.command("profiler", "Starts and stops the times of each frame: profiler on, profiler off", [profiler = parts.profiler](Words words) {
            const bool on = words.empty() ? !profiler->running() : words[0] == "on";
            if (on != profiler->running())
                on ? profiler->start() : profiler->stop();
            return std::string(on ? "It runs" : "It is stopped");
        }, [] { return std::vector<std::string>{"on", "off"}; });
}
} // namespace engine::gpu
