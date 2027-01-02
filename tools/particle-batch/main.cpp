#include <raysynapse/device/d3d12/particles.hpp>
#include <raysynapse/device/particle-curve.hpp>
#include "receiver.hpp"
#include <fstream>
#include <iostream>
#include <vector>

using namespace raysynapse::gpu::d3d12;
using Particle = particle::Particle;

void require(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}

template <class Call> void rejects(Call call) {
    try {
        call();
    } catch (const std::invalid_argument&) {
        return;
    }
    throw std::runtime_error("Invalid input accepted");
}

std::vector<std::byte> readShader(const std::filesystem::path& directory, std::string_view name) {
    auto path = directory / (std::string(name) + ".dxil");
    std::ifstream input(path, std::ios::binary | std::ios::ate);
    if (!input || input.tellg() <= 0)
        throw std::runtime_error("Missing " + path.string());
    std::vector<std::byte> bytes(static_cast<std::size_t>(input.tellg()));
    input.seekg(0);
    if (!input.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size())))
        throw std::runtime_error("Cannot read " + path.string());
    return bytes;
}

template <class T> std::vector<T> read(Context& device, ID3D12Resource& source, std::size_t count) {
    const auto bytes = count * sizeof(T);
    auto staging =
        device.buffer(bytes, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_HEAP_TYPE_READBACK, L"Particle readback");
    auto owner = device.allocator();
    auto command = device.commandList(*owner.Get());
    command->CopyBufferRegion(staging.Get(), 0, &source, 0, bytes);
    device.wait(device.submit(*command.Get()));
    Mapping mapping(*staging.Get(), {0, bytes});
    std::vector<T> data(count);
    std::memcpy(data.data(), mapping.data(), bytes);
    return data;
}

