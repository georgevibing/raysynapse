#include "encode.hpp"
#include "renderer.hpp"
#include <array>
#include <stdexcept>

using namespace engine::render;
int main() {
    Scene s;
    s.materials.resize(2);
    s.materials[1].unlit = true;
    s.indices.resize(9);
    s.nodes.resize(8);
    for (unsigned i = 0; i != 8; ++i)
        s.draws.push_back({i, i >= 6 ? 1u : 0u, i < 4 ? 0u : 3u, i == 5 ? 6u : 3u, {-1, -1, 0}, {1, 1, 0}});
    s.nodes[2].visible = false;
    s.instanceRuns = true;
    Renderer<> r(s);
    const auto& frame =
        r.prepare({.camera = {{0, 0, 3}, {0, 0, -1}, 1.f, 1.f, .1f, 10.f}, .width = 64, .height = 64});
    if (frame.instances[0].detail.w != 0 || frame.instances[6].detail.w != 1)
        return 2;
    auto check = [&](std::span<const unsigned> ids, bool enabled, unsigned expected) {
        size_t cursor = 0;
        unsigned bound = UINT32_MAX, calls = 0;
        encodeInstances(
            s.draws, ids, enabled, [&](unsigned, unsigned material) { bound = material; },
            [&](unsigned id, unsigned first, unsigned count, unsigned copies) {
                ++calls;
                for (unsigned i = 0; i < copies; ++i) {
                    if (cursor >= ids.size() || ids[cursor++] != id + i)
                        throw std::runtime_error("Run changed instance order");
                    const auto& d = s.draws.at(id + i);
                    if (d.material != bound || d.firstIndex != first || d.indexCount != count)
                        throw std::runtime_error("Mixed geometry or materials");
                }
            });
        if (cursor != ids.size() || calls != expected)
            throw std::runtime_error("Unexpected instance count");
    };
    check({}, true, 0);
    check(frame.opaque, true, 5);
    Scene control = s;
    control.instanceRuns = false;
    control.preserveOpaqueOrder = true;
    control.nodes[0].world[3].z = -1.f;
    Renderer<> reference(control);
    const auto& ordered = reference.prepare(
        {.camera = {{0, 0, 3}, {0, 0, -1}, 1.f, 1.f, .1f, 10.f}, .width = 64, .height = 64});
    if (ordered.opaque != frame.opaque)
        return 3;
    check(ordered.opaque, false, 7);
    check(frame.opaque, false, 7);
    check(std::array{7u, 6u, 0u, 1u, 1u}, true, 4);
    try {
        check(std::array{7u, 8u}, true, 1);
    } catch (const std::out_of_range&) {
        return 0;
    }
    return 1;
}
