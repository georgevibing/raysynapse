#pragma once

#include "../particle-interactions.hpp"
#include "context.hpp"
#include <algorithm>
#include <cstring>
#include <limits>
#include <optional>

namespace engine::gpu::d3d12 {

namespace particle = engine::device::particles;

struct ParticleFlow {
    Resource buffer;
    std::array<unsigned, 3> grid{};
    std::array<float, 3> origin{};
    float spacing = 0;
};

struct ParticleInput {
    unsigned steps = 1;
    std::optional<unsigned> active;
    unsigned seed = 0;
    float rate = 0;
    particle::PointSource source;
    particle::Motion motion;
    bool floorContact = false;
    std::optional<ParticleFlow> flow;
    std::array<float, 3> eye{}, forward{0, 0, 1};
    float nearDepth = 0, farDepth = 0;
    unsigned vertices = 6;
};

// Owns a sorted particle pool on one Context queue. Use on one thread. The
// Context must outlive the batch. Submit all consumers before the next run,
// load or teardown.
class ParticleBatch {
  public:
    static constexpr std::array<std::string_view, 6> entries{"particleStep",      "particleKeys",
                                                             "particleHistogram", "particlePrefix",
                                                             "particleScatter",   "particleIndirect"};
    using Shaders = std::array<std::span<const std::byte>, entries.size()>;

