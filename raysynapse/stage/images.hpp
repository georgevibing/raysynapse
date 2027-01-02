#pragma once
// Residency of the mip levels of streamed images on a Stage. An image that streams (render::Texture::finer) always
// keeps its last levels. The others are read from a file when a view needs them and released when the texture budget is
// short. A Stage runs this automatically. See docs/engineering/how-it-works.md#images-that-stream.

#include "../render/scene.hpp"
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <glm/glm.hpp>
#include <limits>
#include <span>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace raysynapse::stage {
// Streamed images of a stage. See Stage::images().
struct ImageState {
    std::uint32_t images = 0;  // Number of streamed images.
    // Those that draw with fewer levels than the last frames asked for. A new one counts as well until every draw was
    // visited once, which takes eight frames. Without a view that draws the stage nothing is requested.
    std::uint32_t waiting = 0;
    std::uint32_t failed = 0;  // Levels that could not be read from a .pages file. They are tried again.
    std::uint64_t used = 0;    // Bytes of all of them in GPU memory.
    std::uint64_t wanted = 0;  // Bytes that the last frames asked for.
    std::uint64_t room = 0;    // Bytes that Budget::textureBytes leaves for them.
    std::string error;         // Error of the last failed level, or empty.
};

namespace detail {
// Texel density of a mesh: texels of an image with one texel per unit of area in UV, along a local unit. Returns the
// lower quartile by area, because the most stretched regions need the finest level and a mean would blur a mesh with
// uneven density. 0 when nothing has an area in UV. `aspect` is the width of the image divided by its height.
inline float texelDensity(std::span<const render::Vertex> vertices, std::span<const std::uint32_t> indices, float aspect) {
    constexpr std::size_t MOST = 4096; // Triangles sampled.
    const std::size_t count = indices.size() / 3, step = count / MOST + 1;
    const float root = std::sqrt(aspect);
    const glm::vec2 shape{root, 1.f / root};
    // Bit patterns of the density and of the area. Those of positive floats sort in the same order. Every list here
    // sorts pairs of these types, so a browser build holds only one instance of the sort.
    std::vector<std::pair<std::uint64_t, std::uint32_t>> found;
    found.reserve(count ? (count - 1) / step + 1 : 0);
    double whole = 0;
    for (std::size_t t = 0; t < count; t += step) {
        const auto &a = vertices[indices[t * 3]], &b = vertices[indices[t * 3 + 1]], &c = vertices[indices[t * 3 + 2]];
        const glm::vec3 e = b.position - a.position, f = c.position - a.position;
        const float length = glm::length(e), area = glm::length(glm::cross(e, f));
        if (!(length > 0) || !(area > 0))
            continue;
        // The triangle in its own plane, then the derivatives of UV along the two axes of that plane.
        const float x = glm::dot(f, e) / length, y = area / length;
        const glm::vec2 u = (b.uv - a.uv) * shape, v = (c.uv - a.uv) * shape;
        const glm::vec2 across = u / length, up = (v - across * x) / y;
        // Smaller singular value of the UV mapping.
        const float sum = glm::dot(across, across) + glm::dot(up, up), det = across.x * up.y - across.y * up.x;
        const float least = std::sqrt((std::max)(0.f, .5f * (sum - std::sqrt((std::max)(0.f, sum * sum - 4 * det * det)))));
        if (!(least > 0) || !std::isfinite(least))
            continue;
        found.emplace_back(std::bit_cast<std::uint32_t>(least), std::bit_cast<std::uint32_t>(area));
        whole += area;
    }
    std::ranges::sort(found);
    double below = 0;
    for (const auto& [density, area] : found)
        if ((below += std::bit_cast<float>(area)) >= .25 * whole)
            return std::bit_cast<float>(std::uint32_t(density));
    return 0;
}

// Limits for the streamed images.
struct ImageLimits {
    std::uint64_t room = 0;             // GPU memory for all of them, in bytes.
    std::uint64_t edit = UINT64_MAX;    // Bytes that one edit may send, Budget::editBytes.
    std::uint64_t now = UINT64_MAX;     // The part of it that is left for this one.
    std::uint32_t side = UINT32_MAX;    // Largest side that the device supports, in texels.
};

class ImageLevels {
  public:
    static constexpr std::uint32_t NONE = UINT32_MAX;
    static constexpr std::uint32_t ROUND = 8;            // Frames in which every draw is visited once.
    static constexpr std::uint64_t PACE = 8ull << 20;    // Bytes read from the file and bytes uploaded in a frame, or one image.
    static constexpr std::uint64_t CONVERT = 128ull << 10; // Bytes of universal blocks converted in a frame, about 1 ms.
    static constexpr std::uint64_t FLIGHT = 64ull << 20; // Bytes that are being read or wait for the upload.
    static constexpr std::uint64_t RETRY = 60;           // Frames until a failed read is tried again. Doubles each time.

