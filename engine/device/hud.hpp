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
#include <ranges>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace engine::gpu {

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
// Colour and depth together use 8 bytes per pixel, 256 MiB at this limit.
inline constexpr uint64_t maxTargetPixels = uint64_t(1) << 25;

// How one HUD rectangle, sprite or target is laid over the picture. The defaults cover, upright and whole.
struct HudStyle {
    float add = 0;    // 0 covers what is behind, 1 adds light to it. Between them, fire with smoke in it.
    float turn = 0;   // Radians clockwise about the middle of the box.
    float sweep = 1;  // Part of a full circle that shows, clockwise from the top of the box. For a cooldown.
    float corner = 0; // Radius of the corners in pixels. Half the shorter side makes a circle or a pill.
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
    static constexpr uint32_t encoded = 2;  // Of all quads with one source: re-encode an sRGB-decoded texel. See passes/hud.hpp.
    static constexpr uint32_t opaque = 4;   // Ignore source alpha. Used for render targets.
    static constexpr uint32_t coverage = 8; // Use the red channel as alpha.
    static constexpr uint32_t shaped = 16;  // Turned, swept or rounded. The shader smooths its edges and clips it.
    static constexpr uint32_t none = UINT32_MAX;
    static constexpr uint32_t feed = 0x80000000u; // Source bit selecting a render target.
    static constexpr uint32_t glyphs = 0x7fffffffu; // The HUD's glyph sheet.
};
static_assert(maxTargets <= 32); // detail::Batch keeps one bit for each.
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
    // Index into scene.textures. RGBA8 or sRGB8 sources only. A box smaller than its part of the
    // texture reads the smaller levels, when the texture has them.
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
    // Text from engine::text, or any host cache that fills a GlyphSheet. The origin snaps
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
    // Restrict later quads to a rectangle. The CPU trims rectangles and UVs, the shader shaped quads.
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
    static constexpr float turnLimit = 1e4f; // About 1,600 turns. Past that a float loses the angle.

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
            // The whole shape goes to the shader, which knows where its middle and corners are.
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

inline void validateTargets(std::span<const RenderTarget> targets, size_t materials, unsigned maxExtent) {
    if (targets.size() > maxTargets)
        throw std::length_error("Too many render targets");
    uint64_t pixels = 0;
    for (size_t i = 0; i < targets.size(); ++i) {
        const auto& t = targets[i];
        if (!t.width || !t.height || t.width > maxExtent || t.height > maxExtent)
            throw std::invalid_argument("Invalid render target extent");
        // Comparisons with NaN are false, so this also rejects every non-finite channel.
        if (!glm::all(glm::greaterThanEqual(t.clearHint, glm::vec4(0))) ||
            !glm::all(glm::lessThanEqual(t.clearHint, glm::vec4(1))))
            throw std::invalid_argument("Invalid render target clear hint");
        pixels += uint64_t(t.width) * t.height;
        if (pixels > maxTargetPixels)
            throw std::length_error("Render target memory exceeds the display budget");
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
    // A new set has no pictures.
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
    // renderTo was called and drew nothing yet, because programs or memory of the view are still being prepared.
    void wait(unsigned target) noexcept { waiting |= 1u << target; }
    // renderTo was called for a target without images. While a browser has not said whether there is memory for them the
    // window waits, also in a frame that leaves the target out. After a refusal the HUD shows it black.
    void missed(unsigned target, bool coming) noexcept { (coming ? late : blank) |= 1u << target; }
    // The browser has said it. New images are black, and a frame that does not draw one of them again is no mistake.
    void answered(bool images) noexcept {
        blank |= std::exchange(late, 0u);
        if (images)
            blank |= std::exchange(pictures, 0u);
    }
    // True when the HUD shows a target whose first picture is on its way. The window then keeps its last picture. A
    // target that nobody draws is a mistake of the caller, which require reports.
    [[nodiscard]] bool holds(uint32_t shown) const noexcept {
        const uint32_t missing = shown & ~pictures, coming = waiting | late;
        return (missing & coming) != 0 && (missing & ~(coming | blank)) == 0;
    }
    explicit operator bool() const noexcept { return used != 0; }
    // One bit for each target that a HUD shows.
    [[nodiscard]] static uint32_t shown(std::span<const HudQuad> quads) noexcept {
        uint32_t bits = 0;
        for (const auto& quad : quads)
            if (quad.source != HudQuad::none && (quad.source & HudQuad::feed))
                bits |= 1u << (quad.source & ~HudQuad::feed);
        return bits;
    }
    // Call before the window draws. It throws while nothing is lost: the batch stays open.
    void require(uint32_t shown) const {
        for (unsigned id = 0; id < maxTargets; ++id)
            if (shown >> id & 1) {
                if (id >= count)
                    missingTarget(id, count);
                if (!((pictures | blank) >> id & 1))
                    emptyTarget(id);
            }
    }
    // The targets that were drawn, one bit each. The others start their history again.
    uint32_t end() noexcept {
        waiting = 0;
        ++turn;
        return std::exchange(used, 0u);
    }
    // A window view failed. The batch stays open for a retry, but a later view cannot tell
    // that from the next tick of the game, so it must not borrow the pose of this one.
    void refused() noexcept { ++turn; }
    // Identifies the open window frame, also after a held window or an empty one.
    [[nodiscard]] uint64_t frame() const noexcept { return turn; }

  private:
    size_t count = 0;
    uint32_t used = 0, pictures = 0; // Drawn in this batch, and at any time.
    uint32_t waiting = 0;            // Asked for in this batch and not drawn yet.
    uint32_t late = 0, blank = 0;    // Asked for without images, before and after the answer about them.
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

// Which rows of a glyph sheet the graphics card still needs. Sheets only grow,
// so rows copied earlier stay correct for frames in flight.
class GlyphUploads {
  public:
    struct Rows {
        unsigned first = 0, count = 0;
        const uint8_t* pixels = nullptr; // Full rows of sheet->size bytes.
    };
    // Another sheet comes with all its rows, since that of a host may not list what it wrote.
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
} // namespace engine::gpu
