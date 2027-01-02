// SPDX-License-Identifier: MIT
#pragma once
// Resources for a pending change of window size, view profile, shadow page size or render targets, used while the
// allocation result is outstanding and after a failure.

#include "../passes/visibility.hpp"
#include "scene-pass.hpp"
#include "submission-check.hpp"
#include "targets.hpp"
#include "timing.hpp"
#include "upscale-part.hpp"
#include <algorithm>
#include <atomic>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace raysynapse::webgpu {

// Result of a group of allocations. It arrives asynchronously, after the requesting frame.
class Grant {
  public:
    template<class Make>
    void ask(const wgpu::Device& gpu, Make make) {
        state = std::make_shared<State>();
        // Views and bind groups of a failed image cause validation errors of their own.
        gpu.PushErrorScope(wgpu::ErrorFilter::Validation);
        gpu.PushErrorScope(wgpu::ErrorFilter::OutOfMemory);
        try {
            make();
        } catch (...) {
            state->refused = true;
            close(gpu);
            throw;
        }
        close(gpu);
    }
    [[nodiscard]] bool asked() const { return bool(state); }
    [[nodiscard]] bool pending() const { return state && state->left.load() > 0; }
    [[nodiscard]] bool refused() const { return state && state->refused.load(); }
    // Error text of a failure other than out of memory.
    [[nodiscard]] std::string fault() const { return refused() && !state->memory.load() ? state->message : std::string{}; }

  private:
    struct State {
        std::atomic<int> left{2};
        std::atomic_bool refused{}, memory{};
        std::string message;
    };
    std::shared_ptr<State> state; // Shared with callbacks that can outlive this object.

    void close(const wgpu::Device& gpu) const {
        for (int i = 0; i < 2; ++i)
            gpu.PopErrorScope(wgpu::CallbackMode::AllowSpontaneous,
                [to = state](wgpu::PopErrorScopeStatus status, wgpu::ErrorType type, wgpu::StringView why) {
                    if (status != wgpu::PopErrorScopeStatus::Success)
                        return; // The device was lost, which the next frame reports.
                    if (type != wgpu::ErrorType::NoError) {
                        if (type == wgpu::ErrorType::OutOfMemory)
                            to->memory = true;
                        else
                            to->message = std::string_view(why).substr(0, 500);
                        to->refused = true;
                    }
                    --to->left;
                });
    }
};

// Logs why the current images are kept: `what` could not be allocated, because of memory or a `fault`. Each reason is
// logged once.
inline void explain(std::string& reason, const std::string& fault, const std::string& what, const std::string& stays) {
    auto text = (fault.empty() ? "The GPU has too little free memory for " : "The images were refused for ") + what + ". " + stays;
    if (!fault.empty())
        text += ". " + fault;
    if (text != reason)
        render::writeLog(render::LogLevel::warning, "gpu", text);
    reason = std::move(text);
}

struct PageImages {
    unsigned side = 0;
    Image depth, still;    // `still` holds the depth of static casters, with Quality::movingShadows.
    wgpu::TextureView all; // All array layers of `depth`.
    std::vector<wgpu::TextureView> layers;
    [[nodiscard]] std::uint64_t bytes() const { return std::uint64_t(side) * side * layers.size() * (still.texture ? 8 : 4); }
};

// Shadow pages of a new size, not yet used by a frame.
struct NextPages {
    PageImages images;
    Grant grant;
    std::string fault; // Failure other than out of memory.
};

struct WindowShape {
    unsigned width = 0, height = 0;
    gpu::ViewProfile views;
    bool operator==(const WindowShape&) const = default;
};

// Images not yet used by a frame.
struct NextWindow {
    WindowShape shape;
    bool sized = false; // True for all window images. False for only the additions of the view profile.
    ViewImages window, spare;
    std::vector<ViewImages> targets; // Additions of the view profile per render target.
    Grant grant;
    std::unique_ptr<UpscalePart> upscale; // Upscaler state for these images, when the window uses one.
    bool askedUpscale = false;
    std::string fault; // Failure other than out of memory.
};

// Higher-resolution window history, not yet used by a frame.
struct NextHistory {
    TemporalBuffers buffers;
    Grant grant;
    std::string fault; // Failure other than out of memory.
};

// Render targets of a new list, not yet used by a frame.
struct NextTargets {
    DisplayTargets set;
    wgpu::CommandBuffer clear; // Clears their images. Submitted once the allocation succeeds.
    gpu::ViewProfile views;    // The profile they were created for.
    Grant grant;
    std::string fault; // Failure other than out of memory.
};