    [[nodiscard]] bool empty() const { return live == 0; }
    [[nodiscard]] std::uint64_t clock() const { return frame; }

    // Registers a new image of the scene. Returns its number here, or NONE for one that is not streamed.
    // Expects dense slot indices (as from Stage's textureSlots arena); `bySlot` grows to `slot + 1`.
    std::uint32_t add(std::uint32_t slot, const render::Texture& image) {
        if (slot == NONE || !image.finer || image.finer->away.empty())
            return NONE;
        Image next;
        const auto& finer = *image.finer;
        next.slot = slot;
        next.tail = image;
        next.levelCount = std::uint32_t(finer.away.size());
        next.maxSide = (std::max)(finer.width, finer.height);
        next.diagSqrt = std::sqrt(double(finer.width) * finer.height);
        next.levels.resize(next.levelCount);
        next.first = next.goal = next.aim = next.levelCount;
        next.lastFine = next.lastCoarse = next.levelCount;
        if (supportCached)
            fillBytes(next, cachedSupport);
        if (const auto existing = find(slot); existing != NONE) {
            auto& old = images[existing];
            forget(old, old.levelCount);
            if (old.looks >= ROUND)
                ++unlooked;
            if (supportCached) {
                cachedUsed = cachedUsed - old.firstBytes + next.firstBytes;
                cachedLeast = cachedLeast - old.tailBytes + next.tailBytes;
            }
            next.activePos = old.activePos;
            old = std::move(next);
            return existing;
        }
        if (freeIds.empty())
            reserveOne(images);
        reserveOne(active);
        if (slot >= bySlot.size())
            bySlot.resize(std::size_t(slot) + 1, NONE);
        // Commit (noexcept from here).
        std::uint32_t id = NONE;
        next.activePos = std::uint32_t(active.size());
        if (!freeIds.empty()) {
            id = freeIds.back();
            freeIds.pop_back();
            images[id] = std::move(next);
        } else {
            id = std::uint32_t(images.size());
            images.push_back(std::move(next));
        }
        active.push_back(id);
        bySlot[slot] = id;
        if (supportCached) {
            cachedUsed += images[id].firstBytes;
            cachedLeast += images[id].tailBytes;
        }
        ++live;
        ++unlooked;
        return id;
    }
    // Releases the entry of an image that left the scene.
    void remove(std::uint32_t slot) {
        const auto id = find(slot);
        if (id == NONE)
            return;
        auto& image = images[id];
        forget(image, image.levelCount);
        if (image.looks < ROUND)
            --unlooked;
        if (supportCached) {
            cachedUsed -= image.firstBytes;
            cachedLeast -= image.tailBytes;
        }
        bySlot[slot] = NONE;
        while (!bySlot.empty() && bySlot.back() == NONE)
            bySlot.pop_back();
        const auto pos = image.activePos;
        const auto lastId = active.back();
        active[pos] = lastId;
        images[lastId].activePos = pos;
        active.pop_back();
        image = {};
        if (!--live) {
            state = {};
            releaseStorage(images);
            releaseStorage(freeIds);
            releaseStorage(active);
            releaseStorage(bySlot);
            releaseStorage(order);
            releaseStorage(ranked);
            releaseStorage(spare);
            supportCached = false;
            cachedSupport = {};
            cachedUsed = 0;
            cachedLeast = 0;
            unlooked = 0;
            busyImages = 0;
            return;
        }
        try {
            freeIds.push_back(id);
        } catch (const std::bad_alloc&) {
            // Leaving this slot unrecycled until the tracker empties keeps every invariant intact.
        }
    }
    [[nodiscard]] std::uint32_t find(std::uint32_t slot) const {
        return slot != NONE && slot < bySlot.size() ? bySlot[slot] : NONE;
    }
    // The image as loaded from its file, whatever levels it has now. Null for one that is not streamed.
    [[nodiscard]] const render::Texture* loaded(std::uint32_t slot) const {
        const auto id = find(slot);
        return id == NONE ? nullptr : &images[id].tail;
    }
    // Marks that a view visits the draws of this frame. Only the first call of a frame counts.
    void looked() {
        if (std::exchange(looking, true))
            return;
        if (!watched) // No view had drawn before the last turn().
            state.waiting = (std::min)(live, state.waiting + unknown());
        if (!unlooked)
            return;
        for (const auto id : active) {
            auto& image = images[id];
            if (image.looks < ROUND && ++image.looks == ROUND)
                --unlooked;
        }
    }
    // Another part uses the image.
    void worn(std::uint32_t id) {
        auto& image = images[id];
        if (!((std::max)(image.want, image.round) > 0)) { // It was not in use.
            if (image.looks >= ROUND)
                ++unlooked;
            image.looks = 0;
        }
    }
    // Requests the level for this many texels per unit of UV.
    void ask(std::uint32_t id, float texels, bool inView) {
        auto& image = images[id];
        image.round = (std::max)(image.round, texels);
        image.viewed |= inView;
    }
    // GPU memory in use now, and the minimum that is always kept.
    [[nodiscard]] std::uint64_t used(render::CompressionSupport support) const {
        if (supportCached && cachedSupport == support)
            return cachedUsed;
        std::uint64_t all = 0;
        for (const auto id : active)
            all += bytes(images[id], images[id].first, support);
        return all;
    }
    [[nodiscard]] std::uint64_t least(render::CompressionSupport support) const {
        if (supportCached && cachedSupport == support)
            return cachedLeast;
        std::uint64_t all = 0;
        for (const auto id : active)
            all += bytes(images[id], images[id].levelCount, support);
        return all;
    }
    // Resets every image to its loaded levels, for a device with other formats.
    void reset(std::span<render::Texture> textures, std::vector<std::uint32_t>& changed) {
        std::size_t toChange = 0;
        for (const auto id : active)
            toChange += std::size_t(images[id].first != images[id].levelCount);
        if (toChange)
            changed.reserve(changed.size() + toChange);
        for (const auto id : active) {
            auto& image = images[id];
            const auto last = image.levelCount;
            if (image.first != last) {
                auto tailCopy = image.tail; // Allocate before mutating this image or textures[slot].
                textures[image.slot] = std::move(tailCopy);
                changed.push_back(image.slot);
                if (supportCached) {
                    cachedUsed = cachedUsed - image.firstBytes + image.tailBytes;
                    image.firstBytes = image.tailBytes;
                }
            }
            forget(image, last);
            for (auto& level : image.levels)
                level.clearAll();
            image.first = image.goal = image.aim = last;
        }
    }

