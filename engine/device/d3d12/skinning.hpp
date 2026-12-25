#pragma once

#include "pipeline.hpp"
#include "slot.hpp"
#include "../../render/skinning.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cstring>
#include <memory>
#include <utility>
#include <vector>

namespace engine::gpu::d3d12 {
// Opt-in linear blend skinning of the whole deformation tail. Rest vertices and influences
// are uploaded on the first frame and again where a setup that takes actors later changed.
// Storage doubles when the tail outgrows it. Each frame writes only the palette rows into
// the upload buffer of the current fenced frame slot.
class SkinPass {
  public:
    [[nodiscard]] bool active() const { return setup != nullptr; }
    // Empty when disabled and while a setup holds no vertices. Validates the frame before
    // any command is recorded.
    [[nodiscard]] render::SkinProfile profile(bool packedMotion, unsigned firstPackedDraw) const {
        return setup && setup->vertices() ? setup->profile(packedMotion, firstPackedDraw) : render::SkinProfile{};
    }

    void create(Context& context, const std::filesystem::path& shaderDirectory,
                const render::Skinning& skinning, const render::Scene& scene, bool retainPositions) {
        if (setup)
            throw std::invalid_argument("Invalid skinning allocation");
        skinning.associate(scene);
        if (!skinning.editable() && (skinning.rest().empty() || !skinning.joints()))
            throw std::invalid_argument("Invalid skinning allocation");
        D3D12_ROOT_PARAMETER constants{};
        constants.ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        constants.Constants = {0, 0, sizeof(render::SkinProfile) / 4};
        const std::array parameters{constants, descriptor(D3D12_ROOT_PARAMETER_TYPE_SRV, 0),
                                    descriptor(D3D12_ROOT_PARAMETER_TYPE_SRV, 1),
                                    descriptor(D3D12_ROOT_PARAMETER_TYPE_SRV, 2),
                                    descriptor(D3D12_ROOT_PARAMETER_TYPE_UAV, 0)};
        root = signature(*context.gpu.Get(), parameters, {});
        Shader shader(shaderDirectory / (retainPositions ? "skin-posed.dxil" : "skin.dxil"));
        D3D12_COMPUTE_PIPELINE_STATE_DESC desc{};
        desc.pRootSignature = root.Get();
        desc.CS = shader.code();
        check(context.gpu->CreateComputePipelineState(&desc, IID_PPV_ARGS(&pipeline)),
              "Create skinning pipeline");
        history = {};
        synced = false;
        setup = &skinning;
        retained = retainPositions;
    }

    // The scene was edited: its vertex buffer may be new and the tail may have moved.
    // Call follows() before the edit and edited() after it.
    void follows(const render::Scene& scene) const {
        if (setup)
            setup->associate(scene);
    }
    void edited() { history.invalidate(); }
    // Bytes the device holds for rest vertices, influences and results once the next frame
    // has made room for the setup.
    [[nodiscard]] UINT64 reserved() const {
        return setup ? UINT64(room(setup->vertices())) * (2 * sizeof(render::Vertex) + sizeof(render::SkinInfluence))
                     : 0;
    }

    // Call after the fence wait of the slot that submits `list` (Slot::begin), with that
    // slot's posing storage. Returns whether a dispatch and tail copy were recorded. An
    // unchanged still pose keeps the last submitted result. On true the caller owns the
    // final COPY_DEST to readable-state barrier and BLAS refits. Several views of one
    // frame share the result: encode for the first of them only. Vertices outside `need`
    // keep an old pose.
    [[nodiscard]] bool encode(Context& context, List& list, Slot::Posing& frame, ID3D12Resource& destination,
                              UINT64 offset, render::SkinProfile job, bool reset, bool shared,
                              const render::SkinNeed& need) {
        if (!setup)
            throw std::invalid_argument("Invalid skinning frame");
        const auto bytes = UINT64(job.count) * sizeof(render::Vertex);
        const auto extent = destination.GetDesc().Width;
        if (offset > extent || offset % sizeof(render::Vertex) || bytes > extent - offset)
            throw std::invalid_argument("Invalid skinning target");
        // The slot's last submission has completed, so nothing still reads these.
        frame.retired.clear();
        frame.staging.Reset();
        // What an earlier frame recorded was never submitted, so its copies may be missing.
        if (std::exchange(recorded, false))
            synced = false;
        // A cut on one camera must not erase the other cameras' shared pose.
        const auto plan = history.plan(*setup, job, reset && !(retained && shared), retained && job.count <= capacity, &need);
        if (!plan.dispatch)
            return false;
        recorded = true;
        const auto rows = plan.current.size_bytes() * 2;
        if (!frame.palette || frame.palette->GetDesc().Width < rows)
            frame.palette = context.buffer(std::bit_ceil(UINT64(rows)), D3D12_RESOURCE_STATE_GENERIC_READ,
                                           D3D12_HEAP_TYPE_UPLOAD, L"Skin palette");
        sync(context, list, frame);
        auto& palette = *frame.palette.Get();
        {
            // Still frames upload only the current rows. The kernel skips prior rows.
            const Mapping mapped(palette);
            std::memcpy(mapped.data(), plan.current.data(), plan.current.size_bytes());
            if (!plan.prior.empty())
                std::memcpy(mapped.data() + plan.current.size_bytes(), plan.prior.data(),
                            plan.prior.size_bytes());
        }
        list.SetComputeRootSignature(root.Get());
        list.SetPipelineState(pipeline.Get());
        list.SetComputeRootShaderResourceView(1, source->GetGPUVirtualAddress());
        list.SetComputeRootShaderResourceView(2, influences->GetGPUVirtualAddress());
        list.SetComputeRootShaderResourceView(3, palette.GetGPUVirtualAddress());
        list.SetComputeRootUnorderedAccessView(4, scratch->GetGPUVirtualAddress());
        // Scratch decays to COMMON between submissions and is promoted to UAV.
        const auto motion = job.motion;
        for (std::size_t i = 0; i < plan.runs.size(); ++i) {
            const auto& run = plan.runs[i];
            job.motion = motion | (i < plan.kept ? 2u : 0u);
            job.first = run.first, job.count = run.count;
            list.SetComputeRoot32BitConstants(0, sizeof(job) / 4, &job, 0);
            list.Dispatch((run.count + 127u) / 128u, 1, 1);
        }
        transition(list, *scratch.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                   D3D12_RESOURCE_STATE_COPY_SOURCE);
        constexpr auto stride = UINT64(sizeof(render::Vertex));
        for (const auto& run : plan.runs)
            list.CopyBufferRegion(&destination, offset + run.first * stride, scratch.Get(), run.first * stride,
                                  run.count * stride);
        return true;
    }
    // Call beside SkinUpload::committed() after a successful submission.
    void committed() {
        history.committed();
        recorded = false;
    }

