// SPDX-License-Identifier: MIT
#pragma once

#include "geometry.hpp"
#include "upscale-part.hpp"
#include "diffuse.hpp"
#include "volumes.hpp"
#include "../debug-draw.hpp"
#include <functional>

namespace engine::gpu::passes::deform {
struct View;
}

namespace engine::gpu::detail {
struct ViewState;
}

namespace engine::gpu::vk {
class Pages;
class HostResolve;
class OpenSkyPass;
struct ThinGeometry;
class Visibility;
class EffectContext;
struct DepthPyramid;
class ClusterPass;
class RayTransport;
// One light map for the current submission. Each camera keeps a separate
// pair of histories. Retire the flight before render starts its uploads.
class TransportPasses {
  public:
    TransportPasses(Context&, EffectContext&, DepthPyramid&, const Config&, const Quality&, const Geometry&,
                    ThinGeometry&, Pages* pages = nullptr, RayTransport* trace = nullptr);
    ~TransportPasses();
#ifdef ENGINE_STUDIO_BENCHMARK
    [[nodiscard]] BenchmarkSample benchmarkSample() const;
#endif

    void resize(VkExtent2D);
    void configureOutput(const OutputState&);
    void setTargets(std::span<const RenderTarget> targets, const Geometry&);
    void edit(Geometry& geometry, const SceneEditSummary& summary, const std::function<void(bool)>& commit);
    void replacePages(Pages&);
    void retainLights(TransportPasses& previous);
    void configureViews(const ViewProfile&);
    bool prepareDetail(unsigned target);
    [[nodiscard]] bool hasDetail(unsigned slot) const noexcept; // The pair of history buffers of a camera.
    [[nodiscard]] uint64_t detailLimit() const noexcept;        // Bytes of one buffer at most.
    [[nodiscard]] uint64_t detailShare(unsigned slot) const noexcept; // One buffer, reserved in the group budget.
    // Waits for the queue. A target that does not get `perField` bytes for each buffer tries the compact pair.
    void makeDetail(unsigned slot, uint64_t perField);
    [[nodiscard]] uint64_t stockBytes(unsigned slot) const noexcept; // Both stock pictures and the pair, also a reserved one.
    [[nodiscard]] bool supportsUpscale() const noexcept;
    uint64_t prepareUpscale(unsigned slot, upscaling::Extent render, upscaling::Extent displaySize,
                            UpscaleFormatTier tier, uint64_t budgetBytes, bool snapshot = false);
    void releaseUpscale(unsigned slot, bool keepSpatial = false);
    [[nodiscard]] uint64_t upscaleBytes(unsigned slot) const noexcept;
    // The facts of a camera and its scene pass. `enlarged`: this frame ends with an upscaler.
    [[nodiscard]] detail::ViewState viewState(unsigned slot, const TemporalState&, bool enlarged) const;
    void reportTemporal(TemporalState&) const noexcept;
    void chargeViewStorage(RasterStorage&) const noexcept;
    [[nodiscard]] std::uint64_t extraTargetBytes(unsigned index) const noexcept;
    [[nodiscard]] std::uint64_t pendingViewBytes(unsigned slot) const noexcept;
    [[nodiscard]] bool mirrorAvailable(unsigned target) const noexcept;
    float beginExposure(unsigned view, float gain, bool cut, const Effects&);
    [[nodiscard]] std::optional<ExposureReading> reading(unsigned view) const;
    [[nodiscard]] LightPointState points() const;
    [[nodiscard]] uint64_t pointBytes() const;
    [[nodiscard]] ScatterMode scatterMode() const noexcept;
    [[nodiscard]] unsigned volumeLayer() const noexcept;
    [[nodiscard]] const OpenSkyPass* sky() const noexcept;
    [[nodiscard]] uint64_t weatherBytes() const noexcept;
    [[nodiscard]] uint64_t volumeBytes() const noexcept;
    [[nodiscard]] bool raysReady() const;
    [[nodiscard]] RayShadowState rayShadows() const;
    [[nodiscard]] bool contactShadows() const;
    [[nodiscard]] unsigned contactLamps() const;
    [[nodiscard]] Visibility* visibility() const;
    struct FlightPlan {
        unsigned flight = 0;
        bool stagePending = false;
        bool waitedAll = false;
        bool ownsDeform = false;
    };
    struct FlightRequest {
        unsigned view = 0;
        bool directView = false;
        bool ownsDeform = false;
        bool hasHud = false;
        bool hasTrace = false;
        bool hasPicks = false;
        bool hasFeed = false;
        bool enlarged = false;
        bool hasDrops = false;
        bool hasShelter = false;
        bool hasDebug = false;
        bool hasExtension = false;
        bool hasLastPass = false;
        bool openSkyEnabled = false;
        bool rayShadowsEnabled = false;
    };
    [[nodiscard]] passes::deform::View beginPose(std::uint64_t windowFrame, bool target, bool cut,
                                                         const detail::SkinUpload&) noexcept;
    [[nodiscard]] FlightPlan beginFlight(const Geometry&, const FlightRequest&);
    void render(const detail::ViewPacket&, const detail::Constants&, const Lighting&, const Effects&, Geometry&,
                unsigned view, const Hud*, const DiffuseWork&, HostResolve*, ClusterPass* picks,
                const pyramid::Seen&, const UpscaleFrame*, FrameStats::Totals*, FlightPlan);
    void present(const Hud&, glm::vec4 clear, const Geometry&);
    [[nodiscard]] const Image& display() const;
    [[nodiscard]] std::uint64_t displaySerial() const noexcept;

  private:
    struct State;
    std::unique_ptr<State> state;
};
} // namespace engine::gpu::vk
