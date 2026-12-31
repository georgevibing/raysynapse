// SPDX-License-Identifier: MIT
#pragma once

#include "../material-route.hpp"
#include "../hud.hpp"
#include "../contact-shadows.hpp"
#include "../graph/plan.hpp"
#include <array>
#include <bit>
#include <cstdint>
#include <span>
#include <stdexcept>

namespace engine::gpu::passes::mixed {

// One short-lived recording. The owner pins these dedicated, whole images
// through completion. Supply the parent image, never the address of a view.
using Image = std::uint64_t;
struct Inputs {
    Image depth, color, motion;
    std::array<Image, 2> history; // Previous, then current for the stock resolve.
    Image reconstructed = 0;    // Upscaler output, sampled by the display pass.
    bool operator==(const Inputs&) const = default;
};

struct View {
    unsigned slot, samples;
    rhi::Extent raster, output;
    bool reverse = false, points = false, traced = false, occlusion = false, current = false;
    bool upscale = false, spatial = false, linear = false;
};

// These three whole images are attached together, then sampled in later
// passes. A smaller raster may occupy their upper left after a scale change.
// Check real allocation metadata before publishing the group to a camera.
struct Attachment {
    rhi::Extent extent;
    unsigned samples;
    bool operator==(const Attachment&) const = default;
};

inline void checkAttachments(rhi::Extent raster, unsigned samples, Attachment depth, Attachment color,
                             Attachment motion) {
    if (!raster.width || !raster.height || (samples != 1 && samples != 4) ||
        depth != color || depth != motion || depth.samples != samples ||
        depth.extent.width < raster.width || depth.extent.height < raster.height)
        throw std::invalid_argument("Camera depth, color and motion must cover the same raster at the requested sample count");
}

struct Dispatch {
    unsigned frame, x, y;
    bool clear;
};

// One mask stores the sun and a second holds lamps. Reserve both for
// lamps even when the sun is off. Keep the sun if only one mask fits.
constexpr detail::ContactLights contactLights(detail::ContactLights requested, rhi::Extent raster,
                                              std::uint64_t available) {
    const auto pixels = std::uint64_t(raster.width) * raster.height;
    if (!pixels || pixels > UINT32_MAX || pixels > available / 4)
        return {};
    requested.lamps &= pixels <= UINT32_MAX / 2 && pixels <= available / 8;
    return requested;
}

enum class CoverageAddress { packed, bounded32 };

// Compute uses an integer first word, while the fragment shader stores it
// in a float. Round up to one representable step without moving exact bases.
constexpr std::uint64_t coverageStart(std::uint64_t bytes, CoverageAddress address = CoverageAddress::packed) {
    // The 32-bit mask descriptors keep 256-byte alignment above 64 MiB.
    // Saturation tells both the ray and contact readers to keep maps.
    if (address == CoverageAddress::bounded32 && bytes > (64u << 20))
        return bytes > UINT32_MAX - 255u ? UINT32_MAX : (bytes + 255u) & ~std::uint64_t(255u);
    const auto step = (std::max)(std::uint64_t{4}, std::bit_floor(bytes) >> 23);
    if (bytes > UINT64_MAX - (step - 1))
        throw std::length_error("Contact address overflow");
    return (bytes + (step - 1)) & ~(step - 1);
}

// Depth is sampled only after depth rendering ends. Clear initializes the
// exact light-buffer tail that the marches update and the camera consumes.
// No barriers are needed between marches that write apart or use atomics.
struct Contacts {
    static constexpr rhi::ImageRange depthRange{.aspects = rhi::Aspect::depth};
    std::span<const detail::ContactFrame> frames;
    rhi::ByteRange coverage{};
    std::array<Dispatch, 2 + detail::contactSlots> work{};
    unsigned count = 0;

    [[nodiscard]] std::span<const Dispatch> dispatches() const { return {work.data(), count}; }