void checkDraw(Context& device, ParticleBatch& batch, const std::filesystem::path& directory, bool styled) {
    D3D12_ROOT_PARAMETER params[3]{};
    for (unsigned i = 0; i < 2; ++i) {
        params[i].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
        params[i].Descriptor.ShaderRegister = i;
        params[i].ShaderVisibility = D3D12_SHADER_VISIBILITY_VERTEX;
    }
    params[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
    params[2].Descriptor.ShaderRegister = 2;
    params[2].ShaderVisibility = D3D12_SHADER_VISIBILITY_VERTEX;
    D3D12_ROOT_SIGNATURE_DESC layout{3, params, 0, nullptr, D3D12_ROOT_SIGNATURE_FLAG_NONE};
    ComPtr<ID3DBlob> blob, errors;
    check(D3D12SerializeRootSignature(&layout, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &errors), "Probe layout");
    ComPtr<ID3D12RootSignature> root;
    check(device.gpu->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(),
                                          IID_PPV_ARGS(&root)),
          "Probe root");
    const auto vs = readShader(directory, "probeVS"), ps = readShader(directory, "probePS");
    D3D12_GRAPHICS_PIPELINE_STATE_DESC desc{};
    desc.pRootSignature = root.Get();
    desc.VS = {vs.data(), vs.size()};
    desc.PS = {ps.data(), ps.size()};
    desc.SampleMask = UINT_MAX;
    desc.SampleDesc.Count = 1;
    desc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    desc.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    desc.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    desc.RasterizerState.DepthClipEnable = TRUE;
    desc.NumRenderTargets = 1;
    desc.RTVFormats[0] = OUTPUT_FORMAT;
    auto& blend = desc.BlendState.RenderTarget[0];
    blend.SrcBlend = blend.SrcBlendAlpha = D3D12_BLEND_ONE;
    blend.DestBlend = blend.DestBlendAlpha = D3D12_BLEND_ZERO;
    blend.BlendOp = blend.BlendOpAlpha = D3D12_BLEND_OP_ADD;
    blend.LogicOp = D3D12_LOGIC_OP_NOOP;
    blend.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    ComPtr<ID3D12PipelineState> pipeline;
    check(device.gpu->CreateGraphicsPipelineState(&desc, IID_PPV_ARGS(&pipeline)), "Draw pipeline");
    auto image = device.create(imageDesc(1, 1, OUTPUT_FORMAT, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET),
                               D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_HEAP_TYPE_DEFAULT, L"Probe pixel");
    auto staging =
        device.buffer(256, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_HEAP_TYPE_READBACK, L"Pixel readback");
    Descriptors targets;
    targets.create(*device.gpu.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 1);
    auto target = targets.cpu(0);
    device.gpu->CreateRenderTargetView(image.Get(), nullptr, target);
    std::array<Particle, 3> source{};
    source[0].positionAge[2] = 2;
    source[0].style = {0, 1, 0, 1};
    source[1].positionAge[2] = 7;
    source[1].style = {1, 0, 0, 1};
    source[2].positionAge[2] = -1;
    source[2].style = {0, 0, 1, 1};
    using Key = raysynapse::render::fx::LifetimeKey;
    const std::array keys{Key{.25f, .25f, {0, .25f, 1, .25f}}, Key{.75f, .5f, {.5f, 1, 1, 1}}};
    if (styled) {
        source[0].positionAge[3] = .5f;
        source[0].style = {1, 1, 1, 1};
    }
    const auto curve =
        particle::packParticleCurve(styled ? std::span<const Key>(keys) : std::span<const Key>{});
    auto material = device.buffer(768, D3D12_RESOURCE_STATE_GENERIC_READ, D3D12_HEAP_TYPE_UPLOAD, L"Curve");
    {
        Mapping bytes(*material.Get());
        std::memcpy(bytes.data(), &curve, sizeof(curve));
    }
    for (auto& p : source)
        p.velocityLife[3] = p.priorSize[3] = 1;
    batch.load(source);
    batch.run({.steps = 0, .vertices = 3});

    auto owner = device.allocator();
    auto list = device.commandList(*owner.Get());
    list->SetGraphicsRootSignature(root.Get());
    list->SetPipelineState(pipeline.Get());
    list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    const D3D12_VIEWPORT viewport{0, 0, 1, 1, 0, 1};
    const D3D12_RECT rect{0, 0, 1, 1};
    list->RSSetViewports(1, &viewport);
    list->RSSetScissorRects(1, &rect);
    list->OMSetRenderTargets(1, &target, FALSE, nullptr);
    batch.bind(*list.Get(), 0, 1);
    list->SetGraphicsRootConstantBufferView(2, material->GetGPUVirtualAddress());
    batch.draw(*list.Get());
    transition(*list.Get(), *image.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET,
               D3D12_RESOURCE_STATE_COPY_SOURCE);
    D3D12_TEXTURE_COPY_LOCATION from{}, to{};
    from.pResource = image.Get();
    from.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    to.pResource = staging.Get();
    to.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    to.PlacedFootprint.Footprint = {OUTPUT_FORMAT, 1, 1, 1, 256};
    list->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
    device.wait(device.submit(*list.Get()));
    const Mapping pixel(*staging.Get(), {0, 4});
    const unsigned char plain[]{0, 255, 0, 255}, tinted[]{64, 159, 96, 159};
    require(std::memcmp(pixel.data(), styled ? tinted : plain, 4) == 0,
            "Indirect particle appearance failed");
}

