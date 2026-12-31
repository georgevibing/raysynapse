// SPDX-License-Identifier: MIT
#pragma once

#include "../../passes/upscale.hpp"
#include "../effects.hpp"
#include <array>
#include <cstdint>
#include <filesystem>
#include <new>
#include <stdexcept>
#include <string>

namespace engine::gpu::d3d12 {

// The steps of passes/upscale.hpp for the built-in upscaler and for those of the vendors. Each of them makes the images,
// counts them and lets go of them itself.

struct UpscaleInputs {
    Resource color, motion, depth, reflection; // Of the scene. The last one may be missing.
};

struct UpscaleImages {
    using Picture = passes::upscale::Picture;
    static constexpr auto REST = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    static constexpr auto KEPT = REST | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE; // Of the picture that both stages read.
    upscaling::Extent render{}, output{};
    std::array<Resource, unsigned(Picture::count)> all;
    Descriptors targets; // Each at the number of its image.
    std::uint64_t bytes = 0;

    [[nodiscard]] Resource& operator[](Picture one) { return all[unsigned(one)]; }
    [[nodiscard]] const Resource& operator[](Picture one) const { return all[unsigned(one)]; }
    [[nodiscard]] D3D12_CPU_DESCRIPTOR_HANDLE target(Picture one) const { return targets.cpu(UINT(one)); }

    // `make` creates one from its size, format, flags, state and name, and counts it. Only a view that compares pictures keeps
    // one. A vendor has names of its own for the report on memory.
    void create(ID3D12Device& gpu, bool compares, const std::array<const char*, unsigned(Picture::count)>& names, auto&& make) {
        targets.create(gpu, D3D12_DESCRIPTOR_HEAP_TYPE_RTV, UINT(all.size()));
        for (unsigned i = 0; i < all.size(); ++i) {
            const auto& image = passes::upscale::images[i];
            const bool kept = Picture(i) == Picture::before;
            if (kept && !compares)
                continue;
            const auto flags = (image.stored ? D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS : D3D12_RESOURCE_FLAG_NONE) |
                               (image.drawn ? D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET : D3D12_RESOURCE_FLAG_NONE);
            make(all[i], image.shown ? output : render, image.format == rhi::Format::rg8 ? DXGI_FORMAT_R8G8_UNORM : HDR_FORMAT, flags,
                 kept ? KEPT : REST, names[i]);
            if (image.drawn)
                gpu.CreateRenderTargetView(all[i].Get(), nullptr, targets.cpu(i));
        }
    }
    [[nodiscard]] static constexpr std::array<const char*, unsigned(Picture::count)> names() {
        std::array<const char*, unsigned(Picture::count)> found{};
        for (unsigned i = 0; i < found.size(); ++i)
            found[i] = passes::upscale::images[i].label;
        return found;
    }
};

// The programs, made once for a pipeline. Without the first group nothing can draw, not even the spatial filter.
struct UpscalePrograms {
    passes::upscale::Programs<EffectContext> all;
    UpscaleReason failure = UpscaleReason::none;
    std::string detail;
    bool finishes = false;

    UpscalePrograms(EffectContext& gpu, const std::filesystem::path& directory) {
        namespace up = passes::upscale;
        const auto add = [&](std::initializer_list<std::span<const up::Program>> groups) {
            const auto there = [&](const char* name) {
                if (!std::filesystem::is_regular_file(directory / (std::string(name) + ".dxil")))
                    failure = UpscaleReason::programMissing, detail = "Upscale program missing: " + std::string(name) + ".dxil";
                return failure == UpscaleReason::none;
            };
            for (const auto some : groups)
                for (const auto one : some)
                    if (!there(up::vertexFile) || !there(up::step(one).file))
                        return false;
            for (const auto some : groups)
                all.add(gpu, some);
            return true;
        };
        try {
            finishes = add({up::finishes});
            if (finishes)
                add({up::masks, up::gas, up::clouds});
        } catch (const DeviceLost&) {
            throw;
        } catch (const std::bad_alloc&) {
            failure = UpscaleReason::memoryRefused, detail = "Upscale bridge program preparation";
        } catch (const std::exception& e) {
            failure = UpscaleReason::evaluationFailed, detail = e.what();
        }
    }
};

// Of one view. Each call sets its own heap and root signature, and the caller sets those of the scene again afterwards. The
// scene draws into its colour, its motion and the mask, so they rest as render targets until encode() of the upscaler.
class UpscaleSteps {
  public:
    using Picture = passes::upscale::Picture;
    using Source = EffectContext::Source;
    using CloudInputs = passes::upscale::View<EffectContext>::CloudInputs;

