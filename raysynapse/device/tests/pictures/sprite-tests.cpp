// SPDX-License-Identifier: MIT
// One sorted particle batch drawn into a small picture, without a Pipeline. The same three states run on
// Direct3D 12 and Vulkan through each native batch.
#include "test-scene.hpp"
#ifdef RAYSYNAPSE_VULKAN
#include "../../vulkan/capture.hpp"
#include "../../vulkan/graphics.hpp"
#include "../../vulkan/particles.hpp"
#else
#include "../../d3d12/particles.hpp"
#include <fstream>
#endif
#include <array>
#include <cstdio>
#include <string>
#include <vector>

namespace {
namespace gpu = raysynapse::gpu;
namespace px = raysynapse::device::particles;
namespace fs = std::filesystem;
constexpr unsigned WIDTH = 192, HEIGHT = 128, CAPACITY = 129;
constexpr float STEP = .125f;

px::Particle sprite(px::Vec4 place, px::Vec4 colour, float half) {
    return {place, {.5f, 0, 0, 4}, {place[0], place[1], place[2], half}, colour};
}

#ifdef RAYSYNAPSE_VULKAN
class Host {
  public:
    using Input = gpu::vk::ParticleInput;
    Host(const gpu::Config& config, const fs::path& shaders)
        : context(config), batch(context, shaders, CAPACITY, STEP),
          image(context, {WIDTH, HEIGHT}, gpu::vk::output,
                VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT),
          pass(gpu::vk::colorPass(context.device, VK_FORMAT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL)),
          frame(gpu::vk::framebuffer(context.device, pass, image.extent, {&image.view, 1})) {
        constexpr auto storage = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        bindings = gpu::vk::descriptorLayout(
            context.device, {{0, storage, VK_SHADER_STAGE_VERTEX_BIT}, {1, storage, VK_SHADER_STAGE_VERTEX_BIT}});
        layout = gpu::vk::pipelineLayout(context.device, {bindings});
        pool = gpu::vk::descriptorPool(context.device, 1, {{storage, 2}});
        set = gpu::vk::allocate(context.device, pool, bindings);
        batch.bind(set, 0, 1);
        const auto vs = gpu::vk::shader(context.device, shaders / "particle-sprite-vs.spv");
        const auto ps = gpu::vk::shader(context.device, shaders / "particle-sprite-ps.spv");
        program = gpu::vk::graphics(context, {.pass = pass,
                                              .layout = layout,
                                              .vs = vs,
                                              .ps = ps,
                                              .mesh = false,
                                              .twoSided = true,
                                              .depth = false,
                                              .depthWrite = false});
    }
    std::string adapter() const { return context.properties.deviceName; }
    void draw(const fs::path& path) {
        const auto commands = context.begin();
        gpu::vk::beginPass(commands, pass, frame, image.extent, {0, 0, 0, 1}, false, -1);
        vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, program);
        vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, 1, &set, 0, nullptr);
        batch.draw(commands);
        vkCmdEndRenderPass(commands);
        context.submit();
        context.wait();
        gpu::vk::capture(context, image, path);
    }

  private:
    gpu::vk::Context context;

  public:
    gpu::vk::ParticleBatch batch;

  private:
    gpu::vk::Image image;
    decltype(gpu::vk::colorPass(VkDevice{}, VK_FORMAT_UNDEFINED, VK_IMAGE_LAYOUT_UNDEFINED)) pass;
    decltype(gpu::vk::framebuffer(VkDevice{}, VkRenderPass{}, VkExtent2D{}, {})) frame;
    decltype(gpu::vk::descriptorLayout(VkDevice{}, {})) bindings;
    decltype(gpu::vk::pipelineLayout(VkDevice{}, {})) layout;
    decltype(gpu::vk::descriptorPool(VkDevice{}, 1, {})) pool;
    VkDescriptorSet set{};
    gpu::vk::Program program;
};
#else
class Host {
  public:
    using Input = gpu::d3d12::ParticleInput;
    Host(const gpu::Config& config, const fs::path& shaders)
        : context({.validate = config.debug, .software = config.softwareAdapter}), kernels(load(shaders)),
          batch(context, views(kernels), CAPACITY, STEP) {
        using gpu::d3d12::check;
        D3D12_ROOT_PARAMETER parameters[2]{};
        for (UINT i = 0; i < 2; ++i) {
            parameters[i].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
            parameters[i].Descriptor.ShaderRegister = i;
            parameters[i].ShaderVisibility = D3D12_SHADER_VISIBILITY_VERTEX;
        }
        const D3D12_ROOT_SIGNATURE_DESC desc{2, parameters, 0, nullptr, D3D12_ROOT_SIGNATURE_FLAG_NONE};
        gpu::d3d12::ComPtr<ID3DBlob> blob, errors;
        check(D3D12SerializeRootSignature(&desc, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &errors), "Sprite layout");
        check(context.gpu->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(),
                                               IID_PPV_ARGS(&root)),
              "Sprite root signature");
        const auto vs = read(shaders / "particle-sprite-vs.dxil"), ps = read(shaders / "particle-sprite-ps.dxil");
        D3D12_GRAPHICS_PIPELINE_STATE_DESC state{};
        state.pRootSignature = root.Get();
        state.VS = {vs.data(), vs.size()};
        state.PS = {ps.data(), ps.size()};
        state.SampleMask = UINT_MAX;
        state.SampleDesc.Count = 1;
        state.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        state.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
        state.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
        state.RasterizerState.DepthClipEnable = TRUE;
        state.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
        state.NumRenderTargets = 1;
        state.RTVFormats[0] = gpu::d3d12::OUTPUT_FORMAT;
        check(context.gpu->CreateGraphicsPipelineState(&state, IID_PPV_ARGS(&program)), "Sprite pipeline");
        const D3D12_CLEAR_VALUE clear{gpu::d3d12::OUTPUT_FORMAT, {0, 0, 0, 1}};
        image = context.create(gpu::d3d12::imageDesc(WIDTH, HEIGHT, gpu::d3d12::OUTPUT_FORMAT,
                                                     D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET),
                               D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_HEAP_TYPE_DEFAULT, L"Sprites", &clear);
        targets.create(*context.gpu.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 1);
        context.gpu->CreateRenderTargetView(image.Get(), nullptr, targets.cpu(0));
    }
    std::string adapter() const { return context.name; }
    void draw(const fs::path& path) {
        const auto owner = context.allocator();
        const auto list = context.commandList(*owner.Get());
        gpu::d3d12::transition(*list.Get(), *image.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE,
                               D3D12_RESOURCE_STATE_RENDER_TARGET);
        const auto target = targets.cpu(0);
        const D3D12_VIEWPORT viewport{0, 0, float(WIDTH), float(HEIGHT), 0, 1};
        const D3D12_RECT area{0, 0, LONG(WIDTH), LONG(HEIGHT)};
        const float clear[]{0, 0, 0, 1};
        list->ClearRenderTargetView(target, clear, 0, nullptr);
        list->SetGraphicsRootSignature(root.Get());
        list->SetPipelineState(program.Get());
        list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        list->RSSetViewports(1, &viewport);
        list->RSSetScissorRects(1, &area);
        list->OMSetRenderTargets(1, &target, FALSE, nullptr);
        batch.bind(*list.Get(), 0, 1);
        batch.draw(*list.Get());
        gpu::d3d12::transition(*list.Get(), *image.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET,
                               D3D12_RESOURCE_STATE_COPY_SOURCE);
        gpu::d3d12::Capture capture;
        capture.record(context, *list.Get(), *image.Get());
        context.wait(context.submit(*list.Get()));
        capture.save(path);
        context.diagnostics();
    }

  private:
    using Batch = gpu::d3d12::ParticleBatch;
    using Bytes = std::vector<std::byte>;
    static Bytes read(const fs::path& path) {
        std::ifstream input(path, std::ios::binary | std::ios::ate);
        const auto size = input ? std::streamoff(input.tellg()) : 0;
        if (size <= 0)
            throw std::runtime_error("Missing " + path.string());
        Bytes bytes(static_cast<std::size_t>(size));
        input.seekg(0);
        input.read(reinterpret_cast<char*>(bytes.data()), size);
        return bytes;
    }
    static std::array<Bytes, px::entries.size()> load(const fs::path& directory) {
        std::array<Bytes, px::entries.size()> all;
        for (std::size_t i = 0; i < all.size(); ++i)
            all[i] = read(directory / (std::string(px::entries[i]) + ".dxil"));
        return all;
    }
    static Batch::Shaders views(const std::array<Bytes, px::entries.size()>& all) {
        Batch::Shaders spans;
        for (std::size_t i = 0; i < all.size(); ++i)
            spans[i] = all[i];
        return spans;
    }
    gpu::d3d12::Context context;
    std::array<Bytes, px::entries.size()> kernels;

  public:
    Batch batch;

  private:
    gpu::d3d12::ComPtr<ID3D12RootSignature> root;
    gpu::d3d12::ComPtr<ID3D12PipelineState> program;
    gpu::d3d12::Resource image;
    gpu::d3d12::Descriptors targets;
};
#endif
} // namespace

