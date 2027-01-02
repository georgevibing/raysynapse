#pragma once

#include "../render/encode.hpp"
#include "../render/frame.hpp"
#include <chrono>
#include <cmath>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>

namespace raysynapse::gpu {
// Opt-in CPU counters. Pipeline writes one Totals snapshot per camera.
// Device::render(packet) can instead predict a forward pass with record().
// record() rejects the packets Device::render refuses on its sampling, wireframe
// and instance-count checks, then replays render::encodeInstances on the
// camera's opaque and then transparent pass. The totals predict the direct CPU
// encoding of a successful, unmodified submission. They cannot include draws a
// GPU culling stage selects later or a frame the device drops. It never
// touches a GPU, allocates or throws. Shadow, lighting, resolve and GPU-driven
// passes are outside its counts. Pass the same scene that built the renderer
// and device.
class FrameStats {
  public:
    // Every counter stays at or below 2^53, so it converts to double exactly.
    static constexpr std::uint64_t limit = std::uint64_t(1) << 53;
    // Largest accepted view side in pixels. Exact in FrameView::screen.
    static constexpr float maxSide = 16777216.f;

    enum class Status { accepted, gpuDriven, sampled, wireframe, malformed, saturated };

    struct Pass {
        std::uint64_t instances = 0; // Submitted draw IDs, i.e. visible placements.
        std::uint64_t calls = 0;     // Indexed draw calls after instance-run merging.
        std::uint64_t triangles = 0; // Sum of indexCount / 3 (rounded down) × instances.
        std::uint64_t binds = 0;     // Material bindings, one per consecutive material run.
        bool saturated = false; // Discard the whole snapshot if a bound was exceeded.
        bool operator==(const Pass&) const = default;
    };
    struct Totals {
        std::uint64_t views = 0;  // Accepted direct camera views.
        std::uint64_t pixels = 0; // Target width × height per view. Not shaded fragments.
        Pass opaque, transparent;
        std::uint64_t timed = 0;                   // Completed time() calls.
        std::chrono::steady_clock::duration cpu{}; // CPU wall time inside those calls.
        bool operator==(const Totals&) const = default;
    };

    // Backends call this at the actual camera command boundary. Keep the
    // uninstrumented loop free of counter work, even for long instance lists.
    template <class Bind, class Emit>
    static void encode(std::span<const render::Draw> draws, std::span<const unsigned> ids, bool runs,
                       Pass* pass, Bind&& bind, Emit&& emit) {
        if (!pass)
            return render::encodeInstances(draws, ids, runs, bind, emit);
        render::encodeInstances(
            draws, ids, runs,
            [&](unsigned id, unsigned material) {
                bind(id, material);
                if (!add(pass->binds, 1))
                    pass->saturated = true;
            },
            [&](unsigned id, unsigned first, unsigned count, unsigned copies) {
                emit(id, first, count, copies);
                if (!add(pass->calls, 1) || !add(pass->instances, copies) ||
                    !add(pass->triangles, std::uint64_t(count / 3) * copies))
                    pass->saturated = true;
            });
    }

    // Accumulate one prepared camera packet. On any status other than
    // `accepted` the totals are left exactly as they were.
    [[nodiscard]] Status record(const render::Scene& scene, const render::FramePacket<>& packet) noexcept;
    // Packets with shadow layers belong to Pipeline, which issues passes this
    // collector cannot see. Reject them at compile time.
    template <std::size_t Layers>
        requires(Layers != 0)
    Status record(const render::Scene&, const render::FramePacket<Layers>&) = delete;

    // Run the caller's command and measure CPU wall time with steady_clock.
    // This covers recording, submission and any blocking inside the command,
    // such as a frame-slot fence or presentation. It is not GPU execution or
    // completion time. An exception propagates and nothing is accumulated. A
    // sample that would exceed `limit` clock ticks is returned but not added.
    template <std::invocable F> std::chrono::duration<double, std::milli> time(F&& command) {
        const auto start = std::chrono::steady_clock::now();
        std::forward<F>(command)();
        const auto elapsed = std::chrono::steady_clock::now() - start;
        using Rep = std::chrono::steady_clock::rep;
        const auto ticks =
            elapsed.count() < 0 ? std::uint64_t(0) : static_cast<std::uint64_t>(elapsed.count());
        auto spent = static_cast<std::uint64_t>(totals_.cpu.count());
        auto calls = totals_.timed;
        if (add(spent, ticks) && add(calls, 1)) {
            totals_.cpu = std::chrono::steady_clock::duration(static_cast<Rep>(spent));
            totals_.timed = calls;
        }
        return elapsed;
    }