    UpscaleSteps(EffectContext& owner, const UpscalePrograms& programs, bool exposed)
        : effects(owner), view(owner, programs.all), photometric(exposed) {}

    // Until the next call. The spatial filter needs no images. An upscaler that takes one mask as a hint keeps no picture and
    // marks no clouds.
    void use(const UpscaleInputs& from, UpscaleImages* own, bool hint = false) {
        release();
        scene = from, images = own, hinted = hint;
        if (scene.color)
            view.create(compares());
    }
    // Before the owner gives up the images. It keeps them until the graphics card is done with them.
    void release() {
        view.release();
        images = nullptr;
    }

    [[nodiscard]] ID3D12Resource* result() const { return images ? (*images)[Picture::result].Get() : nullptr; }
    // The transport keeps the motion of mirrors there until the upscaler replaces it.
    [[nodiscard]] D3D12_CPU_DESCRIPTOR_HANDLE resultView() const { return target(Picture::result); }
    [[nodiscard]] D3D12_CPU_DESCRIPTOR_HANDLE maskView() const { return target(Picture::mask); }

    // Once before the scene.
    void begin(List& list) {
        view.discarded();
        transition(list, *own(Picture::mask), UpscaleImages::REST, D3D12_RESOURCE_STATE_RENDER_TARGET);
        constexpr float zero[4]{};
        list.ClearRenderTargetView(maskView(), zero, 0, nullptr);
    }
    // bridge::Masks says which of these a frame needs.
    void reflections(List& list, const Source& frame) {
        if (compares())
            record(list, frame, [&](auto& recorder, const auto& lend) { view.reflections(recorder, lend, {.view = maskView()}, area()); });
    }
    [[nodiscard]] bool take(const CloudInputs& of) { return hinted || view.take(of, compares()); }
    // Whether it recorded anything.
    bool clouds(List& list, const Source& frame, bool cut) {
        bool found = false;
        if (!hinted)
            record(list, frame, [&](auto& recorder, const auto& lend) { found = view.drift(recorder, lend, {.view = maskView()}, area(), cut); });
        return found;
    }
    void snapshot(List& list, const Source& frame) {
        record(list, frame, [&](auto& recorder, const auto& lend) { view.snapshot(recorder, lend, area()); });
    }
    void composite(List& list, const Source& frame) {
        record(list, frame, [&](auto& recorder, const auto& lend) { view.composite(recorder, lend, {.view = maskView()}, area()); });
    }
    void coverage(List& list, const Source& frame, const detail::VolumeFrame& smoke) {
        record(list, frame, [&](auto& recorder, const auto& lend) { view.coverage(recorder, lend, {.view = maskView()}, area(), smoke); });
    }
    void remember(List& list, const Source& frame) {
        record(list, frame, [&](auto& recorder, const auto& lend) { view.remember(recorder, lend, {.view = target(Picture::before)}, area()); });
    }

