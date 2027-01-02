// SPDX-License-Identifier: MIT
#pragma once
// VisibilityPass alone, without the renderer. Every instance draws one pixel in the row of its level, so the
// picture tells which instances the three kernels kept. Vulkan and WebGPU have no such pass or test it elsewhere.
#include "host.hpp"
#include "../../d3d12/visibility.hpp"
#include <cmath>
#include <cstdio>
#include <optional>

namespace kernels {
namespace vis = raysynapse::gpu::visibility;

class AloneVisibility {
    static constexpr UINT instances = 384, draws = 4, blocks = 3;
    using Float4 = vis::Float4;
    struct Root {
        Float4 a, b;
    };
    struct Camera {
        std::array<Float4, 4> vp{};
        Float4 eye{}, right{}, up{}, forward{}, size{};
    };
    using Rows = std::vector<float>; // draws rows of one pixel for each instance.
    struct Shot {
        dx::Resource picture, copy;
        D3D12_CPU_DESCRIPTOR_HANDLE target{};
    };
    dx::Context& context;
    Path output;
    dx::VisibilityPass pass;
    Path programs;
    vis::Plan plan;
    std::vector<Root> roots;
    const std::vector<vis::Mesh> single{{3, 0}}, levels{{3, 3}, {3, 6}, {3, 9}};
    // Two cameras between the instances, which look opposite ways.
    const Camera ahead{{}, {0, 0, 0, 0}, {.6f, 0, 0, 0}, {0, .45f, 0, 0}, {0, 0, 1, 0}, {640, 480, 1 / 640.f, 1 / 480.f}};
    const Camera behind{{}, {9.3f, 1.1f, 60, 0}, {-.6f, 0, 0, 0}, {0, .45f, 0, 0}, {0, 0, -1, 0}, {640, 480, 1 / 640.f, 1 / 480.f}};
    // Three blocks, one of a shape without levels and two of one with three. A set bit hides its instance.
    struct Table {
        const char* name;
        std::vector<vis::Block> rows, masks;
    };
    static std::vector<vis::Block> three(uint32_t a, uint32_t b, uint32_t c) { return {{0, 128, 0, a}, {128, 128, 1, b}, {256, 100, 1, c}}; }
    static constexpr vis::Block none{}, some{0x80000001u, 0x00f00f00u, 0, 0xffff0000u}, every{~0u, ~0u, ~0u, ~0u};
    const std::array<Table, 6> tables{{{"no-mask", three(0, 0, 0), {}}, {"empty-mask", three(1, 1, 1), {none}}, {"sparse-mask", three(1, 1, 2), {some, none}},
                                       {"full-mask", three(1, 1, 1), {every}}, {"mixed-masks", three(2, 0, 1), {some, every}}, {"empty-table", {}, {}}}};
    dx::Resource source, cameras, indices;
    dx::ComPtr<ID3D12RootSignature> root;
    dx::Pipeline program;
    dx::Descriptors targets;
    std::array<Shot, 4> shots;
    struct Frame {
        dx::ComPtr<ID3D12CommandAllocator> allocator;
        dx::ComPtr<dx::List> list;
        UINT64 serial = 0;
    };
    std::array<Frame, dx::FRAME_COUNT> frames;

