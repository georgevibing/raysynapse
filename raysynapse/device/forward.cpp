// SPDX-License-Identifier: MIT
// Shared forward validation and geometry uploads live apart from the optional
// lighting pipeline. A forward-only host need not link every transport pass.
#include "transport.hpp"
#include "cull.hpp"
#include "passes/forward.hpp"

namespace raysynapse::gpu {
namespace detail {
// The forward Device draws the stock surface. It keeps glTF anisotropy as the stock brush and a
// clear coat as the stock coat, which follows the base, and refuses the lobes it would drop. See docs/meshes.md#glass-cloth-and-brushed-metal.
void checkForwardLobes(const render::Scene& scene) {
    for (const auto& m : scene.materials) {
        const auto& l = m.lobes;
        const char* field = l.transmission > 0                                        ? "transmission"
                            : l.iris > 0                                               ? "iris"
                            : l.hair > 0                                               ? "hair"
                            : l.ior != 1.5f                                            ? "ior"
                            : l.sheenColour != glm::vec3(0)                            ? "sheenColour"
                            : l.specular != 1 || l.specularColour != glm::vec3(1)      ? "specular"
                            : l.scatter > 0                                            ? "scatter"
                                                                                       : nullptr;
        const auto maps = l.maps();
        for (size_t i = 0; i < maps.size() && !field; ++i)
            if (maps[i] >= 0)
                field = render::MaterialLobes::mapNames[i];
        if (field)
            throw std::invalid_argument("Material '" + m.name + "': the forward Device does not draw MaterialLobes::" +
                                        field + ". Use a Pipeline with Quality::lobes");
    }
}
} // namespace detail

void Device::initMaps([[maybe_unused]] const render::Scene& scene, bool enabled) {
    render::checkPoser(scene, nullptr); // The forward Device has no GPU skinning.
    detail::checkForwardLobes(scene);
    if (!enabled)
        return;
#ifndef RAYSYNAPSE_MATERIAL_MAPS
    throw std::invalid_argument("Build with RAYSYNAPSE_MATERIAL_MAPS to enable map replacement");
#else
    mapNormals.reserve(scene.materials.size());
    for (const auto& material : scene.materials)
        mapNormals.push_back(material.normal >= 0);
#endif
}

void Device::prepareMaps(std::span<const MaterialMap> maps) const {
    detail::checkOverrides(maps, mapNormals.size(), [&](unsigned i) { return mapNormals[i]; });
}

namespace detail {
SkinUpload::SkinUpload(const render::Scene& source)
    : scene(source), count(scene.vertices.size()), draws(scene.draws.size()), first(scene.deform.firstVertex),
      draw(scene.deform.firstDraw), revision(scene.deform.revision) {
    if ((first == UINT32_MAX) != (draw == UINT32_MAX) ||
        (first != UINT32_MAX && (first >= count || draw >= scene.draws.size())))
        throw std::invalid_argument("Deformation must describe an existing vertex and draw range");
}
void SkinUpload::rebind() {
    const auto& deform = scene.deform;
    if ((deform.firstVertex == UINT32_MAX) != (deform.firstDraw == UINT32_MAX) ||
        (deform.firstVertex != UINT32_MAX &&
         (deform.firstVertex >= scene.vertices.size() || deform.firstDraw >= scene.draws.size())))
        throw std::invalid_argument("Deformation must describe an existing vertex and draw range");
    if (scene.vertices.size() < count || scene.draws.size() < draws)
        throw std::invalid_argument("A scene can only grow under its device");
    count = scene.vertices.size();
    draws = scene.draws.size();
    first = deform.firstVertex;
    draw = deform.firstDraw;
}
std::span<const std::byte> SkinUpload::changed() const {
    if (count != scene.vertices.size() || draws != scene.draws.size() ||
        first != scene.deform.firstVertex || draw != scene.deform.firstDraw)
        throw std::invalid_argument("Rebuild the device when the vertex range changes");
    if (first == UINT32_MAX || revision == scene.deform.revision)
        return {};
    return std::as_bytes(std::span(scene.vertices).subspan(first));
}
SkinUpload::Ranges SkinUpload::ranges() const {
    Ranges result;
    const auto tail = changed(); // Also enforces the fixed topology.
    if (tail.empty())
        return result;
    const auto whole = [&] {
        result.items[0] = {offset(), tail};
        result.count = 1;
        result.bytes = tail.size();
        return result;
    };
    using History = render::Scene::Deformation;
    const auto& deform = scene.deform;
    // The ring describes the latest revision only when it was the last one recorded.
    if (deform.revision != deform.recorded || deform.revision < revision ||
        deform.revision - revision > uint64_t{History::HISTORY})
        return whole();
    struct Span {
        size_t begin, end;
    };
    std::array<Span, History::HISTORY> spans{};
    size_t n = 0;
    for (uint64_t r = revision + 1, last = deform.revision;; ++r) {
        const auto& change = deform.history[History::index(r)];
        if (change.count == 0 || change.firstVertex < first || change.firstVertex >= count ||
            change.count > count - change.firstVertex)
            return whole(); // Unrecorded, overwritten or invalid history.
        const Span next{change.firstVertex, size_t(change.firstVertex) + change.count};
        size_t at = n++;
        for (; at > 0 && spans[at - 1].begin > next.begin; --at)
            spans[at] = spans[at - 1];
        spans[at] = next;
        if (r == last)
            break;
    }
    size_t merged = 0; // Union overlapping and adjacent ranges.
    for (size_t i = 1; i < n; ++i) {
        if (spans[i].begin <= spans[merged].end)
            spans[merged].end = std::max(spans[merged].end, spans[i].end);
        else
            spans[++merged] = spans[i];
    }
    n = merged + 1;
    while (n > MAX_RANGES) { // Close the smallest gap to bound copy commands.
        size_t best = 0;
        for (size_t i = 1; i + 1 < n; ++i)
            if (spans[i + 1].begin - spans[i].end < spans[best + 1].begin - spans[best].end)
                best = i;
        spans[best].end = spans[best + 1].end;
        std::copy(spans.begin() + best + 2, spans.begin() + n, spans.begin() + best + 1);
        --n;
    }
    for (size_t i = 0; i < n; ++i) {
        const auto vertices =
            std::span(scene.vertices).subspan(spans[i].begin, spans[i].end - spans[i].begin);
        const auto bytes = std::as_bytes(vertices);
        result.items[i] = {spans[i].begin * sizeof(render::Vertex), bytes};
        result.bytes += bytes.size();
    }
    result.count = n;
    // Nearly whole-tail updates (>= 3/4) are cheaper as one copy. No multiplication
    // so 32-bit size_t (wasm) cannot overflow.
    return result.bytes >= tail.size() - tail.size() / 4 ? whole() : result;
}
std::span<const render::Vertex> SkinUpload::bindPose() const {
    if (!changed().empty() || first == UINT32_MAX || count - first > 65535u * 128u)
        throw std::invalid_argument("GPU bends require an immutable deformation range");
    return std::span<const render::Vertex>(scene.vertices).subspan(first);
}
} // namespace detail

namespace passes::forward {

View::View(const render::FramePacket<>& packet, const Lighting& lighting, rhi::Extent size, size_t draws,
           bool culling, rhi::Identity frame, Arguments* backing, rhi::Image destination, bool useMonitors)
    : uniforms(makeUniforms(packet, lighting, size.width, size.height, draws, culling)), extent(size),
      clear(lighting.clear), instances(packet.instances), opaque(packet.opaque), transparent(packet.transparent),
      monitors(useMonitors), upload(frame), output(destination), storage(backing),
      phase(packet.gpuDriven ? Phase::choose : Phase::direct) {}

void Display::bindArguments(std::uint64_t object, std::uint64_t bytes, unsigned stride) {
    if (storage.object)
        throw std::logic_error("Forward argument buffer already bound");
    if (!object || !bytes || (stride != sizeof(cull::Indexed) && stride != sizeof(cull::RootIndexed)) ||
        bytes % stride)
        throw std::invalid_argument("Invalid forward argument buffer or stride");
    const auto owner = session.domain();
    storage = {{{owner, 0, session.issue(owner)}}, object, bytes, 0, stride};
}

void View::prepare(Commands commands) {
    if (!commands.object || commands.object != storage->object || commands.count > cull::MAX_COMMANDS ||
        commands.count > opaque.size() || (!commands.count && !opaque.empty()))
        throw std::invalid_argument("Invalid forward argument buffer or command count");
    if (!commands.count) {
        phase = Phase::direct;
        return;
    }
    buffer = storage->buffer;
    written = {0, std::uint64_t(commands.count) * storage->stride};
    if (!written.fits(storage->bytes))
        throw std::invalid_argument("Forward culling exceeds the argument buffer");
    phase = Phase::write;
}

void View::check(Commands commands) const {
    if (version != storage->version || buffer != storage->buffer || commands.object != storage->object ||
        commands.count != written.size / storage->stride)
        throw std::logic_error("Stale or changed forward indirect arguments");
}

Targets Display::targets(std::span<const RenderTarget> list, size_t materials, unsigned limit, bool maps,
                         std::optional<std::uint64_t> free) {
    if (maps)
        throw std::logic_error("Display targets require Config::materialMaps = false");
    detail::validateTargets(list, materials, limit);
    if (recordedCount)
        throw std::logic_error("Present the recorded views before changing targets");
    replacement = 0;
    Targets next;
    if (std::ranges::equal(list, std::span(active.shapes).first(active.count)))
        return next;
    const auto bytes = [](std::span<const RenderTarget> shapes) {
        std::uint64_t sum = 0;
        for (const auto& target : shapes)
            sum += 8ull * target.width * target.height; // Colour and depth.
        return sum;
    };
    if (free)
        *free += bytes(std::span(active.shapes).first(active.count)); // Released after the change.
    detail::requireTargets(bytes(list), free);

    next.changed = true;
    next.owner = session.domain();
    next.generation = replacement = session.issue(next.owner);
    next.count = list.size();
    for (unsigned i = 0; i < list.size(); ++i) {
        next.shapes[i] = list[i];
        next.images[i] = {{next.owner, i, replacement}};
        next.monitors |= list[i].material != UINT32_MAX;
    }
    return next;
}

void Display::install(const Targets& next) {
    if (recordedCount || !next.changed || !session.accepts(next.owner) || next.generation != replacement)
        throw std::logic_error("Stale or foreign display target replacement");
    for (unsigned i = 0; i < next.count; ++i)
        if (next.images[i].id != rhi::Identity{next.owner, i, replacement})
            throw std::logic_error("Changed target identity during replacement");
    replacement = 0;
    active = next;
    pictures.fill(0);
    awaiting = false;
}

View Display::window(const render::FramePacket<>& packet, const Lighting& light, rhi::Extent extent, size_t draws,
                     bool culling) {
    if (recordedCount)
        throw std::logic_error("Present the recorded views before rendering to the window");
    const auto owner = session.domain();
    return View(packet, light, extent, draws, culling, {owner, 3, session.issue(owner)}, &storage);
}

View Display::target(unsigned id, rhi::Image image, const render::FramePacket<>& packet, const Lighting& light,
                     size_t draws) {
    if (id >= active.count || image != active.images[id])
        throw std::invalid_argument("Invalid or stale render target");
    if (recordedCount >= 4 * maxTargets)
        throw std::logic_error("Present before recording more views");
    const auto& shape = active.shapes[id];
    // A monitor never samples its own attachment. It uses the original scene materials.
    const auto owner = session.domain();
    return View(packet, light, {shape.width, shape.height}, draws, false, {owner, 3, session.issue(owner)}, nullptr, image,
                active.monitors && shape.material == UINT32_MAX);
}

void Display::recorded(View& view) {
    const auto id = view.output.id.slot;
    if (view.phase != View::Phase::drawn || id >= active.count || view.output != active.images[id] ||
        recordedCount >= 4 * maxTargets)
        throw std::logic_error("Forward target was not drawn or is no longer current");
    view.phase = View::Phase::recorded;
    pictures[id] = 1;
    ++recordedCount;
    awaiting = false;
}

Display::Presentation Display::submitted(const Hud& hud) noexcept {
    const DisplayStats stats{recordedCount, hud.size(), hud.batches()};
    recordedCount = 0;
    awaiting = true;
    return {session.domain(), ++number, stats};
}

void Display::presented(Presentation submission) {
    if (!awaiting || !session.accepts(submission.owner) || submission.number != number)
        throw std::logic_error("Unexpected forward presentation");
    last = submission.stats;
    rendered();
}

void Display::missed() noexcept {
    // Already submitted views remain usable as feeds on a later frame.
    recordedCount = 0;
    awaiting = false;
}

} // namespace passes::forward
} // namespace raysynapse::gpu