    // Around the upscaler. `rest` is how colour and motion rest by then.
    void compose(List& list, const Source& frame, D3D12_RESOURCE_STATES rest) {
        record(list, frame, [&](auto& recorder, const auto& lend) { view.compose(recorder, lend, area()); }, rest);
    }
    void finish(List& list, const Source& frame, D3D12_CPU_DESCRIPTOR_HANDLE into, bool linear, const Source& exposure, D3D12_RESOURCE_STATES rest) {
        finish(list, frame, into, linear, exposure, rest, area());
    }
    void spatial(List& list, upscaling::Extent render, upscaling::Extent output, const Source& frame, D3D12_CPU_DESCRIPTOR_HANDLE into, bool linear,
                 const Source& exposure) {
        finish(list, frame, into, linear, exposure, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,
               passes::bridge::prepare(render, output, false, photometric));
    }

    void submitted() { view.submitted(); }
    void discarded() { view.discarded(); }
    void cut() { view.cut(); }

  private:
    [[nodiscard]] passes::bridge::Constants area() const {
        return passes::bridge::prepare(images->render, images->output, true, photometric);
    }
    [[nodiscard]] ID3D12Resource* own(Picture one) const {
        auto* const found = images ? (*images)[one].Get() : nullptr;
        if (!found)
            throw std::logic_error("This view has no image for that step of the upscaling");
        return found;
    }
    [[nodiscard]] D3D12_CPU_DESCRIPTOR_HANDLE target(Picture one) const {
        return images ? images->target(one) : D3D12_CPU_DESCRIPTOR_HANDLE{};
    }
    [[nodiscard]] bool compares() const { return images && (*images)[Picture::before] && scene.color; }
    void finish(List& list, const Source& frame, D3D12_CPU_DESCRIPTOR_HANDLE into, bool linear, const Source& exposure, D3D12_RESOURCE_STATES rest,
                const passes::bridge::Constants& sizes) {
        if (linear && !exposure.resource)
            throw std::invalid_argument("Linear upscale finish requires exposure state");
        record(list, frame, [&](auto& recorder, const auto& lend) { view.finish(recorder, lend, {.view = into}, sizes, linear); }, rest, exposure);
    }
    // How a step uses a resource that rests like this. One that rests readable for it stays so.
    [[nodiscard]] static EffectContext::Lent lent(Source source, D3D12_RESOURCE_STATES rest, graph::State use) {
        const bool draws = use.stage == graph::Stage::fragment;
        const auto wanted = use.access == graph::Access::sample ? (draws ? D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE : D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE)
                            : use.access == graph::Access::storageWrite ? D3D12_RESOURCE_STATE_UNORDERED_ACCESS
                            : use.access == graph::Access::color        ? D3D12_RESOURCE_STATE_RENDER_TARGET
                                                                        : rest;
        return {std::move(source), rest, (rest & wanted) == wanted ? rest : wanted};
    }
    void record(List& list, const Source& frame, auto&& step, D3D12_RESOURCE_STATES rest = D3D12_RESOURCE_STATE_RENDER_TARGET, const Source& exposure = {}) {
        using R = passes::upscale::Resource;
        const auto lend = [&](R one, graph::State use) -> EffectContext::Lent {
            constexpr auto common = D3D12_RESOURCE_STATE_COMMON; // Of buffers, which their owner orders.
            switch (one) {
            case R::frame: return {frame, common, common};
            case R::exposure: return {exposure, common, common};
            case R::colour: return lent({scene.color}, rest, use);
            case R::motion: return lent({scene.motion}, rest, use);
            case R::reflected: return lent({scene.reflection}, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, use);
            case R::before: return lent({own(Picture::before)}, UpscaleImages::KEPT, use);
            case R::composed: return lent({own(Picture::composed)}, UpscaleImages::REST, use);
            case R::result: return lent({own(Picture::result)}, UpscaleImages::REST, use);
            default: throw std::logic_error("A step of the upscaling asks for what the view does not lend");
            }
        };
        EffectContext::Recorder recorder(list, effects);
        step(recorder, lend);
    }
    EffectContext& effects;
    passes::upscale::View<EffectContext> view;
    const bool photometric;
    bool hinted = false;
    UpscaleInputs scene;
    UpscaleImages* images = nullptr;
};

} // namespace engine::gpu::d3d12