    static float dot(const Float4& a, const Float4& b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
    // The level of one instance, or nothing outside the camera. Refuses a fixture that lies on a limit.
    [[nodiscard]] std::optional<uint32_t> level(const Root& item, const vis::Prototype& shape, const Camera& camera) const {
        const Float4 delta{item.a[0] - camera.eye[0], item.a[1] - camera.eye[1], item.a[2] - camera.eye[2], 0};
        const float distance = std::sqrt(dot(delta, delta)), radius = shape.profile.sphere[1] + .005f + distance * 1e-5f, z = dot(delta, camera.forward);
        const auto clear = [](float room) {
            require(std::abs(room) > 1e-3f, "An instance of the fixture lies on a limit");
            return room < 0;
        };
        bool out = clear(z + radius);
        for (const auto& axis : {camera.right, camera.up}) {
            const float s = dot(axis, axis);
            out |= clear(z * s + radius * std::sqrt(s * (1 + s)) - std::abs(dot(delta, axis)));
        }
        if (out)
            return {};
        const float size = distance * 2 * std::sqrt(dot(camera.up, camera.up)) / camera.size[1];
        uint32_t found = 0;
        for (uint32_t i = 0; i + 1 < shape.range[3]; ++i)
            found += !clear((size - shape.profile.cutoffs[i]) * 100);
        return found;
    }
    [[nodiscard]] Rows expected(const Camera& camera) const {
        Rows rows(size_t(instances) * draws);
        for (const auto& b : plan.blocks)
            for (uint32_t lane = 0; lane < b[1]; ++lane) {
                if (b[3] && plan.masks[b[3] - 1][lane / 32] >> lane % 32 & 1)
                    continue;
                const auto& shape = plan.prototypes[b[2]];
                if (const auto found = level(roots[b[0] + lane], shape, camera))
                    rows[(shape.range[2] + *found) * size_t(instances) + b[0] + lane] = 3; // Three corners on one pixel.
            }
        return rows;
    }
    // The arguments of each draw: how many instances, and where they begin.
    void arguments(const Rows& rows) {
        const auto got = pass.results();
        for (uint32_t i = 0, before = 0; i < draws; ++i) {
            uint32_t count = 0;
            for (uint32_t x = 0; x < instances; ++x)
                count += rows[size_t(i) * instances + x] > 0;
            const auto& shape = plan.prototypes[plan.meshes[i].prototype].range;
            before = i == shape[2] ? 0 : before;
            require(got[i].instances == count && got[i].indexCount == 3 && got[i].firstIndex == 3 * i && !got[i].baseVertex &&
                        got[i].firstInstance == shape[0] * vis::LANES + before,
                    "The arguments of draw " + std::to_string(i) + " are wrong");
            before += count;
        }
    }
    dx::List& open(UINT slot) {
        auto& frame = frames[slot];
        context.wait(frame.serial);
        frame.allocator = context.allocator();
        frame.list = context.commandList(*frame.allocator.Get());
        return *frame.list.Get();
    }
    void close(UINT slot) { frames[slot].serial = context.submit(*frames[slot].list.Get()); }
    [[nodiscard]] dx::GpuAddress address(const Camera& camera) const {
        return cameras->GetGPUVirtualAddress() + (&camera == &behind ? 256 : 0);
    }
    void draw(dx::List& list, const dx::VisibilityPass& passes, unsigned shot) {
        auto& at = shots[shot];
        dx::transition(list, *at.picture.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET);
        const float black[4]{};
        list.ClearRenderTargetView(at.target, black, 0, nullptr);
        list.OMSetRenderTargets(1, &at.target, FALSE, nullptr);
        const D3D12_VIEWPORT view{0, 0, float(instances), float(draws), 0, 1};
        const D3D12_RECT area{0, 0, LONG(instances), LONG(draws)};
        list.RSSetViewports(1, &view);
        list.RSSetScissorRects(1, &area);
        list.SetGraphicsRootSignature(root.Get());
        list.SetPipelineState(program.Get());
        list.IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_POINTLIST);
        const D3D12_INDEX_BUFFER_VIEW order{indices->GetGPUVirtualAddress(), 3 * draws * sizeof(uint32_t), DXGI_FORMAT_R32_UINT};
        list.IASetIndexBuffer(&order);
        passes.bind(list, 0);
        passes.draw(list, 0, draws);
        dx::transition(list, *at.picture.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_SOURCE);
        D3D12_TEXTURE_COPY_LOCATION from{at.picture.Get(), D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX, {}}, to{at.copy.Get(), D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT, {}};
        to.PlacedFootprint.Footprint = {DXGI_FORMAT_R32_FLOAT, instances, draws, 1, row};
        list.CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
    }
    static constexpr UINT row = (instances * 4 + 255) & ~255u;
    [[nodiscard]] Rows drawn(unsigned shot) const {
        Rows rows(size_t(instances) * draws);
        const dx::Mapping mapped(*shots[shot].copy.Get(), {0, SIZE_T(row) * draws});
        for (UINT y = 0; y < draws; ++y)
            std::memcpy(rows.data() + size_t(y) * instances, mapped.data() + size_t(y) * row, instances * 4);
        return rows;
    }
    void save(const char* name, std::initializer_list<const Rows*> views) const {
        constexpr int scale = 4;
        Picture image{instances * scale, uint32_t(views.size() * draws * 4 * scale)};
        int top = 0;
        for (const auto* rows : views)
            for (UINT y = 0; y < draws; ++y, top += 4 * scale)
                for (UINT x = 0; x < instances; ++x) {
                    const auto on = (*rows)[size_t(y) * instances + x] > 0;
                    const std::array<uint8_t, 3> dark{24, 24, uint8_t(y % 2 ? 40 : 32)}, light{uint8_t(255 - 50 * y), uint8_t(120 + 40 * y), 64};
                    image.fill(int(x) * scale, top, int(x + 1) * scale, top + 4 * scale, on ? light : dark);
                }
        image.save(output / name);
    }
    void use(const Table& table) { plan.assign(table.rows, instances, blocks, table.masks); }
    // One submission with one camera. The counters are copied after the last draw and read after the fence.
    Rows view(UINT slot, const Camera& camera, const std::string& what, std::span<const dx::VisibilityPass::Patch> patches = {}) {
        auto& list = open(slot);
        pass.encode(context, list, slot, address(camera), *source.Get(), plan, true, patches);
        draw(list, pass, 0);
        pass.captureCounts(list);
        close(slot);
        context.wait(frames[slot].serial);
        const auto got = drawn(0);
        const auto want = expected(camera);
        require(got == want, "Other instances are drawn with " + what);
        arguments(want);
        return got;
    }
    static size_t shown(const Rows& rows) { return size_t(std::count_if(rows.begin(), rows.end(), [](float v) { return v > 0; })); }

