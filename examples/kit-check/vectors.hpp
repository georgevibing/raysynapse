// SPDX-License-Identifier: MIT
// Compare the velocity view with a projection of the same visible surface
// point in two CPU poses. No GPU depth or motion enters the reference.
#pragma once

#include <raysynapse/device/pipeline.hpp>
#include <raysynapse/render/primitives.hpp>
#include <raysynapse/render/stream.hpp>
#include <raysynapse/stage/stage.hpp>

#include <cmath>
#include <iomanip>
#include <sstream>

namespace vectorcheck {
using namespace raysynapse;
constexpr int width = 960, height = 540;
constexpr float scale = 200; // Output pixels per metre in the parallel camera.
constexpr std::array names{"rigid", "walk", "crowd", "stream", "material"};

struct Surface {
    int triangle = -1;
    float z = -100.f;
    glm::vec2 prior{};
};
using Image = std::vector<Surface>;

// CPU z-buffer for the two orthographic projections. The barycentric weights
// of the current pixel locate its previous point, even when the limb rotates.
inline Image raster(std::span<const unsigned> triangles, std::span<const glm::vec3> p,
                    std::span<const glm::vec3> old) {
    Image hits(width * height);
    for (std::size_t k = 0; k < triangles.size(); k += 3) {
        const auto i = triangles[k], j = triangles[k + 1], l = triangles[k + 2];
        const auto a = p[i], b = p[j], c = p[l];
        const glm::mat2 basis(glm::vec2(b - a), glm::vec2(c - a));
        if (std::abs(glm::determinant(basis)) < 1.e-5f)
            continue;
        const auto inverse = glm::inverse(basis);
        const auto lo = glm::max(glm::ivec2(0), glm::ivec2(glm::min(a, glm::min(b, c))));
        const auto hi = glm::min(glm::ivec2(width - 1, height - 1), glm::ivec2(glm::max(a, glm::max(b, c))));
        for (int y = lo.y; y <= hi.y; ++y)
            for (int x = lo.x; x <= hi.x; ++x) {
                const auto t = inverse * (glm::vec2(float(x) + .5f, float(y) + .5f) - glm::vec2(a));
                const float r = 1 - t.x - t.y;
                if (r < 0 || t.x < 0 || t.y < 0)
                    continue;
                auto& hit = hits[std::size_t(y * width + x)];
                const float z = a.z * r + b.z * t.x + c.z * t.y;
                if (z > hit.z)
                    hit = {int(k), z, glm::vec2(old[i] * r + old[j] * t.x + old[l] * t.y)};
            }
    }
    return hits;
}

inline bool interior(const Image& image, int x, int y, int triangle) {
    if (triangle < 0 || x < 1 || x + 1 >= width || y < 1 || y + 1 >= height)
        return false;
    for (int j = -1; j <= 1; ++j)
        for (int i = -1; i <= 1; ++i)
            if (image[std::size_t((y + j) * width + x + i)].triangle != triangle)
                return false;
    return true;
}

class Check {
    unsigned route;
    stage::Stage cast;
    stage::Model robot;
    std::vector<stage::Object> actors;
    std::vector<glm::mat4> transforms;
    std::unique_ptr<render::MeshStream> stream;
    render::MeshStream::Handle moving, edited;
    std::vector<glm::vec3> previous;
    Image last;
    static glm::mat4 shift(float x, float y = 0) { return glm::translate(glm::mat4(1), {x, y, 0}); }

    void characters(std::span<const std::byte> rig) {
        robot = cast.load(rig, "Walk");
        glm::vec3 low{}, high{};
        if (!cast.bounds(robot, cast.clip(robot, "Idle"), 0, low, high))
            throw std::runtime_error("No Idle bounds for the walk");
        const unsigned count = route == 1 ? 1u : 4u;
        const float h = count == 1 ? 2.f : 1.25f;
        const auto fit = glm::translate(glm::scale(glm::mat4(1), glm::vec3(h / (high.y - low.y))),
                                        -.5f * (low + high));
        for (unsigned i = 0; i < count; ++i) {
            const auto pose = shift((float(i) - .5f * float(count - 1)) * 1.16f) *
                              glm::rotate(glm::mat4(1), -.6f, glm::vec3(0, 1, 0)) * fit;
            transforms.push_back(pose);
            actors.push_back(cast.spawn(robot, pose));
            if (!cast.play(actors.back(), "Walk", true, 0))
                throw std::runtime_error("Missing Walk clip");
        }
    }

    void walk(unsigned frame, std::ostringstream& log) {
        const auto& scene = cast.scene();
        const auto& rig = *cast.rig(robot);
        std::vector<glm::vec3> points(scene.vertices.size());
        std::vector<render::Vertex> ref(rig.vertices.size());
        animation::Player player;
        if (!player.bind(rig) || !player.play(rig.clip("Walk")))
            throw std::runtime_error("Cannot pose the CPU reference");
        std::size_t at = scene.deform.firstVertex;
        for (std::size_t i = 0; i < actors.size(); ++i) {
            const double seconds = .28 + double(i) * .17 + double(frame) / 120;
            if (!cast.player(actors[i])->seek(seconds) || !player.seek(seconds) || !player.skin(ref))
                throw std::runtime_error("Invalid walk pose");
            for (const auto& v : ref) {
                const glm::vec3 p(transforms[i] * glm::vec4(v.position, 1));
                points.at(at++) = {width / 2 + scale * p.x, height / 2 - scale * p.y, p.z};
            }
        }
        if (cast.update(0).failed)
            throw std::runtime_error("Walk update failed");
        const auto triangles = std::span(scene.indices).subspan(scene.draws[scene.deform.firstDraw].firstIndex);
        auto current = raster(triangles, points, frame ? previous : points);
        if (frame)
            for (int y = 2; y < height; y += 4)
                for (int x = 2; x < width; x += 4) {
                    const auto& hit = current[std::size_t(y * width + x)];
                    if (interior(current, x, y, hit.triangle) &&
                        interior(last, int(hit.prior.x), int(hit.prior.y), hit.triangle))
                        log << '[' << x << ',' << y << ',' << hit.prior.x << ',' << hit.prior.y << "],";
                }
        last = std::move(current);
        previous = std::move(points);
    }

