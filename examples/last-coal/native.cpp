#include "scene.hpp"
#include "playback.hpp"
#include <raysynapse/device/d3d12/display.hpp>
#include <windowsx.h>
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace coal {
using namespace raysynapse::gpu::d3d12;
namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;
UINT width = 1672, height = 941;
constexpr auto readAccess = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
constexpr auto writeAccess = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
using State = ComPtr<ID3D12PipelineState>;

struct Program {
    std::vector<char> bytes;
    Program(const fs::path& path) {
        std::ifstream input(path, std::ios::binary);
        if (!input)
            throw std::runtime_error("Missing shader " + path.string());
        bytes.assign(std::istreambuf_iterator<char>(input), {});
    }
    operator D3D12_SHADER_BYTECODE() const { return {bytes.data(), bytes.size()}; }
};

struct Field {
    Resource buffer;
    D3D12_RESOURCE_STATES state = D3D12_RESOURCE_STATE_COMMON;
    void create(Context& ctx, UINT stride) {
        buffer = ctx.buffer(64 * 128 * 64 * stride, D3D12_RESOURCE_STATE_COMMON, D3D12_HEAP_TYPE_DEFAULT,
                            L"Gas", D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
    }
    void use(List& cmd, D3D12_RESOURCE_STATES next) {
        if (state != next)
            transition(cmd, *buffer.Get(), state, next);
        state = next;
    }
    auto address() const { return buffer->GetGPUVirtualAddress(); }
};

struct Slot {
    ComPtr<ID3D12CommandAllocator> commands;
    ComPtr<List> list;
    Resource uniform;
    UINT64 serial = 0;
    int sample = -1;
};

struct Player {
    Context ctx;
    Display display;
    Descriptors rtvs, dsv, srv;
    ComPtr<ID3D12RootSignature> root;
    std::array<State, 4> simulation;
    State mesh, wet, mirror, composite, compositeDefault, drawMotes, light;
    std::array<State, 6> particlePipelines;
    ComPtr<ID3D12CommandSignature> indirect;
    unsigned capacity;
    bool ordered;
    std::array<Slot, FRAME_COUNT> slots;
    Field velocity[2], field[2], pressure[2], motes, keys, args;
    Resource geometry, indices, color, reflected, depth, times, materials;
    UINT vertexSize = 0, indexSize = 0, frameNumber = 0;
    ComPtr<ID3D12QueryHeap> queries;
    std::vector<std::array<double, 4>> timings;

    Player(HWND window, const fs::path& path, bool validate, unsigned count, bool sorted)
        : ctx({.validate = validate}), capacity(count), ordered(sorted) {
        display.create(ctx, window, width, height);
        rtvs.create(*ctx.gpu.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_RTV, FRAME_COUNT + 2);
        dsv.create(*ctx.gpu.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_DSV, 1);
        srv.create(*ctx.gpu.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 3);
        loadMaterials(path / "coal.bin");
        display.resize(ctx, rtvs, width, height);
        auto hdr = imageDesc(width, height, HDR_FORMAT, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET);
        hdr.SampleDesc.Count = 4;
        D3D12_CLEAR_VALUE clear{};
        clear.Format = HDR_FORMAT;
        color = ctx.create(hdr, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_HEAP_TYPE_DEFAULT,
                           L"Opaque colour and distance", &clear);
        ctx.gpu->CreateRenderTargetView(color.Get(), nullptr, rtvs.cpu(FRAME_COUNT));
        ctx.gpu->CreateShaderResourceView(color.Get(), nullptr, srv.cpu(0));
        reflected = ctx.create(hdr, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_HEAP_TYPE_DEFAULT,
                               L"Planar reflection", &clear);
        ctx.gpu->CreateRenderTargetView(reflected.Get(), nullptr, rtvs.cpu(FRAME_COUNT + 1));
        ctx.gpu->CreateShaderResourceView(reflected.Get(), nullptr, srv.cpu(2));
        auto z = imageDesc(width, height, DEPTH_FORMAT, D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL);
        z.SampleDesc.Count = 4;
        clear.Format = DEPTH_FORMAT;
        clear.DepthStencil.Depth = 1;
        depth = ctx.create(z, D3D12_RESOURCE_STATE_DEPTH_WRITE, D3D12_HEAP_TYPE_DEFAULT, L"Depth", &clear);
        ctx.gpu->CreateDepthStencilView(depth.Get(), nullptr, dsv.cpu(0));

        for (auto& slot : slots) {
            slot.commands = ctx.allocator();
            slot.list = ctx.commandList(*slot.commands.Get());
            check(slot.list->Close(), "Prepare command list");
            slot.uniform =
                ctx.buffer(8 * 512, D3D12_RESOURCE_STATE_GENERIC_READ, D3D12_HEAP_TYPE_UPLOAD, L"Frame");
        }
        for (unsigned n = 0; n < 2; ++n) {
            velocity[n].create(ctx, 16);
            field[n].create(ctx, 16);
            pressure[n].create(ctx, 8);
        }
        auto plan = particles::layout(std::max(1u, count), true);
        args.buffer = ctx.buffer(16, D3D12_RESOURCE_STATE_COMMON, D3D12_HEAP_TYPE_DEFAULT, L"Draw arguments",
                                 D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
        motes.buffer = ctx.buffer(plan.particleBytes, D3D12_RESOURCE_STATE_COMMON, D3D12_HEAP_TYPE_DEFAULT,
                                  L"Particles", D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
        keys.buffer = ctx.buffer(plan.keyBytes, D3D12_RESOURCE_STATE_COMMON, D3D12_HEAP_TYPE_DEFAULT,
                                 L"Sort keys", D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
        auto scene = brazier();
        static_assert(sizeof(Vertex) == 48);
        vertexSize = UINT(sizeof(Vertex) * scene.vertices.size());
        indexSize = UINT(4 * scene.indices.size());
        geometry = upload(scene.vertices.data(), vertexSize);
        indices = upload(scene.indices.data(), indexSize);
        D3D12_QUERY_HEAP_DESC q{};
        q.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP;
        q.Count = 4 * FRAME_COUNT;
        check(ctx.gpu->CreateQueryHeap(&q, IID_PPV_ARGS(&queries)), "Create timestamp queries");
        times =
            ctx.buffer(8 * q.Count, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_HEAP_TYPE_READBACK, L"GPU times");
        signature();
        std::array<const char*, 4> names{"advectMain", "divergenceMain", "pressureMain", "projectMain"};
        for (unsigned i = 0; i < 4; i++) {
            D3D12_COMPUTE_PIPELINE_STATE_DESC p{};
            Program kernel(path / (std::string(names[i]) + ".dxil"));
            p.pRootSignature = root.Get();
            p.CS = kernel;
            check(ctx.gpu->CreateComputePipelineState(&p, IID_PPV_ARGS(&simulation[i])), "Create gas pass");
        }
        Program lightingProgram(path / "lightMain.dxil");
        D3D12_COMPUTE_PIPELINE_STATE_DESC integrate{};
        integrate.pRootSignature = root.Get();
        integrate.CS = lightingProgram;
        check(ctx.gpu->CreateComputePipelineState(&integrate, IID_PPV_ARGS(&light)),
              "Create light integration");
        D3D12_INDIRECT_ARGUMENT_DESC command{};
        command.Type = D3D12_INDIRECT_ARGUMENT_TYPE_DRAW;
        D3D12_COMMAND_SIGNATURE_DESC draw{sizeof(D3D12_DRAW_ARGUMENTS), 1, &command, 0};
        check(ctx.gpu->CreateCommandSignature(&draw, nullptr, IID_PPV_ARGS(&indirect)),
              "Create indirect draw");
        std::array<const char*, 6> stages{"particleStep",   "particleKeys",    "particleHistogram",
                                          "particlePrefix", "particleScatter", "particleIndirect"};
        for (unsigned i = 0; i < stages.size(); ++i) {
            Program code(path / (std::string(stages[i]) + ".dxil"));
            D3D12_COMPUTE_PIPELINE_STATE_DESC step{};
            step.pRootSignature = root.Get();
            step.CS = code;
            check(ctx.gpu->CreateComputePipelineState(&step, IID_PPV_ARGS(&particlePipelines[i])),
                  "Create particle stage");
        }
        drawMotes = pipeline(Program(path / "moteVS.dxil"), Program(path / "motePS.dxil"), false, true);
        mesh = pipeline(Program(path / "meshVS.dxil"), Program(path / "meshPS.dxil"), true);
        wet = pipeline(Program(path / "wetVS.dxil"), Program(path / "wetPS.dxil"), true);
        mirror = pipeline(Program(path / "mirrorVS.dxil"), Program(path / "wetPS.dxil"), true);
        compositeDefault = pipeline(Program(path / "screenVS.dxil"), Program(path / "compositeDefault.dxil"), false);
        composite = pipeline(Program(path / "screenVS.dxil"), Program(path / "compositePS.dxil"), false);
        std::cout << ctx.name << " | " << indexSize / 12 << " triangles | " << width << "x" << height
                  << " 4x MSAA\n";
    }

    Resource upload(const void* data, UINT bytes) {
        auto buffer =
            ctx.buffer(bytes, D3D12_RESOURCE_STATE_GENERIC_READ, D3D12_HEAP_TYPE_UPLOAD, L"Static geometry");
        std::memcpy(Mapping(*buffer.Get()).data(), data, bytes);
        return buffer;
    }

    void loadMaterials(const fs::path& path) {
        constexpr UINT levels = 10, layers = 4, count = levels * layers;
        std::ifstream input(path, std::ios::binary | std::ios::ate);
        if (!input)
            throw std::runtime_error("Missing material texture " + path.string());
        if (input.tellg() != std::streampos(layers * 1398100))
            throw std::runtime_error("Expected 5592400 bytes in " + path.string());
        input.seekg(0);
        const auto desc =
            imageDesc(512, 512, DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_FLAG_NONE, levels, layers);
        materials =
            ctx.create(desc, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_HEAP_TYPE_DEFAULT, L"Coal materials");
        std::array<D3D12_PLACED_SUBRESOURCE_FOOTPRINT, count> layouts{};
        UINT64 bytes = 0;
        ctx.gpu->GetCopyableFootprints(&desc, 0, count, 0, layouts.data(), nullptr, nullptr, &bytes);
        auto staging =
            ctx.buffer(bytes, D3D12_RESOURCE_STATE_GENERIC_READ, D3D12_HEAP_TYPE_UPLOAD, L"Coal upload");
        auto allocator = ctx.allocator();
        auto list = ctx.commandList(*allocator.Get());
        {
            Mapping data(*staging.Get());
            // Subresources follow file order, with all mips of one layer together.
            for (UINT i = 0; i < count; ++i) {
                const auto& layout = layouts[i];
                const auto& mip = layout.Footprint;
                auto* base = reinterpret_cast<char*>(data.data() + layout.Offset);
                for (UINT row = 0; row < mip.Height; ++row) {
                    if (!input.read(base + row * mip.RowPitch, mip.Width * 4))
                        throw std::runtime_error("Incomplete material texture " + path.string());
                }
                D3D12_TEXTURE_COPY_LOCATION src{}, dst{};
                src.pResource = staging.Get();
                src.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
                src.PlacedFootprint = layout;
                dst.pResource = materials.Get();
                dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
                dst.SubresourceIndex = i;
                list->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
            }
        }
        transition(*list.Get(), *materials.Get(), D3D12_RESOURCE_STATE_COPY_DEST,
                   D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        ctx.wait(ctx.submit(*list.Get()));
        D3D12_SHADER_RESOURCE_VIEW_DESC view{};
        view.Format = desc.Format;
        view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
        view.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        view.Texture2DArray.MipLevels = levels;
        view.Texture2DArray.ArraySize = layers;
        ctx.gpu->CreateShaderResourceView(materials.Get(), &view, srv.cpu(1));
    }

    void signature() {
        D3D12_ROOT_PARAMETER p[13]{};
        p[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
        for (UINT i = 1; i <= 6; ++i) {
            p[i].ParameterType =
                (i == 3 || i == 4 || i == 6) ? D3D12_ROOT_PARAMETER_TYPE_UAV : D3D12_ROOT_PARAMETER_TYPE_SRV;
            p[i].Descriptor.ShaderRegister = i;
        }
        D3D12_DESCRIPTOR_RANGE range{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 7, 0, 0};
        p[7].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        p[7].DescriptorTable = {1, &range};
        p[8].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
        p[8].Descriptor.ShaderRegister = 8;
        p[9].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
        p[9].Descriptor.ShaderRegister = 9;
        p[10].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
        p[10].Descriptor.ShaderRegister = 10;
        D3D12_DESCRIPTOR_RANGE maps{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 11, 0, 0};
        p[11].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        p[11].DescriptorTable = {1, &maps};
        p[11].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
        D3D12_STATIC_SAMPLER_DESC sampler{};
        sampler.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
        sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
        sampler.MaxAnisotropy = 1;
        sampler.ComparisonFunc = D3D12_COMPARISON_FUNC_NEVER;
        sampler.MaxLOD = D3D12_FLOAT32_MAX;
        sampler.ShaderRegister = 12;
        sampler.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
        D3D12_DESCRIPTOR_RANGE pool{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 13, 0, 0};
        p[12].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        p[12].DescriptorTable = {1, &pool};
        p[12].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
        D3D12_ROOT_SIGNATURE_DESC desc{13, p, 1, &sampler,
                                       D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT};
        ComPtr<ID3DBlob> blob, errors;
        check(D3D12SerializeRootSignature(&desc, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &errors),
              "Serialize effect layout");
        check(ctx.gpu->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(),
                                           IID_PPV_ARGS(&root)),
              "Create effect layout");
    }

    State pipeline(const Program& vs, const Program& ps, bool opaque, bool blend = false) {
        D3D12_INPUT_ELEMENT_DESC attributes[] = {
            {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
            {"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
            {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 24, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
            {"COLOR", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 32, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA,
             0}};
        D3D12_GRAPHICS_PIPELINE_STATE_DESC p{};
        p.pRootSignature = root.Get();
        p.VS = vs;
        p.PS = ps;
        if (opaque)
            p.InputLayout = {attributes, 4};
        p.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
        p.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
        p.RasterizerState.DepthClipEnable = TRUE;
        p.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
        if (blend) {
            auto& target = p.BlendState.RenderTarget[0];
            target.BlendEnable = TRUE;
            target.SrcBlend = target.SrcBlendAlpha = D3D12_BLEND_ONE;
            target.DestBlend = target.DestBlendAlpha = D3D12_BLEND_INV_SRC_ALPHA;
            target.BlendOp = target.BlendOpAlpha = D3D12_BLEND_OP_ADD;
        }
        p.DepthStencilState.DepthEnable = opaque;
        p.DepthStencilState.DepthWriteMask =
            opaque ? D3D12_DEPTH_WRITE_MASK_ALL : D3D12_DEPTH_WRITE_MASK_ZERO;
        p.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_LESS;
        p.DSVFormat = opaque ? DEPTH_FORMAT : DXGI_FORMAT_UNKNOWN;
        p.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        p.SampleMask = UINT_MAX;
        p.SampleDesc.Count = opaque ? 4 : 1;
        p.NumRenderTargets = 1;
        p.RTVFormats[0] = opaque ? HDR_FORMAT : OUTPUT_FORMAT;
        State state;
        check(ctx.gpu->CreateGraphicsPipelineState(&p, IID_PPV_ARGS(&state)), "Create graphics pass");
        return state;
    }

    void simulate(List& list, raysynapse::device::flow::Dispatch step) {
        const auto i = step.field, p = step.pressure;
        velocity[i].use(list, readAccess);
        field[i].use(list, readAccess);
        velocity[1 - i].use(list, writeAccess);
        field[1 - i].use(list, writeAccess);
        pressure[p].use(list, readAccess);
        pressure[1 - p].use(list, writeAccess);
        list.SetPipelineState(simulation[unsigned(step.pass)].Get());
        list.SetComputeRootShaderResourceView(1, velocity[i].address());
        list.SetComputeRootShaderResourceView(2, field[i].address());
        list.SetComputeRootUnorderedAccessView(3, velocity[1 - i].address());
        list.SetComputeRootUnorderedAccessView(4, field[1 - i].address());
        list.SetComputeRootShaderResourceView(5, pressure[p].address());
        list.SetComputeRootUnorderedAccessView(6, pressure[1 - p].address());
        list.Dispatch(8, 32, 16);
    }

    void collect(unsigned index) {
        Slot& slot = slots[index];
        ctx.wait(slot.serial);
        if (slot.sample < 0)
            return;
        SIZE_T offset = index * 32;
        Mapping map(*times.Get(), {offset, offset + 32});
        const auto* stamp = reinterpret_cast<const UINT64*>(map.data() + offset);
        auto& row = timings[slot.sample];
        for (unsigned j = 0; j < 3; j++)
            row[j] = double(stamp[j + 1] - stamp[j]) * 1000. / double(ctx.frequency);
        slot.sample = -1;
    }

    void draw(const Frame& frame, bool advance, bool show, const fs::path& output = {},
              bool measure = false) {
        const unsigned n = frameNumber++ % FRAME_COUNT;
        collect(n);
        auto start = Clock::now();
        Slot& slot = slots[n];
        List& list = *slot.list.Get();
        check(slot.commands->Reset(), "Reset allocator");
        check(list.Reset(slot.commands.Get(), nullptr), "Reset command list");
        {
            Mapping constants(*slot.uniform.Get());
            for (unsigned i = 0; i < (ordered ? 8u : 1u); ++i) {
                Frame snapshot = frame;
                snapshot.sort.x = float(i);
                std::memcpy(constants.data() + 512 * i, &snapshot, sizeof(snapshot));
            }
        }
        auto mark = [&](UINT i) {
            if (measure)
                list.EndQuery(queries.Get(), D3D12_QUERY_TYPE_TIMESTAMP, n * 4 + i);
        };
        mark(0);
        list.SetComputeRootSignature(root.Get());
        const auto address = slot.uniform->GetGPUVirtualAddress();
        list.SetComputeRootConstantBufferView(0, address);
        const bool simulateFX = frame.settings.y != 4;
        if (advance && simulateFX)
            raysynapse::device::flow::step(8, [&](auto dispatch) { simulate(list, dispatch); });
        if (simulateFX && (advance || ordered || frame.sim.options.x >= 16)) {
            velocity[0].use(list, readAccess);
            field[0].use(list, readAccess);
            motes.use(list, writeAccess);
            keys.use(list, writeAccess);
            args.use(list, writeAccess);
            list.SetComputeRootShaderResourceView(1, velocity[0].address());
            list.SetComputeRootShaderResourceView(2, field[0].address());
            if (advance || frame.sim.options.x >= 16) {
                // After projection the intermediate velocity grid is free
                // until the next tick. Reuse it for lights and shadows.
                velocity[1].use(list, writeAccess);
                list.SetComputeRootUnorderedAccessView(3, velocity[1].address());
                list.SetPipelineState(light.Get());
                list.Dispatch(lighting.groups, 1, 1);
            }
            list.SetComputeRootUnorderedAccessView(3, motes.address());
            list.SetComputeRootUnorderedAccessView(4, keys.address());
            list.SetComputeRootUnorderedAccessView(6, args.address());
            particles::schedule(capacity, advance, ordered, [&](auto dispatch) {
                list.SetComputeRootConstantBufferView(0, address + 512 * dispatch.digit);
                list.SetPipelineState(particlePipelines[unsigned(dispatch.pass)].Get());
                list.Dispatch(dispatch.groups, 1, 1);
                D3D12_RESOURCE_BARRIER barrier{};
                barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
                barrier.UAV.pResource = keys.buffer.Get();
                list.ResourceBarrier(1, &barrier);
            });
            motes.use(list, readAccess);
            keys.use(list, readAccess);
            args.use(list, D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT);
        }
        mark(1);
        Capture capture;
        if (show) {
            field[0].use(list, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
            velocity[0].use(list, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
            velocity[1].use(list, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
            list.SetGraphicsRootSignature(root.Get());
            ID3D12DescriptorHeap* heaps[] = {srv.get()};
            list.SetDescriptorHeaps(1, heaps);
            list.SetGraphicsRootDescriptorTable(11, srv.gpu(1));
            list.SetGraphicsRootShaderResourceView(10, velocity[1].address());
            list.SetGraphicsRootConstantBufferView(0, slot.uniform->GetGPUVirtualAddress());
            list.SetGraphicsRootShaderResourceView(1, velocity[0].address());
            list.SetGraphicsRootShaderResourceView(2, field[0].address());
            const bool water = frame.forward.w > 0;
            const auto count = indexSize / 4 - (water ? 6u : 0u);
            list.SetPipelineState(water ? wet.Get() : mesh.Get());
            auto target = rtvs.cpu(FRAME_COUNT), z = dsv.cpu(0);
            const float black[4]{};
            list.ClearRenderTargetView(target, black, 0, nullptr);
            list.ClearDepthStencilView(z, D3D12_CLEAR_FLAG_DEPTH, 1., 0, 0, nullptr);
            list.OMSetRenderTargets(1, &target, FALSE, &z);
            viewport(list, width, height);
            list.IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            D3D12_VERTEX_BUFFER_VIEW vb{geometry->GetGPUVirtualAddress(), vertexSize, sizeof(Vertex)};
            D3D12_INDEX_BUFFER_VIEW ib{indices->GetGPUVirtualAddress(), indexSize, DXGI_FORMAT_R32_UINT};
            list.IASetVertexBuffers(0, 1, &vb);
            list.IASetIndexBuffer(&ib);
            if (water) {
                auto view = rtvs.cpu(FRAME_COUNT + 1);
                transition(list, *reflected.Get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,
                           D3D12_RESOURCE_STATE_RENDER_TARGET);
                list.ClearRenderTargetView(view, black, 0, nullptr);
                list.OMSetRenderTargets(1, &view, FALSE, &z);
                list.SetPipelineState(mirror.Get());
                list.DrawIndexedInstanced(count, 1, 0, 0, 0);
                list.OMSetRenderTargets(1, &target, FALSE, &z);
                transition(list, *reflected.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET,
                           D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
                list.ClearDepthStencilView(z, D3D12_CLEAR_FLAG_DEPTH, 1., 0, 0, nullptr);
                list.SetPipelineState(wet.Get());
            }
            list.DrawIndexedInstanced(count, 1, 0, 0, 0);
            mark(2);
            transition(list, *color.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET,
                       D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
            const auto back = display.acquire();
            auto& surface = display.surface(back);
            transition(list, surface, D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_RENDER_TARGET);
            target = rtvs.cpu(back);
            list.OMSetRenderTargets(1, &target, FALSE, nullptr);
            list.SetGraphicsRootDescriptorTable(7, srv.gpu(0));
            list.SetGraphicsRootDescriptorTable(12, srv.gpu(2));
            list.SetPipelineState((water || frame.right.w > 0 || frame.up.w > 0 || frame.sim.options.x >= 8) ? composite.Get() : compositeDefault.Get());
            list.DrawInstanced(3, 1, 0, 0);
            if (simulateFX) {
                list.SetPipelineState(drawMotes.Get());
                list.SetGraphicsRootShaderResourceView(8, motes.address());
                list.SetGraphicsRootShaderResourceView(9, keys.address());
                if (ordered)
                    list.ExecuteIndirect(indirect.Get(), 1, args.buffer.Get(), 0, nullptr, 0);
                else if (capacity)
                    list.DrawInstanced(6, capacity, 0, 0);
            }
            mark(3);
            transition(list, *color.Get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,
                       D3D12_RESOURCE_STATE_RENDER_TARGET);
            if (!output.empty()) {
                transition(list, surface, D3D12_RESOURCE_STATE_RENDER_TARGET,
                           D3D12_RESOURCE_STATE_COPY_SOURCE);
                capture.record(ctx, list, surface);
                transition(list, surface, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_PRESENT);
            } else
                transition(list, surface, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PRESENT);
        }
        if (measure)
            list.ResolveQueryData(queries.Get(), D3D12_QUERY_TYPE_TIMESTAMP, n * 4, 4, times.Get(), n * 32);
        slot.serial = ctx.submit(list);
        if (measure) {
            slot.sample = int(timings.size());
            timings.push_back(
                {0., 0., 0., std::chrono::duration<double, std::milli>(Clock::now() - start).count()});
        }
        if (show)
            display.present(ctx, true);
        if (!output.empty()) {
            ctx.wait(slot.serial);
            capture.save(output);
        }
    }

    ~Player() {
        // A failed capture can unwind before finish(). Keep the submitted
        // frame's resources alive until the queue retires.
        try {
            ctx.drain();
        } catch (const std::exception& e) {
            std::fprintf(stderr, "%s\n", e.what());
        }
    }

    void finish(const fs::path& path) {
        for (unsigned i = 0; i < FRAME_COUNT; ++i)
            collect(i);
        ctx.drain();
        ctx.diagnostics();
        if (!path.empty()) {
            std::ofstream out(path);
            out << "simulation_ms,opaque_ms,volume_ms,submit_ms\n";
            for (const auto& row : timings)
                out << row[0] << "," << row[1] << "," << row[2] << "," << row[3] << "\n";
            if (!out)
                throw std::runtime_error("Unable to save timings");
        }
    }
};

struct Controls {
    Shot shot;
    sound::Playback audio;
    bool allowAudio = true;
    bool paused = false, step = false, fly = false;
    float orbit = 0, elevation = 0, radius = 0;
    vec3 target{};
    int mouseX = 0, mouseY = 0;
    unsigned gust = 0;
    void toggle() {
        if (fly) {
            shot.orbit = orbit;
            shot.elevation = elevation;
            shot.radius = radius;
            shot.target = target;
        } else {
            orbit = shot.orbit;
            elevation = shot.elevation;
            radius = shot.radius;
            target = shot.target;
            shot.target = vec3(shot.frame.eye);
            shot.radius = 0;
        }
        fly = !fly;
    }
    void move(float dt) {
        if (!fly)
            return;
        auto button = [](int key) { return GetAsyncKeyState(key) < 0 ? 1.f : 0.f; };
        shot.target +=
            dt * .55f *
            (vec3(shot.frame.forward) * (button('W') - button('S')) +
             vec3(shot.frame.right) * (button('D') - button('A')) + vec3(0, button('E') - button('Q'), 0));
    }
};

LRESULT CALLBACK events(HWND window, UINT message, WPARAM key, LPARAM data) {
    auto* controls = reinterpret_cast<Controls*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (!controls)
        return DefWindowProcW(window, message, key, data);
    auto& c = *controls;
    switch (message) {
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    case WM_LBUTTONDOWN:
        SetCapture(window);
        return 0;
    case WM_LBUTTONUP:
        ReleaseCapture();
        return 0;
    case WM_MOUSEMOVE: {
        int x = GET_X_LPARAM(data), y = GET_Y_LPARAM(data);
        if ((key & MK_LBUTTON) || c.fly) {
            c.shot.orbit -= float(x - c.mouseX) * .004f;
            c.shot.elevation = std::clamp(c.shot.elevation + float(y - c.mouseY) * .004f, -1.52f, 1.52f);
        }
        c.mouseX = x;
        c.mouseY = y;
        return 0;
    }
    case WM_MOUSEWHEEL:
        if (!c.fly)
            c.shot.zoom(std::exp(-.001f * float(GET_WHEEL_DELTA_WPARAM(key))));
        return 0;
    case WM_KEYDOWN:
        if (data & (1 << 30))
            return 0;
        if (key == VK_ESCAPE)
            DestroyWindow(window);
        if (key == VK_OEM_3)
            c.toggle();
        if (key == 'F')
            c.shot.fuel = !c.shot.fuel;
        if (key == 'C') {
            c.fly = false;
            c.shot.shore = !c.shot.shore;
            c.shot.entrance();
        }
        if (key == 'P')
            c.shot.water = !c.shot.water;
        if (key == 'B')
            c.shot.hearth = !c.shot.hearth;
        if (key == 'L')
            c.shot.scatter = !c.shot.scatter;
        if (key == 'T')
            c.shot.refraction = !c.shot.refraction;
        if (key == 'M' && c.allowAudio)
            c.audio.cycle();
        if (key == 'R') {
            c.audio.restart();
            c.shot.restart();
            c.shot.fuel = true;
            c.shot.wind = 0;
            c.gust = 0;
            c.step = true;
            c.shot.entrance();
            c.fly = false;
        }
        if (key == 'G') {
            c.gust = 48;
            c.paused = false;
        }
        if (key == VK_SPACE)
            c.paused = !c.paused;
        if (key == VK_OEM_PERIOD) {
            c.paused = true;
            c.step = true;
        }
        return 0;
    }
    return DefWindowProcW(window, message, key, data);
}

constexpr auto title = L"The Last Coal   |   B burn   L scatter   T refraction   G gust   F fuel   R restart   Space pause   ` fly";

std::wstring label(sound::Playback::Mode mode, sound::Playback::Status status) {
    using Status = sound::Playback::Status;
    const std::wstring name = mode == sound::Playback::Mode::music ? L"Fire + music" : L"Fire only";
    switch (status) {
    case Status::off: return L"Off";
    case Status::loading: return L"Loading";
    case Status::failed: return L"Unavailable, M to retry";
    case Status::silent: return name + L" (no speakers)";
    case Status::blocked:
    case Status::muted: return name + L" (muted)";
    case Status::playing: break;
    }
    return name;
}

HWND create(Controls& controls) {
    WNDCLASSW cls{};
    cls.hInstance = GetModuleHandleW(nullptr);
    cls.lpfnWndProc = events;
    cls.lpszClassName = L"RaySynapseLastCoal";
    cls.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    RegisterClassW(&cls);
    HWND window = CreateWindowW(cls.lpszClassName, title,
                                WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, 1280, 760, nullptr,
                                nullptr, cls.hInstance, nullptr);
    if (!window)
        throw std::runtime_error("Cannot create the window. Windows error " + std::to_string(GetLastError()));
    SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&controls));
    return window;
}
} // namespace coal
int main(int argc, char** argv) try {
    using namespace coal;
    Controls controls;
    auto& shot = controls.shot;
    fs::path capture, benchmark, sequence;
    unsigned ticks = 100, gust = 0, stop = 0;
    bool debug = false, ordered = true, take = false, recoverOptics = false;
    bool film = false, uhd = false;
    unsigned every = 2;
    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        auto next = [&]() -> std::string {
            if (++i >= argc)
                throw std::invalid_argument("Missing " + arg + " value");
            return argv[i];
        };
        if (arg == "--capture")
            capture = next();
        else if (arg == "--benchmark")
            benchmark = next();
        else if (arg == "--sequence")
            sequence = next();
        else if (arg == "--ticks")
            ticks = unsigned(std::stoul(next()));
        else if (arg == "--gust")
            gust = unsigned(std::stoul(next()));
        else if (arg == "--cut")
            stop = unsigned(std::stoul(next()));
        else if (arg == "--mode")
            shot.mode = unsigned(std::stoul(next()));
        else if (arg == "--water")
            shot.water = true;
        else if (arg == "--hearth")
            shot.hearth = true;
        else if (arg == "--scatter")
            shot.scatter = true;
        else if (arg == "--refraction")
            shot.refraction = true;
        else if (arg == "--recover-optics")
            recoverOptics = true;
        else if (arg == "--wind")
            shot.wind = std::stof(next());
        else if (arg == "--orbit")
            shot.orbit = std::stof(next());
        else if (arg == "--elevation")
            shot.elevation = std::stof(next());
        else if (arg == "--radius")
            shot.radius = std::stof(next());
        else if (arg == "--exposure")
            shot.exposure = std::stof(next());
        else if (arg == "--dense")
            ordered = false;
        else if (arg == "--particles") {
            auto count = std::stoul(next());
            if (count > particles::MAX_COUNT)
                throw std::invalid_argument("Particle count exceeds 65536");
            shot.active = shot.capacity = unsigned(count);
        } else if (arg == "--linear")
            shot.highOrder = false;
        else if (arg == "--debug")
            debug = true;
        else if (arg == "--shore") {
            shot.shore = true;
            shot.entrance();
        } else if (arg == "--target-y")
            shot.target.y = std::stof(next());
        else if (arg == "--film")
            film = true;
        else if (arg == "--uhd")
            uhd = true;
        else if (arg == "--every")
            every = unsigned(std::stoul(next()));
        else if (arg == "--take")
            take = true;
        else
            throw std::invalid_argument("Unknown option " + arg);
    }
    if (film && (take || !benchmark.empty() || (sequence.empty() && capture.empty()) ||
                 (sequence.empty() && (!ticks || ticks > Shot::filmTicks || ticks % 2)) ||
                 recoverOptics || stop || gust || shot.mode))
        throw std::invalid_argument("Use --film with --sequence or --capture and even --ticks 2..1080");
    if (every < 2 || every > Shot::filmTicks || every % 2 || (every != 2 && (!film || sequence.empty())))
        throw std::invalid_argument("--every requires --sequence and --film and an even interval 2..1080");
    if (uhd) {
        if (sequence.empty() && capture.empty())
            throw std::invalid_argument("Use --uhd for captures or sequences");
        width = 3840;
        height = 2160;
    }
    if (!std::isfinite(shot.target.y))
        throw std::invalid_argument("Use a finite camera height");
    if (!sequence.empty() && (!benchmark.empty() || !capture.empty()))
        throw std::invalid_argument("Capture, sequence and benchmark runs must be separate");
    if (take && (capture.empty() || ticks > 720 || !benchmark.empty()))
        throw std::invalid_argument("Use --take with --capture and --ticks 1..720");
    if (recoverOptics && (capture.empty() || !benchmark.empty() || shot.mode != 0 ||
                          !shot.scatter || !shot.refraction))
        throw std::invalid_argument("Use --recover-optics with --capture, --scatter and --refraction in mode 0");
    const bool interactive = capture.empty() && benchmark.empty() && sequence.empty();
    controls.allowAudio = interactive && !debug;
    HWND window = interactive ? create(controls) : nullptr;
    auto directory = fs::absolute(argv[0]).parent_path();
    controls.audio = sound::Playback(directory / "audio");
    Player player(window, directory, debug, shot.capacity, ordered);
    if (interactive) {
        std::pair heard{sound::Playback::Mode::fire, sound::Playback::Status::failed};
        auto previous = Clock::now();
        double owed = 1.;
        ShowWindow(window, SW_SHOW);
        MSG msg{};
        while (msg.message != WM_QUIT) {
            while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
                if (msg.message == WM_QUIT)
                    break;
            }
            if (msg.message == WM_QUIT)
                break;
            auto now = Clock::now();
            double dt = std::min(.05, std::chrono::duration<double>(now - previous).count());
            previous = now;
            controls.move(float(dt));
            if (!controls.paused)
                owed += dt * 60.;
            unsigned steps = unsigned(owed);
            owed -= steps;
            if (controls.step) {
                steps = 1;
                controls.step = false;
            }
            for (unsigned i = 0; i < std::max(steps, 1u); ++i) {
                float wind = shot.wind;
                if (controls.gust && steps) {
                    shot.wind += 1.55f * std::sin(3.14159265f * float(48 - controls.gust) / 48.f);
                    --controls.gust;
                }
                shot.update(width, height, steps > 0);
                shot.wind = wind;
                player.draw(shot.frame, steps > 0, i + 1 >= steps);
            }
            if (controls.allowAudio) {
                bool muted = controls.paused || GetForegroundWindow() != window || IsIconic(window);
                const auto status = controls.audio.update(shot.frame, float(dt), muted);
                if (const std::pair current{controls.audio.playing(), status}; current != heard) {
                    heard = current;
                    SetWindowTextW(window, (std::wstring(title) + L"   |   M audio   " + label(heard.first, heard.second)).c_str());
                }
            }
        }
    } else if (film) {
        if (!sequence.empty() && !fs::create_directories(sequence))
            throw std::invalid_argument("Choose a fresh sequence folder");
        shot.hearth = shot.water = shot.refraction = shot.scatter = true;
        const unsigned end = sequence.empty() ? ticks : Shot::filmTicks;
        for (unsigned i = 1; i <= Shot::leadIn + end; ++i) {
            const unsigned time = i > Shot::leadIn ? i - Shot::leadIn : 0;
            shot.film(time);
            shot.update(width, height, true);
            fs::path file;
            if (sequence.empty() && time == end)
                file = capture;
            if (!sequence.empty() && time && time % every == 0)
                file = sequence / ("coal-" + std::to_string(time / 2) + ".png");
            player.draw(shot.frame, true, !file.empty(), file);
        }
    } else if (!sequence.empty()) {
        if (!fs::create_directories(sequence))
            throw std::runtime_error("Choose a fresh sequence folder");
        for (unsigned i = 1; i <= 720; ++i) {
            shot.take(i);
            shot.update(width, height, true);
            fs::path file;
            if (i % 2 == 0)
                file = sequence / ("coal-" + std::to_string(i / 2) + ".png");
            player.draw(shot.frame, true, !file.empty(), file);
        }
    } else {
        const float initial = shot.wind;
        if (!benchmark.empty())
            ticks = 420;
        if (ticks == 0)
            throw std::invalid_argument("Use --ticks with a number from 1");
        for (unsigned i = 1; i <= ticks; i++) {
            if (stop && i >= stop)
                shot.fuel = false;
            if (take)
                shot.take(i);
            if (gust && i >= gust)
                shot.wind =
                    initial + (i - gust < 48 ? 1.55f * std::sin(3.14159265f * float(i - gust) / 48.f) : 0.f);
            shot.update(width, height, true);
            player.draw(shot.frame, true, i == ticks || !benchmark.empty(),
                        i == ticks && !recoverOptics ? capture : fs::path{},
                        !benchmark.empty() && i > 60);
        }
        if (recoverOptics) {
            shot.scatter = shot.refraction = false;
            shot.update(width, height, false);
            player.draw(shot.frame, false, true, capture);
        }
    }
    player.finish(benchmark);
    if (!interactive && sequence.empty()) {
        std::cout << std::boolalpha << "Review {\"tick\":" << ticks << ",\"mode\":" << shot.mode
                  << ",\"samples\":4,\"highOrder\":" << shot.highOrder
                  << ",\"water\":" << (shot.frame.forward.w > 0)
                  << ",\"hearth\":" << (shot.frame.sim.options.x >= 8)
                  << ",\"scatter\":" << (shot.frame.right.w > 0) << ",\"refraction\":" << (shot.frame.up.w > 0)
                  << ",\"recovered\":" << recoverOptics
                  << ",\"camera\":{\"orbit\":" << shot.orbit << ",\"elevation\":" << shot.elevation
                  << ",\"radius\":" << shot.radius << ",\"y\":" << shot.target.y << "},\"exposure\":" << shot.exposure
                  << ",\"capacity\":" << shot.capacity << ",\"ordered\":" << ordered
                  << ",\"fuel\":" << shot.fuel << ",\"vendor\":\"" << player.ctx.name
                  << "\",\"fallback\":false}\n";
    }
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << "\n";
    return 1;
}