    Contacts(const View& view, const detail::ContactPlan* plan, std::uint64_t capacity) {
        if (!plan)
            return;
        if (plan->count > plan->frames.size() || (plan->sun && !plan->count))
            throw std::invalid_argument("Invalid contact light count");
        frames = std::span(plan->frames).first(std::max(1u, plan->count));
        const auto& whole = frames.front();
        if (whole.layout.y != view.raster.width || whole.layout.z != view.raster.height ||
            (whole.lamp.z != 1 && whole.lamp.z != 2))
            throw std::invalid_argument("Contact shadows require matching camera depth");
        const auto words = std::uint64_t(whole.layout.y) * whole.layout.z;
        if (!words || words > UINT32_MAX / unsigned(whole.lamp.z))
            throw std::length_error("Contact coverage exceeds the shader address range");
        coverage = {4ull * whole.layout.x, detail::contactBytes(whole.layout.y, whole.layout.z, whole.lamp.z == 2)};
        if (!coverage.fits(capacity) || (coverage.offset + coverage.size) / 4 > UINT32_MAX)
            throw std::length_error("Contact coverage exceeds the light buffer");
        const auto add = [&](unsigned index, std::uint64_t groups, bool clear) {
            constexpr auto row = detail::contactRow;
            const auto rows = (groups + row - 1) / row;
            if (rows > 65535)
                throw std::length_error("Contact dispatch exceeds the portable group limit");
            work[count++] = {index, row, unsigned(rows), clear};
        };
        add(0, (coverage.size / 4 + 63) / 64, true);
        for (unsigned i = 0; i < plan->count; ++i) {
            const auto& f = frames[i];
            if (f.layout.x != whole.layout.x || f.layout.y != whole.layout.y || f.layout.z != whole.layout.z ||
                f.lamp.z != whole.lamp.z || f.layout.w > f.fans.size() || f.depth.x != (view.reverse ? 0.f : 1.f))
                throw std::invalid_argument("Contact march disagrees with the cleared view");
            // Bound every signed product and their sum before counting lines.
            const auto cells = INT32_MAX / detail::contactLine / f.fans.size();
            for (unsigned j = 0; j < f.layout.w; ++j) {
                const auto& fan = f.fans[j];
                if (fan.z <= 0 || fan.w <= 0 || std::uint64_t(fan.z) * fan.w > cells)
                    throw std::invalid_argument("Invalid contact fan");
            }
            add(i, detail::contactLines(f), false);
        }
    }
};

// Read the packet once before the adapter partitions the opaque list. The
// second copy must include opaque readers of the first if glass or blended
// draws will see them. Never merge across that intermediate color write.
struct Copies {
    bool first = false, distance = false, blendedDistance = false, blendedGlass = false;

    [[nodiscard]] bool again(bool opaqueReaders, bool glass) const {
        return first && opaqueReaders && (glass || blendedDistance || blendedGlass);
    }
};
[[nodiscard]] inline Copies copies(const render::Scene& scene, std::span<const unsigned> opaque,
                                   std::span<const unsigned> blended, std::span<const std::uint8_t> seeing,
                                   const detail::LobeRoute& route, bool lobes, bool reserved, bool inspect = false) {
    Copies work;
    if (inspect) // Finish::layers counts surfaces. Nothing in that view shows what lies behind.
        return work;
    work.blendedDistance = detail::anySeeing(blended, scene, seeing);
    work.distance = work.blendedDistance || detail::anySeeing(opaque, scene, seeing);
    work.blendedGlass = lobes && (reserved || work.distance) && detail::anyTransmissive(blended, scene, route);
    work.first = work.distance || (lobes && reserved && (work.blendedGlass || detail::anyTransmissive(opaque, scene, route)));
    return work;
}

enum class Occlusion { off, current, next };
enum class Resolve { stock, upscale, spatial };

[[nodiscard]] inline Resolve resolve(bool upscale, bool spatial) {
    if (upscale && spatial)
        throw std::invalid_argument("Ambiguous camera resolve");
    return upscale ? Resolve::upscale : spatial ? Resolve::spatial : Resolve::stock;
}

// A spatial pass samples the current scene. Previous reconstruction may
// already have released both history slots. Only open the selected source.
template<class History, class Scene, class Reconstructed>
[[nodiscard]] auto feedback(Resolve route, History history, Scene scene, Reconstructed reconstructed) {
    switch (route) {
    case Resolve::stock: return history();
    case Resolve::spatial: return scene();
    case Resolve::upscale: return reconstructed();
    }
    throw std::invalid_argument("Unknown camera resolve");
}

struct Depth {
    graph::Load load;
    graph::Store store;
    float clear;
    bool sampled; // Restore graphics bindings after the depth-reading compute passes.
};

// Dedicated depth, mip 0, layer 0. Keep the sampled view as well as the
// parent, since a cached descriptor can be stale even with a valid image.
// The light prefix includes the live light list and any point-light field.
struct Binding {
    Image depth, sampled;
    rhi::Extent extent;
    unsigned samples;
    std::uint64_t lights, capacity, prefix;
    glm::vec4 fragment; // Camera constants, in words and pixels.
    bool operator==(const Binding&) const = default;
};

struct Output {
    Resolve resolve;
    bool linear;
    graph::Effect handoff;
    Image source;
    [[nodiscard]] Image bind(Image actual) const {
        if (!actual || actual != source)
            throw std::invalid_argument("Output sampled a different camera image");
        return actual;
    }
    [[nodiscard]] bool presents() const { return handoff == graph::Effect::present; }
};

// Direct recording for a fixed chain. No ownership or cached native IDs cross
// a view boundary. The prefix can be submitted without acquiring a surface.
// A sampleable depth and a writable depth never share a render-pass scope.
class Camera {
  public:
    const View view;
    const Contacts contacts;
    const bool prepass;
    const Occlusion ambient;
    const float clear;