void checkMotion(Context& device, const ParticleBatch::Shaders& shaders) {
    ParticleBatch batch(device, shaders, 3, .125f);
    auto velocity =
        device.buffer(128, D3D12_RESOURCE_STATE_GENERIC_READ, D3D12_HEAP_TYPE_UPLOAD, L"Velocity");
    {
        Mapping mapping(*velocity.Get());
        const particle::Vec4 cell{4, 0, 0, 0};
        for (unsigned i = 0; i < 8; ++i)
            std::memcpy(mapping.data() + i * sizeof(cell), &cell, sizeof(cell));
    }
    ParticleInput input{.steps = 2,
                        .active = 1,
                        .rate = 8,
                        .floorContact = true,
                        .flow = ParticleFlow{velocity, {2, 2, 2}, {}, 1}};
    input.source.centreRadius = {1, 1, 1, .5f};
    input.source.launchDrag = {0, -2, 0, 1};
    input.motion.floorHeight = .5f;
    input.motion.restitution = .5f;
    auto invalid = input;
    invalid.flow->grid[0] = 3;
    rejects([&] { batch.run(invalid); });
    invalid.flow->buffer = &batch.pool();
    rejects([&] { batch.run(invalid); });
    batch.run(input);
    const auto records = read<Particle>(device, batch.pool(), 3);
    const auto& p = records[0];
    const auto decay = std::exp(-.125f);
    require(std::abs(p.velocityLife[0] - 4 * (1 - decay)) < .00001f &&
                std::abs(p.velocityLife[1] - decay) < .00001f && p.positionAge[1] == 1 &&
                records[1].positionAge[3] < 0 && records[2].positionAge[3] < 0,
            "Flow or floor");
    batch.run({.active = 0});
    require(!read<D3D12_DRAW_ARGUMENTS>(device, batch.arguments(), 1)[0].InstanceCount, "Active cutoff");
    device.diagnostics();
}

std::size_t test(Context& device, const ParticleBatch::Shaders& shaders, unsigned count, unsigned hz,
                 const std::filesystem::path& directory) {
    ParticleBatch batch(device, shaders, count, 1.f / hz);
    rejects([&] { batch.run({.active = count + 1}); });
    rejects([&] { batch.run({.steps = 9}); });
    rejects([&] { batch.run({.forward = {0, 0, 0}}); });
    rejects([&] { batch.run({.flow = ParticleFlow{}}); });
    rejects([&] { batch.run({.nearDepth = 3, .farDepth = 2}); });
    require(!batch.run({.steps = 0}) && !batch.tick() && !batch.ready(), "Invalid state change");
    if (!count) {
        require(!batch.run() && !batch.ready(), "Empty dispatch");
        return 0;
    }
    if (count == 129 && hz == 60) {
        checkDraw(device, batch, directory, false);
        checkDraw(device, batch, directory, true);
        std::cout << "Empty and interpolated curve pixels passed\n";
    }
    std::vector<Particle> loaded(count);
    for (unsigned i = 0; i < count; ++i) {
        loaded[i].positionAge = {0, 0, float(i * 19 % 17) - 8, i % 13 == 12 ? -1.f : 0.f};
        loaded[i].velocityLife[3] = .25f;
        loaded[i].priorSize[3] = .5f;
    }
    batch.load(loaded);
    std::size_t compared = 0;
    for (float sign : {1.f, -1.f}) {
        batch.run({.steps = 0, .forward = {0, 0, sign}, .nearDepth = 1, .farDepth = 7, .vertices = 3});
        auto args = read<D3D12_DRAW_ARGUMENTS>(device, batch.arguments(), 1)[0];
        auto order = read<std::array<unsigned, 2>>(device, batch.order(), count);
        std::vector<unsigned> reference;
        auto depth = [&](unsigned i) { return sign * loaded[i].positionAge[2]; };
        for (unsigned i = 0; i < count; ++i)
            if (loaded[i].positionAge[3] >= 0 && depth(i) > 1 && depth(i) <= 7)
                reference.push_back(i);
        std::stable_sort(reference.begin(), reference.end(),
                         [&](unsigned i, unsigned j) { return depth(i) > depth(j); });
        require(args.VertexCountPerInstance == 3 && !args.StartInstanceLocation &&
                    !args.StartVertexLocation && args.InstanceCount == reference.size(),
                "Indirect arguments");
        for (unsigned i = 0; i < reference.size(); ++i)
            require(order[i][1] == reference[i], "Unstable order");
        compared += reference.size();
    }
    auto paused = read<Particle>(device, batch.pool(), count);
    require(!std::memcmp(paused.data(), loaded.data(), count * sizeof(Particle)) && batch.tick() == 1,
            "Paused mutation");

    ParticleInput input{.steps = 8, .seed = 17, .rate = float(hz)};
    input.source.centreRadius = {0, 0, 1, 1};
    input.source.spreadLifetime[3] = .5f;
    input.source.launchDrag = {0, 1, 0, 0};
    input.source.style = {2, 1, .25f, 1};
    input.source.velocityVariation[0] = .5f;
    batch.reset();
    batch.run(input);
    auto first = read<Particle>(device, batch.pool(), count);
    require(std::abs(first[0].positionAge[1] - 7.f / hz) < .00001f && first[0].style == input.source.style,
            "Source or time step");
    batch.reset();
    input.steps = 1;
    for (unsigned i = 0; i < 8; i++)
        batch.run(input);
    auto second = read<Particle>(device, batch.pool(), count);
    require(!std::memcmp(first.data(), second.data(), count * sizeof(Particle)), "Replay mismatch");
    for (unsigned i = 0; i < 8; i++)
        batch.run({.steps = 8});
    require(!read<D3D12_DRAW_ARGUMENTS>(device, batch.arguments(), 1)[0].InstanceCount, "Drain");
    device.diagnostics();
    return compared;
}

