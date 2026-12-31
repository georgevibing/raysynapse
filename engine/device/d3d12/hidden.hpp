#pragma once
// Quality::occlusionCulling on D3D12: the passes that count what shows of each draw. What they test: ../hidden.hpp.
// Program: ../shaders/hidden.slang. Mirrors webgpu/hidden.hpp.

#include "../hidden.hpp"
#include "../hud.hpp"
#include "../output.hpp"
#include "draws.hpp"
#include "pipeline.hpp"
#include <algorithm>
#include <array>
#include <cstring>
#include <iterator>
#include <vector>

namespace engine::gpu::d3d12 {

class HiddenPass {
  public:
    static constexpr UINT SLOTS = 1 + UINT(maxTargets); // Window, then each render target.
    void create(Context& context, const std::filesystem::path& directory) {
        std::vector<D3D12_ROOT_PARAMETER> params{descriptor(D3D12_ROOT_PARAMETER_TYPE_CBV, 0)};
        for (UINT i = 0; i < 5; ++i)
            params.push_back(descriptor(D3D12_ROOT_PARAMETER_TYPE_SRV, i));
        for (UINT i = 0; i < 4; ++i)
            params.push_back(descriptor(D3D12_ROOT_PARAMETER_TYPE_UAV, i));
        root = signature(*context.gpu.Get(), params, {});
        const auto program = [&](const char* name) {
            const Shader code(directory / ("hidden-" + std::string(name) + ".dxil"));
            D3D12_COMPUTE_PIPELINE_STATE_DESC compute{};
            compute.pRootSignature = root.Get();
            compute.CS = code.code();
            return build(context, compute, "Create occlusion culling");
        };
        test = program("test"), start = program("starts"), draws = program("draws");
        const auto argument = [&](D3D12_INDIRECT_ARGUMENT_TYPE type, UINT stride) {
            D3D12_INDIRECT_ARGUMENT_DESC what{};
            what.Type = type;
            const D3D12_COMMAND_SIGNATURE_DESC desc{stride, 1, &what, 0};
            ComPtr<ID3D12CommandSignature> made;
            check(context.gpu->CreateCommandSignature(&desc, nullptr, IID_PPV_ARGS(&made)), "Create an indirect call");
            return made;
        };
        dispatch = argument(D3D12_INDIRECT_ARGUMENT_TYPE_DISPATCH, sizeof(D3D12_DISPATCH_ARGUMENTS));
        indexed = argument(D3D12_INDIRECT_ARGUMENT_TYPE_DRAW_INDEXED, sizeof(D3D12_DRAW_INDEXED_ARGUMENTS));
    }
    [[nodiscard]] bool ready() const { return root != nullptr; }
    [[nodiscard]] UINT64 bytes() const {
        UINT64 sum = 0;
        for (auto* r : {bits.Get(), starts.Get(), objects.Get(), args.Get()})
            sum += r ? r->GetDesc().Width : 0;
        return sum;
    }