  public:
    std::unique_ptr<gpu::Pipeline> pipeline;
    Check(const std::filesystem::path& root, bool debug, unsigned step, std::span<const std::byte> rig)
        : route(step), cast({}, route == 2 ? stage::Skin::gpu : stage::Skin::cpu) {
        if (route == 0 || route == 3 || route == 4) {
            stream = std::make_unique<render::MeshStream>(cast.scene(), render::MeshStream::Limits{2, 2});
            moving = stream->add(render::plane(1.5f, 1.5f), {}, shift(-1));
            edited = stream->add(render::plane(1.5f, 1.5f), {}, shift(1));
            stream->flush(4096);
        } else {
            characters(rig);
        }
        const gpu::Config config{.width = width, .height = height, .shaderDirectory = root / "shaders",
                                 .debug = debug, .offscreenClear = {0, 0, 0, 1}, .repeatable = true};
        gpu::Quality quality{.photometric = true};
        quality.temporalScale = gpu::TemporalScale::native;
        quality.skinning = cast.skinning();
        if (route == 4) {
            quality.shaders = {"wave"};
            for (auto& m : cast.scene().materials) {
                m.shader = 0;
                m.displacement = .1f;
            }
        }
        pipeline = std::make_unique<gpu::Pipeline>(cast.scene(), config, quality);
        if (!stream)
            (void)cast.sync(*pipeline);
        if (route == 2) {
            constexpr gpu::RenderTarget target{.width = width, .height = height, .clearHint = {0, 0, 0, 1}};
            pipeline->setTargets(std::array{target, target});
        }
    }

    std::string draw(unsigned frame) {
        std::ostringstream log;
        log << std::setprecision(9) << '[';
        render::Perspective camera{{0, 0, 5}, {0, 0, -1}, .8f, float(width) / height, .1f, 20};
        camera.orthoHeight = height / scale;
        // The rigid and stream tests include projection jitter. The walk uses
        // an unjittered grid so both CPU poses have the same exact sample sites.
        render::ViewInput view{.camera = camera, .width = width, .height = height,
                               .sampling = render::Sampling::temporal, .jitter = bool(stream)};
        gpu::Lighting light;
        light.clear = {0, 0, 0, 1};
        gpu::Effects effects;
        effects.shadows = false;
        effects.indirect = effects.reflections = 0;
        effects.finish.debug = route == 3 && frame >= 2 ? 4 : 2;
        if (stream) {
            const float dx = route == 3 ? 3.5f : 0;
            view.camera.eye.x = float(frame) * 1.375f / scale;
            stream->move(moving, shift(-1 + float(frame) * dx / scale));
            if (route == 3 && (frame == 1 || frame == 2)) {
                // Recycle a different page at exactly the old depth.
                stream->replace(edited, render::plane(1.5f, 1.5f));
                if (stream->flush(4096).published != 1)
                    throw std::runtime_error("Mesh page was not published");
            }
            // A material can move a stationary mesh. Change both time and
            // phase so a stale value for either is visible in the velocity.
            float dy = 0;
            if (route == 4) {
                const auto lift = [](unsigned i) { return .1f * std::sin(.4f - .15f * float(i)); };
                view.time = float(frame) / 30;
                for (auto& m : cast.scene().materials)
                    m.parameters = {.1f, 0, 3, .4f - .05f * float(frame)};
                if (frame)
                    dy = (lift(frame) - lift(frame - 1)) * scale;
            }
            if (frame == 1 || (route == 4 && frame))
                for (int y = 170; y < 370; y += 4)
                    for (int x = 180; x < 380; x += 4)
                        log << '[' << x << ',' << y << ',' << float(x) + .5f + 1.375f - dx << ',' << float(y) + .5f + dy << "],";
            pipeline->draw(view, light, effects, stream->policy());
        } else {
            walk(frame, log);
            if (route == 2) {
                auto other = view;
                other.cut = true; // This camera must not erase the next camera's previous pose.
                pipeline->renderTo(0, other, light, effects, cast.policy());
                pipeline->renderTo(1, view, light, effects, cast.policy());
                gpu::Hud hud;
                hud.target(1, {0, 0, float(width), float(height)});
                pipeline->present(hud);
            } else {
                pipeline->draw(view, light, effects, cast.policy());
            }
        }
        if (pipeline->temporalState().scale != gpu::TemporalScale::native)
            throw std::runtime_error("Velocity comparison needs native temporal resolution");
        auto json = log.str();
        if (json.back() == ',')
            json.pop_back();
        return json + ']';
    }
};
} // namespace vectorcheck