    ParticleBatch(Context& device, const Shaders& shaders, unsigned capacity, float dt = 1.f / 60.f,
                  std::span<const std::byte> interactionShader = {},
                  unsigned maxTriangles = particle::InteractionPlan::smallTriangles, bool moving = false)
        : context(device), count(capacity), delta(dt), triangleBudget(maxTriangles), motionEnabled(moving) {
        if (moving && interactionShader.empty())
            throw std::invalid_argument("Moving contacts require particleInteract.dxil");
        const auto sizes = particle::layout(count, true);
        const auto recordLimit = particle::InteractionPlan::recordLimit(maxTriangles, moving);
        if (!std::isnormal(delta) || delta <= 0 || delta > 1)
            throw std::invalid_argument("Particle step must be positive and at most one second");
        for (auto bytes : shaders)
            if (bytes.empty())
                throw std::invalid_argument("Missing particle shader");
        createPipelines(shaders, interactionShader);
        auto writable = [&](UINT64 bytes, std::wstring_view label) {
            return context.buffer(bytes, D3D12_RESOURCE_STATE_COMMON, D3D12_HEAP_TYPE_DEFAULT, label,
                                  D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
        };
        slots = writable(std::max<std::size_t>(64, sizes.particleBytes), L"Particle pool");
        keys = writable(std::max<std::size_t>(8, sizes.keyBytes), L"Particle order");
        args = writable(sizeof(D3D12_DRAW_ARGUMENTS), L"Particle arguments");
        if (interact) {
            events =
                writable((moving ? 32ull : 16ull) * std::max<unsigned>(1, count), L"Particle event counters");
            rules = writable(recordLimit * sizeof(particle::Vec4), L"Particle interaction rules");
        }
        for (auto& frame : frames) {
            frame.allocator = context.allocator();
            frame.list = context.commandList(*frame.allocator.Get());
            check(frame.list->Close(), "Close particle list");
            frame.upload = context.buffer(stride * (maxSteps + 7), D3D12_RESOURCE_STATE_GENERIC_READ,
                                          D3D12_HEAP_TYPE_UPLOAD, L"Particle snapshots");
        }
    }

    ParticleBatch(const ParticleBatch&) = delete;
    ParticleBatch& operator=(const ParticleBatch&) = delete;
    ~ParticleBatch() {
        // Draws submitted by the caller may still reference pool, order and args.
        try {
            context.drain();
        } catch (...) { /* Destruction after device loss. */
        }
    }

    [[nodiscard]] unsigned tick() const { return clock; }
    [[nodiscard]] bool ready() const { return sorted; }
    [[nodiscard]] ID3D12Resource& pool() const { return *slots.Get(); }
    [[nodiscard]] ID3D12Resource& order() const { return *keys.Get(); }
    [[nodiscard]] ID3D12Resource& arguments() const { return *args.Get(); }
    [[nodiscard]] unsigned roots() const { return interacting ? unsigned(shape[0]) : count; }
    [[nodiscard]] ID3D12Resource* eventCounters() const { return interacting ? events.Get() : nullptr; }

    void setInteractions(std::span<const particle::Triangle> mesh = {},
                         std::span<const particle::Child> chain = {}, float friction = 0) {
        if (!interact)
            throw std::invalid_argument("Supply particleInteract.dxil at construction");
        if (mesh.size() > triangleBudget)
            throw std::invalid_argument("Increase maxTriangles at batch creation");
        auto plan = particle::InteractionPlan::make(count, mesh, chain, friction);
        if (!mesh.empty() || !chain.empty()) {
            const auto bytes = plan.records.size() * sizeof(particle::Vec4);
            auto upload = context.buffer(bytes, D3D12_RESOURCE_STATE_GENERIC_READ, D3D12_HEAP_TYPE_UPLOAD,
                                         L"Particle rule upload");
            {
                Mapping mapping(*upload.Get());
                std::memcpy(mapping.data(), plan.records.data(), bytes);
            }
            auto& frame = begin();
            frame.list->CopyBufferRegion(rules.Get(), 0, upload.Get(), 0, bytes);
            frame.fence = context.submit(*frame.list.Get());
            context.wait(frame.fence);
        }
        shape = plan.shape;
        treeNodes = plan.nodes;
        surfaceFriction = friction;
        interacting = !mesh.empty() || !chain.empty();
        if (motionEnabled)
            posePlan = std::move(plan);
        reset();
    }

    // The pair is consumed on the next non-paused step. The final pose
    // remains installed until the next pair or setInteractions().
    void setMovingCollider(std::span<const particle::Triangle> before,
                           std::span<const particle::Triangle> after) {
        if (!motionEnabled || !interacting || before.empty() || before.size() != after.size() ||
            after.size() != unsigned(shape[3]))
            throw std::invalid_argument("Enable motion and match the installed triangle count in both poses");
        posePlan.updatePoses(before, after);
        const auto first = particle::InteractionPlan::firstTriangle;
        const auto bytes = (posePlan.records.size() - first) * sizeof(particle::Vec4);
        // Wait for this upload ring slot before reusing its mapped bytes.
        auto& frame = frames[next];
        context.wait(frame.fence);
        if (!frame.poses || frame.poses->GetDesc().Width < bytes)
            frame.poses = context.buffer(bytes, D3D12_RESOURCE_STATE_GENERIC_READ, D3D12_HEAP_TYPE_UPLOAD,
                                         L"Particle pose upload");
        {
            Mapping mapping(*frame.poses.Get());
            std::memcpy(mapping.data(), posePlan.records.data() + first, bytes);
        }
        begin();
        frame.list->CopyBufferRegion(rules.Get(), first * sizeof(particle::Vec4), frame.poses.Get(), 0,
                                     bytes);
        frame.fence = context.submit(*frame.list.Get());
        pending = true;
    }

    void reset() {
        pending = false;
        sorted = false;
        clock = 0;
    }

    // Replace tick 1 with validated records. Wait for this upload to complete.
    // A short span marks all remaining slots inactive.
    void load(std::span<const particle::Particle> records) {
        if (records.size() > roots())
            throw std::invalid_argument("Too many particle records");
        for (const auto& p : records) {
            for (const auto& v : {p.positionAge, p.velocityLife, p.priorSize, p.style})
                for (float x : v)
                    if (!std::isfinite(x))
                        throw std::invalid_argument("Nonfinite particle record");
            if (p.positionAge[3] >= 0 && (p.positionAge[3] >= p.velocityLife[3] ||
                                          p.priorSize[3] < (std::numeric_limits<float>::min)()))
                throw std::invalid_argument("Check particle age, lifetime and radius");
        }
        if (!count)
            return;
        const auto bytes = count * sizeof(particle::Particle);
        const auto extra = interacting ? count * (motionEnabled ? 32ull : 16ull) : 0ull;
        auto staging = context.buffer(bytes + extra, D3D12_RESOURCE_STATE_GENERIC_READ,
                                      D3D12_HEAP_TYPE_UPLOAD, L"Initial particles");
        {
            Mapping mapping(*staging.Get());
            if (extra)
                std::memset(mapping.data() + bytes, 0, extra);
            if (!records.empty())
                std::memcpy(mapping.data(), records.data(), records.size_bytes());
            particle::Particle inactive{};
            inactive.positionAge[3] = -1;
            for (auto i = records.size(); i < count; ++i)
                std::memcpy(mapping.data() + i * sizeof(inactive), &inactive, sizeof(inactive));
        }
        auto& frame = begin();
        frame.list->CopyBufferRegion(slots.Get(), 0, staging.Get(), 0, bytes);
        if (extra)
            frame.list->CopyBufferRegion(events.Get(), 0, staging.Get(), bytes, extra);
        frame.fence = context.submit(*frame.list.Get());
        context.wait(frame.fence);
        sorted = false;
        clock = 1;
    }

    // One queue submission. Buffers promote on first access and decay to COMMON
    // between ExecuteCommandLists calls. Keep all accesses on this direct queue.
    UINT64 run(const ParticleInput& input = {}) {
        auto params = constants(input);
        if (!count || !(clock + input.steps))
            return 0;
        auto& frame = begin();
        auto& list = *frame.list.Get();
        frame.motion = input.flow ? input.flow->buffer : nullptr;
        list.SetComputeRootSignature(root.Get());
        const auto base = frame.upload->GetGPUVirtualAddress();
        list.SetComputeRootShaderResourceView(1, frame.motion ? frame.motion->GetGPUVirtualAddress() : base);
        list.SetComputeRootUnorderedAccessView(2, slots->GetGPUVirtualAddress());
        list.SetComputeRootUnorderedAccessView(3, keys->GetGPUVirtualAddress());
        list.SetComputeRootUnorderedAccessView(4, args->GetGPUVirtualAddress());
        if (interact) {
            list.SetComputeRootShaderResourceView(5, rules->GetGPUVirtualAddress());
            list.SetComputeRootUnorderedAccessView(6, events->GetGPUVirtualAddress());
        }
        {
            Mapping mapping(*frame.upload.Get());
            unsigned previous = 0;
            auto dispatch = [&](particle::Dispatch op) {
                if (previous) {
                    D3D12_RESOURCE_BARRIER barrier{};
                    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
                    // Covers both the pool and keys between simulation steps.
                    list.ResourceBarrier(1, &barrier);
                }
                const auto step = (std::min)(previous + 1, input.steps);
                const auto offset = ((step ? step - 1 : 0) + op.digit) * stride;
                params.control[0] = float(clock + step) * delta;
                params.reserved[1][3] = motionEnabled ? (pending && step == 1 ? 2.f : 1.f) : 0.f;
                params.stage[0] = float(op.digit);
                std::memcpy(mapping.data() + offset, &params, sizeof(params));
                list.SetComputeRootConstantBufferView(0, base + offset);
                list.SetPipelineState(interacting && op.pass == particle::Kernel::step
                                          ? interact.Get()
                                          : pipelines[static_cast<unsigned>(op.pass)].Get());
                list.Dispatch(op.groups, 1, 1);
                ++previous;
            };
            for (unsigned i = 1; i < input.steps; ++i)
                particle::schedule(count, true, false, dispatch);
            particle::schedule(count, input.steps != 0, true, dispatch);
        }
        frame.fence = context.submit(list);
        clock += input.steps;
        if (input.steps)
            pending = false;
        sorted = true;
        return frame.fence;
    }

    // Caller sets the graphics pipeline and two vertex-stage root SRVs.
    void bind(List& list, UINT poolRoot, UINT orderRoot) const {
        list.SetGraphicsRootShaderResourceView(poolRoot, slots->GetGPUVirtualAddress());
        list.SetGraphicsRootShaderResourceView(orderRoot, keys->GetGPUVirtualAddress());
    }
    void draw(List& list) const {
        if (sorted)
            list.ExecuteIndirect(signature.Get(), 1, args.Get(), 0, nullptr, 0);
    }

  private:
    static constexpr unsigned maxSteps = 8;
    static constexpr UINT64 stride = 512;
    static_assert(sizeof(particle::Frame) <= stride &&
                  stride % D3D12_CONSTANT_BUFFER_DATA_PLACEMENT_ALIGNMENT == 0);
    Context& context;
    unsigned count;
    float delta;
    unsigned triangleBudget, treeNodes = 0;
    unsigned clock = 0, next = 0;
    bool sorted = false;
    Resource slots, keys, args;
    Resource rules, events;
    ComPtr<ID3D12PipelineState> interact;
    particle::Vec4 shape{};
    particle::InteractionPlan posePlan;
    float surfaceFriction = 0;
    bool interacting = false, motionEnabled = false, pending = false;
    ComPtr<ID3D12RootSignature> root;
    ComPtr<ID3D12CommandSignature> signature;
    std::array<ComPtr<ID3D12PipelineState>, entries.size()> pipelines;
    struct Submission {
        ComPtr<ID3D12CommandAllocator> allocator;
        ComPtr<List> list;
        UINT64 fence = 0;
        Resource upload, motion, poses;
    };
    std::array<Submission, FRAME_COUNT> frames;

    Submission& begin() {
        auto& frame = frames[next];
        next = (next + 1) % FRAME_COUNT;
        context.wait(frame.fence);
        check(frame.allocator->Reset(), "Reset particle allocator");
        check(frame.list->Reset(frame.allocator.Get(), nullptr), "Reset particle list");
        return frame;
    }

    particle::Frame constants(const ParticleInput& input) const {
        if (input.steps > maxSteps || clock + input.steps > (1u << 22) || input.seed > 0xffffff ||
            !std::isfinite(input.rate) || input.rate < 0 || !std::isfinite(input.nearDepth) ||
            input.nearDepth < 0 || !std::isfinite(input.farDepth) ||
            (input.farDepth != 0 && input.farDepth <= input.nearDepth) || input.vertices == 0 ||
            input.vertices > 0xffffff)
            throw std::invalid_argument("Check particle clock, seed, rate, depth and vertex count");
        particle::Frame result{};
        particle::setSource(result, input.source);
        if (!std::isnormal(input.source.centreRadius[3]) || !std::isnormal(input.source.spreadLifetime[3]))
            throw std::invalid_argument("Particle radius and lifetime must be normal floats");
        particle::setMotion(result, input.motion);
        unsigned flags = particle::wind;
        if (interacting) {
            result.reserved[0] = shape;
            result.reserved[1] = {surfaceFriction, float(input.floorContact), float(treeNodes), 0};
        }
        if (input.floorContact && !interacting)
            flags |= particle::floorContact;
        if (input.flow) {
            const auto& flow = *input.flow;
            if (!flow.buffer || !std::isnormal(flow.spacing) || flow.spacing <= 0)
                throw std::invalid_argument("Particle flow requires a buffer and positive spacing");
            if (flow.buffer == slots || flow.buffer == keys || flow.buffer == args || flow.buffer == events ||
                flow.buffer == rules)
                throw std::invalid_argument("Particle velocity cannot alias batch buffers");
            ComPtr<ID3D12Device> device;
            ComPtr<IUnknown> owner, expected;
            D3D12_HEAP_PROPERTIES heap{};
            if (FAILED(flow.buffer->GetDevice(IID_PPV_ARGS(&device))) || FAILED(device.As(&owner)) ||
                FAILED(context.gpu.As(&expected)) || owner != expected ||
                FAILED(flow.buffer->GetHeapProperties(&heap, nullptr)) ||
                heap.Type == D3D12_HEAP_TYPE_READBACK)
                throw std::invalid_argument("Particle velocity requires a readable buffer on this device");
            const auto info = flow.buffer->GetDesc();
            if (info.Dimension != D3D12_RESOURCE_DIMENSION_BUFFER ||
                (info.Flags & D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE))
                throw std::invalid_argument("Invalid particle velocity buffer");
            UINT64 cells = std::min<UINT64>(info.Width / 16, 0xffffffffu);
            for (unsigned i = 0; i < 3; ++i) {
                const auto n = flow.grid[i];
                if (n < 2 || n > 0xffffff || n > cells || !std::isfinite(flow.origin[i]))
                    throw std::invalid_argument("Check particle flow dimensions and storage");
                cells /= n;
                result.grid[i] = float(n);
                result.origin[i] = flow.origin[i];
            }
            result.grid[3] = flow.spacing;
            flags |= particle::flow;
        }
        particle::configure(result, count, input.active.value_or(count), flags);
        result.origin[3] = delta;
        result.control[1] = input.rate;
        result.control[3] = float(input.seed);
        const auto& f = input.forward;
        const auto length = std::hypot(double(f[0]), double(f[1]), double(f[2]));
        if (!std::isfinite(length) || length == 0)
            throw std::invalid_argument("Invalid particle view");
        double offset = 0;
        for (unsigned i = 0; i < 3; ++i) {
            result.view[i] = float(f[i] / length);
            offset += double(result.view[i]) * input.eye[i];
        }
        if (!std::isfinite(offset) || std::abs(offset) > (std::numeric_limits<float>::max)())
            throw std::invalid_argument("Invalid particle eye position");
        result.view[3] = float(offset);
        result.stage = {0, input.nearDepth, input.farDepth, float(input.vertices)};
        return result;
    }

    void createPipelines(const Shaders& shaders, std::span<const std::byte> extra) {
        D3D12_ROOT_PARAMETER params[7]{};
        constexpr UINT registers[]{0, 1, 3, 4, 6, 2, 5};
        const UINT parameters = extra.empty() ? 5 : 7;
        for (UINT i = 0; i < parameters; ++i) {
            params[i].ParameterType = i == 0             ? D3D12_ROOT_PARAMETER_TYPE_CBV
                                      : i == 1 || i == 5 ? D3D12_ROOT_PARAMETER_TYPE_SRV
                                                         : D3D12_ROOT_PARAMETER_TYPE_UAV;
            params[i].Descriptor.ShaderRegister = registers[i];
        }
        D3D12_ROOT_SIGNATURE_DESC layout{parameters, params, 0, nullptr, D3D12_ROOT_SIGNATURE_FLAG_NONE};
        ComPtr<ID3DBlob> blob, errors;
        check(D3D12SerializeRootSignature(&layout, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &errors),
              "Serialize particle root signature");
        check(context.gpu->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(),
                                               IID_PPV_ARGS(&root)),
              "Create particle root signature");
        for (unsigned i = 0; i < entries.size(); ++i) {
            D3D12_COMPUTE_PIPELINE_STATE_DESC desc{};
            desc.pRootSignature = root.Get();
            desc.CS = {shaders[i].data(), shaders[i].size()};
            check(context.gpu->CreateComputePipelineState(&desc, IID_PPV_ARGS(&pipelines[i])),
                  "Create particle compute pipeline");
        }
        if (!extra.empty()) {
            D3D12_COMPUTE_PIPELINE_STATE_DESC desc{};
            desc.pRootSignature = root.Get();
            desc.CS = {extra.data(), extra.size()};
            check(context.gpu->CreateComputePipelineState(&desc, IID_PPV_ARGS(&interact)),
                  "Create particle interaction pipeline");
        }
        D3D12_INDIRECT_ARGUMENT_DESC arg{};
        arg.Type = D3D12_INDIRECT_ARGUMENT_TYPE_DRAW;
        D3D12_COMMAND_SIGNATURE_DESC draw{sizeof(D3D12_DRAW_ARGUMENTS), 1, &arg, 0};
        check(context.gpu->CreateCommandSignature(&draw, nullptr, IID_PPV_ARGS(&signature)),
              "Create particle draw signature");
    }
};

} // namespace engine::gpu::d3d12