    // Take what an earlier frame of this flight found, also in a frame without a test. The flight is idle.
    void collect(UINT slot, UINT flight) {
        auto& eye = eyes[slot];
        auto& from = eye.flights[flight];
        if (!from.words)
            return;
        const Mapping mapped(*from.results.Get(), {0, 4 * (from.words + hidden::COUNTS)});
        eye.shown.resize(from.words);
        std::memcpy(eye.shown.data(), mapped.data(), 4 * from.words);
        std::memcpy(eye.last.data(), mapped.data() + 4 * from.words, sizeof(eye.last));
        from.words = 0;
    }
    // The memory for this frame, after collect() and before its list opens. False when there is too little.
    [[nodiscard]] bool reserve(Context& context, UINT slot, UINT flight, const hidden::Plan& plan) {
        now = &eyes[slot].flights[flight];
        now->retired.clear();
        const auto fit = [&](Resource& at, UINT64 bytes, const wchar_t* name, D3D12_HEAP_TYPE heap = D3D12_HEAP_TYPE_DEFAULT) {
            if (at && at->GetDesc().Width >= bytes)
                return true;
            const auto state = heap == D3D12_HEAP_TYPE_DEFAULT ? D3D12_RESOURCE_STATE_COMMON
                               : heap == D3D12_HEAP_TYPE_UPLOAD ? D3D12_RESOURCE_STATE_GENERIC_READ : D3D12_RESOURCE_STATE_COPY_DEST;
            auto longer = context.tryBuffer(heap == D3D12_HEAP_TYPE_READBACK ? bytes : bytes + bytes / 2, state, heap, name,
                                            heap == D3D12_HEAP_TYPE_DEFAULT ? D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS : D3D12_RESOURCE_FLAG_NONE);
            if (!longer)
                return false;
            if (at)
                replaced.push_back(std::move(at)); // A frame on its way may still read it.
            at = std::move(longer);
            return true;
        };
        const auto aligned = [](UINT64 at) { return (at + 255) / 256 * 256; };
        const hidden::Storage need(plan.boxes.size(), plan.words());
        now->guess = aligned(BOXES + need.boxes);
        now->commands = aligned(now->guess + need.bits);
        now->list = aligned(now->commands + need.commands);
        now->places = plan.places();
        return fit(bits, need.bits, L"What shows") && fit(starts, need.prefixes, L"Where lists start") &&
               fit(objects, need.objects, L"Objects that show") && fit(args, need.arguments, L"Draws of what shows") &&
               fit(now->upload, now->list + need.objects, L"Occlusion culling", D3D12_HEAP_TYPE_UPLOAD) &&
               fit(now->results, 4ull * (hidden::MOST / 32 + 1 + hidden::COUNTS), L"Hidden objects", D3D12_HEAP_TYPE_READBACK);
    }
    // Upload the boxes of this frame and what the first round draws, after reserve(). Every buffer starts the list
    // in COMMON.
    template<class Work>
    void begin(UINT slot, hidden::Plan& plan, const glm::mat4& vp, glm::uvec2 pixels, bool reversed,
               const pyramid::Seen& seen, GpuAddress pyramid, Work& work, auto& writer) {
        farthest = pyramid;
        words = plan.words();
        const auto constants = work.prepare(writer, occlusionStorage<Work>(), plan, eyes[slot].shown, guess, vp,
                                            {glm::vec2(pixels), reversed ? 1.f : 0.f, 0}, seen.mips);
        const UINT64 boxes = plan.boxes.size() * sizeof(hidden::Box);
        const Mapping mapped(*now->upload.Get());
        std::memcpy(mapped.data(), &constants, sizeof(constants));
        std::memcpy(mapped.data() + BOXES, plan.boxes.data(), boxes);
        std::memcpy(mapped.data() + now->guess, guess.data(), 4 * guess.size());
        states = {D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COMMON};
    }
    // Between the two rounds, with the pyramid of what the first one drew.
    template<class Work> void look(List& list, Work& work) {
        const auto upload = now->upload->GetGPUVirtualAddress();
        constexpr auto output = D3D12_RESOURCE_STATE_UNORDERED_ACCESS, input = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        to(list, BITS, D3D12_RESOURCE_STATE_COPY_DEST);
        list.CopyBufferRegion(bits.Get(), 0, now->upload.Get(), now->guess, 4 * guess.size());
        list.SetComputeRootSignature(root.Get());
        list.SetComputeRootConstantBufferView(FRAME, upload);
        const std::array read{upload + BOXES, farthest, starts->GetGPUVirtualAddress(), bits->GetGPUVirtualAddress(), upload + now->commands};
        for (UINT i = 0; i < read.size(); ++i)
            list.SetComputeRootShaderResourceView(READ + i, read[i]);
        const std::array written{bits.Get(), starts.Get(), objects.Get(), args.Get()};
        for (UINT i = 0; i < written.size(); ++i)
            list.SetComputeRootUnorderedAccessView(WRITTEN + i, written[i]->GetGPUVirtualAddress());
        work.record(occlusionStorage<Work>(), [&](unsigned groups) {
            to(list, BITS, output);
            list.SetPipelineState(test.Get());
            list.Dispatch(groups, 1, 1);
        }, [&](unsigned groups) {
            to(list, BITS, input);
            to(list, STARTS, output);
            list.SetPipelineState(start.Get());
            list.Dispatch(groups, 1, 1);
        }, [&] {
            to(list, STARTS, input);
            to(list, OBJECTS, output);
            to(list, ARGS, output);
            list.SetPipelineState(draws.Get());
            list.ExecuteIndirect(dispatch.Get(), 1, now->upload.Get(), GROUPS, nullptr, 0);
        });
        to(list, BITS, D3D12_RESOURCE_STATE_COPY_SOURCE);
        list.CopyBufferRegion(now->results.Get(), 0, bits.Get(), 4ull * hidden::SHOWS * words, 4ull * (words + hidden::COUNTS));
        now->words = words;
        // Last. With a copy between these and the draws, a GeForce RTX 4090 (driver 616.92) drew the lists of the
        // frame before. kit-check --culling shows it at a cut.
        to(list, OBJECTS, D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER);
        to(list, ARGS, D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT);
    }
    // After the last draw of the frame, before the list runs. The graphics card reads this memory only then.
    template<class Work> void close(const hidden::Plan& plan, Work& work) {
        const auto groups = work.close(occlusionStorage<Work>(), plan);
        now->retired.insert(now->retired.end(), std::make_move_iterator(replaced.begin()), std::make_move_iterator(replaced.end()));
        replaced.clear();
        const Mapping mapped(*now->upload.Get());
        std::memcpy(mapped.data() + GROUPS, groups.data(), sizeof(groups));
        std::memcpy(mapped.data() + now->commands, plan.commands.data(), plan.commands.size() * sizeof(hidden::Command));
        std::memcpy(mapped.data() + now->list, plan.list.data(), 4 * plan.list.size());
    }
    void lost(UINT slot, UINT flight) { eyes[slot].flights[flight].words = 0; } // No results come from this frame.
    // The commands of the plan, the numbers that the graphics card writes for them, one for each copy, and Plan::list.
    void lend(DrawSources& to) const {
        to.tested = {indexed.Get(), args.Get()};
        to.counted = {objects->GetGPUVirtualAddress(), UINT(objects->GetDesc().Width), 4};
        to.expected = {now->upload->GetGPUVirtualAddress() + now->list, 4 * now->places, 4};
    }
    // What the last finished frame of a view left out. See hidden::Count.
    [[nodiscard]] const std::array<UINT, hidden::COUNTS>& last(UINT slot) const { return eyes[slot].last; }