  public:
    AloneVisibility(Host& owner, const Path& shaders, const Path& folder) : context(owner.native()), output(folder) {
        for (UINT i = 0; i < instances; ++i)
            roots.push_back({{(float(i % 16) - 7.5f) * 4.13f, (float(i / 16 % 8) - 3.5f) * 3.37f, -40.5f + float(i * 37 % 97) * 1.9f, 1}, {.3f, .4f, float(i), 1}});
        vis::Profile shape;
        shape.sphere[1] = .5f;
        shape.options[1] = 1;
        plan.add(shape, std::span(single));
        shape.cutoffs = {.05f, .11f, 0, 0};
        plan.add(shape, std::span(levels));
        use(tables[0]);
        programs = shaders;
        pass.create(context, shaders, plan, blocks, true);

        const auto upload = [&](std::span<const std::byte> data, const wchar_t* name) {
            auto made = context.buffer(data.size(), D3D12_RESOURCE_STATE_GENERIC_READ, D3D12_HEAP_TYPE_UPLOAD, name);
            const dx::Mapping mapped(*made.Get());
            std::memcpy(mapped.data(), data.data(), data.size());
            return made;
        };
        std::vector<std::byte> both(512);
        std::memcpy(both.data(), &ahead, sizeof(ahead));
        std::memcpy(both.data() + 256, &behind, sizeof(behind));
        cameras = upload(both, L"Visibility cameras");
        std::vector<uint32_t> order(3 * draws);
        for (UINT i = 0; i < 3 * draws; ++i)
            order[i] = i / 3;
        indices = upload(std::as_bytes(std::span(order)), L"Visibility rows");
        source = context.buffer(sizeof(Root) * instances, D3D12_RESOURCE_STATE_COMMON, D3D12_HEAP_TYPE_DEFAULT, L"Visibility instances");
        targets.create(*context.gpu.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_RTV, UINT(shots.size()));
        const D3D12_CLEAR_VALUE nothing{DXGI_FORMAT_R32_FLOAT};
        for (UINT i = 0; i < shots.size(); ++i) {
            shots[i].picture = context.create(dx::imageDesc(instances, draws, DXGI_FORMAT_R32_FLOAT, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET),
                                              D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_HEAP_TYPE_DEFAULT, L"Visibility rows drawn", &nothing);
            shots[i].copy = context.buffer(UINT64(row) * draws, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_HEAP_TYPE_READBACK, L"Visibility rows read");
            shots[i].target = targets.cpu(i);
            context.gpu->CreateRenderTargetView(shots[i].picture.Get(), nullptr, shots[i].target);
        }
        D3D12_ROOT_SIGNATURE_DESC empty{};
        empty.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;
        dx::ComPtr<ID3DBlob> blob;
        dx::check(D3D12SerializeRootSignature(&empty, D3D_ROOT_SIGNATURE_VERSION_1, &blob, nullptr), "Describe the test draw");
        dx::check(context.gpu->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(&root)), "Create the test draw");
        const dx::Shader vs(shaders / "visibility-test-vs.dxil"), ps(shaders / "visibility-test-ps.dxil");
        const D3D12_INPUT_ELEMENT_DESC input[]{
            {"ANCHOR", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 0, D3D12_INPUT_CLASSIFICATION_PER_INSTANCE_DATA, 1},
            {"SHAPE", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 16, D3D12_INPUT_CLASSIFICATION_PER_INSTANCE_DATA, 1}};
        D3D12_GRAPHICS_PIPELINE_STATE_DESC desc{};
        desc.pRootSignature = root.Get();
        desc.VS = vs.code();
        desc.PS = ps.code();
        auto& blend = desc.BlendState.RenderTarget[0];
        blend = {TRUE, FALSE, D3D12_BLEND_ONE, D3D12_BLEND_ONE, D3D12_BLEND_OP_ADD, D3D12_BLEND_ONE, D3D12_BLEND_ONE, D3D12_BLEND_OP_ADD,
                 D3D12_LOGIC_OP_NOOP, D3D12_COLOR_WRITE_ENABLE_ALL};
        desc.SampleMask = UINT_MAX;
        desc.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
        desc.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
        desc.RasterizerState.DepthClipEnable = TRUE;
        desc.InputLayout = {input, 2};
        desc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_POINT;
        desc.NumRenderTargets = 1;
        desc.RTVFormats[0] = DXGI_FORMAT_R32_FLOAT;
        desc.SampleDesc.Count = 1;
        program = dx::build(context, desc);
    }
    ~AloneVisibility() {
        try {
            context.drain();
        } catch (...) {
        }
    }
    void check() {
        // The instances come with the first frame. Every table draws with both cameras.
        const dx::VisibilityPass::Patch all{0, std::as_bytes(std::span(roots))};
        Rows full, sparse;
        UINT turn = 0;
        size_t most = 0;
        for (const auto& table : tables)
            for (const auto* camera : {&ahead, &behind}) {
                use(table);
                const std::string name = std::string(table.name) + (camera == &ahead ? "-ahead" : "-behind");
                const auto got = view(turn % dx::FRAME_COUNT, *camera, name, turn ? std::span<const dx::VisibilityPass::Patch>{} : std::span(&all, 1));
                ++turn;
                const auto count = shown(got);
                const std::string_view kind(table.name);
                require((kind == "full-mask" || kind == "empty-table") == !count, name + " draws " + std::to_string(count) + " instances");
                if (kind == "no-mask") {
                    most = std::max(most, count);
                    for (UINT y = 0; y < draws; ++y)
                        require(std::any_of(got.begin() + y * instances, got.begin() + (y + 1) * instances, [](float v) { return v > 0; }), "A level has no instance");
                }
                if (camera == &ahead && kind == "no-mask")
                    full = got;
                if (camera == &ahead && kind == "sparse-mask")
                    sparse = got;
                require(camera != &ahead || kind != "empty-mask" || got == full, "A mask without a bit hides something");
                save(("visibility-" + name + ".png").c_str(), {&got});
            }
        require(shown(sparse) < shown(full), "A mask hides nothing");
        use(tables[2]);
        require(view(0, ahead, "the sparse mask") == sparse, "The same table draws something else");

        // Every refusal comes before a command, so the list only draws what the last camera left.
        auto& list = open(1);
        const auto before = plan;
        const auto wrong = [&](const char* what, std::vector<vis::Block> rows, std::vector<vis::Block> masks = {}) {
            refused(what, [&] { plan.assign(rows, instances, blocks, masks); });
        };
        wrong("blocks out of order", {{128, 128, 1, 0}, {0, 128, 0, 0}});
        wrong("a block with too many instances", {{0, 129, 0, 0}});
        wrong("a block after the last instance", {{300, 100, 1, 0}});
        wrong("an unknown shape", {{0, 128, 2, 0}});
        wrong("a mask that does not exist", three(1, 1, 3), {some, none});
        wrong("too many blocks", {{0, 64, 0, 0}, {64, 64, 0, 0}, {128, 128, 1, 0}, {256, 100, 1, 0}});
        require(plan.blocks == before.blocks && plan.masks == before.masks, "A refused table changed the plan");
        auto other = plan;
        other.add(before.prototypes[0].profile, std::span(single));
        refused("a plan with another draw", [&] { pass.upload(context, list, 1, *source.Get(), other, true, {}); });
        refused("another draw at the dispatch", [&] { pass.dispatch(list, address(ahead), *source.Get(), other); });
        refused("a frame without its own staging", [&] { pass.upload(context, list, dx::FRAME_COUNT, *source.Get(), plan, true, {}); });
        const dx::VisibilityPass::Patch outside{instances - 1, std::as_bytes(std::span(roots)).first(64)};
        refused("instances after the end", [&] { pass.upload(context, list, 1, *source.Get(), plan, true, std::span(&outside, 1)); });
        refused("a second allocation", [&] { pass.create(context, programs, plan, blocks, true); });
        refused<std::out_of_range>("a draw after the last", [&] { pass.draw(list, 1, draws); });
        dx::VisibilityPass quiet;
        refused("a pass without blocks", [&] { quiet.create(context, programs, plan, 0, true); });
        quiet.create(context, programs, plan, blocks, false);
        refused("a dispatch before the first table", [&] { quiet.dispatch(list, address(ahead), *source.Get(), plan); });
        refused<std::logic_error>("counters without measure", [&] { (void)quiet.results(); });
        draw(list, pass, 0);
        close(1);
        context.wait(frames[1].serial);
        const auto kept = drawn(0);
        require(kept == sparse, "A refusal changed the last view");
        save("visibility-refused.png", {&kept});
        const auto again = view(2, ahead, "the right table again");
        require(again == sparse, "The right table does not bring the view back");
        save("visibility-again.png", {&again});

        // Without measure the pass draws the same, asks for no copy of the counters and still refuses to give them.
        {
            auto& next = open(0);
            quiet.encode(context, next, 0, address(ahead), *source.Get(), plan, true, {});
            draw(next, quiet, 0);
            quiet.captureCounts(next);
            close(0);
            context.wait(frames[0].serial);
        }
        const auto unmeasured = drawn(0);
        require(unmeasured == sparse && quiet.bytes() + draws * sizeof(vis::Indexed) == pass.bytes(), "The pass without counters differs");
        refused<std::logic_error>("counters without measure after a frame", [&] { (void)quiet.results(); });
        save("visibility-unmeasured.png", {&unmeasured});

        // Two cameras in one submission. The first is drawn before the second takes its place.
        use(tables[0]);
        {
            auto& next = open(0);
            pass.upload(context, next, 0, *source.Get(), plan, true, {});
            pass.dispatch(next, address(ahead), *source.Get(), plan);
            draw(next, pass, 0);
            pass.dispatch(next, address(behind), *source.Get(), plan, true);
            draw(next, pass, 1);
            pass.captureCounts(next);
            close(0);
            context.wait(frames[0].serial);
        }
        const auto first = drawn(0), second = drawn(1);
        require(first == full && second == expected(behind) && second != first, "Two cameras of one submission differ from the reference");
        arguments(second);
        save("visibility-two-views.png", {&first, &second});

        // Three frames before the first wait. Each has staging memory of its own.
        std::array<Rows, dx::FRAME_COUNT> wants;
        for (UINT i = 0; i < dx::FRAME_COUNT; ++i) {
            const std::vector<vis::Block> lanes{{0xffffu << 8 * i, 0, 0, 0}};
            plan.assign(three(1, 0, 0), instances, blocks, lanes);
            wants[i] = expected(ahead);
            auto& next = open(i);
            pass.encode(context, next, i, address(ahead), *source.Get(), plan, true, {});
            draw(next, pass, i);
            close(i);
        }
        context.drain();
        for (UINT i = 0; i < dx::FRAME_COUNT; ++i)
            require(drawn(i) == wants[i] && (!i || wants[i] != wants[i - 1]), "A frame in flight read the table of another");
        save("visibility-flights.png", {&wants[0], &wants[1], &wants[2]});
        context.diagnostics();
        std::printf("visibility alone: 6 tables with 2 cameras draw and count what the reference expects, at most %zu of %u instances, "
                    "16 refusals, 2 views in one submission, %u frames in flight\n", most, instances, dx::FRAME_COUNT);
    }
};
} // namespace kernels