    // The device refused an edit with these images. They are reset to their loaded levels, which are in `textures` for
    // the next edit, and the refused levels are blocked for a while.
    void refused(std::span<render::Texture> textures, std::span<const std::uint32_t> slots, const char* why) {
        std::string reason = why ? why : "";
        for (const auto slot : slots) {
            const auto id = find(slot);
            if (id == NONE)
                continue;
            auto& image = images[id];
            const auto last = image.levelCount;
            if (image.first == last)
                continue; // Already at its loaded levels.
            auto tailCopy = image.tail; // Allocate before mutating this image or textures[slot].
            forget(image, last);
            image.finest = (std::min)(image.first + 1, last);
            image.until = frame + (RETRY << (std::min)(image.refusals++, 5u));
            textures[image.slot] = std::move(tailCopy);
            if (supportCached) {
                cachedUsed = cachedUsed - image.firstBytes + image.tailBytes;
                image.firstBytes = image.tailBytes;
            }
            image.first = image.goal = image.aim = last;
        }
        ++state.failed;
        state.error = std::move(reason);
    }

    // Once a frame. Reads the requested levels, keeps all images within the limits and writes those with other levels
    // into `textures` and their numbers into `changed`. `prepare` converts an image of universal blocks for the device.
    // Without `converts` the images keep them.
    template <class Prepare>
    void turn(std::span<render::Texture> textures, const ImageLimits& limits, render::CompressionSupport support, bool converts,
              const Prepare& prepare, std::vector<std::uint32_t>& changed) {
        if (empty()) {
            state = {};
            return;
        }
        ++frame;
        watched = std::exchange(looking, false);
        ensureSupport(support);
        const auto room = limits.room;
        const auto choice = choose(limits);
        state.images = live;
        state.waiting = 0;
        state.failed = choice.refusedFailed;
        state.used = cachedUsed;
        state.wanted = choice.wanted;
        state.room = room;
        bool trouble = false;
        std::uint64_t taken = 0, now = cachedUsed, converted = 0, flying = 0, arrived = 0;
        // Levels are released only where another image or a new model needs the memory, which spreads the cost. Images
        // out of view come first, then the largest saving.
        constexpr auto LAST = std::uint64_t(1) << 63;
        spare.clear();
        if (choice.anyShrink) {
            for (const auto id : active)
                if (const auto& i = images[id]; i.aim > i.first)
                    spare.emplace_back((i.inView ? LAST : 0) + (LAST - 1 - (bytesOf(i, i.first) - bytesOf(i, i.aim))), id);
            if (spare.size() > 1)
                std::ranges::sort(spare);
        }
        std::size_t next = 0;
        const auto shrink = [&](Image& image) {
            auto& texture = textures[image.slot];
            std::size_t cut = 0;
            for (auto level = image.first; level < image.aim; ++level)
                cut += std::size_t(size(image, level, texture.format));
            std::vector<std::uint8_t> kept(texture.bytes.begin() + std::ptrdiff_t(cut), texture.bytes.end());
            reserveOne(changed);
            const auto oldBytes = image.firstBytes;
            texture.bytes = std::move(kept);
            place(image, texture, image.aim);
            now = now - oldBytes + image.firstBytes;
            cachedUsed = state.used = now;
            taken += image.firstBytes;
            changed.push_back(image.slot);
        };
        const auto fits = [&](std::uint64_t more) {
            while (now + more > room && next < spare.size() && taken + bytesOf(images[spare[next].second], images[spare[next].second].aim) <= limits.now)
                shrink(images[spare[next++].second]);
            return now + more <= room;
        };
        if (!spare.empty())
            (void)fits(0);
        ranked.clear();
        if (busyImages || choice.anyGrow) {
            for (const auto id : active) {
                auto& image = images[id];
                if (image.anyBusy) {
                    forget(image, image.aim);
                    if (image.anyBusy) {
                        bool stillBusy = false;
                        for (const auto& level : image.levels) {
                            if (level.reading || !level.got.empty())
                                flying += level.words * 4ull;
                            stillBusy |= level.busy();
                        }
                        if (!stillBusy)
                            clearBusy(image);
                    }
                }
                if (image.aim < image.first) // Images in view come first, then the largest difference in sharpness.
                    ranked.emplace_back((image.inView ? 0 : LAST) + (LAST - 1 - (image.first - image.aim)), id);
            }
            if (ranked.size() > 1)
                std::ranges::sort(ranked);
        }
        for (const auto& [rank, id] : ranked) {
            auto& image = images[id];
            const auto& finer = *image.tail.finer;
            const auto target = converts ? render::selectTextureFormat(finer.format, support) : finer.format;
            image.direct = target != finer.format && !finer.bc7.empty() && (target == render::Format::bc7 || target == render::Format::bc7srgb);
            for (auto number = image.first; number-- > image.aim;) {
                auto& level = image.levels[number];
                const auto& away = source(image)[number];
                if (level.done)
                    continue;
                if (!level.reading && level.got.empty()) {
                    if (frame < level.again) {
                        forget(image, number); // The finer levels depend on it, and their memory is needed.
                        break;
                    }
                    if (flying && flying + away.words * 4ull > FLIGHT)
                        break;
                    finer.source->ask(away.at, away.words);
                    level.reading = true;
                    level.words = away.words;
                    markBusy(image);
                    flying += away.words * 4ull;
                }
                if (level.reading && arrived < PACE) {
                    trouble |= !arrive(level, away, *finer.source);
                    arrived += level.got.size() * 4;
                    if (!level.busy())
                        refreshBusy(image);
                }
                if (!level.got.empty()) {
                    trouble |= !convert(level, finer, number, image.direct ? finer.format : target, prepare, converted);
                    if (!level.busy())
                        refreshBusy(image);
                }
            }
            auto ready = image.first;
            while (ready > image.aim && image.levels[ready - 1].done)
                --ready;
            if (ready == image.first) {
                ++state.waiting;
                continue;
            }
            // Wait briefly for the finest level, which avoids an upload of the image for each level.
            const auto readyBytes = bytesOf(image, ready);
            const auto more = readyBytes - image.firstBytes;
            const auto send = taken + readyBytes;
            if ((ready > image.aim && ++image.held < 6) || (taken && send > PACE) || send > limits.now || !fits(more) ||
                taken + readyBytes > limits.now) {
                ++state.waiting;
                continue;
            }
            auto& texture = textures[image.slot];
            render::Texture prepared{};
            const render::Texture* base = &texture;
            std::string wrong;
            try {
                if (texture.format != target) {
                    prepared = prepare(texture);
                    base = &prepared;
                }
                if (base->format != target)
                    wrong = "The image " + base->name + " was converted to " + render::formatName(base->format) + " before it reached the stage";
            } catch (const std::exception& error) {
                wrong = error.what();
            }
            if (!wrong.empty()) {
                state.error = std::move(wrong);
                trouble = true;
                ++state.waiting;
                continue;
            }
            std::size_t all = base->bytes.size();
            for (auto number = ready; number < image.first; ++number)
                all += image.levels[number].ready().size();
            std::vector<std::uint8_t> merged;
            merged.reserve(all);
            for (auto number = ready; number < image.first; ++number) {
                const auto part = image.levels[number].ready();
                merged.insert(merged.end(), part.begin(), part.end());
            }
            merged.insert(merged.end(), base->bytes.begin(), base->bytes.end());
            reserveOne(changed);
            // Commit (noexcept from here).
            for (auto number = ready; number < image.first; ++number)
                image.levels[number].clearAll();
            if (base == &prepared)
                texture = std::move(prepared);
            texture.bytes = std::move(merged);
            place(image, texture, ready);
            refreshBusy(image);
            now += more;
            cachedUsed = state.used = now;
            taken += readyBytes;
            changed.push_back(image.slot);
            state.waiting += ready > image.aim;
        }
        for (const auto& [_, id] : ranked) {
            const auto& image = images[id];
            for (auto i = image.aim; i < image.first; ++i)
                state.failed += image.levels[i].fails > 0 && !image.levels[i].done;
        }
        if (watched)
            state.waiting += unknown();
        state.used = now;
        if (!state.failed && !trouble)
            state.error.clear();
    }
    // The same for a device that cannot change levels.
    void refuse(const char* why) {
        std::string reason = why ? why : "";
        ++frame;
        watched = std::exchange(looking, false);
        state = {.images = live, .waiting = live, .error = std::move(reason)};
    }
    [[nodiscard]] const ImageState& report() const { return state; }