  private:
    template<class Work> typename Work::Storage occlusionStorage() const {
        const auto upload = reinterpret_cast<uintptr_t>(now->upload.Get());
        const auto size = now->upload->GetDesc().Width;
        return {{reinterpret_cast<uintptr_t>(bits.Get()), bits->GetDesc().Width},
                {reinterpret_cast<uintptr_t>(starts.Get()), starts->GetDesc().Width},
                {reinterpret_cast<uintptr_t>(objects.Get()), objects->GetDesc().Width},
                {reinterpret_cast<uintptr_t>(args.Get()), args->GetDesc().Width},
                {upload, size}, {upload, size, BOXES}, {upload, size, GROUPS},
                {upload, size, now->commands}, {upload, size, now->list}, {upload, size, now->guess}};
    }
    enum Root : UINT { FRAME, READ, WRITTEN = READ + 5 };
    enum Buffer : UINT { BITS, STARTS, OBJECTS, ARGS };
    static constexpr UINT64 GROUPS = 448, BOXES = 512; // In the upload buffer, behind the constants.
    static_assert(sizeof(hidden::Constants) <= GROUPS);
    static_assert(sizeof(D3D12_DISPATCH_ARGUMENTS) == hidden::Storage::dispatch);
    static_assert(sizeof(D3D12_DRAW_INDEXED_ARGUMENTS) == hidden::Storage::stride);
    struct Flight {
        Resource upload, results;
        UINT64 guess = 0, commands = 0, list = 0; // Where they start in the upload buffer.
        UINT places = 0;                          // In the list.
        UINT words = 0;                           // Of the results that this flight brings back, or none.
        std::vector<Resource> retired;            // Read by frames up to this one.
    };
    struct Eye {
        std::array<Flight, FRAME_COUNT> flights;
        std::array<UINT, hidden::COUNTS> last{};
        std::vector<UINT> shown; // A bit for each object that showed in that frame.
    };
    void to(List& list, Buffer which, D3D12_RESOURCE_STATES next) {
        auto* const buffer = std::array{bits.Get(), starts.Get(), objects.Get(), args.Get()}[which];
        if (states[which] != next)
            transition(list, *buffer, std::exchange(states[which], next), next);
    }
    ComPtr<ID3D12RootSignature> root;
    ComPtr<ID3D12CommandSignature> dispatch, indexed;
    Pipeline test, start, draws;
    Resource bits, starts, objects, args;
    std::vector<Resource> replaced; // By longer ones since close().
    std::array<D3D12_RESOURCE_STATES, 4> states{};
    std::array<Eye, SLOTS> eyes;
    std::vector<UINT> guess; // Plan::expect.
    Flight* now = nullptr;
    GpuAddress farthest = 0;
    UINT words = 0;
};

} // namespace engine::gpu::d3d12