// Renders the scene at one size and scales it to a canvas of another size. The HUD and panels are drawn at canvas
// resolution.
class ScaledPicture {
  public:
    // Returns whether a view of this size can render into it. Needs at most a quarter of the memory of the camera
    // images, and its allocation can also fail. A resized canvas is empty, so a view draws before the result arrives. Submit
    // those commands with excuse(), and separately from everything that later views read.
    bool fit(const Device& gpu, wgpu::Extent3D size, wgpu::TextureFormat format) {
        const bool fits = image.texture && extent.width == size.width && extent.height == size.height && made == format;
        if (fits && !grant.refused())
            return true;
        if (fits && !wait.again(true))
            return false;
        release(gpu);
        if (made != format)
            create(gpu, format);
        extent = size;
        grant.ask(gpu, [&] {
            const wgpu::TextureDescriptor desc{.label = "Window at an earlier size", .usage = ATTACH,
                                               .dimension = wgpu::TextureDimension::e2D, .size = size, .format = format};
            image.texture = gpu.CreateTexture(&desc);
            image.view = image.texture.CreateView();
            const std::array entries{bind(0, image.view), bind(1, linear)};
            const wgpu::BindGroupDescriptor bound{
                .layout = program.GetBindGroupLayout(0), .entryCount = entries.size(), .entries = entries.data()};
            group = gpu.CreateBindGroup(&bound);
        });
        return true;
    }
    [[nodiscard]] bool pending() const { return grant.pending(); }
    [[nodiscard]] bool refused() const { return grant.refused(); }
    [[nodiscard]] std::string fault() const { return grant.fault(); }
    // Callback for SubmissionCheck::submit. Records the loss even if this object holds another image by then.
    [[nodiscard]] auto excuse() const {
        return [grant = grant, lost = lost] {
            const bool excused = grant.pending() || grant.refused();
            if (excused)
                *lost = true;
            return excused;
        };
    }
    // Returns whether submissions failed since the last call. The histories that they should have written are not valid.
    [[nodiscard]] bool lostPictures() { return lost->exchange(false); }
    [[nodiscard]] const Image& picture() const { return image; }
    [[nodiscard]] std::uint64_t bytes() const {
        return image.texture && !refused() ? std::uint64_t(extent.width) * extent.height * (made == OUTPUT ? 4 : 8) : 0;
    }
    // Lets the next view request a refused image again without the waiting time.
    void retry(const Device& gpu) {
        if (refused())
            release(gpu);
    }
    void release(const Device& gpu) {
        gpu.retire(image.texture);
        image = {};
        group = nullptr;
        grant = {};
        wait.retry();
    }

    void show(const wgpu::CommandEncoder& encoder, const wgpu::TextureView& canvas) const {
        const auto color = attachment(canvas);
        const wgpu::RenderPassDescriptor desc{.label = "Earlier size", .colorAttachmentCount = 1, .colorAttachments = &color};
        auto pass = beginPass(encoder, desc);
        pass.SetPipeline(program);
        pass.SetBindGroup(0, group);
        pass.Draw(3);
        pass.End();
    }

  private:
    Image image;
    wgpu::Extent3D extent{};
    Grant grant;
    std::shared_ptr<std::atomic_bool> lost = std::make_shared<std::atomic_bool>(); // Shared, because the result can arrive later.
    gpu::passes::visibility::MemoryWait wait;
    wgpu::RenderPipeline program;
    wgpu::TextureFormat made = wgpu::TextureFormat::Undefined;
    wgpu::Sampler linear;
    wgpu::BindGroup group;

    void create(const Device& gpu, wgpu::TextureFormat format) {
        static constexpr std::string_view text = R"(@group(0) @binding(0) var picture: texture_2d<f32>;
@group(0) @binding(1) var between: sampler;
struct Corner { @builtin(position) at: vec4f, @location(0) uv: vec2f }
@vertex fn vsEarlier(@builtin(vertex_index) i: u32) -> Corner {
    let t = vec2f(f32((i << 1u) & 2u), f32(i & 2u));
    return Corner(vec4f(t * vec2f(2, -2) + vec2f(-1, 1), 0, 1), t);
}
@fragment fn psEarlier(corner: Corner) -> @location(0) vec4f {
    return vec4f(textureSampleLevel(picture, between, corner.uv, 0).rgb, 1);
}
)";
        const wgpu::ShaderSourceWGSL source{{.code = text}};
        const wgpu::ShaderModuleDescriptor shader{.nextInChain = &source, .label = "earlier-size"};
        const auto module = gpu.CreateShaderModule(&shader);
        const wgpu::ColorTargetState target{.format = format};
        const wgpu::FragmentState fragment{.module = module, .entryPoint = "psEarlier", .targetCount = 1, .targets = &target};
        const wgpu::RenderPipelineDescriptor desc{.label = "Earlier size",
                                                  .vertex = {.module = module, .entryPoint = "vsEarlier"},
                                                  .primitive = {.topology = wgpu::PrimitiveTopology::TriangleList},
                                                  .fragment = &fragment};
        program = gpu.CreateRenderPipeline(&desc);
        made = format;
        if (!linear) {
            const wgpu::SamplerDescriptor smooth{.magFilter = wgpu::FilterMode::Linear, .minFilter = wgpu::FilterMode::Linear};
            linear = gpu.CreateSampler(&smooth);
        }
    }
};

} // namespace raysynapse::webgpu