  private:
    template <class T> static void releaseStorage(std::vector<T>& v) noexcept {
        if (v.capacity())
            std::vector<T>{}.swap(v);
    }
    template <class T> static void reserveOne(std::vector<T>& v) {
        if (v.size() == v.capacity())
            v.reserve((std::max)(v.capacity() * 2, v.size() + 1));
    }
    struct Level { // A level that is not in the texture yet.
        std::vector<std::uint32_t> got;  // As read from the file.
        std::vector<std::uint8_t> bytes; // Converted blocks, for a device that needs them.
        std::size_t at = 0;              // Converted part of `got`.
        std::uint32_t words = 0;
        bool reading = false, done = false;
        std::uint32_t fails = 0;
        std::uint64_t again = 0;
        std::uint64_t chainBytes = 0;    // Cached textureByteSize from this level down, for `cachedSupport`.
        [[nodiscard]] bool busy() const noexcept {
            return reading || done || at != 0 || got.capacity() != 0 || bytes.capacity() != 0;
        }
        void release() noexcept {
            releaseStorage(got);
            releaseStorage(bytes);
            at = 0;
            words = 0;
            reading = false;
            done = false;
        }
        void clearAll() noexcept {
            release();
            fails = 0;
            again = 0;
        }
        [[nodiscard]] std::span<const std::uint8_t> ready() const {
            return bytes.empty() ? std::span(reinterpret_cast<const std::uint8_t*>(got.data()), got.size() * 4) : std::span<const std::uint8_t>(bytes);
        }
    };
    struct Image {
        std::uint32_t slot = NONE;       // Its texture in the scene. NONE for a free entry.
        std::uint32_t activePos = NONE;  // Its position in `active`.
        std::uint32_t levelCount = 0;    // Cached `levels.size()`.
        std::uint32_t maxSide = 0;       // Cached `max(finer.width, finer.height)`.
        std::uint32_t first = 0;         // The first level that the texture has.
        std::uint32_t goal = 0, aim = 0; // Level that the views ask for, and the one that the limits allow.
        std::uint32_t held = 0;          // Frames in which some levels waited for finer ones.
        std::uint32_t finest = 0;        // Levels finer than this one were refused by the device.
        std::uint32_t refusals = 0;      // Number of refusals, for the backoff.
        std::uint32_t looks = 0;         // Frames with a view, up to a whole round. The goal is unknown before that.
        std::uint32_t lastFine = 0;      // Cached `level(image, lastTexels)`.
        std::uint32_t lastCoarse = 0;    // Cached `level(image, lastTexels * 1.25f)`, or NONE until needed.
        float round = 0, want = 0;       // Texels per unit of UV, in this round and in the last complete one.
        float lastTexels = 0;            // Last `max(want, round)` evaluated in choose().
        double diagSqrt = 0;             // Cached `sqrt(double(finer.width) * finer.height)`.
        std::uint64_t until = 0;         // Refusal backoff deadline frame.
        std::uint64_t firstBytes = 0;    // Cached GPU bytes at `first`, for `cachedSupport`.
        std::uint64_t tailBytes = 0;     // Cached GPU bytes at `levelCount`, for `cachedSupport`.
        bool viewed = false, inView = false;
        bool direct = false;             // Reads blocks that need no conversion.
        bool anyBusy = false;            // At least one entry in `levels` may be reading/converting/ready.
        render::Texture tail;            // As loaded.
        std::vector<Level> levels;
    };
    std::vector<Image> images;
    std::vector<std::uint32_t> freeIds;
    std::vector<std::uint32_t> active;
    std::vector<std::uint32_t> bySlot;
    std::vector<std::uint32_t> order;
    std::vector<std::pair<std::uint64_t, std::uint32_t>> ranked; // The smallest number comes first.
    std::vector<std::pair<std::uint64_t, std::uint32_t>> spare;  // Persistent shrink candidates.
    std::uint32_t live = 0;
    std::uint32_t unlooked = 0;
    std::uint32_t busyImages = 0;
    std::uint64_t frame = 0;
    std::uint64_t cachedUsed = 0, cachedLeast = 0;
    render::CompressionSupport cachedSupport{};
    bool supportCached = false;
    bool looking = false, watched = false; // A view has drawn since the last turn(), and before it.
    ImageState state;

