// SPDX-License-Identifier: MIT
#pragma once
#include "../../../raysynapse/device/graph/plan.hpp"
#include "../../../raysynapse/device/rhi/graphics.hpp"
#include <memory>
#include <string>

// One native device with just enough commands for these checks. It holds no decision of its own: the shared
// recording and the graph say what to do and in which state, and an implementation per API lowers it.
namespace hardware {
using namespace raysynapse::gpu;
using graph::Access;
using graph::Load;
using graph::Stage;
using graph::State;
using graph::Store;

struct Object {
    std::uint64_t handle = 0, memory = 0; // Native identity. Pictures in one block share the memory.
    std::uint64_t bytes = 0;
    rhi::Extent extent{};
    virtual ~Object() = default;
};
struct Words : Object {};
struct Picture : Object {};
struct Block : Object {};
struct Kernel : Object {};
struct Raster : Object {};
struct Surface : Object {};

enum class Memory { upload, device, readback };
enum class Format { rgba8 = 1, rgba8srgb };
// Slots 0 to 5 are sampled pictures, 6 and 7 storage pictures, 8 and 9 storage buffers.
inline constexpr unsigned firstStore = 6, firstWords = 8, slotCount = 10;
struct Bound {
    unsigned slot;
    Object* object;
};
struct Clock {
    unsigned first = 0, last = 1;
};

class Commands {
  public:
    virtual ~Commands() = default;
    // One barrier from every earlier use to every use that follows in the same layout. Without an earlier use
    // the contents are new.
    virtual void transition(Object&, std::span<const State> before, std::span<const State> after) = 0;
    virtual void alias(Picture& prior, std::span<const State> before, Picture& next, std::span<const State> after) = 0;
    virtual void dispatch(Kernel&, std::span<const Bound>, rhi::Groups) = 0;
    virtual void dispatchIndirect(Kernel&, std::span<const Bound>, Words& arguments, std::uint64_t offset) = 0;
    virtual void begin(Picture&, Load, Store, std::span<const float, 4> clear, const Clock* = nullptr) = 0;
    virtual void end() = 0;
    virtual void draw(Raster&, std::span<const Bound>) = 0; // One triangle over the whole target.
    virtual void bind(Raster&, Words& vertices, unsigned stride, Words& indices) = 0;
    virtual void drawIndexed(unsigned count) = 0;
    virtual void drawIndirect(Words& arguments, std::uint64_t offset) = 0;
    virtual void copy(Words& from, Words& to, std::uint64_t bytes) = 0;
    virtual void copy(Picture& from, Words& to) = 0; // Rows at the pitch of footprint().
    virtual void resolve(Clock, Words& to) = 0;
};

struct Options {
    bool clock = false, surface = false;
};
class Bench {
  public:
    static std::unique_ptr<Bench> open(Options = {});
    virtual ~Bench() = default;
    rhi::Session session;

    [[nodiscard]] virtual std::string name() const = 0;
    [[nodiscard]] virtual bool supports(Format, Access) const = 0;
    [[nodiscard]] virtual bool shares() const = 0; // Can two pictures lie in one block?
    [[nodiscard]] virtual double tick() const = 0; // Nanoseconds.

    virtual std::shared_ptr<Words> words(Memory, std::uint64_t bytes, std::span<const std::byte> initial = {}) = 0;
    // Bytes that one picture needs in a block, a multiple of its alignment.
    [[nodiscard]] virtual std::uint64_t need(rhi::Extent) const = 0;
    virtual std::shared_ptr<Block> block(std::uint64_t bytes) = 0;
    virtual std::shared_ptr<Picture> picture(rhi::Extent, Format = Format::rgba8) = 0;
    virtual std::shared_ptr<Picture> picture(rhi::Extent, std::shared_ptr<Block>, std::uint64_t offset) = 0;
    virtual std::shared_ptr<Kernel> kernel(std::span<const std::byte> code, std::span<const rhi::BindingSlot>) = 0;
    virtual std::shared_ptr<Raster> raster(std::span<const std::byte> vertex, std::span<const std::byte> fragment,
                                           std::span<const rhi::BindingSlot>, bool vertices) = 0;

    virtual std::shared_ptr<Surface> surface(rhi::Extent) = 0;
    virtual void resize(Surface&, rhi::Extent) = 0;                  // An empty extent hides it.
    virtual std::shared_ptr<Picture> acquire(Surface&) = 0;          // Nothing while it cannot show a picture.

    virtual std::shared_ptr<Commands> record() = 0;
    virtual std::uint64_t submit(std::shared_ptr<Commands>, Surface* = nullptr) = 0;
    virtual void present(Surface&) = 0;
    [[nodiscard]] virtual std::uint64_t completed() = 0;             // Newest serial that the GPU finished.
    [[nodiscard]] virtual bool read(Words&, std::span<std::byte>) = 0; // False while a browser maps it.
    // Waits for everything that was submitted. A browser cannot wait and keeps the objects that the GPU still uses.
    virtual void finish() noexcept {}

    [[nodiscard]] rhi::Domain domain() const { return session.domain(); }
    [[nodiscard]] static rhi::Footprint footprint(rhi::Extent size) {
        return rhi::rgba8Footprint(size, {UINT32_MAX, 16384, 1, true}, 256);
    }
};

struct Unsupported : std::invalid_argument {
    using invalid_argument::invalid_argument;
};
} // namespace hardware