  private:
    using Frame = Slot::Posing;
    struct Piece {
        std::uint32_t first, count;
    };
    const render::Skinning* setup{};
    render::SkinHistory history;
    Resource source, influences, scratch;
    std::vector<Piece> pieces;
    size_t capacity{}, resident{}; // Vertices the buffers hold, and how many were sent.
    std::uint64_t seen{};
    bool synced{}, recorded{}, retained{};
    Pipeline pipeline;
    ComPtr<ID3D12RootSignature> root;

    [[nodiscard]] size_t room(size_t count) const {
        return count <= capacity
                   ? capacity
                   : std::min(std::max<size_t>(std::bit_ceil(count), 1024), render::Skinning::MAX_VERTICES);
    }
    // Bring rest vertices and influences up to date inside this frame's commands. Buffers
    // idle in COMMON between submissions, so the copies below promote them.
    void sync(Context& context, List& list, Frame& frame) {
        const auto rest = setup->rest();
        const auto weights = setup->influences();
        const auto count = rest.size();
        if (synced && seen == setup->layout() && count <= capacity)
            return;
        pieces.clear();
        const bool whole = !synced || !setup->changes(seen, [&](std::uint32_t first, std::uint32_t n) {
            if (first < count)
                pieces.push_back({first, std::uint32_t(std::min<size_t>(n, count - first))});
        });
        if (whole)
            pieces.assign(1, {0, std::uint32_t(count)});
        size_t total = 0;
        for (const auto& piece : pieces)
            total += piece.count;
        constexpr auto vertexBytes = sizeof(render::Vertex), weightBytes = sizeof(render::SkinInfluence);
        Resource staging, nextSource, nextInfluences, nextScratch;
        size_t nextCapacity = capacity;
        // Allocate everything before recording, so a failure leaves this pass as it was.
        if (total)
            staging = context.buffer(total * (vertexBytes + weightBytes), D3D12_RESOURCE_STATE_GENERIC_READ,
                                     D3D12_HEAP_TYPE_UPLOAD, L"Skin payload staging");
        if (count > capacity) {
            nextCapacity = room(count);
            nextSource = context.buffer(nextCapacity * vertexBytes, D3D12_RESOURCE_STATE_COMMON,
                                        D3D12_HEAP_TYPE_DEFAULT, L"Skin rest vertices");
            nextInfluences = context.buffer(nextCapacity * weightBytes, D3D12_RESOURCE_STATE_COMMON,
                                            D3D12_HEAP_TYPE_DEFAULT, L"Skin influences");
            nextScratch = context.buffer(nextCapacity * vertexBytes, D3D12_RESOURCE_STATE_COMMON,
                                         D3D12_HEAP_TYPE_DEFAULT, L"Skin result",
                                         D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
            frame.retired.reserve(frame.retired.size() + 3);
        }
        bool written = total != 0;
        if (nextSource) {
            const auto kept = whole ? 0 : std::min(resident, count);
            if (kept) {
                list.CopyBufferRegion(nextSource.Get(), 0, source.Get(), 0, kept * vertexBytes);
                list.CopyBufferRegion(nextInfluences.Get(), 0, influences.Get(), 0, kept * weightBytes);
                written = true;
            }
            for (auto* old : {std::addressof(source), std::addressof(influences), std::addressof(scratch)})
                if (*old)
                    frame.retired.push_back(std::move(*old));
            source = std::move(nextSource);
            influences = std::move(nextInfluences);
            scratch = std::move(nextScratch);
            capacity = nextCapacity;
            synced = false; // Until the copies below are recorded.
        }
        if (total) {
            const Mapping mapped(*staging.Get());
            size_t at = 0;
            for (const auto& piece : pieces) {
                std::memcpy(mapped.data() + at, rest.data() + piece.first, piece.count * vertexBytes);
                list.CopyBufferRegion(source.Get(), piece.first * vertexBytes, staging.Get(), at,
                                      piece.count * vertexBytes);
                at += piece.count * vertexBytes;
                std::memcpy(mapped.data() + at, weights.data() + piece.first, piece.count * weightBytes);
                list.CopyBufferRegion(influences.Get(), piece.first * weightBytes, staging.Get(), at,
                                      piece.count * weightBytes);
                at += piece.count * weightBytes;
            }
            frame.staging = std::move(staging);
        }
        if (written) {
            transition(list, *source.Get(), D3D12_RESOURCE_STATE_COPY_DEST,
                       D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
            transition(list, *influences.Get(), D3D12_RESOURCE_STATE_COPY_DEST,
                       D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        }
        resident = count;
        seen = setup->layout();
        synced = true;
    }
};
} // namespace engine::gpu::d3d12