    void markBusy(Image& image) noexcept {
        if (!image.anyBusy) {
            image.anyBusy = true;
            ++busyImages;
        }
    }
    void clearBusy(Image& image) noexcept {
        if (image.anyBusy) {
            image.anyBusy = false;
            --busyImages;
        }
    }
    void refreshBusy(Image& image) noexcept {
        if (!image.anyBusy)
            return;
        for (const auto& level : image.levels)
            if (level.busy())
                return;
        clearBusy(image);
    }
    // Images that are not counted as waiting although a view may still ask for more.
    [[nodiscard]] std::uint32_t unknown() const {
        if (!unlooked)
            return 0;
        std::uint32_t count = 0;
        for (const auto id : active)
            if (const auto& i = images[id]; i.looks < ROUND && i.aim >= i.first)
                ++count;
        return count;
    }

    static const std::vector<render::clusters::Away>& source(const Image& image) {
        return image.direct ? image.tail.finer->bc7 : image.tail.finer->away;
    }
    static std::uint64_t size(const Image& image, std::uint32_t level, render::Format format) {
        const auto& finer = *image.tail.finer;
        return render::mipByteSize(format, (std::max)(finer.width >> level, 1u), (std::max)(finer.height >> level, 1u));
    }
    static std::uint64_t bytes(const Image& image, std::uint32_t first, render::CompressionSupport support) {
        const auto& finer = *image.tail.finer;
        return render::textureByteSize(render::selectTextureFormat(finer.format, support),
                                       (std::max)(finer.width >> first, 1u), (std::max)(finer.height >> first, 1u),
                                       finer.levels - first);
    }
    static void fillBytes(Image& image, render::CompressionSupport support) noexcept {
        const auto& finer = *image.tail.finer;
        const auto target = render::selectTextureFormat(finer.format, support);
        const auto last = image.levelCount;
        std::uint64_t running = render::textureByteSize(target, (std::max)(finer.width >> last, 1u),
                                                        (std::max)(finer.height >> last, 1u), finer.levels - last);
        image.tailBytes = running;
        for (std::uint32_t i = last; i-- > 0;) {
            running += render::mipByteSize(target, (std::max)(finer.width >> i, 1u), (std::max)(finer.height >> i, 1u));
            image.levels[i].chainBytes = running;
        }
        image.firstBytes = image.first < last ? image.levels[image.first].chainBytes : image.tailBytes;
    }
    [[nodiscard]] static std::uint64_t bytesOf(const Image& image, std::uint32_t level) noexcept {
        if (level == image.first)
            return image.firstBytes;
        return level < image.levelCount ? image.levels[level].chainBytes : image.tailBytes;
    }
    void ensureSupport(render::CompressionSupport support) noexcept {
        if (supportCached && cachedSupport == support)
            return;
        cachedSupport = support;
        supportCached = true;
        cachedUsed = 0;
        cachedLeast = 0;
        for (const auto id : active) {
            auto& image = images[id];
            fillBytes(image, support);
            cachedUsed += image.firstBytes;
            cachedLeast += image.tailBytes;
        }
    }
    // The finest level that the limits allow.
    [[nodiscard]] std::uint32_t finest(const Image& image, const ImageLimits& limits) const noexcept {
        const auto last = image.levelCount;
        auto level = frame < image.until ? image.finest : 0u;
        if (limits.side == UINT32_MAX && limits.edit == UINT64_MAX)
            return level;
        while (level < last && ((image.maxSide >> level) > limits.side || bytesOf(image, level) > limits.edit))
            ++level;
        return level;
    }
    // The coarsest level with a texel for every pixel.
    static std::uint32_t level(const Image& image, float texels) {
        const auto last = image.levelCount;
        if (!(texels > 0))
            return last;
        const double ratio = image.diagSqrt / texels;
        return ratio >= 1 ? (std::min)(last, std::uint32_t(std::log2(ratio))) : 0;
    }
    static void place(Image& image, render::Texture& texture, std::uint32_t first) noexcept {
        const auto& finer = *image.tail.finer;
        texture.width = (std::max)(finer.width >> first, 1u);
        texture.height = (std::max)(finer.height >> first, 1u);
        texture.levels = finer.levels - first;
        image.first = first;
        image.firstBytes = first < image.levelCount ? image.levels[first].chainBytes : image.tailBytes;
        image.held = 0;
    }
    // Discards the data of the levels before this one.
    void forget(Image& image, std::uint32_t end) {
        if (!image.anyBusy)
            return;
        for (std::uint32_t i = 0; i < end; ++i) {
            auto& level = image.levels[i];
            if (!level.busy())
                continue;
            if (level.reading)
                image.tail.finer->source->drop(source(image)[i].at);
            level.release();
        }
        if (end == image.levelCount)
            clearBusy(image);
        else
            refreshBusy(image);
    }
    // Takes the result of a read. False on a failure.
    bool arrive(Level& level, const render::clusters::Away& away, render::clusters::Source& source) {
        using State = render::clusters::Source::State;
        const auto got = source.take(away.at, level.got);
        if (got == State::reading)
            return true;
        level.reading = false;
        if (got == State::none) {
            level.release();
            return true; // Another stage took the result.
        }
        if (got == State::ready && level.got.size() == away.words && render::clusters::checksum(level.got) == away.sum)
            return true;
        level.release();
        level.again = frame + (RETRY << (std::min)(level.fails++, 5u));
        state.error = got == State::failed ? source.error() : "The mip levels of an image belong to another import";
        return false;
    }
    // Returns whether the blocks could be converted.
    template <class Prepare>
    bool convert(Level& level, const render::FinerLevels& finer, std::uint32_t number, render::Format target,
                 const Prepare& prepare, std::uint64_t& converted) {
        if (target != finer.format) {
            // In bands of whole block rows, which spreads a large image over several frames.
            const std::span from(reinterpret_cast<const std::uint8_t*>(level.got.data()), level.got.size() * 4);
            const std::uint32_t across = (std::max)(finer.width >> number, 1u);
            const std::uint32_t down = (std::max)(finer.height >> number, 1u);
            const std::size_t row = std::size_t((across + 3) / 4) * 16;
            const std::size_t rows = (std::max)(std::size_t(1), (std::size_t(128) << 10) / row);
            const auto expected = std::size_t(render::mipByteSize(target, across, down));
            try {
                while (level.at < from.size() && converted < CONVERT) {
                    const auto part = from.subspan(level.at, (std::min)(row * rows, from.size() - level.at));
                    const std::uint32_t doneRows = std::uint32_t(level.at / row) * 4;
                    const std::uint32_t left = down > doneRows ? down - doneRows : 1u;
                    const std::uint32_t bandHeight = (std::min)(std::uint32_t(part.size() / row) * 4, left);
                    const auto band = prepare(render::Texture{"band", across, bandHeight, 1, finer.format,
                                                              std::vector<std::uint8_t>(part.begin(), part.end())});
                    if (level.at == 0)
                        level.bytes.reserve(expected);
                    level.bytes.insert(level.bytes.end(), band.bytes.begin(), band.bytes.end());
                    level.at += part.size();
                    converted += part.size();
                }
            } catch (const std::exception& error) {
                level.release();
                level.again = frame + (RETRY << (std::min)(level.fails++, 5u));
                state.error = error.what();
                return false;
            }
            if (level.at < from.size())
                return true;
            releaseStorage(level.got);
            level.words = 0;
        }
        level.done = true;
        level.fails = 0;
        return true;
    }
    // Selects the level for each image: what the views ask for, within the limits.
    struct Choice {
        std::uint64_t wanted = 0;
        std::uint32_t refusedFailed = 0;
        bool anyShrink = false;
        bool anyGrow = false;
    };
    Choice choose(const ImageLimits& limits) {
        const auto room = limits.room;
        const bool whole = frame % ROUND == 0;
        std::uint64_t total = 0;
        std::uint32_t growCount = 0;
        bool anyExcess = false;
        Choice out;
        for (const auto id : active) {
            auto& image = images[id];
            if (whole) {
                image.want = std::exchange(image.round, 0.f);
                image.inView = std::exchange(image.viewed, false);
            }
            const float texels = (std::max)(image.want, image.round);
            image.inView |= image.viewed;
            // Hysteresis: refine at once, coarsen later.
            if (texels != image.lastTexels) {
                image.lastTexels = texels;
                image.lastFine = level(image, texels);
                image.lastCoarse = NONE;
            }
            if (image.lastFine <= image.goal) {
                image.goal = image.lastFine;
            } else {
                if (image.lastCoarse == NONE)
                    image.lastCoarse = level(image, texels * 1.25f);
                image.goal = (std::min)(image.lastFine, (std::max)(image.goal, image.lastCoarse));
            }
            image.goal = (std::max)(image.goal, finest(image, limits));
            image.aim = (std::min)(image.goal, image.first);
            total += bytesOf(image, image.aim);
            out.wanted += bytesOf(image, image.goal);
            out.refusedFailed += frame < image.until ? 1u : 0u;
            growCount += image.aim < image.first ? 1u : 0u;
            anyExcess |= image.aim < image.goal;
        }
        if (total <= room) {
            out.anyGrow = growCount > 0;
            return out;
        }
        const auto lower = [&](Image& image, std::uint32_t to) {
            total -= bytesOf(image, image.aim) - bytesOf(image, to);
            if (image.aim < image.first && to >= image.first)
                --growCount;
            image.aim = to;
            if (to > image.first)
                out.anyShrink = true;
        };
        // Release levels that no view asks for, out of view first.
        if (anyExcess) {
            for (const bool seen : {false, true}) {
                if (total <= room)
                    break;
                for (const auto id : active)
                    if (auto& image = images[id]; image.inView == seen && image.aim < image.goal) {
                        lower(image, image.goal);
                        if (total <= room)
                            break;
                    }
            }
        }
        // Then one level at a time, from the largest. Among equal sizes the one that is not read yet comes first.
        for (const bool seen : {false, true}) {
            if (total <= room)
                break;
            const auto smaller = [&](std::uint32_t a, std::uint32_t b) {
                const auto x = bytesOf(images[a], images[a].aim), y = bytesOf(images[b], images[b].aim);
                const bool here = images[a].aim >= images[a].first, there = images[b].aim >= images[b].first;
                return x != y ? x < y : here != there ? here : a > b;
            };
            order.clear();
            for (const auto id : active)
                if (const auto& image = images[id]; image.inView == seen && image.aim < image.levelCount)
                    order.push_back(id);
            if (order.empty())
                continue;
            std::ranges::make_heap(order, smaller);
            while (total > room && !order.empty()) {
                std::ranges::pop_heap(order, smaller);
                auto& image = images[order.back()];
                lower(image, image.aim + 1);
                if (image.aim < image.levelCount)
                    std::ranges::push_heap(order, smaller);
                else
                    order.pop_back();
            }
        }
        out.anyGrow = growCount > 0;
        return out;
    }
};
} // namespace detail
} // namespace raysynapse::stage
