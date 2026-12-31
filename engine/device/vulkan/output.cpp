// SPDX-License-Identifier: MIT
#include "output.hpp"

namespace engine::gpu::vk {
namespace po = passes::output;

HdrOutput::HdrOutput(Context& ctx, VkExtent2D size) {
    const auto device = ctx.device;
    constexpr auto layout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    color = Image(ctx, size, hdr, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
    pass = colorPass(device, VK_FORMAT_UNDEFINED, layout, hdr, false, VK_SAMPLE_COUNT_1_BIT, false, false, false, false,
                     {.reused = true});
    overlay = overlayPass(device, hdr, layout);
    frame = framebuffer(device, pass, size, std::array{color.view});
    over = framebuffer(device, overlay, size, std::array{color.view});
}

OutputPass::OutputPass(Context& ctx, EffectContext& shared, const Config& config, const Quality& quality,
                       VkDescriptorSetLayout inputs, bool temporal)
    : context(ctx), effects(shared) {
    const auto d = ctx.device;
    // The meter uses a 16x16 group. Vulkan 1.1 guarantees only 128
    // invocations. Keep the manual display effects available there.
    display.create(effects, po::viewSlots, quality.openSky ? "open-sky-output-ps" : "output-ps", quality.bloomPyramid,
                   ctx.properties.limits.maxComputeWorkGroupInvocations >= 256);
    if (quality.focusBlur) {
        focus.create(effects, po::viewSlots);
        layered = overlayPass(d, hdr);
    }
    const auto shows = [&](VkImageLayout layout) {
        return colorPass(d, VK_FORMAT_UNDEFINED, layout, output, false, VK_SAMPLE_COUNT_1_BIT, false, false, false, false,
                         {.reused = true});
    };
    window = shows(VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL), target = shows(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    linear = colorPass(d, VK_FORMAT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, hdr, true, VK_SAMPLE_COUNT_1_BIT,
                       false, false, false, false, {.reused = quality.lobes && quality.screenReflections});
    constexpr auto storage = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    exposure = descriptorLayout(d, {{0, storage, VK_SHADER_STAGE_FRAGMENT_BIT}});
    pool = descriptorPool(d, po::viewSlots, {{storage, po::viewSlots}});
    for (unsigned i = 0; i < po::viewSlots; ++i) {
        const auto state = display.state(effects, i);
        exposures[i] = allocate(d, pool, exposure);
        bindBuffer(d, exposures[i], 0, {state.buffer, state.offset, state.bytes});
    }
    layout = pipelineLayout(d, {inputs, exposure});
    const std::string prefix = std::string(quality.openSky && temporal ? "open-sky-"
                                           : quality.atmosphere        ? "atmosphere-"
                                                                       : "physical-") +
                               (temporal ? "temporal-linear-" : "linear-");
    program = graphics(ctx, {.pass = linear,
                             .layout = layout,
                             .vs = shader(d, config.shaderDirectory / "resolve-vs.spv"),
                             .ps = shader(d, config.shaderDirectory /
                                                 (prefix + (quality.sceneSamples == 4 ? "resolve4-ps.spv" : "resolve-ps.spv"))),
                             .mesh = false,
                             .twoSided = true,
                             .depth = false,
                             .dual = true});
}

float OutputPass::begin(unsigned slot, float hostGain, bool cut, const Effects& settings) {
    const bool automatic = settings.exposure.mode == ExposureMode::automatic;
    if (automatic && !display.canMeter())
        throw std::invalid_argument("Automatic exposure needs at least 256 Vulkan compute invocations per group");
    return display.begin(effects, slot, hostGain, cut, automatic);
}

void OutputPass::forget(unsigned slot) {
    display.forget(effects, slot);
    if (focus.ready())
        focus.release(slot);
    views.at(slot).reset();
}

bool OutputPass::prepare(unsigned slot, const Effects& settings, detail::Constants& frame, const Image& color,
                         const std::array<Image, 2>& history, bool drops, const HdrOutput* high) {
    const po::Mapping finishing(settings, slot, high != nullptr, drops, focus.ready());
    blurred = finishing.defocused;
    if (!finishing.linear(true))
        return false;
    const auto extent = color.extent;
    display.prepare(effects, slot, finishing, frame, {extent.width, extent.height}, high ? high->headroom : 1.f,
                    high ? high->white : 1.f);
    if (blurred)
        focus.prepare(effects, slot, {extent.width, extent.height});
    // They live as long as the images of the camera, which `forget` ends for both.
    if (auto& view = views.at(slot); !view) {
        View made;
        for (unsigned i = 0; i < 2; ++i)
            made.histories[i] = framebuffer(context.device, linear, extent, std::array{picture(slot).view, history[i].view});
        made.shown = framebuffer(context.device, slot ? target : window, extent, std::array{color.view});
        view = std::move(made);
    }
    return true;
}

VkFramebuffer OutputPass::foreground(unsigned slot, VkRenderPass pass) {
    auto& frame = views.at(slot)->foreground;
    if (!frame)
        frame = framebuffer(context.device, pass, picture(slot).extent, std::array{picture(slot).view});
    return frame;
}

VkDescriptorSet OutputPass::beginLinear(VkCommandBuffer cmd, unsigned slot, unsigned write) {
    EffectContext::Recorder recorder(cmd);
    display.open(recorder, slot);
    beginPass(cmd, linear, views.at(slot)->histories[write], picture(slot).extent, {}, true, -1.f);
    return exposures[slot];
}

void OutputPass::resolve(VkCommandBuffer cmd, unsigned slot, unsigned write, VkDescriptorSet source) {
    const std::array sets{source, beginLinear(cmd, slot, write)};
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, program);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, 2, sets.data(), 0, nullptr);
    vkCmdDraw(cmd, 3, 1, 0, 0);
    vkCmdEndRenderPass(cmd);
}

void OutputPass::defocus(VkCommandBuffer cmd, unsigned slot, unsigned write, const Finish& lens, const Image& feedback) {
    const auto& sharp = picture(slot);
    EffectContext::Recorder recorder(cmd);
    focus.record(effects, recorder, slot, write,
                 detail::focusFrame(sharp.extent.width, sharp.extent.height, lens.focusDistance, lens.defocus, lens.maxBlurPixels),
                 {effects.source(sharp)}, {effects.source(feedback)}, {layered, foreground(slot, layered)});
}

void OutputPass::map(VkCommandBuffer cmd, unsigned slot, const HdrOutput* high) {
    EffectContext::Recorder recorder(cmd);
    const EffectContext::Target shown{high ? high->pass : slot ? target : window,
                                      high ? high->frame : views.at(slot)->shown};
    display.record(effects, recorder, slot, shown);
}
} // namespace engine::gpu::vk