    Camera(View settings, Inputs attachments, const detail::ContactPlan* contact, std::uint64_t lightBytes)
        : view(settings), contacts(view, contact, lightBytes), prepass(view.points || view.traced || contact),
          ambient(!view.occlusion ? Occlusion::off : view.current ? Occlusion::current : Occlusion::next),
          clear(view.reverse ? 0.f : 1.f), images(attachments) {
        if (view.slot > maxTargets || (view.samples != 1 && view.samples != 4) ||
            !view.raster.width || !view.raster.height ||
            view.raster.width > view.output.width || view.raster.height > view.output.height ||
            (view.spatial && view.upscale))
            throw std::invalid_argument("Invalid camera viewport or sample mode");
        if (ambient == Occlusion::current && !view.points)
            throw std::invalid_argument("Current occlusion needs early light points");
        if (!images.depth || !images.color || !images.motion || images.depth == images.color ||
            images.depth == images.motion || images.color == images.motion)
            throw std::invalid_argument("Camera attachments require distinct storage");
        if (view.upscale != bool(images.reconstructed) ||
            (view.upscale && (aliasesScene(images.reconstructed) ||
                              images.reconstructed == images.history[0] || images.reconstructed == images.history[1])))
            throw std::invalid_argument("Invalid or overlapping reconstruction result");
        if (!view.spatial && !view.upscale) {
            for (auto id : images.history)
                if (!id || aliasesScene(id))
                    throw std::invalid_argument("Camera history overlaps the scene");
            if (images.history[0] == images.history[1])
                throw std::invalid_argument("Camera history cannot sample its own output");
        }
    }

    // An earlier visibility pass can already have supplied complete depth.
    [[nodiscard]] bool drawDepth(bool ready) const { return prepass && !ready; }
    [[nodiscard]] Depth opaque(bool ready, bool keep) const {
        return {prepass || ready ? graph::Load::load : graph::Load::clear,
                keep || view.occlusion || view.upscale ? graph::Store::store : graph::Store::discard,
                clear, prepass};
    }

    // A snapshot samples this camera's attachments. It must not replace the
    // scene, its depth or a history slot needed by the later resolve.
    void checkSnapshot(unsigned slot, Image source, Image color, Image distance) const {
        if (slot != view.slot || source != images.color)
            throw std::invalid_argument("Snapshot belongs to another camera");
        const auto reserved = [&](Image id) {
            return aliasesScene(id) || id == images.history[0] || id == images.history[1] ||
                   id == images.reconstructed;
        };
        if (!color || reserved(color) || (distance && (distance == color || reserved(distance))))
            throw std::invalid_argument("Snapshot overlaps a camera attachment");
    }