void checkInteractions(Context& device, const ParticleBatch::Shaders& shaders,
                       const std::filesystem::path& directory) {
    using History = std::array<unsigned, 4>;
    const auto kernel = readShader(directory, "particleInteract");
    ParticleBatch batch(device, shaders, 11, .125f, kernel);
    std::array<particle::Triangle, 2> mesh{
        particle::Triangle{{-2, 0, -1}, {2, 0, -1}, {0, 0, 3}},
        particle::Triangle{{-2, -.25f, -1}, {2, -.25f, -1}, {0, -.25f, 3}}};
    std::array<particle::Child, 2> chain{particle::Child{.trigger = particle::Trigger::impact,
                                                         .count = 2,
                                                         .seed = 11,
                                                         .velocity = {0, 2, 0},
                                                         .variation = {.5f, 0, 0},
                                                         .radius = .0625f,
                                                         .lifetime = .125f,
                                                         .style = {1, 0, 1, 1},
                                                         .minImpactSpeed = .35f},
                                         particle::Child{.trigger = particle::Trigger::death,
                                                         .count = 1,
                                                         .radius = .03125f,
                                                         .lifetime = .5f,
                                                         .style = {0, 1, 1, 1}}};
    batch.setInteractions(mesh, chain, .5f);
    require(batch.roots() == 2, "Family reservation");
    std::array<Particle, 2> source{};
    source[0] = {{0, 1, 1, 0}, {0, -16, 0, 1}, {0, 1, 1, .125f}, {}};
    source[1] = {{4, 1, 1, 0}, {0, -16, 0, 1}, {4, 1, 1, .125f}, {}};
    batch.load(source);
    auto invalid = chain;
    invalid[1].count = 6;
    rejects([&] { batch.setInteractions(mesh, invalid); });
    rejects([&] { batch.setInteractions(std::array<particle::Triangle, 1>{}); });
    rejects([&] { batch.load(std::array<Particle, 3>{}); });
    require(batch.roots() == 2 && batch.tick() == 1, "Rejected interaction changed state");
    ParticleInput input{.seed = 7};
    input.motion.restitution = .5f;
    batch.run(input);
    auto p = read<Particle>(device, batch.pool(), 11);
    auto h = read<History>(device, *batch.eventCounters(), 11);
    require(p[0].positionAge[1] == .6875f && p[0].velocityLife[1] == 8 && p[1].positionAge[1] == -1 &&
                h[0] == History{0, 1, 0, 0} && h[1] == History{},
            "Nearest face or miss");
    for (unsigned i : {2u, 4u})
        require(p[i].positionAge[3] == 0 && p[i].positionAge[1] == .0625f && p[i].style == chain[0].style &&
                    h[i] == History{1, 0, 0, 0},
                "Impact child");
    require(p[2].velocityLife[0] != p[4].velocityLife[0] && p[10].positionAge[3] < 0 &&
                read<D3D12_DRAW_ARGUMENTS>(device, batch.arguments(), 1)[0].InstanceCount == 4,
            "Independent children");
    batch.run(input);
    auto after = read<Particle>(device, batch.pool(), 11);
    h = read<History>(device, *batch.eventCounters(), 11);
    for (unsigned i : {6u, 8u})
        require(after[i].positionAge[3] == 0 && after[i].positionAge[1] == .3125f &&
                    after[i].style == chain[1].style && h[i] == History{2, 0, 0, 0} && h[i - 4][2] == 1,
                "Death chain");
    batch.run({.steps = 0, .forward = {0, 0, -1}});
    require(read<History>(device, *batch.eventCounters(), 11) == h, "Paused event mutation");
    batch.load(source);
    input.steps = 2;
    batch.run(input);
    auto replay = read<Particle>(device, batch.pool(), 11);
    require(!std::memcmp(replay.data(), after.data(), 11 * sizeof(Particle)) &&
                read<History>(device, *batch.eventCounters(), 11) == h,
            "Event replay");
    batch.load(source);
    batch.run({.active = 1});
    require(read<History>(device, *batch.eventCounters(), 1)[0] == History{0, 1, 0, 2}, "Bounded drops");
    batch.setInteractions(std::array{particle::Triangle{{0, 0, 0}, {2, 0, 0}, {0, 0, 2}}});
    source[0].positionAge = {-.0625f, 1, .5f, 0};
    source[1].positionAge = {-.0625f, 1, -.0625f, 0};
    batch.load(source);
    batch.run();
    p = read<Particle>(device, batch.pool(), 2);
    require(p[0].velocityLife[0] < 0 && p[1].velocityLife[0] < 0 && p[1].velocityLife[2] < 0,
            "Edge or vertex");
    auto thin = source;
    for (unsigned i = 0; i < 2; ++i) {
        thin[i].positionAge = {-.00006f, 5, i ? -.00004f : .5f, 0};
        thin[i].velocityLife = {0, -80, 0, 1};
        thin[i].priorSize = {0, 0, 0, .0001f};
    }
    batch.load(thin);
    batch.run();
    p = read<Particle>(device, batch.pool(), 2);
    require(p[0].velocityLife[0] < 0 && p[1].velocityLife[2] < 0, "Thin edge and cap");
    auto death = chain[1];
    death.radius = .1f;
    batch.setInteractions({}, std::array{death});
    thin[0] = {{0, .05f, 0, 0}, {1, 0, 0, 1}, {0, .05f, 0, .1f}, {}};
    thin[1] = {{0, .05f, 0, 0}, {1, 0, 0, .125f}, {0, .05f, 0, .05f}, {}};
    batch.load(thin);
    batch.run({.floorContact = true});
    p = read<Particle>(device, batch.pool(), 11);
    h = read<History>(device, *batch.eventCounters(), 11);
    require(p[0].positionAge[1] == .1f && p[6].positionAge[1] == .1f && p[6].priorSize[1] == .1f &&
                !h[0][1] && !h[1][1],
            "Floor repair without false impacts");
    batch.setInteractions();
    require(!batch.tick() && batch.roots() == 11 && !batch.eventCounters(), "Disable interactions");
    batch.load(source);
    batch.run();
    require(read<Particle>(device, batch.pool(), 1)[0].positionAge[1] == -1, "Off recovery");
    device.diagnostics();
    std::cout << "Swept mesh, impact and death generations, bounded overflow, pause and recovery passed\n";
}

