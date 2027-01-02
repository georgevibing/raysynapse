// SPDX-License-Identifier: MIT
// Exercise both portable FSR layouts without a camera, window or scene.
#include "effects.hpp"
#include "upscale-part.hpp"
#include "../passes/fsr31.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <glm/gtc/packing.hpp>
#include <string_view>

namespace {
namespace gpu = raysynapse::gpu;
namespace vk = gpu::vk;
namespace up = gpu::upscaling;
namespace fsr = gpu::passes::reconstruction;
using Tier = gpu::UpscaleFormatTier;
using Samples = std::vector<uint16_t>;
using Series = std::vector<Samples>;

void require(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}
void reject(auto call) {
    try {
        call();
    } catch (const std::invalid_argument&) {
        return;
    }
    throw std::runtime_error("Expected an FSR input rejection");
}
VkImageMemoryBarrier transition(const vk::Image& image, VkImageLayout from, VkImageLayout to,
                                VkAccessFlags src, VkAccessFlags dst) {
    VkImageMemoryBarrier change{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    change.srcAccessMask = src;
    change.dstAccessMask = dst;
    change.oldLayout = from;
    change.newLayout = to;
    change.srcQueueFamilyIndex = change.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    change.image = image.image;
    const VkImageAspectFlags aspect =
        image.format == VK_FORMAT_D32_SFLOAT ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
    change.subresourceRange = {aspect, 0, 1, 0, 1};
    return change;
}
VkBufferImageCopy copy(const vk::Image& image) {
    const VkImageAspectFlags aspect =
        image.format == VK_FORMAT_D32_SFLOAT ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
    return {0, 0, 0, {aspect, 0, 0, 1}, {}, {image.extent.width, image.extent.height, 1}};
}
constexpr auto transfer = VK_PIPELINE_STAGE_TRANSFER_BIT;
constexpr auto compute = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
constexpr auto destination = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
constexpr auto sampled = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

struct Upscaler {
    vk::Context& context;
    vk::EffectContext gpu;
    fsr::Programs<vk::EffectContext> programs;
    fsr::View<vk::EffectContext> view;
    unsigned flight = 0;
    Upscaler(vk::Context& owner, Tier tier, const std::filesystem::path& directory) : context(owner), gpu(owner, directory) {
        programs.create(gpu, tier);
        require(programs.state(gpu) == gpu::rhi::Compiled::ready, "Unprepared FSR programs");
    }
};

void rectangle(Upscaler& work, VkExtent2D r, VkExtent2D d, Series& series) {
    auto& context = work.context;
    auto& view = work.view;
    const up::Extent render{r.width, r.height}, output{d.width, d.height};
    work.gpu.begin(work.flight);
    require(view.prepare(work.gpu, work.programs, render, output) == gpu::rhi::Fit::yes, "FSR memory refused");
    view.accept(work.gpu);
    reject([&] { (void)view.prepare(work.gpu, work.programs, {63, r.height}, output); });
    require(view.render() == render && view.output() == output, "Refused resize dropped FSR resources");
    constexpr auto input = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    vk::Image color(context, r, vk::hdr, input), motion(context, d, vk::hdr, input),
        depth(context, d, VK_FORMAT_D32_SFLOAT, input, VK_IMAGE_ASPECT_DEPTH_BIT),
        masks(context, d, VK_FORMAT_R8G8_UNORM, input),
        result(context, d, vk::hdr,
               VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
    const auto lent = [&](const vk::Image& image) { return vk::EffectContext::Lent{work.gpu.source(image)}; };
    const auto colorLent = lent(color), depthLent = lent(depth), motionLent = lent(motion), masksLent = lent(masks);
    const vk::EffectContext::Lent resultLent{work.gpu.source(result), true, result.image};

    const auto area = r.width * r.height;
    std::vector<uint64_t> texels(area);
    vk::Buffer upload(context, 8ull * area, VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
    vk::Buffer capture(context, 8ull * d.width * d.height, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    const std::array images{&color, &motion, &depth, &masks};
    std::array<VkImageMemoryBarrier, 4> toUpload{}, toCompute{};
    for (unsigned i = 0; i < images.size(); ++i) {
        toUpload[i] =
            transition(*images[i], VK_IMAGE_LAYOUT_UNDEFINED, destination, 0, VK_ACCESS_TRANSFER_WRITE_BIT);
        toCompute[i] = transition(*images[i], destination, sampled, VK_ACCESS_TRANSFER_WRITE_BIT,
                                  VK_ACCESS_SHADER_READ_BIT);
    }
    const auto read = transition(result, sampled, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                 VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT);
    const auto src = copy(color), dst = copy(result);
    const VkMemoryBarrier host{VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, VK_ACCESS_TRANSFER_WRITE_BIT,
                               VK_ACCESS_HOST_READ_BIT};
    for (unsigned frame = 0; frame < 3; ++frame) {
        const bool reversed = frame == 2;
        for (unsigned i = 0; i < area; ++i) {
            const bool red = (i % r.width < r.width / 2 + frame) != reversed;
            const auto rgb = red ? glm::vec4(.75f, .25f, .125f, 1) : glm::vec4(.125f, .25f, .75f, 1);
            texels[i] = glm::packHalf4x16(rgb);
        }
        upload.write(texels.data(), size_t(upload.size));
        up::fsr31::Constants c;
        c.deviceToViewDepth = {reversed ? 0.f : 1.f, reversed ? 1.f : -1.f, 1, .75f};
        c.tanHalfFov = 1;
        c.invertedDepth = reversed;
        c.jitter = frame == 1 ? std::array<float, 2>{.25f, -.25f} : std::array<float, 2>{};
        c.deltaTime = 1.f / 60;
        if (reversed)
            view.reset();
        const auto record = [&] {
            auto cmd = context.begin();
            vkCmdPipelineBarrier(cmd, compute, transfer, 0, 0, nullptr, 0, nullptr, 4, toUpload.data());
            vkCmdCopyBufferToImage(cmd, upload.buffer, color.image, destination, 1, &src);
            const VkClearColorValue velocity{{frame == 1 ? -1.f / r.width : 0.f, 0, 0, 0}};
            const VkClearColorValue mask{{.125f, .25f, 0, 0}};
            const VkClearDepthStencilValue z{.5f, 0};
            vkCmdClearColorImage(cmd, motion.image, destination, &velocity, 1, &toUpload[1].subresourceRange);
            vkCmdClearDepthStencilImage(cmd, depth.image, destination, &z, 1, &toUpload[2].subresourceRange);
            vkCmdClearColorImage(cmd, masks.image, destination, &mask, 1, &toUpload[3].subresourceRange);
            vkCmdPipelineBarrier(cmd, transfer, compute, 0, 0, nullptr, 0, nullptr, 4, toCompute.data());
            work.gpu.begin(work.flight);
            work.gpu.open();
            vk::EffectContext::Recorder recorder(cmd);
            reject([&] { (void)view.record(work.gpu, recorder, work.programs, {colorLent, depthLent, motionLent, masksLent, motionLent, output}, c); });
            (void)view.record(work.gpu, recorder, work.programs, {colorLent, depthLent, motionLent, masksLent, resultLent, output}, c);
            return cmd;
        };
        // Abandon an initial recording. A stale parity/layout commit would
        // skip first-use initialization when the actual submission follows.
        if (frame == 0) {
            record();
            require(view.discarded(view.pending()), "Abandoned FSR recording kept its ticket");
        }
        const auto cmd = record();
        vkCmdPipelineBarrier(cmd, compute, transfer, 0, 0, nullptr, 0, nullptr, 1, &read);
        vkCmdCopyImageToBuffer(cmd, result.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, capture.buffer, 1,
                               &dst);
        vkCmdPipelineBarrier(cmd, transfer, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &host, 0, nullptr, 0, nullptr);
        context.submit();
        work.gpu.submitted(context.submittedSerial());
        require(view.submitted(view.pending()), "Submitted FSR recording lost its ticket");
        work.flight = (work.flight + 1) % vk::EffectContext::flights;
        context.wait();
        auto& pixels = series.emplace_back(size_t(capture.size / 2));
        capture.read(pixels.data(), size_t(capture.size));
        for (size_t i = 0; i < pixels.size(); ++i) {
            const float value = glm::unpackHalf1x16(pixels[i]);
            require(std::isfinite(value), "Nonfinite FSR output");
            if (i % 4 == 3)
                require(value == 2.f, "Incorrect FSR axial depth");
        }
        for (unsigned side = 0; side < 2; ++side) {
            const auto index = 4 * ((d.height / 2) * d.width + (1 + 2 * side) * d.width / 4);
            const auto red = glm::unpackHalf1x16(pixels[index]);
            const auto blue = glm::unpackHalf1x16(pixels[index + 2]);
            require((bool(side) == reversed ? red - blue : blue - red) > .5f,
                    "FSR did not retain the two coloured regions");
        }
    }
    std::printf("FSR %s %ux%u to %ux%u, cold/retry/warm/cut passed\n",
                work.programs.tier() == Tier::narrow ? "narrow" : "wide", r.width, r.height, d.width, d.height);
}

Series run(vk::Context& context, Tier tier, const std::filesystem::path& directory) {
    Upscaler work(context, tier, directory);
    require(!work.view, "Unprepared FSR already owns history");
    Series result;
    // Both sides of the global SPD reduction cutoff. Odd sizes exercise
    // partial dispatches, floor-divided mip levels and the packed lock tail.
    rectangle(work, {95, 65}, {143, 97}, result);
    rectangle(work, {129, 87}, {193, 131}, result);
    work.view.release(work.gpu);
    return result;
}
} // namespace

int main(int argc, char** argv) try {
    gpu::Config config{.width = 1, .height = 1};
    if (argc < 2)
        throw std::invalid_argument("Supply a shader directory, optionally --software and --debug");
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
    std::printf("Vulkan FSR 3.1 on %s\n", context.properties.deviceName);
    const auto tier = vk::upscaleTier(context);
    const auto limits = vk::upscaleLimits(context);
    if (const auto failed = up::portableLimit({129, 87}, {193, 131}, tier, limits)) {
        const auto why = up::limitDetail(*failed, {129, 87}, {193, 131});
        std::printf("Skipped FSR compute. %s\n", why.c_str());
        return 77;
    }
    const auto wide = run(context, Tier::wide, argv[1]);
    if (tier == Tier::narrow) {
        const auto narrow = run(context, tier, argv[1]);
        float worst = 0;
        for (size_t frame = 0; frame < wide.size(); ++frame)
            for (size_t i = 0; i < wide[frame].size(); ++i)
                worst = std::max(worst, std::abs(glm::unpackHalf1x16(wide[frame][i]) -
                                                 glm::unpackHalf1x16(narrow[frame][i])));
        std::printf("Maximum wide/narrow difference %.9g\n", double(worst));
        require(worst <= 1.f / 1024, "Wide and narrow FSR disagree");
    } else
        std::puts("Skipped narrow FSR. Extended storage image support is unavailable");
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr, "Vulkan FSR format test failed. %s\n", error.what());
    return 1;
}
