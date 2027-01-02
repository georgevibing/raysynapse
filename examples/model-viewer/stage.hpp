#pragma once

#include "shot-track.hpp"
#include "rig-stamp.hpp"
#include <raysynapse/render/lights.hpp>
#include <algorithm>
#include <charconv>
#include <raysynapse/render/scene.hpp>
#include <glm/ext/matrix_transform.hpp>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace model_viewer {
// Example-only lighting, lens framing and rigid motion in the pack's Y-up, metre space.
struct Stage {
    using Light = raysynapse::render::lights::Light;
    std::vector<Light> lights;
    std::vector<uint32_t> shadowed;
    ShotTrack shots;
    float shotDistance = 0;
    std::string rotor;
    float speed = 0;
    size_t index = 0;
    glm::mat4 rest{1};
    float yaw = 0, pitch = 0, zoom = 1, azimuth = 0;
    glm::vec3 key{1};
    bool enabled = false;
    int surfaceDraw = -1;
    std::optional<RigStamp> stamp;
    bool effects = false;
    glm::vec3 decal{}, emitter{}, rigOrigin{0};

    static Stage read(const std::filesystem::path& file, const raysynapse::render::Scene& scene) {
        Stage result;
        if (file.empty()) return result;
        if (std::filesystem::file_size(file) > 65536)
            throw std::invalid_argument("Stage file exceeds 64 KiB");
        std::ifstream input(file);
        if (!input) throw std::invalid_argument("Cannot open stage file");
        std::string line, kind;
        bool haveRigOrigin = false;
        while (std::getline(input, line)) {
            std::istringstream row(line);
            if (!(row >> kind) || kind.starts_with('#')) continue;
            auto number = [&](float lo, float hi) {
                float n = 0;
                if (!(row >> n) || !std::isfinite(n) || n < lo || n > hi)
                    throw std::invalid_argument("Stage value missing or out of range in " + kind);
                return n;
            };
            auto colour = [&] {
                return glm::vec3{number(0, 100000), number(0, 100000), number(0, 100000)};
            };
            if (kind == "view" && !result.enabled) {
                result.yaw = number(-6.29f, 6.29f);
                result.pitch = number(-1.53f, 1.53f);
                result.zoom = number(.1f, 20);
                result.azimuth = number(-6.29f, 6.29f);
                result.enabled = true;
            } else if (kind == "key") {
                result.key = colour();
            } else if ((kind == "point" || kind == "shadow") && result.lights.size() < 128) {
                if (kind == "shadow") {
                    if (result.shadowed.size() >= 7)
                        throw std::invalid_argument("At most seven local shadow casters per stage");
                    result.shadowed.push_back(static_cast<uint32_t>(result.lights.size()));
                }
                Light lamp;
                lamp.position = {number(-10000, 10000), number(-10000, 10000), number(-10000, 10000)};
                lamp.intensity = colour();
                lamp.range = number(.01f, 10000);
                lamp.radius = number(.001f, lamp.range);
                result.lights.push_back(lamp);
            } else if (kind == "rig-surface" && result.surfaceDraw == -1) {
                std::string token;
                row >> token;
                unsigned draw = 0;
                const auto end = token.data() + token.size();
                const auto parsed = std::from_chars(token.data(), end, draw);
                if (parsed.ec != std::errc{} || parsed.ptr != end || draw > 2147483647u)
                    throw std::invalid_argument("rig-surface needs one nonnegative draw index");
                result.surfaceDraw = static_cast<int>(draw);
            } else if (kind == "rig-stamp" && !result.stamp) {
                auto triple = [&](float lo, float hi) {
                    return glm::vec3{number(lo, hi), number(lo, hi), number(lo, hi)};
                };
                const auto center = triple(-10000, 10000);
                const auto normal = triple(-1, 1);
                const auto half = triple(.000001f, 10000);
                const auto roll = number(-6.29f, 6.29f);
                const auto box = raysynapse::render::fx::DecalBox::fromNormal(center, normal, half, {0, 0, -1}, roll);
                result.stamp = RigStamp{box, number(0, std::min(.1f, half.z)), triple(0, 1), number(0, 1)};
            } else if (kind == "rig-origin" && !haveRigOrigin) {
                result.rigOrigin = {number(-10000, 10000), number(-10000, 10000), number(-10000, 10000)};
                haveRigOrigin = true;
            } else if (kind == "fx" && !result.effects) {
                auto centre = [&] {
                    return glm::vec3{number(-10000, 10000), number(-10000, 10000), number(-10000, 10000)};
                };
                result.decal = centre();
                result.emitter = centre();
                result.effects = true;
            } else if (kind == "cut" || kind == "move") {
                std::string token;
                row >> token;
                unsigned frame = 0;
                const char* end = token.data() + token.size();
                const auto parsed = std::from_chars(token.data(), end, frame);
                if (parsed.ec != std::errc{} || parsed.ptr != end)
                    throw std::invalid_argument("Expected a nonnegative integer camera frame");
                auto point = [&] {
                    return glm::vec3{number(-10000, 10000), number(-10000, 10000), number(-10000, 10000)};
                };
                const auto eye = point();
                result.shots.add({frame, eye, point(), kind == "cut"});
                result.shotDistance = std::max(result.shotDistance, glm::length(eye));
            } else if (kind == "spin" && result.rotor.empty()) {
                row >> result.rotor;
                result.speed = number(-360, 360);
                for (; result.index < scene.nodes.size(); ++result.index) {
                    if (scene.nodes[result.index].name == result.rotor) break;
                }
                if (result.index == scene.nodes.size())
                    throw std::invalid_argument("Missing rotating node in this pack");
                result.rest = scene.nodes[result.index].local;
            } else {
                throw std::invalid_argument("Unknown or repeated stage record");
            }
            if (row >> kind) throw std::invalid_argument("Unexpected stage fields");
        }
        if (!input.eof() || !result.enabled) throw std::invalid_argument("Stage requires a view");
        if (result.stamp && result.surfaceDraw < 0)
            throw std::invalid_argument("rig-stamp requires rig-surface");
        return result;
    }

    void animate(raysynapse::render::Scene& scene, float seconds) const {
        if (rotor.empty()) return;
        scene.nodes.at(index).local = glm::rotate(rest, glm::radians(speed * seconds), glm::vec3{0, 0, 1});
        scene.updateWorld();
    }
};
} // namespace model_viewer
