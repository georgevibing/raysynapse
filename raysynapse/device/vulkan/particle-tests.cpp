// SPDX-License-Identifier: MIT
// Mirrored controls from tools/particle-batch. No window, engine-wide
// Pipeline or client geometry is needed for the standalone simulation.
#include "particles.hpp"
#include "graphics.hpp"

#include <algorithm>
#include <bit>
#include <cstdio>
#include <cstring>
#include <limits>
#include <string_view>

namespace {
namespace gpu = raysynapse::gpu;
namespace vk = gpu::vk;
namespace px = raysynapse::device::particles;
using Path = std::filesystem::path;

void require(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}

template <class Error = std::invalid_argument> void reject(auto invoke) {
    try {
        invoke();
    } catch (const Error&) {
        return;
    }
    throw std::runtime_error("Expected particle input rejection");
}

px::Particle drop(float z) {
    return {{0, 0, z, 0}, {0, 0, 0, 1}, {0, 0, z, .125f}, {1, 0, 0, 1}};
}

void ordering(vk::Context& context, const Path& shaders, unsigned count) {
    vk::ParticleBatch batch(context, shaders, count);
    reject([&] { batch.run({.active = count + 1}); });
    reject([&] { batch.run({.steps = 9}); });
    reject([&] { batch.run({.forward = {0, 0, 0}}); });
    reject([&] { batch.run({.nearDepth = 3, .farDepth = 2}); });
    reject([&] { batch.run({.vertices = 0}); });
    reject([&] { batch.run({.flow = vk::ParticleFlow{}}); });
    reject([&] { batch.setInteractions(); });
    reject<std::logic_error>([&] { (void)batch.readback(); });
    require(!batch.run({.steps = 0}) && !batch.tick() && !batch.ready(), "Invalid state change");
    if (!count) {
        require(!batch.run() && !batch.ready(), "Empty dispatch");
        return;
    }
    std::vector<px::Particle> loaded(count);
    for (unsigned i = 0; i < count; ++i) {
        loaded[i] = drop(float(i * 19 % 17) - 8);
        if (i % 13 == 12)
            loaded[i].positionAge[3] = -1;
    }
    batch.load(loaded);
    for (float sign : {1.f, -1.f}) {
        require(
            batch.run({.steps = 0, .forward = {0, 0, sign}, .nearDepth = 1, .farDepth = 7, .vertices = 3}),
            "Missing paused sort");
        const auto result = batch.readback();
        const auto depth = [&](unsigned i) { return sign * loaded[i].positionAge[2]; };
        const auto visible = [&](unsigned i) {
            return loaded[i].positionAge[3] >= 0 && depth(i) > 1 && depth(i) <= 7;
        };
        std::vector<unsigned> reference;
        for (unsigned i = 0; i < count; ++i)
            if (visible(i))
                reference.push_back(i);
        std::stable_sort(reference.begin(), reference.end(),
                         [&](unsigned i, unsigned j) { return depth(i) > depth(j); });
        const auto& args = result.arguments;
        require(args.vertexCount == 3 && args.instanceCount == reference.size() && !args.firstVertex &&
                    !args.firstInstance,
                "Indirect arguments");
        for (unsigned i = 0; i < count; ++i)
            if (!visible(i))
                reference.push_back(i);
        require(result.pool.size() == count && result.order.size() == count && result.events.empty(),
                "Snapshot size");
        for (unsigned i = 0; i < count; ++i) {
            const auto slot = reference[i];
            const auto key = visible(slot) ? ~std::bit_cast<uint32_t>(depth(slot)) : UINT32_MAX;
            require(result.order[i][0] == key && result.order[i][1] == slot, "Unstable particle order");
        }
        require(batch.tick() == 1 &&
                    !std::memcmp(result.pool.data(), loaded.data(), loaded.size() * sizeof(px::Particle)),
                "Paused state mutation");
    }
    std::printf("Stable two-camera order for %u particles\n", count);
}

void replay(vk::Context& context, const Path& shaders) {
    vk::ParticleBatch batch(context, shaders, 129, .125f);
    vk::ParticleInput input{.steps = 8, .seed = 17, .rate = 8};
    input.source.centreRadius = {0, 0, 4, .25f};
    input.source.spreadLifetime = {.5f, 0, .5f, 2};
    input.source.launchDrag = {0, 1, 0, 0};
    input.source.style = {.2f, .4f, .7f, 1};
    batch.run(input);
    const auto first = batch.readback();
    require(batch.tick() == 8 && first.pool[0].positionAge[1] == .875f &&
                first.pool[0].style == input.source.style,
            "Missing simulation steps");
    batch.reset();
    require(!batch.tick() && !batch.ready(), "Reset kept indirect draw");
    input.steps = 1;
    for (unsigned i = 0; i < 8; ++i)
        batch.run(input);
    const auto after = batch.readback();
    require(after.order == first.order &&
                !std::memcmp(first.pool.data(), after.pool.data(), first.pool.size() * sizeof(px::Particle)),
            "Eight-step replay mismatch");
    auto invalid = drop(1);
    invalid.style[1] = std::numeric_limits<float>::quiet_NaN();
    reject([&] { batch.load({&invalid, 1}); });
    reject([&] { batch.run({.rate = -1}); });
    require(batch.ready() && batch.tick() == 8, "Rejected update mutated state");
    batch.run({.steps = 8});
    batch.run({.steps = 8});
    require(batch.readback().arguments.instanceCount == 0, "Expired pool still drawing");
}

void flow(vk::Context& context, const Path& shaders) {
    vk::ParticleBatch batch(context, shaders, 3, .125f);
    std::array<px::Vec4, 8> cells;
    cells.fill({4, 0, 0, 0});
    auto velocity = std::make_shared<vk::Buffer>(context, sizeof(cells), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    velocity->write(cells.data(), sizeof(cells));
    vk::ParticleInput input{.steps = 2,
                            .active = 1,
                            .rate = 8,
                            .floorContact = true,
                            .flow = vk::ParticleFlow{velocity, {2, 2, 2}, {}, 1}};
    input.source.centreRadius = {1, 1, 1, .5f};
    input.source.launchDrag = {0, -2, 0, 1};
    input.motion.floorHeight = .5f;
    input.motion.restitution = .5f;
    auto bad = input;
    bad.flow->grid[0] = 3;
    reject([&] { batch.run(bad); });
    bad = input;
    bad.flow->buffer = std::make_shared<vk::Buffer>(context, sizeof(cells), VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
    reject([&] { batch.run(bad); });
    batch.run(input);
    input.flow.reset();
    velocity.reset();
    const auto records = batch.readback();
    const auto& p = records.pool.front();
    const auto decay = std::exp(-.125f);
    require(std::abs(p.velocityLife[0] - 4 * (1 - decay)) < .00001f &&
                std::abs(p.velocityLife[1] - decay) < .00001f && p.positionAge[1] == 1 &&
                records.pool[1].positionAge[3] < 0 && records.pool[2].positionAge[3] < 0,
            "Flow or floor");
    batch.run({.active = 0});
    require(!batch.readback().arguments.instanceCount, "Active cutoff");
}

void contacts(vk::Context& context, const Path& shaders) {
    vk::ParticleBatch batch(context, shaders, 6, .125f, true, 1, true);
    const std::array before{px::Triangle{{-2, -1, -2}, {2, -1, -2}, {0, -1, 2}}};
    const std::array after{px::Triangle{{-1.75f, 1, -2}, {2.25f, 1, -2}, {.25f, 1, 2}}};
    const std::array burst{px::Child{.trigger = px::Trigger::impact, .radius = .0625f, .minImpactSpeed = 15}};
    const std::array loaded{drop(0)};
    reject([&] { batch.setMovingCollider(before, after); });
    batch.setInteractions(before, burst, .5f);
    batch.load(loaded);
    batch.setMovingCollider(before, after);
    batch.run({.steps = 0});
    require(batch.tick() == 1 && batch.ready() && batch.roots() == 3 && batch.eventCounters(),
            "Pause consumed a pose");
    reject([&] { batch.load(std::array<px::Particle, 4>{}); });
    reject([&] { batch.setInteractions(std::array{before[0], after[0]}); });
    reject([&] { batch.setMovingCollider(before, std::array<px::Triangle, 1>{}); });
    vk::ParticleInput input;
    input.motion.restitution = .5f;
    batch.run(input);
    const auto hit = batch.readback();
    require(hit.events.size() == 12 && hit.events[0][1] == 1 &&
                std::bit_cast<px::Vec4>(hit.events[6]) == px::Vec4{.4375f, 2, 16, 0} &&
                hit.pool[0].positionAge[0] == .0703125f && hit.pool[0].positionAge[1] == 1.6875f &&
                hit.pool[0].velocityLife[0] == 1 && hit.pool[0].velocityLife[1] == 24 &&
                hit.pool[3].positionAge[0] == .140625f && hit.pool[3].positionAge[1] == 1.0625f,
            "Moving contact and child emission");
    batch.run(input);
    const auto second = batch.readback();
    require(std::bit_cast<px::Vec4>(second.events[6])[0] == -1 && second.pool[0].positionAge[1] == 4.6875f,
            "Stale motion");
    batch.setMovingCollider(before, after);
    batch.load(loaded);
    input.steps = 2;
    batch.run(input);
    const auto replayed = batch.readback();
    require(replayed.events == second.events && !std::memcmp(replayed.pool.data(), second.pool.data(),
                                                             second.pool.size() * sizeof(px::Particle)),
            "Moving pose replay");
    batch.setInteractions();
    require(!batch.ready() && !batch.tick() && batch.roots() == 6 && !batch.eventCounters(),
            "Interaction reset");
}

void indirect(vk::Context& context, const Path& shaders) {
    const auto device = context.device;
    vk::ParticleBatch batch(context, shaders, 129);
    std::array points{drop(2), drop(5), drop(-1)};
    points[0].style = {0, 1, 0, 1};
    batch.load(points);
    batch.run({.steps = 0, .vertices = 3});
    constexpr VkExtent2D extent{1, 1};
    vk::Image pixel(context, extent, vk::output,
                    VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
    const auto pass = vk::colorPass(device, VK_FORMAT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    const auto framebuffer = vk::framebuffer(device, pass, extent, {&pixel.view, 1});
    constexpr auto storage = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    const auto bindings = vk::descriptorLayout(
        device, {{0, storage, VK_SHADER_STAGE_VERTEX_BIT}, {1, storage, VK_SHADER_STAGE_VERTEX_BIT}});
    const auto layout = vk::pipelineLayout(device, {bindings});
    const auto pool = vk::descriptorPool(device, 1, {{storage, 2}});
    const auto set = vk::allocate(device, pool, bindings);
    batch.bind(set, 0, 1);
    const auto vs = vk::shader(device, shaders / "particle-test-vs.spv");
    const auto ps = vk::shader(device, shaders / "particle-test-ps.spv");
    const auto program = vk::graphics(context, {.pass = pass,
                                               .layout = layout,
                                               .vs = vs,
                                               .ps = ps,
                                               .mesh = false,
                                               .twoSided = true,
                                               .depth = false,
                                               .depthWrite = false});
    vk::Buffer bytes(context, 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    const auto cmd = context.begin();
    vk::beginPass(cmd, pass, framebuffer, extent, {}, false, -1);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, program);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, 1, &set, 0, nullptr);
    batch.draw(cmd);
    vkCmdEndRenderPass(cmd);
    const VkBufferImageCopy copy{0, 0, 0, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {}, {1, 1, 1}};
    vkCmdCopyImageToBuffer(cmd, pixel.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, bytes.buffer, 1, &copy);
    const VkMemoryBarrier ready{VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, VK_ACCESS_TRANSFER_WRITE_BIT,
                                VK_ACCESS_HOST_READ_BIT};
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &ready, 0,
                         nullptr, 0, nullptr);
    context.submit();
    context.wait();
    std::array<uint8_t, 4> color{};
    bytes.read(color.data(), color.size());
    require(color == std::array<uint8_t, 4>{0, 255, 0, 255}, "Indirect draw did not show nearest particle");
}
} // namespace

int main(int argc, char** argv) try {
    gpu::Config config{.width = 1, .height = 1};
    if (argc < 2)
        throw std::invalid_argument("Supply a particle shader directory, optionally --software and --debug");
    for (int i = 2; i < argc; ++i) {
        const std::string_view flag(argv[i]);
        if (flag == "--software" && !config.softwareAdapter)
            config.softwareAdapter = true;
        else if (flag == "--debug" && !config.debug)
            config.debug = true;
        else
            throw std::invalid_argument("Expected --software or --debug once each");
    }
    vk::Context context(config);
    std::printf("Vulkan particles on %s\n", context.properties.deviceName);
    const Path directory(argv[1]);
    reject([&] { vk::ParticleBatch invalid(context, directory, px::MAX_COUNT + 1); });
    reject([&] { vk::ParticleBatch invalid(context, directory, 4, .125f, false, 1, true); });
    reject([&] { vk::ParticleBatch invalid(context, directory, 4, 0.f); });
    for (unsigned count : {0u, 129u, px::MAX_COUNT})
        ordering(context, directory, count);
    replay(context, directory);
    flow(context, directory);
    contacts(context, directory);
    indirect(context, directory);
    std::puts("Particle sorting, replay, flow, contacts and indirect draw passed");
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr, "Vulkan particle test failed. %s\n", error.what());
    return 1;
}
