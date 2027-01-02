// SPDX-License-Identifier: MIT
// Check exposure, output and the host's final drawing pass.
#include "hdr-tests.hpp"
#include "test-scene.hpp"
#include "../../../render/profile.hpp"
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <stdexcept>
#include <string>
#include <system_error>
#include <utility>
#include <vector>
#ifdef __EMSCRIPTEN__
#include <webgpu/webgpu.h>
#elif !defined(RAYSYNAPSE_VULKAN)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <d3d12.h>
#endif

namespace {
namespace gpu = raysynapse::gpu;
namespace fs = std::filesystem;

void checkReading(const std::optional<gpu::ExposureReading>& reading, float expected) {
    if (!reading || !reading->frame || !std::isfinite(reading->metered) || !std::isfinite(reading->ev100) ||
        !std::isfinite(reading->gain) || std::abs(reading->metered - 2.f) > .02f ||
        std::abs(reading->ev100 - expected) > .02f ||
        std::abs(reading->gain - std::exp2(-expected) / 1.2f) > .005f)
        throw std::runtime_error("Expected a metered EV100 of 2 and gain for EV100 " +
                                 std::to_string(expected));
    std::printf("Metered EV100 %.3f, used %.3f, gain %.4f, frame %llu\n", reading->metered, reading->ev100,
                reading->gain, static_cast<unsigned long long>(reading->frame));
}

#ifdef RAYSYNAPSE_VULKAN
// Draw over a black HUD rectangle with a host command. The first draw
// exercises ordinary SDR resolve and the second uses the FP16 output pass.
void checkVulkanClear(gpu::Pipeline& pipeline, const gpu::Config& config, const fs::path& output) {
    struct Panel final : gpu::LastPass {
        unsigned calls = 0;
        void draw(const Frame& f) override {
            const bool high = calls != 0;
            if (!f.instance || !f.physical || !f.device || !f.queue || !f.commands || !f.pass ||
                f.width < 16 || f.height < 16 || high != f.hdr || f.white != (high ? 2.f : 1.f) ||
                f.format != uint32_t(high ? VK_FORMAT_R16G16B16A16_SFLOAT : VK_FORMAT_R8G8B8A8_UNORM))
                throw std::runtime_error("Invalid Vulkan LastPass frame");
            VkClearAttachment color{};
            color.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            color.clearValue.color.float32[1] = f.white;
            color.clearValue.color.float32[3] = 1.f;
            const VkClearRect area{{{0, 0}, {16, 16}}, 0, 1};
            vkCmdClearAttachments(f.commands, 1, &color, 1, &area);
            ++calls;
        }
    } panel;
    auto view = gpu::test::camera(config);
    gpu::Effects effects{};
    effects.lastPass = &panel;
    gpu::Hud hud;
    hud.rect({0, 0, 32, 32}, {0, 0, 0, 1});
    pipeline.setHud(hud);
    const gpu::RenderTarget feed{144, 96};
    pipeline.setTargets({&feed, 1});
    auto target = view;
    target.width = feed.width;
    target.height = feed.height;
    pipeline.renderTo(0, target, {}, effects);
    if (panel.calls)
        throw std::runtime_error("A render target invoked LastPass");
    pipeline.draw(view, {}, effects);
    pipeline.setTargets({});
    pipeline.setOutput({.hdr = gpu::Hdr::always, .paperWhite = 160});
    pipeline.draw(view, {}, effects);
    const auto path = output / "last-pass-frame.pfm";
    pipeline.capture(path);
    std::ifstream in(path, std::ios::binary);
    std::string magic;
    uint32_t width{}, height{};
    float scale{};
    if (!(in >> magic >> width >> height >> scale) || magic != "PF" || width != config.width ||
        height != config.height || in.get() != '\n')
        throw std::runtime_error("Expected a raw LastPass capture");
    // PFM stores the bottom scan line first. Read the top left pixel.
    in.seekg(std::streamoff(width) * (height - 1) * 3 * sizeof(float), std::ios::cur);
    float pixel[3]{};
    if (!in.read(reinterpret_cast<char*>(pixel), sizeof(pixel)) || panel.calls != 2 || pixel[0] != 0 ||
        pixel[1] != 2 || pixel[2] != 0)
        throw std::runtime_error("LastPass did not draw over the HUD at paper white");
    pipeline.setHud({});
    pipeline.setOutput({});
}
#endif

void check(const gpu::Config& config, const fs::path& output) {
    auto scene = gpu::test::receiverAndBlocker();
    // At 0.5 cd/m² the reflected-light meter reads log2(0.5) + 3 = 2.
    scene.nodes[0].local[0][0] = 3;
    scene.nodes[0].local[1][1] = 2;
    scene.materials[0].base = {.5f, .5f, .5f, 1};
    scene.materials[0].unlit = true;
    scene.materials[1].base = {.8f, .3f, .1f, 1};
    scene.materials[1].emissive = {2.f, .5f, .2f};
    scene.materials[1].unlit = true;
    scene.nodes[1].visible = false;
    scene.updateWorld();
    gpu::Pipeline pipeline(scene, config,
                           {.shadowResolution = 128,
                            .photometric = true,
                            .layerInspection = true,
                            .outputPass = true,
                            .bloomPyramid = true,
                            .focusBlur = true});
    std::printf("SDR output on %s\n", pipeline.adapter().c_str());
    auto view = gpu::test::camera(config);
    gpu::Effects effects{.indirect = 0, .reflections = 0, .shadows = false};
    const auto draw = [&](const char* name) {
        pipeline.draw(view, {}, effects);
        pipeline.capture(output / (std::string("output-") + name + ".png"));
    };
    if (pipeline.exposure())
        throw std::runtime_error("Exposure available before first draw");
    draw("manual");
    if (!pipeline.exposure() || pipeline.exposure()->gain != 1 || pipeline.output().hdr)
        throw std::runtime_error("Expected manual gain 1 and SDR output");
    effects.exposure.mode = gpu::ExposureMode::automatic;
    effects.exposure.seconds = 1.f / 60;
    view.cut = true;
    draw("auto");
    checkReading(pipeline.exposure(), 2);
    const gpu::RenderTarget feed{144, 96};
    pipeline.setTargets({&feed, 1});
    auto target = view;
    target.width = feed.width;
    target.height = feed.height;
    auto other = effects;
    other.exposure.compensation = 1;
    pipeline.renderTo(0, target, {}, other);
    view.cut = false;
    draw("independent");
    checkReading(pipeline.exposure(), 2);
    checkReading(pipeline.exposure(0), 1);
    pipeline.setTargets({});
    pipeline.resize(253, 171);
    view.width = 253;
    view.height = 171;
    view.camera.aspect = 253.f / 171.f;
    effects.exposure.compensation = 1;
    draw("resized");
    checkReading(pipeline.exposure(), 1);
    pipeline.resize(config.width, config.height);
    view = gpu::test::camera(config);
    effects.exposure = {};
    draw("restored");
    effects.exposure = {.mode = gpu::ExposureMode::automatic, .seconds = 1.f / 60};
    view.cut = true;
    draw("exposure-again");
    checkReading(pipeline.exposure(), 2);
    std::puts("State exposure on output-auto, off output-restored, again output-exposure-again");
    effects.exposure = {};
    view = gpu::test::camera(config);

    scene.nodes[1].visible = true;
    scene.updateWorld();
    draw("edge");
    effects.finish.sharpen = 1;
    draw("sharpen");
    effects.finish.sharpen = 0;
    effects.finish.bloomFilter = gpu::BloomFilter::pyramid;
    effects.finish.bloom = 1;
    draw("bloom");
    effects.finish.bloom = 0;
    draw("bloom-off");
    effects.finish.bloom = 1;
    draw("bloom-again");
    std::puts("State bloom on output-bloom, off output-bloom-off, again output-bloom-again");
    effects.finish = {.filmic = true, .temperature = .7f, .contrast = 1.4f, .saturation = .3f};
    draw("colour-on");
    effects.finish = {};
    draw("colour-off");
    effects.finish = {.filmic = true, .temperature = .7f, .contrast = 1.4f, .saturation = .3f};
    draw("colour-again");
    std::puts("State colour on output-colour-on, off output-colour-off, again output-colour-again");
    effects.finish = {};
    effects.finish.debug = gpu::Finish::layers;
    draw("layers");
    if (pipeline.layerShown() != gpu::PictureLayer::overdraw)
        throw std::runtime_error("Expected overdraw inspection");
    effects.finish = {};
    effects.finish.focusDistance = 3;
    effects.finish.defocus = 24;
    draw("focus");
    if (pipeline.focusBlur() != gpu::FocusTechnique::layered)
        throw std::runtime_error("Expected layered focus");
    effects.finish = {};
    draw("reset");
    if (pipeline.focusBlur() != gpu::FocusTechnique::none)
        throw std::runtime_error("Failed to disable focus");
    effects.finish.focusDistance = 3;
    effects.finish.defocus = 24;
    draw("focus-again");
    if (pipeline.focusBlur() != gpu::FocusTechnique::layered)
        throw std::runtime_error("The layered focus did not return");
    std::puts("State focus-layered on output-focus, off output-reset, again output-focus-again");
    // The same focus on a target that meters its own light. The window shows its pixels one to one.
    pipeline.setTargets({&feed, 1});
    auto metered = effects;
    metered.exposure = {.mode = gpu::ExposureMode::automatic, .seconds = 1.f / 60};
    target.cut = true;
    const auto drawTarget = [&](const char* name, float defocus) {
        metered.finish.defocus = defocus;
        pipeline.renderTo(0, target, {}, metered);
        if (pipeline.focusBlur() != (defocus > 0 ? gpu::FocusTechnique::layered : gpu::FocusTechnique::none))
            throw std::runtime_error(std::string("Unexpected focus technique on the target in ") + name);
        gpu::Hud panel;
        panel.target(0, {8, 8, 144, 96});
        pipeline.present(panel, {0, 0, 0, 1});
        pipeline.capture(output / (std::string("output-") + name + ".png"));
        const auto reading = pipeline.exposure(0);
        if (!reading || !(reading->gain > 0 && reading->gain < .5f))
            throw std::runtime_error(std::string("Expected a metered gain below 0.5 in ") + name);
        std::printf("Target metered EV100 %.4f, gain %.5f in %s\n", reading->metered, reading->gain, name);
    };
    drawTarget("target-focus", 24);
    drawTarget("target-sharp", 0);
    drawTarget("target-focus-again", 24);
    pipeline.setTargets({});
    effects.finish = {};
    gpu::test::checkHdr(pipeline, config, output);
#ifdef RAYSYNAPSE_VULKAN
    checkVulkanClear(pipeline, config, output);
#endif
}

// Without Quality::focusBlur the small filter in the resolve draws the same request.
void checkCompactFocus(const gpu::Config& config, const fs::path& output) {
    auto scene = gpu::test::receiverAndBlocker();
    scene.materials[0].unlit = scene.materials[1].unlit = true;
    scene.updateWorld();
    gpu::Pipeline pipeline(scene, config, {.shadowResolution = 128, .photometric = true, .outputPass = true});
    gpu::Effects effects{.indirect = 0, .reflections = 0, .shadows = false};
    const auto draw = [&](const char* step, gpu::FocusTechnique expected) {
        effects.finish.focusDistance = 3;
        effects.finish.defocus = expected == gpu::FocusTechnique::none ? 0.f : 24.f;
        pipeline.draw(gpu::test::camera(config), {}, effects);
        if (pipeline.focusBlur() != expected)
            throw std::runtime_error(std::string("Unexpected focus technique in compact ") + step);
        pipeline.capture(output / (std::string("output-compact-") + step + ".png"));
        std::printf("State focus-compact %s output-compact-%s: %s\n", step, step,
                    expected == gpu::FocusTechnique::compact ? "compact" : "none");
    };
    draw("on", gpu::FocusTechnique::compact);
    draw("off", gpu::FocusTechnique::none);
    draw("again", gpu::FocusTechnique::compact);
}

struct TempCapture {
    fs::path path;
    ~TempCapture() {
        std::error_code ec;
        fs::remove(path, ec);
    }
};

std::vector<std::uint8_t> captureBytes(const gpu::Pipeline& pipeline, const fs::path& path) {
    pipeline.capture(path);
    std::ifstream in(path, std::ios::binary);
    if (!in)
        throw std::runtime_error("Cannot open temporary output capture " + path.string());
    std::vector<std::uint8_t> bytes(std::istreambuf_iterator<char>(in), {});
    if (bytes.empty())
        throw std::runtime_error("Temporary output capture is empty");
    return bytes;
}

// Disturb the borrowed recorder before refusing. The following frame must
// still draw the feed and a HUD rectangle well outside this tiny scissor.
void checkLastPass(const gpu::Config& config, const fs::path& output, unsigned samples) {
    struct Panel final : gpu::LastPass {
        struct Refused {};
        unsigned calls = 0;
        bool refuse = false, timestamps = false;
        void draw(const Frame& f) override {
            if (!f.device || !f.queue || f.width != 288 || f.height != 192 || f.hdr || f.white != 1)
                throw std::runtime_error("Expected the SDR display in LastPass");
#ifdef RAYSYNAPSE_VULKAN
            if (!f.physical || !f.commands || !f.pass || f.format != VK_FORMAT_R8G8B8A8_UNORM)
                throw std::runtime_error("Invalid Vulkan panel");
            if (!calls) {
                uint32_t count = 0;
                vkGetPhysicalDeviceQueueFamilyProperties(f.physical, &count, nullptr);
                std::vector<VkQueueFamilyProperties> families(count);
                vkGetPhysicalDeviceQueueFamilyProperties(f.physical, &count, families.data());
                timestamps = families.at(f.family).timestampValidBits != 0;
            }
            const VkViewport viewport{0, 0, 32, 32, 0, 1};
            const VkRect2D rect{{0, 0}, {8, 8}};
            vkCmdSetViewport(f.commands, 0, 1, &viewport);
            vkCmdSetScissor(f.commands, 0, 1, &rect);
#elif defined(__EMSCRIPTEN__)
            if (!f.pass || (f.format != WGPUTextureFormat_BGRA8Unorm && f.format != WGPUTextureFormat_RGBA8Unorm))
                throw std::runtime_error("Invalid WebGPU panel");
            timestamps = wgpuDeviceHasFeature(f.device, WGPUFeatureName_TimestampQuery);
            wgpuRenderPassEncoderSetViewport(f.pass, 0, 0, 32, 32, 0, 1);
            wgpuRenderPassEncoderSetScissorRect(f.pass, 0, 0, 8, 8);
#else
            if (!f.list || f.format != DXGI_FORMAT_R8G8B8A8_UNORM)
                throw std::runtime_error("Invalid D3D12 panel");
            if (!calls) {
                UINT64 gpu{}, cpu{};
                timestamps = SUCCEEDED(f.queue->GetClockCalibration(&gpu, &cpu));
            }
            const D3D12_VIEWPORT viewport{0, 0, 32, 32, 0, 1};
            const D3D12_RECT rect{0, 0, 8, 8};
            f.list->RSSetViewports(1, &viewport);
            f.list->RSSetScissorRects(1, &rect);
#endif
            ++calls;
            if (refuse)
                throw Refused{};
        }
    } panel;
    auto scene = gpu::test::receiverAndBlocker();
    gpu::Pipeline pipeline(scene, config, {.shadowResolution = 128, .sceneSamples = samples, .photometric = true});
    const gpu::RenderTarget feed{144, 96};
    pipeline.setTargets({&feed, 1});
    auto view = gpu::test::camera(config);
    view.cut = true;
    auto target = view;
    target.width = feed.width;
    target.height = feed.height;
    target.camera.eye.x = .5f;
    gpu::Effects effects{.indirect = 0, .reflections = 0, .shadows = false};
    const auto image = [&](const char* name) {
        return captureBytes(pipeline, output / ("panel-" + std::to_string(samples) + "-" + name + ".png"));
    };
    pipeline.draw(view, {}, effects);
    const auto bare = image("bare");
    gpu::Hud hud;
    hud.target(0, {48, 36, feed.width, feed.height});
    hud.rect({224, 144, 48, 32}, {0, 1, 0, 1});
    pipeline.setHud(hud);
    pipeline.renderTo(0, target, {}, effects);
    pipeline.draw(view, {}, effects);
    const auto reference = image("reference");
    if (bare == reference)
        throw std::runtime_error("Missing HUD control");
    // Drop the reference feed so a stale target cannot mask a rejected submission.
    pipeline.setTargets({});
    pipeline.setTargets({&feed, 1});
    effects.lastPass = &panel;
    const auto attempt = [&](bool refuse) {
        panel.refuse = refuse;
        const auto before = panel.calls;
        gpu::FrameStats::Totals stats{};
        try {
            pipeline.draw(view, {}, effects, raysynapse::render::ScenePolicy{}, nullptr, &stats);
            if (!refuse && panel.calls == before + 1 && stats.views)
                return;
        } catch (const Panel::Refused&) {
            if (refuse && panel.calls == before + 1 && !stats.views)
                return;
        }
        throw std::runtime_error("Unexpected LastPass call or submission");
    };
    raysynapse::render::Profiler profiler;
    profiler.start();
    profiler.frame();
    pipeline.renderTo(0, target, {}, effects);
    if (panel.calls)
        throw std::runtime_error("A render target invoked LastPass");
    attempt(true); // Ticket 1 keeps the accepted feed. Retry without recording the feed again.
    profiler.frame();
    attempt(false);
    if (image("retry") != reference)
        throw std::runtime_error("LastPass retry lost the accepted target or HUD");
    profiler.frame();
    attempt(true); // Ticket 3 has no accepted work at all.
    profiler.frame();
    attempt(false);
    if (image("repeat") != reference)
        throw std::runtime_error("Standalone LastPass retry changed the picture");
    profiler.frame();
    effects.lastPass = nullptr;
    pipeline.draw(view, {}, effects); // Collect the preceding submission after its capture.
    if (image("restored") != reference || panel.calls != 4)
        throw std::runtime_error("The following draw inherited host state");
    for (unsigned i = 0; i != 4; ++i) {
        const auto frame = profiler.latest(i);
        if (!frame || frame->number != 4 - i || bool(frame->gpu) != (panel.timestamps && frame->number != 3))
            throw std::runtime_error("Unexpected LastPass profiling ticket");
    }
    // Three timed frames, two window submissions. A refused panel must not publish a span.
    unsigned matched = 0;
    for (const auto& row : profiler.rows(raysynapse::render::ProfileTrack::graphics))
        if (row.name == "Last pass" || row.name == "HUD") {
            if (!std::isfinite(row.ms) || row.ms < 0 || std::abs(row.calls * 3 - 2) > 1e-6)
                throw std::runtime_error("Unexpected panel timing or call count");
            ++matched;
        }
    if (matched != (panel.timestamps ? 2u : 0u))
        throw std::runtime_error("Expected HUD and Last pass profiling rows on a timestamp-capable queue");
    effects.lastPass = &panel;
    attempt(false);
    if (image("again") != reference || panel.calls != 5)
        throw std::runtime_error("The host did not draw once more");
    std::printf("Host pass on panel-%u-repeat, off panel-%u-restored, again panel-%u-again: %u calls\n", samples,
                samples, samples, panel.calls);
    std::printf("LastPass %ux on %s restored the target and HUD. Timestamps %s\n", samples, pipeline.adapter().c_str(),
                panel.timestamps ? "passed" : "unsupported");
}

// Consecutive offscreen + main automatic exposure frames with no intermediate
// waits, verifying both views' readbacks stay independent and non-clobbered
// across reset and compensation swaps, and pixels match the serialized path.
void checkOverlapExposure(const gpu::Config& config, const fs::path& output) {
    const TempCapture temp{output / ".overlap-output-tmp.png"};
    const auto run = [&](bool serialize) {
        auto scene = gpu::test::receiverAndBlocker();
        scene.nodes[0].local[0][0] = 3;
        scene.nodes[0].local[1][1] = 2;
        scene.materials[0].base = {.5f, .5f, .5f, 1};
        scene.materials[0].unlit = true;
        scene.nodes[1].visible = false;
        scene.updateWorld();
        gpu::Pipeline pipeline(scene, config,
                               {.shadowResolution = 128, .photometric = true, .outputPass = true});
        const gpu::RenderTarget feed{144, 96};
        pipeline.setTargets({&feed, 1});
        gpu::Hud hud;
        hud.target(0, {8, 8, feed.width, feed.height});
        hud.rect({8, 120, 64, 24}, {.2f, .4f, .6f, 1});
        pipeline.setHud(hud);

        auto view = gpu::test::camera(config);
        auto target = view;
        target.width = feed.width;
        target.height = feed.height;
        gpu::Effects mainEffects{.indirect = 0, .reflections = 0, .shadows = false};
        mainEffects.exposure.mode = gpu::ExposureMode::automatic;
        mainEffects.exposure.seconds = 1.f / 60;
        auto targetEffects = mainEffects;
        targetEffects.exposure.compensation = 1;

        const auto step = [&](unsigned tick, bool cut, bool waitEach) {
            view.cut = target.cut = cut;
            view.camera.eye.x = .01f * float(tick);
            target.camera.eye.x = -.01f * float(tick);
            view.time = target.time = float(tick) / 60.f;
            pipeline.renderTo(0, target, {}, targetEffects);
            if (waitEach)
                pipeline.capture(temp.path);
            pipeline.draw(view, {}, mainEffects);
            if (waitEach)
                pipeline.capture(temp.path);
            gpu::test::nextFrame();
        };

        // Warmup establishes initial exposure readings for both views and valid capture state.
        step(0, true, false);
        const auto startPng = captureBytes(pipeline, temp.path);
        const auto mainStart = pipeline.exposure();
        const auto targetStart = pipeline.exposure(0);
        checkReading(mainStart, 2);
        checkReading(targetStart, 1);

        // Wait-free consecutive burst before reset: mid-flight polls must never swap/clobber views.
        for (unsigned i = 1; i <= 3; ++i) {
            step(i, false, serialize);
            if (const auto r = pipeline.exposure())
                checkReading(r, 2);
            if (const auto r = pipeline.exposure(0))
                checkReading(r, 1);
        }

        // Reset mid-burst and swap compensations so stale/clobbered readbacks stand out immediately.
        pipeline.reset();
        mainEffects.exposure.compensation = 1;
        targetEffects.exposure.compensation = -1;
        for (unsigned i = 4; i <= 7; ++i)
            step(i, false, serialize);

        const auto finalPng = captureBytes(pipeline, temp.path);
        const auto mainEnd = pipeline.exposure();
        const auto targetEnd = pipeline.exposure(0);
        checkReading(mainEnd, 1);
        checkReading(targetEnd, 3);
        if (mainEnd->frame != 8 || targetEnd->frame != 8 || mainEnd->frame <= mainStart->frame ||
            targetEnd->frame <= targetStart->frame)
            throw std::runtime_error("Overlapped automatic exposure readback dropped or stalled a view");
        return std::pair{startPng, finalPng};
    };

    const auto [overlappedStart, overlappedFinal] = run(false);
    const auto [serializedStart, serializedFinal] = run(true);
    if (overlappedStart != serializedStart)
        throw std::runtime_error("Overlap exposure warmup diverged from serialized baseline");
    if (overlappedFinal == overlappedStart)
        throw std::runtime_error("Overlapped exposure output did not reflect post-reset compensation swap");
    if (overlappedFinal != serializedFinal)
        throw std::runtime_error("Overlapped offscreen+main exposure output diverged from serialized path");
    std::puts("Overlapped offscreen+main exposure matched serialized readings and output");
}
} // namespace

int main(int argc, char** argv) try {
    auto config = raysynapse::gpu::test::captureConfig(argc, argv);
    config.width = 288;
    config.height = 192;
    check(config, argv[2]);
    checkCompactFocus(config, argv[2]);
    checkOverlapExposure(config, argv[2]);
    for (auto samples : {1u, 4u})
        checkLastPass(config, argv[2], samples);
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr, "Output test failed. %s\n", error.what());
    return 1;
}
