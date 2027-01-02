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

namespace raysynapse::gpu {
// Renderer objects exposed to a console. All of them must outlive the console.
struct ConsoleParts {
    std::function<Pipeline&()> pipeline;  // Called for each command, because the game may recreate the Pipeline.
    PictureLayer* layer = nullptr;        // Registers `layer`. Assign the value to Finish::layer each frame.
    render::Profiler* profiler = nullptr; // Registers `profiler`.
};
// Registers `graphics`, `memory`, `capture` and `lose-device`, plus the commands enabled by `parts`. See
// docs/console.md.
inline void addCommands(render::Console& console, ConsoleParts parts) {
    using Words = render::Console::Words;
    if (!parts.pipeline)
        throw std::invalid_argument("ConsoleParts::pipeline is empty");
    const auto pipeline = parts.pipeline;
    console.command("graphics", "Shows the GPU, texture memory, pending shader compilation and device loss", [pipeline](Words) {
        auto& p = pipeline();
        const auto textures = p.textureStats();
        std::string out = p.adapter() + "\nTextures " + std::to_string(textures.count) + ", " + render::describeBytes(textures.gpuBytes) + ", " + textures.uploadedFormats();
        if (const auto waiting = p.compiling())
            out += "\nStill compiling " + std::to_string(waiting) + " programs";
        if (const auto lost = p.lost())
            out += "\n" + lost->text();
        return out;
    });
    console.command("memory", "Shows memory use by name, largest first. memory 30 lists 30 names", [pipeline](Words words) {
        unsigned most = 12;
        if (!words.empty())
            (void)std::from_chars(words[0].data(), words[0].data() + words[0].size(), most);
        return pipeline().memory().text(most);
    });
    console.command("capture", "Captures the next frame with RenderDoc or PIX. capture 3 captures three frames", [](Words words) {
        unsigned frames = 1;
        if (!words.empty())
            (void)std::from_chars(words[0].data(), words[0].data() + words[0].size(), frames);
        // The timestamp keeps the name distinct from RenderDoc's own captures.
        const auto now = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
        return captureTool() == CaptureTool::none ? captureFrames("none").text
                                                  : captureFrames(std::filesystem::temp_directory_path() / "RaySynapse" / ("capture-" + std::to_string(now)), frames).text;
    });
    console.command("lose-device", "Removes the graphics device, to test how the game handles device loss", [pipeline](Words) {
        pipeline().loseDevice();
        return std::string("The graphics device was removed");
    });
    if (parts.layer) {
        std::vector<std::pair<std::string, PictureLayer>> layers;
        for (const auto& each : pictureLayers())
            layers.emplace_back(each.name, each.layer);
        console.add("layer", *parts.layer, std::move(layers), "Shows one layer of the image, such as normals or depth");
    }
    if (parts.profiler)
        console.command("profiler", "Starts or stops the profiler: profiler on, profiler off", [profiler = parts.profiler](Words words) {
            const bool on = words.empty() ? !profiler->running() : words[0] == "on";
            if (on != profiler->running())
                on ? profiler->start() : profiler->stop();
            return std::string(on ? "The profiler is running" : "The profiler is stopped");
        }, [] { return std::vector<std::string>{"on", "off"}; });
}
} // namespace raysynapse::gpu
