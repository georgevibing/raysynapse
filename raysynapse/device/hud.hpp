#pragma once

// Portable display composition for the forward Device and the HDR Pipeline.
// CPU only. Backends consume HudQuad records directly. See docs/display.md.

#include "../render/glyphs.hpp"
#include "../render/scene.hpp"
#include <glm/glm.hpp>
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <ranges>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace raysynapse::gpu {

// An offscreen Device or Pipeline view. Dimensions are independent of the window. An
// optional scene material ID displays this feed as albedo in later views.
struct RenderTarget {
    unsigned width = 0, height = 0;
    unsigned material = UINT32_MAX;
    // Optimisation hint for D3D12, like Config::offscreenClear. Match the Lighting::clear passed to
    // renderTo(), which still sets the actual colour. The default equals Lighting{}.clear.
    glm::vec4 clearHint{.025f, .035f, .05f, 1};
    // Ignores the hint. Changing only the hint must not reallocate a feed and lose its image.
    bool operator==(const RenderTarget& other) const {
        return width == other.width && height == other.height && material == other.material;
    }
};

inline constexpr size_t maxTargets = 16;

// How one HUD rectangle, sprite or target is composited. The defaults give a complete, axis-aligned quad, blended by its
// alpha.
struct HudStyle {
    float add = 0;    // 0 covers the image by alpha, 1 adds light to it. Values between do both in part, for example for fire with smoke.
    float turn = 0;   // Clockwise rotation about the centre of the rectangle, in radians.
    float sweep = 1;  // Visible fraction of a full circle, clockwise from the top. Used for cooldown indicators.
    float corner = 0; // Corner radius in pixels. Half the shorter side gives a circle or a capsule.
};

// GPU record. Pixel rectangles are x, y, width, height from the top left.
// UV is u, v, du, dv. Colour is straight alpha in display (sRGB encoded) units.
struct HudQuad {
    glm::vec4 rect, uv, color;
    uint32_t mode, source;
    float add, turn;
    glm::vec4 bounds; // Shaped quads only: the clip as left, top, right, bottom in pixels.
    float sweep, corner;
    uint32_t reserved0, reserved1;
    static constexpr uint32_t textured = 1; // Multiply by the source texel.
    static constexpr uint32_t encoded = 2;  // Set on all quads of one source: re-encode an sRGB-decoded texel. See
                                            // passes/hud.hpp.
    static constexpr uint32_t opaque = 4;   // Ignore source alpha. Used for render targets.
    static constexpr uint32_t coverage = 8; // Use the red channel as alpha.
    static constexpr uint32_t shaped = 16;  // Rotated, swept or rounded. The shader antialiases its edges and clips it.
    static constexpr uint32_t none = UINT32_MAX;
    static constexpr uint32_t feed = 0x80000000u; // Source bit selecting a render target.
    static constexpr uint32_t glyphs = 0x7fffffffu; // The HUD's glyph sheet.
};
static_assert(maxTargets <= 32); // detail::Batch keeps one bit per target.
static_assert(sizeof(HudQuad) == 96 && offsetof(HudQuad, mode) == 48 && offsetof(HudQuad, bounds) == 64);

struct DisplayStats {
    unsigned views = 0; // renderTo calls in the last presented frame
    size_t quads = 0, batches = 0;
};

// Draw order is call order. Later quads blend over earlier ones. clear()
// keeps the allocation, so a host can rebuild the same Hud every frame.
class Hud {
  public:
    static constexpr size_t capacity = 65536;

    Hud& target(unsigned id, glm::vec4 box, glm::vec4 uv = {0, 0, 1, 1}, glm::vec4 tint = glm::vec4(1),
                HudStyle style = {}) {
        // IDs at or past maxTargets can never name a live target, and feed | 0x7fffffff would
        // equal HudQuad::none. Smaller IDs without a live target still fail later in checkHud.
        if (id >= maxTargets)
            throw std::invalid_argument("Invalid HUD target");
        push(box, uv, tint, HudQuad::textured | HudQuad::opaque, HudQuad::feed | id, style);
        return *this;
    }
    Hud& rect(glm::vec4 box, glm::vec4 color, HudStyle style = {}) {
        push(box, {0, 0, 1, 1}, color, 0, HudQuad::none, style);
        return *this;
    }
    // Index into scene.textures. RGBA8 or sRGB8 sources only. Minified sprites sample the mip chain when the texture
    // has one.
    Hud& sprite(unsigned texture, glm::vec4 box, glm::vec4 uv = {0, 0, 1, 1},
                glm::vec4 color = glm::vec4(1), HudStyle style = {}) {
        if (texture >= HudQuad::glyphs)
            throw std::invalid_argument("Invalid HUD texture");
        push(box, uv, color, HudQuad::textured, texture, style);
        return *this;
    }
    // Each byte selects one cell of a 16 x 16 atlas, row-major from the top left.
    // '\n' starts a new line at origin.x and a space only advances. cell is one glyph in pixels.
    Hud& text(unsigned texture, std::string_view ascii, glm::vec2 origin, glm::vec2 cell,
              glm::vec4 color = glm::vec4(1)) {
        if (texture >= HudQuad::glyphs || !bounded(glm::vec4(origin, cell)) || cell.x <= 0 || cell.y <= 0 ||
            !validColor(color))
            throw std::invalid_argument("Invalid HUD text");
        const auto before = items.size();
        try {
            glm::vec2 pen = origin;
            for (const char c : ascii) {
                const auto code = static_cast<unsigned char>(c);
                if (code == '\n') {
                    pen = {origin.x, pen.y + cell.y};
                    continue;
                }
                // The pen can run past the coordinate limit on long lines. push() rejects
                // such glyphs, and the catch below rolls back this call's quads.
                if (code != ' ')
                    push(glm::vec4(pen, cell),
                         glm::vec4(float(code % 16) / 16, float(code / 16) / 16, 1.f / 16, 1.f / 16), color,
                         HudQuad::textured, texture);
                pen.x += cell.x;
            }
        } catch (...) {
            items.resize(before);
            throw;
        }
        return *this;
    }
    // Text from RaySynapse::text, or any host cache that fills a GlyphSheet. The origin snaps
    // to whole pixels so glyphs map one to one. One sheet per HUD. The HUD keeps it alive.
    Hud& glyphs(const std::shared_ptr<const render::GlyphSheet>& source,
                std::span<const render::GlyphQuad> quads, glm::vec2 origin, glm::vec4 color = glm::vec4(1)) {
        if (!source || !source->valid() || (sheet && sheet != source) || !bounded(glm::vec4(origin, 0, 0)) ||
            !validColor(color))
            throw std::invalid_argument("Invalid HUD glyphs. Use one valid sheet in each HUD");
        const auto before = items.size();
        const glm::vec4 shift(glm::round(origin), 0, 0);
        try {
            for (const auto& quad : quads)
                push(quad.rect + shift, quad.uv, color, HudQuad::textured | HudQuad::coverage, HudQuad::glyphs);
        } catch (...) {
            items.resize(before);
            throw;
        }
        if (!quads.empty())
            sheet = source;
        return *this;
    }
    // Restrict later quads to a rectangle. Plain quads are trimmed on the CPU, shaped quads in the shader.
    Hud& clip(glm::vec4 box) {
        if (!finite(box) || box.z < 0 || box.w < 0)
            throw std::invalid_argument("Invalid HUD clip");
        bounds = box;
        clipped = true;
        return *this;
    }
    Hud& unclip() noexcept {
        clipped = false;
        return *this;
    }
    void clear() noexcept {
        items.clear();
        sheet.reset();
        clipped = false;
    }

    [[nodiscard]] std::span<const HudQuad> quads() const noexcept { return items; }
    [[nodiscard]] bool empty() const noexcept { return items.empty(); }
    [[nodiscard]] const std::shared_ptr<const render::GlyphSheet>& glyphSheet() const noexcept { return sheet; }
    [[nodiscard]] size_t size() const noexcept { return items.size(); }

    // f(first, count, source). Untextured quads join the surrounding batch.
    template <class F> static void forEachBatch(std::span<const HudQuad> list, F&& f) {
        size_t start = 0;
        uint32_t key = HudQuad::none;
        for (size_t i = 0; i < list.size(); ++i) {
            const auto source = list[i].source;
            if (source == HudQuad::none)
                continue;
            if (key != HudQuad::none && source != key) {
                f(start, i - start, key);
                start = i;
            }
            key = source;
        }
        if (start < list.size())
            f(start, list.size() - start, key);
    }
    [[nodiscard]] size_t batches() const noexcept {
        size_t count = 0;
        forEachBatch(items, [&](size_t, size_t, uint32_t) { ++count; });
        return count;
    }

  private:
    std::vector<HudQuad> items;
    std::shared_ptr<const render::GlyphSheet> sheet;
    glm::vec4 bounds{0};
    bool clipped = false;

    // Limit for every rect and UV component and for their endpoints (x + w, u + du).
    // Far beyond any screen or atlas, yet sums and clip results stay finite in float.
    // Clip bounds need no limit: results lie inside the already bounded quad.
    static constexpr float coordLimit = 1e8f;
    static constexpr float turnLimit = 1e4f; // Radians. Beyond it float precision is too low for the angle.

    template <class V> static bool finite(const V& v) {
        for (int i = 0; i < V::length(); ++i)
            if (!std::isfinite(v[i]))
                return false;
        return true;
    }
    static bool bounded(glm::vec4 v) {
        return finite(v) && glm::all(glm::lessThanEqual(glm::abs(v), glm::vec4(coordLimit))) &&
               std::abs(v.x + v.z) <= coordLimit && std::abs(v.y + v.w) <= coordLimit;
    }
    static bool validColor(glm::vec4 c) {
        return finite(c) && !glm::any(glm::lessThan(c, glm::vec4(0))) &&
               !glm::any(glm::greaterThan(c, glm::vec4(1)));
    }

    void push(glm::vec4 r, glm::vec4 uv, glm::vec4 color, uint32_t mode, uint32_t source, HudStyle style = {}) {
        if (!bounded(r) || r.z < 0 || r.w < 0 || !bounded(uv) || !validColor(color))
            throw std::invalid_argument(
                "HUD rectangles need bounded finite nonnegative sizes, bounded UVs and "
                "colours in [0, 1]");
        // Written so that NaN fails.
        if (!(style.add >= 0 && style.add <= 1) || !(std::abs(style.turn) <= turnLimit) ||
            !(style.sweep >= 0 && style.sweep <= 1) || !(style.corner >= 0 && style.corner <= coordLimit))
            throw std::invalid_argument("HudStyle needs add and sweep in [0, 1], a finite turn in radians "
                                        "and a corner of zero or more pixels");
        if (r.z == 0 || r.w == 0 || style.sweep == 0)
            return;
        glm::vec4 limits(-coordLimit, -coordLimit, coordLimit, coordLimit);
        const bool shaped = style.turn != 0 || style.sweep < 1 || style.corner > 0;
        if (shaped) {
            // Shaped quads are passed whole, because the shader needs their centre and corners.
            mode |= HudQuad::shaped;
            if (clipped) {
                const glm::vec2 middle(r.x + r.z / 2, r.y + r.w / 2);
                const float reach = .5f * std::hypot(r.z, r.w) + 1;
                limits = {bounds.x, bounds.y, bounds.x + bounds.z, bounds.y + bounds.w};
                if (!(limits.z > limits.x) || !(limits.w > limits.y) || middle.x + reach <= limits.x ||
                    middle.x - reach >= limits.z || middle.y + reach <= limits.y || middle.y - reach >= limits.w)
                    return;
            }
        } else if (clipped) {
            const float x0 = std::max(r.x, bounds.x), y0 = std::max(r.y, bounds.y);
            const float x1 = std::min(r.x + r.z, bounds.x + bounds.z);
            const float y1 = std::min(r.y + r.w, bounds.y + bounds.w);
            if (!(x1 > x0) || !(y1 > y0))
                return;
            // Fractions of the quad kept. Clamping guards tiny sizes and rounding, so the
            // trimmed UVs stay within twice the limit and remain finite.
            const auto frac = [](float d, float extent) { return std::clamp(d / extent, 0.f, 1.f); };
            uv = {uv.x + frac(x0 - r.x, r.z) * uv.z, uv.y + frac(y0 - r.y, r.w) * uv.w,
                  uv.z * frac(x1 - x0, r.z), uv.w * frac(y1 - y0, r.w)};
            r = {x0, y0, x1 - x0, y1 - y0};
        }
        if (items.size() >= capacity)
            throw std::length_error("HUD quad capacity exceeded");
        items.push_back({r, uv, color, mode, source, style.add, style.turn, limits, style.sweep, style.corner, 0, 0});
    }
};

namespace detail {
inline constexpr uint8_t hudUnsupported = 0, hudLinear = 1, hudSrgb = 2;

inline uint8_t hudMode(render::Format format) {
    switch (format) {
    case render::Format::rgba8:
    case render::Format::bc7:
    case render::Format::astc4x4:
    case render::Format::etc2:
        return hudLinear;
    case render::Format::srgb8:
    case render::Format::bc7srgb:
    case render::Format::astc4x4srgb:
    case render::Format::etc2srgb:
        return hudSrgb;
    default:
        return hudUnsupported; // rgba16f (HDR) and unresolved universal formats
    }
}

// Images and histories that a view can draw without may together use this much of the GPU memory that is free without them.
// The rest stays available for streaming and for other programs.
[[nodiscard]] constexpr uint64_t optionalShare(uint64_t free) { return free / 4 * 3; }

// Temporal histories may together use this much of the memory budget. The small history of a view may always exceed it. At
// 3840 x 2160 the finer history needs 633 MiB, which an 8 GB GPU needs for textures.
[[nodiscard]] constexpr uint64_t historyShare(uint64_t budget) { return budget / 16; }

// GPU memory of this process as the driver reports it, and what a change does to it. A new set of images is created while
// the old one still exists.
struct GpuMemory {
    uint64_t budget = 0, used = 0; // `used` includes Config::reservedMiB.
    uint64_t leaving = 0;          // The part of `used` that the change releases.
    uint64_t promised = 0;         // Not in `used` yet: required images of the change, and parts that are created on first use.
    uint64_t optional = 0;         // Optional parts that stay, whether used or promised.
    uint64_t histories = 0;        // The temporal histories among them.

    // For required images.
    [[nodiscard]] constexpr uint64_t free() const {
        const auto all = budget + leaving, gone = used + promised;
        return gone < all ? all - gone : 0;
    }
    // For another optional part.
    [[nodiscard]] constexpr uint64_t spare() const {
        const auto share = optionalShare(free() + optional);
        return optional < share ? share - optional : 0;
    }
    // For another temporal history that is larger than the small one. Part of spare().
    [[nodiscard]] constexpr uint64_t finer() const {
        const auto share = historyShare(budget);
        return histories < share ? share - histories : 0;
    }
    // The change releases optional parts of this size. `pairs`: the temporal histories among them.
    constexpr void drop(uint64_t bytes, uint64_t pairs = 0) {
        leaving += bytes;
        optional -= std::min(optional, bytes);
        histories -= std::min(histories, pairs);
    }
};

// Memory for the images of all render targets together where the driver does not report free memory, as in a browser.
inline constexpr uint64_t targetBudget = uint64_t(768) << 20;

// Call before any allocation. The reported number changes with other programs, so a set within targetBudget is always tried.
// `held`: bytes of the temporal history and the mirror of the window, which stay allocated.
inline void requireTargets(uint64_t bytes, std::optional<uint64_t> free, uint64_t held = 0) {
    const auto room = std::max(free.value_or(0), targetBudget);
    if (bytes <= room)
        return;
    const auto mebibytes = [](uint64_t size) { return std::to_string((size >> 20) + (size % (1 << 20) != 0)); };
    auto text = "The render targets need " + mebibytes(bytes) + " MiB of GPU memory and " + std::to_string(room >> 20) +
                " MiB are available. Reduce their size, count or samples. ";
    if (held)
        text += "The temporal history and the mirror of the window use " + mebibytes(held) +
                " MiB: turn off ViewProfile::temporalScale or ViewProfile::screenReflections, or reduce Config::reservedMiB. ";
    throw std::length_error(text + "The previous targets stay in use");
}

inline void validateTargets(std::span<const RenderTarget> targets, size_t materials, unsigned maxExtent) {
    if (targets.size() > maxTargets)
        throw std::length_error("Too many render targets: " + std::to_string(targets.size()) + ", at most " + std::to_string(maxTargets));
    for (size_t i = 0; i < targets.size(); ++i) {
        const auto& t = targets[i];
        if (!t.width || !t.height || t.width > maxExtent || t.height > maxExtent)
            throw std::invalid_argument("Render target " + std::to_string(i) + " is " + std::to_string(t.width) + " x " +
                                        std::to_string(t.height) + " pixels. Each side must be 1 to " + std::to_string(maxExtent));
        // Comparisons with NaN are false, so this also rejects every non-finite channel.
        if (!glm::all(glm::greaterThanEqual(t.clearHint, glm::vec4(0))) ||
            !glm::all(glm::lessThanEqual(t.clearHint, glm::vec4(1))))
            throw std::invalid_argument("Invalid render target clear hint");
        if (t.material == UINT32_MAX)
            continue;
        if (t.material >= materials)
            throw std::invalid_argument("Render target material out of range");
        for (size_t j = 0; j < i; ++j)
            if (targets[j].material == t.material)
                throw std::invalid_argument("A material can display only one render target");
    }
}

[[noreturn]] inline void missingTarget(unsigned id, size_t count) {
    throw std::invalid_argument("The HUD shows render target " + std::to_string(id) + ", but setTargets declared " +
                                std::to_string(count) + ". Set a HUD without it, or declare it");
}
[[noreturn]] inline void emptyTarget(unsigned id) {
    throw std::logic_error("The HUD shows render target " + std::to_string(id) +
                           ", which has no picture yet. Draw it with renderTo first");
}

// The render targets drawn since the last window frame. The next window draw or present ends the batch.
class Batch {
  public:
    // The images of a new target set are empty.
    void configure(size_t targets) noexcept {
        count = targets;
        used = pictures = waiting = late = blank = 0;
    }
    void add(unsigned target) noexcept {
        used |= 1u << target;
        pictures |= 1u << target;
        waiting &= ~(1u << target);
    }
    [[nodiscard]] bool drawn(unsigned target) const noexcept { return (used >> target & 1u) != 0; }
    // renderTo was called but drew nothing, because programs or memory of the view are still being prepared.
    void wait(unsigned target) noexcept { waiting |= 1u << target; }
    // renderTo was called for a target whose images do not exist. While the allocation result is pending in a
    // browser, the window is held, also in a frame that omits the target. After a failed allocation the HUD shows
    // the target black.
    void missed(unsigned target, bool coming) noexcept { (coming ? late : blank) |= 1u << target; }
    // The allocation result arrived. New images are black, and a frame that does not redraw one of them is valid.
    void answered(bool images) noexcept {
        blank |= std::exchange(late, 0u);
        if (images)
            blank |= std::exchange(pictures, 0u);
    }
    // True when the HUD shows a target whose first image is pending. The window then keeps its last image. A target
    // that is never drawn is a caller error, reported by require().
    [[nodiscard]] bool holds(uint32_t shown) const noexcept {
        const uint32_t missing = shown & ~pictures, coming = waiting | late;
        return (missing & coming) != 0 && (missing & ~(coming | blank)) == 0;
    }
    explicit operator bool() const noexcept { return used != 0; }
    // One bit per target referenced by the quads.
    [[nodiscard]] static uint32_t shown(std::span<const HudQuad> quads) noexcept {
        uint32_t bits = 0;
        for (const auto& quad : quads)
            if (quad.source != HudQuad::none && (quad.source & HudQuad::feed))
                bits |= 1u << (quad.source & ~HudQuad::feed);
        return bits;
    }
    // Call before drawing the window. When it throws, the batch stays open and nothing is lost.
    void require(uint32_t shown) const {
        for (unsigned id = 0; id < maxTargets; ++id)
            if (shown >> id & 1) {
                if (id >= count)
                    missingTarget(id, count);
                if (!((pictures | blank) >> id & 1))
                    emptyTarget(id);
            }
    }
    // Returns the targets drawn in this batch, one bit each. The history of all others has to be reset.
    uint32_t end() noexcept {
        waiting = 0;
        ++turn;
        return std::exchange(used, 0u);
    }
    // A window view failed. The batch stays open for a retry. A later view cannot distinguish the retry from the
    // next game tick, so it must not reuse the pose of this frame.
    void refused() noexcept { ++turn; }
    // Identifies the open window frame, also after a held window or an empty one.
    [[nodiscard]] uint64_t frame() const noexcept { return turn; }

  private:
    size_t count = 0;
    uint32_t used = 0, pictures = 0; // Drawn in this batch, and drawn at any time.
    uint32_t waiting = 0;            // Requested in this batch and not drawn yet.
    uint32_t late = 0, blank = 0;    // Requested without images: allocation pending, and allocation finished.
    uint64_t turn = 0;
};

// textures: the uploaded format of each scene texture. targets: nonzero once rendered.
// Resolved 8-bit UNORM and block-compressed textures (rgba8, srgb8, bc7, astc4x4, etc2) are
// sampled natively by the HUD pass; HDR float (rgba16f) and unresolved
// universal formats are rejected naming the format and "HUD sprite".
template<std::ranges::random_access_range Formats>
void checkHud(std::span<const HudQuad> quads, const Formats& textures, std::span<const uint8_t> targets) {
    Hud::forEachBatch(quads, [&](size_t, size_t, uint32_t source) {
        if (source == HudQuad::none || source == HudQuad::glyphs)
            return; // Hud::glyphs accepts only a valid sheet.
        if (source & HudQuad::feed) {
            const auto id = source & ~HudQuad::feed;
            if (id >= targets.size())
                missingTarget(id, targets.size());
            if (!targets[id])
                emptyTarget(id);
        } else {
            if (source >= std::ranges::size(textures)) {
                throw std::invalid_argument("HUD sprite references texture " + std::to_string(source) +
                                            ", which this pipeline has not received yet; call Stage::sync before setHud");
            }
            if (hudMode(textures[source]) == hudUnsupported)
                throw std::invalid_argument("HUD sprite cannot sample texture format " + render::formatName(textures[source]) +
                                            "; HUD sprites need an 8-bit UNORM or block-compressed scene texture");
        }
    });
}

// Tracks the rows of a glyph sheet that still have to be uploaded. Sheets only grow, so rows copied earlier stay
// correct for frames in flight.
class GlyphUploads {
  public:
    struct Rows {
        unsigned first = 0, count = 0;
        const uint8_t* pixels = nullptr; // Full rows of sheet->size bytes.
    };
    // A different sheet is uploaded completely, since a host-owned sheet may not list its changed rows.
    Rows take(const std::shared_ptr<const render::GlyphSheet>& sheet) {
        const auto size = sheet->size;
        if (sheet != current) {
            current = sheet;
            copied = sheet->writes.size();
            return {0, size, sheet->coverage.data()};
        }
        unsigned first = size, last = 0;
        for (; copied < sheet->writes.size(); ++copied) {
            // Include the empty texel around each glyph.
            const auto& r = sheet->writes[copied];
            first = std::min(first, r.y ? r.y - 1 : 0);
            last = std::max(last, std::min(size, r.y + r.height + 1));
        }
        if (last <= first)
            return {};
        return {first, last - first, sheet->coverage.data() + size_t(first) * size};
    }

  private:
    std::shared_ptr<const render::GlyphSheet> current;
    size_t copied = 0;
};
} // namespace detail
} // namespace raysynapse::gpu
