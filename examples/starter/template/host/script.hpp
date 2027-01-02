#pragma once
// Deterministic input schedule reader for ./dev shot.
// Compiled by examples/starter/script.mjs from a JSON input script:
//   script 1 <fps> <width> <height>
//   <heldMask> <edgesMask> <lookX> <lookY> [shotName ...] [+film/picture]
// Version 2 has films. Their pictures come without a state file.

#include "game.hpp"

#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace host {

struct ScriptFrame {
    Input input{};
    std::vector<std::string> shots;
    std::string picture; // Of a film, or empty.
};

struct ScriptSchedule {
    float fps = 60.f;
    unsigned width = 1280, height = 720;
    std::vector<ScriptFrame> frames;
};

inline ScriptSchedule readScriptSchedule(const std::filesystem::path& file) {
    std::ifstream in(file);
    if (!in)
        throw std::runtime_error("Cannot open input schedule " + file.string());
    ScriptSchedule out;
    std::string header, tag;
    unsigned version = 0;
    if (!std::getline(in, header))
        throw std::runtime_error("The input schedule " + file.string() + " is empty");
    std::istringstream hs(header);
    if (!(hs >> tag >> version >> out.fps >> out.width >> out.height) || tag != "script" || version < 1 || version > 2 ||
        !std::isfinite(out.fps) || out.fps <= 0.f || out.width < minimumSize || out.height < minimumSize ||
        out.width > maximumSize || out.height > maximumSize)
        throw std::runtime_error("The first line of " + file.string() + " has to be: script <1 or 2> <fps> <width> <height>. A side has 16 to 8192 pixels. Found: " + header);
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        if (line.empty())
            continue;
        std::istringstream ls(line);
        ScriptFrame frame;
        if (!(ls >> frame.input.held >> frame.input.edges >> frame.input.look.x >> frame.input.look.y))
            throw std::runtime_error("Invalid line in input schedule: " + line);
        std::string shot;
        while (ls >> shot)
            if (shot.starts_with('+'))
                frame.picture = shot.substr(1);
            else
                frame.shots.push_back(std::move(shot));
        out.frames.push_back(std::move(frame));
    }
    if (out.frames.empty())
        throw std::runtime_error("The input schedule " + file.string() + " has no frames");
    return out;
}

} // namespace host