int main(int argc, char** argv) try {
    const auto config = gpu::test::captureConfig(argc, argv);
    const fs::path output(argv[2]);
    Host host(config, argv[1]);
    std::printf("Particles on %s\n", host.adapter().c_str());
    // The near green sprite covers a part of the far red one, whatever their order in memory. One is
    // behind the eye and one has expired, so two of four draw.
    std::array loaded{sprite({-.375f, .25f, 2, 0}, {0, 1, 0, 1}, .5f), sprite({.125f, -.25f, 5, 0}, {1, 0, 0, 1}, .5f),
                      sprite({0, 0, -1, 0}, {0, 0, 1, 1}, 1), sprite({0, 0, 3, -1}, {1, 1, 1, 1}, 1)};
    Host::Input input{.steps = 2};
    input.nearDepth = 1;
    input.farDepth = 8;
    const auto draw = [&](const char* step, bool enabled) {
        host.batch.reset();
        if (enabled) {
            host.batch.load(loaded);
            if (!host.batch.run(input))
                throw std::runtime_error("The particle batch did not run");
        }
        if (host.batch.ready() != enabled || host.batch.tick() != (enabled ? 3u : 0u))
            throw std::runtime_error("Unexpected particle state");
        host.draw(output / (std::string("sprites-") + step + ".png"));
        std::printf("State particles %s sprites-%s: %u loaded, %u steps, %s\n", step, step,
                    enabled ? unsigned(loaded.size()) : 0, enabled ? input.steps : 0,
                    enabled ? "one indirect draw" : "no draw");
    };
    draw("on", true);
    draw("off", false);
    draw("again", true);
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr, "Particle pictures failed. %s\n", error.what());
    return 1;
}