void checkDense(Context& device, const ParticleBatch::Shaders& shaders,
                const std::filesystem::path& directory) {
    const auto kernel = readShader(directory, "particleInteract");
    auto mesh = fixture::receiver();
    const auto drops = fixture::drops();
    ParticleBatch batch(device, shaders, unsigned(drops.size()), .125f, kernel, 32768);
    batch.setInteractions(mesh);
    batch.load(drops);
    mesh.push_back(mesh[0]);
    rejects([&] { batch.setInteractions(mesh); });
    require(batch.tick() == 1, "Rejected dense input changed state");
    ParticleInput input{};
    input.motion.restitution = .5f;
    batch.run(input);
    const auto slots = read<Particle>(device, batch.pool(), drops.size());
    const auto events = read<std::array<unsigned, 4>>(device, *batch.eventCounters(), drops.size());
    for (unsigned i = 0; i < drops.size(); ++i) {
        const auto& p = drops[i].positionAge;
        const auto expected =
            i == 256 ? -.5f : .4375f + 1.5f * fixture::height(unsigned(p[0]), unsigned(p[2]));
        require(slots[i].positionAge[1] == expected && events[i][1] == unsigned(i != 256),
                "Large mesh sweep");
    }
    batch.setInteractions(std::span(mesh).first(2));
    batch.load(drops);
    batch.run(input);
    require(read<Particle>(device, batch.pool(), 1)[0].positionAge[1] == -.5f, "Large to small replacement");
    batch.setInteractions(fixture::corner(), fixture::child);
    batch.load(std::span(&fixture::source, 1));
    batch.run(input);
    const auto child = read<Particle>(device, batch.pool(), 129)[128];
    require(child.positionAge[0] == .125f && child.positionAge[1] == .0625f,
            "Threaded equal-time contact priority");
    device.diagnostics();
    std::cout << "32768 triangles, 257 drops and direct replacement passed\n";
}

