// SPDX-License-Identifier: MIT
#pragma once

#include "../device.hpp"
#include "../rhi/storage.hpp"
#include <array>
#include <optional>
#include <span>
#include <stdexcept>

namespace raysynapse::gpu::passes::forward {

// A culler may retain the original ranges or return a compacted list. The
// native owner holds both that list and the indirect commands until consumed.
struct Selection {
    std::span<const unsigned> opaque;
    bool indirect;
};

// The culler owns a single argument buffer for its lifetime. Each view writes
// a new prefix. The checked prefix must survive unchanged through the draw.
struct Commands {
    std::uint64_t object;
    size_t count;
};

struct Arguments {
    rhi::Buffer buffer{};
    std::uint64_t object = 0, bytes = 0, version = 0;
    unsigned stride = 0;
};

// One call to render or renderTo. The packet and any culled IDs are borrowed
// only while recording. A display never retains this object for a HUD retry.
class View {
  public:
    View(const View&) = delete;
    View& operator=(const View&) = delete;

    const Uniforms uniforms;
    const rhi::Extent extent;
    const glm::vec4 clear;
    const std::span<const render::Instance> instances;
    std::span<const unsigned> opaque;
    const std::span<const unsigned> transparent;
    const bool monitors;

    template<class Snapshot, class Select>
    void cull(Snapshot commands, Select select) {
        if (phase == Phase::direct)
            return;
        if (phase != Phase::choose)
            throw std::logic_error("Forward culling already selected");
        phase = Phase::encoding;
        if (storage->version == UINT64_MAX)
            throw std::overflow_error("Forward culling versions exhausted");
        version = ++storage->version;
        const auto choice = select();
        opaque = choice.opaque;
        if (choice.indirect)
            prepare(commands());
        else
            phase = Phase::direct;
    }

    template<class Snapshot, class Prepare, class Fallback>
    void cull(Snapshot commands, Prepare plan, Fallback fallback) {
        cull(commands, [&] { return plan() ? Selection{opaque, true} : Selection{fallback(), false}; });
    }

    [[nodiscard]] bool indirect() const noexcept { return phase == Phase::write || phase == Phase::arguments; }

    // The writer must also make the storage writes visible as indirect
    // arguments. Native encoders own the transition or pass-scope boundary.
    template<class Snapshot, class Write>
    void dispatch(Snapshot commands, Write write) {
        if (phase == Phase::direct)
            return;
        if (phase != Phase::write)
            throw std::logic_error("Invalid forward culling dispatch");
        check(commands());
        phase = Phase::encoding;
        write();
        phase = Phase::arguments;
    }

    // Keep material grouping, instance runs and native draw calls in the
    // existing encoders. Transparency never consumes indirect commands.
    template<class Snapshot, class Emit>
    void draw(Snapshot commands, Emit emit) {
        if (phase != Phase::direct && phase != Phase::arguments)
            throw std::logic_error("Forward draw requires a ready view");
        checkSelection();
        const bool useArguments = indirect();
        if (useArguments)
            check(commands());
        phase = Phase::encoding;
        if (!opaque.empty())
            emit(opaque, false, useArguments);
        if (!transparent.empty())
            emit(transparent, true, false);
        phase = Phase::drawn;
    }

  private:
    friend class Display;
    template<class> friend class Batch;
    enum class Phase { choose, direct, write, arguments, encoding, drawn, recorded };
    View(const render::FramePacket<>&, const Lighting&, rhi::Extent, size_t draws, bool culling,
         rhi::Identity upload, Arguments* backing, rhi::Image destination = {}, bool useMonitors = false);
    void prepare(Commands);
    void check(Commands) const;
    void checkSelection() const {
        // The CPU fallback also borrows storage from the culler. Another
        // selection may have overwritten it or freed the underlying vector.
        if (version && version != storage->version)
            throw std::logic_error("Stale forward culling selection");
    }

    const rhi::Identity upload;
    const rhi::Image output;
    Arguments* storage;
    rhi::Buffer buffer{};
    rhi::ByteRange written{};
    std::uint64_t version = 0;
    Phase phase;
};

// The native owner prepares a complete replacement and attaches each typed
// identity to its image. Installation happens only after allocation succeeds.
struct Targets {
    bool changed = false;
    bool monitors = false;
    std::array<rhi::Image, maxTargets> images{};

  private:
    friend class Display;
    std::array<RenderTarget, maxTargets> shapes{};
    size_t count = 0;
    rhi::Domain owner{};
    std::uint32_t generation = 0;
};

class Display {
  public:
    void bindArguments(std::uint64_t object, std::uint64_t bytes, unsigned stride);
    [[nodiscard]] Targets targets(std::span<const RenderTarget> list, size_t materials, unsigned limit, bool maps,
                                  std::optional<std::uint64_t> free = {});
    void install(const Targets& next);

    [[nodiscard]] View window(const render::FramePacket<>&, const Lighting&, rhi::Extent, size_t draws,
                              bool culling);
    [[nodiscard]] View target(unsigned id, rhi::Image image, const render::FramePacket<>&, const Lighting&,
                              size_t draws);
    void recorded(View& view);
    [[nodiscard]] std::span<const uint8_t> drawn() const noexcept { return {pictures.data(), active.count}; }

    // Submission closes the batch even when presentation later fails. This
    // acknowledgement is only for display statistics, never for GPU reuse.
    struct Presentation {
        rhi::Domain owner;
        std::uint64_t number;
        DisplayStats stats;
    };
    [[nodiscard]] Presentation submitted(const Hud& hud) noexcept;
    void presented(Presentation submission);
    void missed() noexcept;
    [[nodiscard]] DisplayStats stats() const noexcept { return last; }
    void resized() noexcept { captured = awaiting = false; }
    void rendered() noexcept {
        captured = true;
        awaiting = false;
    }
    [[nodiscard]] bool canCapture() const noexcept { return captured; }

  private:
    rhi::Session session;
    Arguments storage;
    Targets active;
    std::array<uint8_t, maxTargets> pictures{};
    unsigned recordedCount = 0;
    std::uint32_t replacement = 0;
    std::uint64_t number = 0;
    bool awaiting = false, captured = false;
    DisplayStats last{};
};

} // namespace raysynapse::gpu::passes::forward