    [[nodiscard]] const Totals& totals() const noexcept { return totals_; }
    // Empty until a time() call completes.
    [[nodiscard]] std::optional<double> cpuMilliseconds() const noexcept {
        if (totals_.timed == 0)
            return std::nullopt;
        return std::chrono::duration<double, std::milli>(totals_.cpu).count();
    }
    void clear() noexcept { totals_ = {}; }

    [[nodiscard]] static constexpr const char* describe(Status status) noexcept {
        switch (status) {
        case Status::accepted:
            return "accepted";
        case Status::gpuDriven:
            return "GPU-driven packet, counts unknown on the CPU";
        case Status::sampled:
            return "temporal or progressive sampling, the forward device needs single";
        case Status::wireframe:
            return "wireframe material, line counts differ by backend";
        case Status::malformed:
            return "malformed packet or scene mismatch";
        case Status::saturated:
            return "a counter would exceed FrameStats::limit";
        }
        return "unknown";
    }

  private:
    Totals totals_;

    // Requires total <= limit, which every counter maintains.
    static constexpr bool add(std::uint64_t& total, std::uint64_t value) noexcept {
        if (value > limit - total)
            return false;
        total += value;
        return true;
    }
};

inline FrameStats::Status FrameStats::record(const render::Scene& scene,
                                             const render::FramePacket<>& packet) noexcept {
    if (packet.gpuDriven)
        return Status::gpuDriven;
    // Device::render accepts only single-sample frames.
    if (packet.view.sampling != render::Sampling::single)
        return Status::sampled;
    const auto& draws = scene.draws;
    const auto indices = scene.indices.size();
    const auto materials = scene.materials.size();
    if (!packet.wireframe.empty() && packet.wireframe.size() != materials)
        return Status::malformed;
    for (const bool lines : packet.wireframe)
        if (lines)
            return Status::wireframe;

    const auto side = [](float v) { return v >= 1 && v <= maxSide && v == std::floor(v); }; // NaN fails
    const float width = packet.view.screen.x, height = packet.view.screen.y;
    // Device::render requires exactly one instance per scene draw.
    if (!side(width) || !side(height) || draws.size() > UINT32_MAX || packet.instances.size() != draws.size())
        return Status::malformed;
    // Validate first so encodeInstances cannot throw.
    const auto valid = [&](std::span<const unsigned> ids) {
        for (const auto id : ids) {
            if (id >= draws.size())
                return false;
            const auto& d = draws[id];
            if (d.material >= materials || d.firstIndex > indices || d.indexCount > indices - d.firstIndex)
                return false;
        }
        return true;
    };
    if (!valid(packet.opaque) || !valid(packet.transparent))
        return Status::malformed;

    // Accumulate into a copy and commit only if every counter stays bounded.
    Totals next = totals_;
    bool ok = add(next.views, 1) &&
              add(next.pixels, static_cast<std::uint64_t>(width) * static_cast<std::uint64_t>(height));
    const auto count = [&](std::span<const unsigned> ids, Pass& pass) {
        render::encodeInstances(
            std::span<const render::Draw>(draws), ids, scene.instanceRuns,
            [&](unsigned, unsigned) { ok = add(pass.binds, 1) && ok; },
            [&](unsigned, unsigned, unsigned indexCount, unsigned copies) {
                ok = add(pass.calls, 1) && add(pass.instances, copies) &&
                     add(pass.triangles, std::uint64_t(indexCount / 3) * copies) && ok;
            });
    };
    count(packet.opaque, next.opaque);
    count(packet.transparent, next.transparent);
    if (!ok)
        return Status::saturated;
    totals_ = next;
    return Status::accepted;
}
} // namespace raysynapse::gpu