    // Resolve is a fullscreen shader read of 1x or 4x color and motion, not
    // a fixed-function MSAA resolve. It writes one history and one output.
    // Bind the late destination only after successful surface acquisition.
    [[nodiscard]] Output output(Image target) const {
        if (!target || aliasesScene(target) || target == images.history[0] || target == images.history[1] ||
            target == images.reconstructed)
            throw std::invalid_argument("Camera output overlaps its inputs");
        const auto route = resolve(view.upscale, view.spatial);
        const auto source = feedback(route, [&] { return images.history[1]; }, [&] { return images.color; },
                                     [&] { return images.reconstructed; });
        return {route, view.linear, view.slot ? graph::Effect::publish : graph::Effect::present, source};
    }

  private:
    friend class Recording;
    Inputs images;
    [[nodiscard]] bool aliasesScene(Image id) const {
        return id == images.depth || id == images.color || id == images.motion;
    }
};

// A fixed chain on one queue. Each recording imports the native owners'
// dedicated images and the shared light allocation. A later recording can
// reuse the same addresses, but can never consume this recording's coverage.
// The native frame slot (WebGPU command buffer) pins the objects through GPU
// completion, including an unseen or separately submitted scene prefix.
class Sequence {
  public:
    Sequence() = default;
    Sequence(const Sequence&) = delete;
    Sequence& operator=(const Sequence&) = delete;

  private:
    friend class Recording;
    std::uint64_t latest = 0;
};

// Only the camera depth attachment can feed the early lighting dispatches.
// A reflection capture can replace a visibility result with partial coverage.
enum class Producer { none, visibility, reflection, partial, fill };
enum class Reader { points, rays, ambient };

class Recording {
  public:
    Recording(Sequence& queue, const Camera& plan, Binding resources)
        : owner(queue), camera(plan), bound(resources) {
        if (camera.contacts.count) {
            const auto& view = camera.view;
            const auto coverage = camera.contacts.coverage;
            if (bound.depth != camera.images.depth || !bound.sampled || bound.samples != view.samples ||
                bound.extent.width < view.raster.width || bound.extent.height < view.raster.height)
                throw std::invalid_argument("Contact depth does not match the camera attachment");
            if (!bound.lights || camera.aliasesScene(bound.lights) || bound.lights == camera.images.history[0] ||
                bound.lights == camera.images.history[1] || bound.lights == camera.images.reconstructed ||
                !coverage.fits(bound.capacity) ||
                coverage.offset != bound.prefix || view.traced)
                throw std::invalid_argument("Contact coverage overlaps live camera storage");
            // A rounded float address would make the fragment shader load a
            // different word from the one initialized by the compute shader.
            if (double(bound.fragment.x) * 4 != double(coverage.offset) ||
                double(bound.fragment.y) != view.raster.width ||
                double(bound.fragment.w) != (camera.contacts.frames.front().lamp.z == 2 ? view.raster.height : 0u))
                throw std::invalid_argument("Camera samples the wrong contact coverage");
        }
        if (owner.latest == UINT64_MAX)
            throw std::overflow_error("Camera recording versions exhausted");
        version = ++queue.latest;
    }
    Recording(const Recording&) = delete;
    Recording& operator=(const Recording&) = delete;
    Recording(Sequence&, const Camera&&, Binding) = delete;

    // Depth can run before sampling or at the start of the opaque pass.
    // A material draw must use the live camera for this attempt.
    template<class Emit>
    void geometry(Inputs current, bool color, Emit&& emit) {
        const auto expected = color || phase == Phase::scene ? Phase::scene : Phase::initial;
        check(expected);
        if (solids)
            throw std::logic_error("Opaque materials already recorded");
        if (current != camera.images)
            throw std::invalid_argument("Geometry uses stale camera attachments");
        phase = Phase::interrupted;
        emit();
        check(Phase::interrupted);
        solids = color;
        phase = expected;
    }

