#include <raysynapse/animation/import.hpp>
#include <raysynapse/render/fx-runtime.hpp>

#include <charconv>
#include <cmath>
#include <cstddef>
#include <iostream>
#include <span>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace anim = raysynapse::animation;
namespace fx = raysynapse::render::fx;
using V = glm::vec3;
using Mesh = std::vector<fx::Triangle>;

unsigned number(std::string_view input) {
    unsigned n = 0;
    auto last = input.data() + input.size();
    auto result = std::from_chars(input.data(), last, n);
    if (result.ec != std::errc{} || result.ptr != last)
        throw std::invalid_argument("Use a nonnegative clip and tick index");
    return n;
}

int main(int argc, char** argv) try {
    if (argc == 2 && std::string_view(argv[1]) == "--help") {
        std::cout << "Usage: moving-contact-rig path.rig clipIndex tickIndex\n";
        return 0;
    }
    if (argc != 4)
        throw std::invalid_argument("Usage: moving-contact-rig path.rig clipIndex tickIndex");
    const auto clip = number(argv[2]), tick = number(argv[3]);
    raysynapse::render::Scene scene;
    const auto actor = anim::appendActor(scene, argv[1]);
    const auto& rig = actor.rig;
    if (scene.indices.empty() || scene.indices.size() % 3 || scene.indices.size() / 3 > 65536)
        throw std::invalid_argument("Supply a rig with 1 to 65536 indexed triangles");
    anim::Player player;
    if (clip >= rig.clips.size() || !player.bind(rig) || !player.play(int(clip), false))
        throw std::runtime_error("Cannot play this clip");
    if ((tick + 1.) / fx::ticksPerSecond > rig.clips[clip].duration)
        throw std::runtime_error("The tick must fit inside the clip");
    const auto pose = [&](double fraction) {
        auto v = rig.vertices;
        if (!player.seek((tick + fraction) / fx::ticksPerSecond) || !player.skin(v))
            throw std::runtime_error("Cannot sample the pose");
        return v;
    };
    const auto a = pose(0), mid = pose(.5), b = pose(1);
    // Place a stationary sphere just beyond the vertex with the largest
    // observed departure from its chord. Another face may reach it first.
    std::size_t pick = 0;
    glm::dvec3 gap{};
    for (std::size_t i = 0; i < mid.size(); i++) {
        const auto g =
            glm::dvec3(mid[i].position) - .5 * (glm::dvec3(a[i].position) + glm::dvec3(b[i].position));
        if (glm::length(g) > glm::length(gap)) {
            gap = g;
            pick = i;
        }
    }
    const auto error = glm::length(gap);
    std::cout << rig.clips[clip].name << " at " << (tick + .5) / fx::ticksPerSecond
              << " s, largest midpoint gap " << error * 1000 << " mm on vertex " << pick << "\n";
    if (error < 1.e-8) {
        std::cout << "No measurable bend at this midpoint. Try another tick.\n";
        return 0;
    }
    const auto normal = V(gap / error);
    constexpr float radius = .00035f;
    const V centre = mid[pick].position + normal * radius * .5f;
    std::cout << "position " << centre.x << "," << centre.y << "," << centre.z << "\n";
    const auto gather = [&](const auto& vertices) {
        Mesh mesh;
        const auto point = [&](std::size_t i) {
            return vertices.at(scene.indices.at(i) - actor.firstVertex).position;
        };
        for (std::size_t i = 0; i < scene.indices.size(); i += 3)
            mesh.push_back({point(i), point(i + 1), point(i + 2)});
        return mesh;
    };
    // Omit any face collapsed at a sampled pose, preserving identical
    // topology for every sweep. This preprocessing is specific to the probe.
    constexpr unsigned samples = 64;
    std::vector<Mesh> meshes;
    std::vector<bool> valid(scene.indices.size() / 3, true);
    for (unsigned j = 0; j <= samples; ++j) {
        meshes.push_back(gather(pose(double(j) / samples)));
        for (std::size_t i = 0; i < valid.size(); ++i) {
            const auto& t = meshes.back()[i];
            using D = glm::dvec3;
            if (glm::length(glm::cross(D(t.b) - D(t.a), D(t.c) - D(t.a))) < 1.e-12)
                valid[i] = false;
        }
    }
    for (auto& mesh : meshes) {
        std::size_t count = 0;
        for (std::size_t i = 0; i < valid.size(); ++i)
            if (valid[i])
                mesh[count++] = mesh[i];
        mesh.resize(count);
    }
    const auto faces = static_cast<unsigned>(meshes[0].size());
    if (!faces)
        throw std::runtime_error("No triangle remained valid at every pose");
    std::cout << faces << " of " << valid.size() << " faces\n";
    // Re-run the first contact one simple sweep at a time. This is possible
    // here because the particle stays still until touched. Geometry only,
    // never use these shortened sweeps to predict the response velocity.
    const auto reference = [&](unsigned intervals) {
        const unsigned stride = samples / intervals;
        for (unsigned j = 0; j < samples; j += stride) {
            fx::World w({.particles = 1, .events = 1, .triangles = faces});
            w.setMovingCollider(meshes[j], meshes[j + stride]);
            w.emit({.radius = radius}, fx::Burst{.position = centre});
            w.step();
            if (!w.events().empty())
                return (j + stride * double(w.events()[0].tickFraction)) / samples;
        }
        return 2.;
    };
    const auto full = reference(samples);
    for (unsigned n : {1u, 2u, 4u, 8u, 16u, 32u}) {
        std::vector<std::span<const fx::Triangle>> poses;
        for (unsigned j = 0; j <= samples; j += samples / n)
            poses.push_back(meshes[j]);
        const auto run = [&]() {
            fx::World w({.particles = 1, .events = 4, .triangles = faces, .motionSegments = n});
            if (n == 1)
                w.setMovingCollider(poses.front(), poses.back());
            else
                w.setSampledCollider(poses);
            w.emit({.radius = radius}, fx::Burst{.position = centre});
            w.step();
            return std::vector<fx::ParticleEvent>(w.events().begin(), w.events().end());
        };
        const auto hits = run();
        if (hits != run())
            throw std::runtime_error("Replay changed contact events");
        const auto fraction = hits.empty() ? 2. : double(hits.front().tickFraction);
        if (n == 32 && std::abs(reference(n) - fraction) > 1.e-6)
            throw std::runtime_error("Joined intervals disagree with individual sweeps");
        std::cout << n << (n == 1 ? " segment" : " segments");
        if (hits.empty())
            std::cout << ", miss";
        else {
            std::cout << ", first hit at " << fraction << " of a tick";
            if (full <= 1.)
                std::cout << ", delta from 64 sweeps " << (fraction - full) * 1.e6 / fx::ticksPerSecond
                          << " us";
        }
        std::cout << '\n';
    }
    if (full <= 1.)
        std::cout << "64-sweep reference " << full << " of a tick\n";
    else
        std::cout << "64-sweep reference missed\n";
} catch (const std::exception& e) {
    std::cerr << e.what() << "\n";
    return 1;
}
