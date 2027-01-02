// SPDX-License-Identifier: MIT
// A host with its own commands that bends two ranges, as the device guides of Direct3D 12 and WebGPU describe it. It sees
// the installed headers alone. On Windows it runs without a graphics card and compares the result with the processor.
#include <raysynapse/render/bend.hpp>
#ifdef __EMSCRIPTEN__
#include <raysynapse/device/webgpu/bend.hpp>
#else
#include <raysynapse/device/d3d12/bend.hpp>
#include <cstdio>
#endif
#include <vector>

namespace {
using namespace raysynapse;
constexpr std::size_t VERTEX = sizeof(render::Vertex);

#ifdef __EMSCRIPTEN__
struct Host {
    webgpu::BendPass bends;
    void start(const webgpu::Device& device, const wgpu::ShaderModule& module, std::span<const render::Vertex> pose) {
        bends.create(device, device.GetQueue(), module, pose, pose.size(), 2);
    }
    void draw(const webgpu::Device& device, const wgpu::Buffer& scene, const render::BendProfile& one, const render::BendProfile& other) const {
        const auto queue = device.GetQueue();
        const auto encoder = device.CreateCommandEncoder();
        bends.encode(queue, encoder, scene, 0, 4 * VERTEX, one);
        bends.encode(queue, encoder, scene, 1, (4 + one.count) * VERTEX, other);
        const auto commands = encoder.Finish();
        queue.Submit(1, &commands);
    }
};
#else
using namespace raysynapse::gpu::d3d12;

bool equal(glm::vec4 a, glm::vec4 b) { return glm::length(a - b) < 2e-5f * (1 + glm::length(b)); }

// The posed vertices that a frame leaves in the buffer, against the same field on the processor.
bool same(std::span<const render::Vertex> made, std::span<const render::Vertex> pose, const render::Bend& now, const render::Bend& last) {
    std::vector<render::Vertex> wanted(pose.begin(), pose.end());
    for (auto& one : wanted)
        one.color.w = render::Bend::pack(one.color), one.position = last.point(one.position);
    now.apply(pose, wanted);
    for (std::size_t i = 0; i < pose.size(); ++i)
        if (!equal(glm::vec4(made[i].position, 0), glm::vec4(wanted[i].position, 0)) || !equal(glm::vec4(made[i].normal, 0), glm::vec4(wanted[i].normal, 0)) ||
            made[i].uv != pose[i].uv || !equal(made[i].tangent, wanted[i].tangent) || !equal(glm::vec4(glm::vec3(made[i].color), 0), glm::vec4(glm::vec3(wanted[i].color), 0)) ||
            made[i].color.w != wanted[i].color.w)
            return false;
    return true;
}

int run(const std::filesystem::path& shaders, bool validate) {
    Context context({.validate = validate, .software = true});
    std::vector<render::Vertex> pose(300);
    for (std::size_t i = 0; i < pose.size(); ++i) {
        const float at = float(i) / 299;
        pose[i].position = {.3f * at, 1.2f * at - .6f, .1f - .2f * at};
        pose[i].normal = glm::normalize(glm::vec3(1, at, .5f));
        pose[i].uv = {at, 1 - at};
        pose[i].tangent = {glm::normalize(glm::vec3(-at, 1, .2f)), i % 2 ? 1.f : -1.f};
        pose[i].color = {at, .5f, 1 - at, 1};
    }
    BendPass first;
    first.create(context, shaders, pose, 200);
    const BendPass bends = first;
    render::Bend last{.pivotScale = {0, .1f, 0, .7f}, .reach = {2, -3, .4f, .12f}, .top = {.08f, -.04f, .03f, 0}, .bottom = {-.04f, .06f, 0, .02f}, .collar = .018f};
    const auto scene = context.buffer(304 * VERTEX, D3D12_RESOURCE_STATE_COMMON, D3D12_HEAP_TYPE_DEFAULT, L"Host vertices");
    const auto result = context.buffer(300 * VERTEX, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_HEAP_TYPE_READBACK, L"Bent vertices");
    for (const float turn : {.02f, -.05f, .07f}) {
        auto now = last;
        now.top.x = turn, now.bottom.y = -turn;
        auto one = render::BendProfile::pose(now, last, 200), other = render::BendProfile::pose(now, last, 100);
        other.inputBase = 200, other.outputBase = 60;
        const auto allocator = context.allocator();
        const auto list = context.commandList(*allocator.Get());
        bends.encode(*list.Get(), *scene.Get(), 4 * VERTEX, one, false);
        bends.encode(*list.Get(), *scene.Get(), 204 * VERTEX, other, true);
        transition(*list.Get(), *scene.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_COPY_SOURCE);
        list->CopyBufferRegion(result.Get(), 0, scene.Get(), 4 * VERTEX, 300 * VERTEX);
        context.wait(context.submit(*list.Get()));
        const Mapping mapped(*result.Get(), {0, 300 * VERTEX});
        if (!same({reinterpret_cast<const render::Vertex*>(mapped.data()), 300}, pose, now, last))
            return std::puts("The bent vertices differ from those of the processor"), 1;
        last = now;
    }
    context.diagnostics();
    std::printf("A host bends two ranges in three frames%s\n", validate ? ", with the debug layer" : "");
    return 0;
}
#endif
} // namespace

#ifdef __EMSCRIPTEN__
int main() {
    // Keep both calls in the link without opening a device.
    auto volatile start = &Host::start;
    auto volatile draw = &Host::draw;
    return !start || !draw;
}
#else
int main(int argc, char** argv) try {
    return run(argc > 1 ? argv[1] : "shaders", argc > 2 && std::string_view(argv[2]) == "--debug");
} catch (const std::exception& issue) {
    std::fprintf(stderr, "%s\n", issue.what());
    return 1;
}
#endif