    // Report the store at the end of the actual native writer. A partial
    // reflection invalidates the previous result, even on the same image.
    void stored(Inputs current, Producer source) {
        check(Phase::initial);
        if (current != camera.images || source == Producer::none)
            throw std::invalid_argument("Depth store does not belong to this camera");
        const bool replace = source == Producer::reflection || source == Producer::partial;
        if (points || rays || ambient ||
            (source == Producer::fill ? !needsDepth() :
             producer != Producer::none && !(producer == Producer::visibility && replace)))
            throw std::logic_error("Unexpected or repeated camera depth store");
        producer = source;
    }

    [[nodiscard]] bool hasDepth() const {
        return producer != Producer::none && producer != Producer::partial;
    }
    [[nodiscard]] bool needsDepth() const { return camera.drawDepth(hasDepth()); }

    // Contacts can run before or after independent readers. Current
    // occlusion always consumes the point field produced in this view.
    template<class Encode>
    void sample(Inputs current, Reader reader, Encode&& encode) {
        const auto prior = phase == Phase::covered ? Phase::covered : Phase::initial;
        check(prior);
        if (current != camera.images || !hasDepth())
            throw std::invalid_argument("Lighting requires this camera's stored depth");
        const bool allowed = reader == Reader::points ? camera.view.points && !points :
                             reader == Reader::rays ? camera.view.traced && !rays :
                             camera.ambient == Occlusion::current && points && !ambient;
        if (!allowed)
            throw std::logic_error("Unexpected or repeated early lighting pass");
        phase = Phase::interrupted;
        encode();
        check(Phase::interrupted);
        if (reader == Reader::points)
            points = true;
        else if (reader == Reader::rays)
            rays = true;
        else
            ambient = true;
        phase = prior;
    }

    // Stored depth -> sampled depth. The clear produces the entire range,
    // including the case with no marches. An interrupted writer is unusable.
    template<class Encode>
    bool shade(Binding current, Encode encode) {
        check(Phase::initial);
        if (!camera.contacts.count)
            return false;
        if (!hasDepth() || current != bound)
            throw std::invalid_argument("Contact dispatch lacks the selected depth or light buffer");
        phase = Phase::interrupted;
        encode(camera.contacts);
        check(Phase::interrupted);
        phase = Phase::covered;
        return true;
    }

    // Storage writes -> fragment reads, sampled depth -> loaded attachment.
    // Without contacts no coverage is reserved, written or required.
    [[nodiscard]] Depth opaque(Inputs images, Binding current, bool keep) {
        check(camera.contacts.count ? Phase::covered : Phase::initial);
        if (needsDepth() || points != camera.view.points || rays != camera.view.traced ||
            ambient != (camera.ambient == Occlusion::current))
            throw std::logic_error("Incomplete camera lighting before opaque drawing");
        if (images != camera.images || (camera.contacts.count && current != bound))
            throw std::invalid_argument("Opaque camera consumes stale attachments or coverage");
        phase = Phase::scene;
        return camera.opaque(hasDepth(), keep);
    }

    // A provider can submit scene work separately and resume on a new list.
    void split() {
        check(Phase::scene);
        phase = Phase::prefix;
    }

    [[nodiscard]] Output output(Inputs images, Image target) {
        check(phase == Phase::prefix ? Phase::prefix : Phase::scene);
        if (images != camera.images)
            throw std::invalid_argument("Composite no longer reads the recorded scene");
        const auto result = camera.output(target);
        phase = Phase::composite;
        return result;
    }

    // The submission owner handles acceptance and completion. A browser
    // prefix closes this attempt without publishing a history or output.
    void seal(bool publish) {
        if (publish)
            check(Phase::composite);
        else if (version != owner.latest || (phase != Phase::initial && phase != Phase::scene))
            throw std::logic_error("Cannot submit this camera prefix");
        phase = Phase::closed;
    }

  private:
    enum class Phase { initial, interrupted, covered, scene, prefix, composite, closed };
    const Sequence& owner;
    const Camera& camera;
    const Binding bound;
    std::uint64_t version;
    Phase phase = Phase::initial;
    Producer producer = Producer::none;
    bool solids = false, points = false, rays = false, ambient = false;

    void check(Phase expected) const {
        if (version != owner.latest || phase != expected)
            throw std::logic_error("Stale or out-of-order camera recording");
    }
};

} // namespace engine::gpu::passes::mixed