// All contacts are read after the draw submission. The first half is the
// existing uint4 counters. The optional second half holds float4 reports.
void checkMoving(Context& device, const ParticleBatch::Shaders& shaders,
                 const std::filesystem::path& directory) {
    const auto kernel = readShader(directory, "particleInteract");
    ParticleBatch batch(device, shaders, 6, .125f, kernel, 257, true);
    ParticleInput input{};
    input.motion.restitution = .5f;
    const auto report = [&]() { return read<particle::Vec4>(device, *batch.eventCounters(), 12); };
    const std::array drop{fixture::drop(0, 0, 0)};
    rejects([&] { batch.setMovingCollider(fixture::start, fixture::lift); });
    batch.setInteractions(fixture::start, fixture::burst, .5f);
    batch.load(drop);
    batch.setMovingCollider(fixture::start, fixture::lift);
    batch.run({.steps = 0});
    require(batch.tick() == 1 && batch.ready() && batch.roots() == 3, "Pause consumed a pose");
    rejects([&] { batch.setMovingCollider(fixture::start, fixture::rising); });
    rejects([&] { batch.setMovingCollider(fixture::start, std::array<particle::Triangle, 1>{}); });
    batch.run(input);
    auto h = report();
    auto p = read<Particle>(device, batch.pool(), 6);
    require(h[6] == particle::Vec4{.4375f, 2, 16, 0} && h[9][0] == -1 && p[0].positionAge[0] == .0703125f &&
                p[0].positionAge[1] == 1.6875f && p[0].velocityLife[0] == 1 && p[0].velocityLife[1] == 24 &&
                p[3].positionAge[0] == .140625f && p[3].positionAge[1] == 1.0625f,
            "Translation and attached burst");
    batch.run(input);
    const auto after = read<Particle>(device, batch.pool(), 6);
    require(report()[6][0] == -1 && after[0].positionAge[1] == 4.6875f, "Stale motion");
    batch.setMovingCollider(fixture::start, fixture::lift);
    batch.load(drop);
    input.steps = 2;
    batch.run(input);
    auto replay = read<Particle>(device, batch.pool(), 6);
    require(!std::memcmp(replay.data(), after.data(), 6 * sizeof(Particle)) && report()[6][0] == -1,
            "Motion replay in catch-up call");
    input.steps = 1;
    batch.setMovingCollider(fixture::start, fixture::bend);
    batch.load(std::array{fixture::drop(0, 0, 0, .01f)});
    batch.run(input);
    h = report();
    require(std::abs(h[6][0] - .329955f) < 1e-5 && std::abs(h[6][2] - 24.00651f) < 1e-4 &&
                read<Particle>(device, batch.pool(), 1)[0].velocityLife[2] < 0,
            "Deforming face");
    batch.load(fixture::rim);
    batch.setMovingCollider(fixture::edgeA, fixture::edgeB);
    batch.run(input);
    h = report();
    require(std::abs(h[6][0] - .49f) < 1e-5 && std::abs(h[7][0] - .4925f) < 1e-5 && h[8][0] == -1 &&
                std::abs(h[6][2] - 80) < 1e-4,
            "Moving edge, vertex and miss");
    batch.setInteractions(fixture::walls);
    batch.setMovingCollider(fixture::walls, fixture::rising);
    batch.load(std::array{fixture::drop(0, .5f, 0, .1f, 20.8f)});
    input.motion.restitution = 1;
    batch.run(input);
    h = report();
    require(read<unsigned>(device, *batch.eventCounters(), 2)[1] == 2 && std::abs(h[6][0] - .25f) < 1e-5 &&
                std::abs(read<Particle>(device, batch.pool(), 1)[0].positionAge[1] - 1.5f) < 1e-5,
            "Moving corridor");
    const auto from = fixture::translated(-1), to = fixture::translated(1);
    batch.setInteractions(from);
    batch.setMovingCollider(from, to);
    batch.load(std::array{fixture::drop(.5f, 0, .5f), fixture::drop(512.5f, 0, .5f),
                          fixture::drop(1024.5f, 0, .5f)});
    batch.run(input);
    h = report();
    for (unsigned i = 6; i < 9; ++i)
        require(h[i] == particle::Vec4{.4375f, 0, 16, 0}, "Swept tree");
    batch.setMovingCollider(from, to);
    batch.reset();
    batch.load(std::array{fixture::drop(.5f, 0, .5f)});
    batch.run(input);
    require(report()[6][0] == -1, "Motion reset");
    batch.setInteractions();
    require(!batch.eventCounters() && batch.tick() == 0, "Moving receiver removal");
    device.diagnostics();
    std::cout << "Moving faces, edges, receiver bounds, events, replay and reset passed\n";
}

int main(int argc, char** argv) try {
    require(argc == 2, "Usage: particle-batch SHADER_DIRECTORY");
    ParticleBatch::Shaders shaders{};
    std::array<std::vector<std::byte>, shaders.size()> blobs;
    for (unsigned i = 0; i < blobs.size(); ++i) {
        blobs[i] = readShader(argv[1], ParticleBatch::entries[i]);
        shaders[i] = blobs[i];
    }
    Context device({.validate = true});
    std::cout << device.name << std::endl;
    checkMotion(device, shaders);
    checkInteractions(device, shaders, argv[1]);
    checkDense(device, shaders, argv[1]);
    checkMoving(device, shaders, argv[1]);
    std::size_t compared = 0;
    for (unsigned hz : {30u, 60u, 120u})
        for (unsigned count : {0u, 1u, 129u, 1024u, 65536u})
            compared += test(device, shaders, count, hz, argv[1]);
    device.drain();
    require(compared == 130383, "Missing slots");
    std::cout << compared << " slot comparisons, indirect pixel, flow, floor, replay and drain passed\n";
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
