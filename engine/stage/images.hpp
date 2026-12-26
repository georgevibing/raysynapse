#pragma once
// Which mip levels of its images a Stage has in memory. An image that streams (render::Texture::finer) always keeps
// its last levels. The others come from a file when a view needs them and go when the texture budget is short.
// A Stage does all of this by itself. How it works: docs/engineering/how-it-works.md#images-that-stream.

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

namespace engine::stage {
// The images that stream. See Stage::images().
struct ImageState {
    std::uint32_t images = 0;  // How many there are.
    // Those that draw with fewer levels than the last frames asked for. A new one counts as well until a view has looked
    // at the whole stage once, which takes eight frames. While no view draws the stage, nobody asks for anything.
    std::uint32_t waiting = 0;
    std::uint32_t failed = 0;  // Levels that a .pages file did not give. They are tried again.
    std::uint64_t used = 0;    // Bytes that all of them take on the graphics card.
    std::uint64_t wanted = 0;  // Bytes that the last frames asked for.
    std::uint64_t room = 0;    // Bytes that Budget::textureBytes leaves for them.
    std::string error;         // Why the last level failed, or empty.
};

namespace detail {
// How densely a mesh wears its texture: texels of an image with one texel per unit of area in UV, along a local unit.
// Where the surface stretches the image most, a view needs the finest level, so this is the value that a quarter of the
// area stays below. An average would blur a mesh that gives a part of itself more texels. 0 when nothing has an area in UV. `aspect` is the width of the image divided by its height.
inline float texelDensity(std::span<const render::Vertex> vertices, std::span<const std::uint32_t> indices, float aspect) {
    constexpr std::size_t MOST = 4096; // Triangles looked at.
    const std::size_t count = indices.size() / 3, step = count / MOST + 1;
    const glm::vec2 shape{std::sqrt(aspect), 1 / std::sqrt(aspect)};
    // The bits of the density and of the area. Those of positive numbers have the same order. All lists of this library
    // sort pairs of these types, because a browser game carries the code of every other kind of sort.
    std::vector<std::pair<std::uint64_t, std::uint32_t>> found;
    double whole = 0;
    for (std::size_t t = 0; t < count; t += step) {
        const auto &a = vertices[indices[t * 3]], &b = vertices[indices[t * 3 + 1]], &c = vertices[indices[t * 3 + 2]];
        const glm::vec3 e = b.position - a.position, f = c.position - a.position;
        const float length = glm::length(e), area = glm::length(glm::cross(e, f));
        if (!(length > 0) || !(area > 0))
            continue;
        // The triangle in its own plane, then how UV changes along the two axes of that plane.
        const float x = glm::dot(f, e) / length, y = area / length;
        const glm::vec2 u = (b.uv - a.uv) * shape, v = (c.uv - a.uv) * shape;
        const glm::vec2 across = u / length, up = (v - across * x) / y;
        // The smaller of its two stretches.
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

// What the images may use.
struct ImageLimits {
    std::uint64_t room = 0;             // Bytes on the graphics card for all of them.
    std::uint64_t edit = UINT64_MAX;    // Bytes that one edit may send, Budget::editBytes.
    std::uint64_t now = UINT64_MAX;     // What is left of it in this one.
    std::uint32_t side = UINT32_MAX;    // Texels along a side that the device takes.
};

class ImageLevels {
  public:
    static constexpr std::uint32_t NONE = UINT32_MAX;
    static constexpr std::uint32_t ROUND = 8;            // Frames in which every draw is looked at once.
    static constexpr std::uint64_t PACE = 8ull << 20;    // Bytes taken from the file in a frame, and for the card, or one image.
    static constexpr std::uint64_t CONVERT = 128ull << 10; // Bytes of universal blocks converted in a frame, about 1 ms.
    static constexpr std::uint64_t FLIGHT = 64ull << 20; // Bytes read or waiting at a time.
    static constexpr std::uint64_t RETRY = 60;           // Frames until a failed read is tried again. Doubles each time.

    [[nodiscard]] bool empty() const { return live == 0; }
    [[nodiscard]] std::uint64_t clock() const { return frame; }

    // Follow a new image of the scene. Returns its number here, or NONE for one that is whole.
    std::uint32_t add(std::uint32_t slot, const render::Texture& image) {
        if (!image.finer || image.finer->away.empty())
            return NONE;
        const auto gap = std::ranges::find(images, NONE, &Image::slot);
        const auto id = std::uint32_t(gap - images.begin());
        if (gap == images.end())
            images.emplace_back();
        auto& next = images[id] = {};
        next.slot = slot;
        next.tail = image;
        next.levels.resize(image.finer->away.size());
        next.first = next.goal = next.aim = std::uint32_t(next.levels.size());
        ++live;
        return id;
    }
    // The image left the scene.
    void remove(std::uint32_t slot) {
        const auto found = std::ranges::find(images, slot, &Image::slot);
        if (slot == NONE || found == images.end())
            return;
        forget(*found, std::uint32_t(found->levels.size()));
        *found = {};
        if (!--live)
            state = {};
    }
    [[nodiscard]] std::uint32_t find(std::uint32_t slot) const {
        const auto found = std::ranges::find(images, slot, &Image::slot);
        return slot == NONE || found == images.end() ? NONE : std::uint32_t(found - images.begin());
    }
    // The image as its file brought it, whatever levels it has now. Null for one that is whole.
    [[nodiscard]] const render::Texture* loaded(std::uint32_t slot) const {
        const auto id = find(slot);
        return id == NONE ? nullptr : &images[id].tail;
    }
    // A view looks at the draws of this frame. The first call of a frame counts.
    void looked() {
        if (std::exchange(looking, true))
            return;
        if (!watched) // The last turn() did not know that anybody looks.
            state.waiting = (std::min)(live, state.waiting + unknown());
        for (auto& image : images)
            image.looks += image.looks < ROUND;
    }
    // Something new wears the image.
    void worn(std::uint32_t id) {
        auto& image = images[id];
        if (!((std::max)(image.want, image.round) > 0)) // Nobody did.
            image.looks = 0;
    }
    // A view shows the image with this many texels for a unit of UV.
    void ask(std::uint32_t id, float texels, bool inView) {
        auto& image = images[id];
        image.round = (std::max)(image.round, texels);
        image.viewed |= inView;
    }
    // Bytes on the graphics card now, and with only what never leaves.
    [[nodiscard]] std::uint64_t used(render::CompressionSupport support) const {
        std::uint64_t all = 0;
        for (const auto& image : images)
            all += image.slot == NONE ? 0 : bytes(image, image.first, support);
        return all;
    }
    [[nodiscard]] std::uint64_t least(render::CompressionSupport support) const {
        std::uint64_t all = 0;
        for (const auto& image : images)
            all += image.slot == NONE ? 0 : bytes(image, std::uint32_t(image.levels.size()), support);
        return all;
    }
    // Every image goes back to what its file brought, for a device with other formats.
    void reset(std::span<render::Texture> textures, std::vector<std::uint32_t>& changed) {
        for (auto& image : images) {
            if (image.slot == NONE)
                continue;
            forget(image, std::uint32_t(image.levels.size()));
            for (auto& level : image.levels)
                level = {};
            if (image.first != image.levels.size()) {
                textures[image.slot] = image.tail;
                changed.push_back(image.slot);
            }
            image.first = image.goal = image.aim = std::uint32_t(image.levels.size());
        }
    }

    // The device refused an edit with these images. They go back to what their file brought, which is in `textures` for the
    // next edit, and the levels that were too much wait for a while.
    void refused(std::span<render::Texture> textures, std::span<const std::uint32_t> slots, const char* why) {
        for (auto& image : images) {
            if (image.slot == NONE || std::ranges::find(slots, image.slot) == slots.end())
                continue;
            const auto last = std::uint32_t(image.levels.size());
            if (image.first == last)
                continue; // As its file brought it.
            forget(image, last);
            image.finest = (std::min)(image.first + 1, last);
            image.until = frame + (RETRY << (std::min)(image.refusals++, 5u));
            textures[image.slot] = image.tail;
            image.first = image.goal = image.aim = last;
        }
        ++state.failed;
        state.error = why;
    }

    // Once a frame. Reads what the views asked for, keeps all of them within the limits and writes the images that
    // got other levels into `textures` and their numbers into `changed`. `prepare` converts an image of universal
    // blocks for the device. Without `converts` the images keep them.
    template <class Prepare>
    void turn(std::span<render::Texture> textures, const ImageLimits& limits, render::CompressionSupport support, bool converts,
              const Prepare& prepare, std::vector<std::uint32_t>& changed) {
        if (empty()) {
            state = {};
            return;
        }
        ++frame;
        watched = std::exchange(looking, false);
        const auto room = limits.room;
        choose(limits, support);
        state = {.images = live, .room = room, .error = std::move(state.error)};
        bool trouble = false;
        std::uint64_t taken = 0, now = used(support), converted = 0, flying = 0, arrived = 0;
        // Levels go only where another image or a new model needs their room. All at once would be a long frame.
        // What is out of view goes first, then what gives the most.
        constexpr auto LAST = std::uint64_t(1) << 63;
        ranked.clear();
        for (std::uint32_t id = 0; id < images.size(); ++id)
            if (const auto& i = images[id]; i.slot != NONE && i.aim > i.first)
                ranked.emplace_back((i.inView ? LAST : 0) + (LAST - 1 - (bytes(i, i.first, support) - bytes(i, i.aim, support))), id);
        std::ranges::sort(ranked);
        const auto spare = std::exchange(ranked, {});
        std::size_t next = 0;
        const auto shrink = [&](Image& image) {
            auto& texture = textures[image.slot];
            std::size_t cut = 0;
            for (auto level = image.first; level < image.aim; ++level)
                cut += std::size_t(size(image, level, texture.format));
            now -= bytes(image, image.first, support);
            render::Texture less{texture.name, 0, 0, 0, texture.format,
                                 std::vector<std::uint8_t>(texture.bytes.begin() + std::ptrdiff_t(cut), texture.bytes.end()), texture.finer};
            place(image, less, image.aim);
            texture = std::move(less);
            now += bytes(image, image.first, support);
            taken += bytes(image, image.first, support);
            changed.push_back(image.slot);
        };
        const auto fits = [&](std::uint64_t more) {
            while (now + more > room && next < spare.size() && taken + bytes(images[spare[next].second], images[spare[next].second].aim, support) <= limits.now)
                shrink(images[spare[next++].second]);
            return now + more <= room;
        };
        (void)fits(0);
        for (std::uint32_t id = 0; id < images.size(); ++id) {
            auto& image = images[id];
            if (image.slot == NONE)
                continue;
            forget(image, image.aim);
            for (const auto& level : image.levels)
                flying += level.reading || !level.got.empty() ? level.words * 4ull : 0;
            if (image.aim < image.first) // What is in view first, then what is blurred most.
                ranked.emplace_back((image.inView ? 0 : LAST) + (LAST - 1 - (image.first - image.aim)), id);
        }
        std::ranges::sort(ranked);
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
                        forget(image, number); // The finer ones are of no use without it, and others need the room.
                        break;
                    }
                    if (flying && flying + away.words * 4ull > FLIGHT)
                        break;
                    finer.source->ask(away.at, away.words);
                    level.reading = true;
                    level.words = away.words;
                    flying += away.words * 4ull;
                }
                if (level.reading && arrived < PACE) {
                    trouble |= !arrive(level, away, *finer.source);
                    arrived += level.got.size() * 4;
                }
                if (!level.got.empty())
                    trouble |= !convert(level, finer, number, image.direct ? finer.format : target, prepare, converted);
            }
            auto ready = image.first;
            while (ready > image.aim && image.levels[ready - 1].done)
                --ready;
            if (ready == image.first) {
                ++state.waiting;
                continue;
            }
            // Wait a little for the finest one, so that the card does not get the image once for each level.
            const auto more = bytes(image, ready, support) - bytes(image, image.first, support);
            const auto send = taken + bytes(image, ready, support);
            if ((ready > image.aim && ++image.held < 6) || (taken && send > PACE) || send > limits.now || !fits(more) ||
                taken + bytes(image, ready, support) > limits.now) {
                ++state.waiting;
                continue;
            }
            auto& texture = textures[image.slot];
            std::string wrong;
            try {
                if (texture.format != target)
                    texture = prepare(texture);
                if (texture.format != target)
                    wrong = "The image " + texture.name + " was converted to " + render::formatName(texture.format) + " before it reached the stage";
            } catch (const std::exception& error) {
                wrong = error.what();
            }
            if (!wrong.empty()) {
                state.error = std::move(wrong);
                trouble = true;
                ++state.waiting;
                continue;
            }
            render::Texture sharp{texture.name, 0, 0, 0, texture.format, {}, texture.finer};
            std::size_t all = texture.bytes.size();
            for (auto number = ready; number < image.first; ++number)
                all += image.levels[number].ready().size();
            sharp.bytes.reserve(all);
            for (auto number = ready; number < image.first; ++number) {
                auto& level = image.levels[number];
                const auto part = level.ready();
                sharp.bytes.insert(sharp.bytes.end(), part.begin(), part.end());
                level = {};
            }
            sharp.bytes.insert(sharp.bytes.end(), texture.bytes.begin(), texture.bytes.end());
            place(image, sharp, ready);
            texture = std::move(sharp);
            now += more;
            taken += bytes(image, ready, support);
            changed.push_back(image.slot);
            state.waiting += ready > image.aim;
        }
        for (const auto& image : images)
            if (image.slot != NONE) {
                state.wanted += bytes(image, image.goal, support);
                for (auto i = image.aim; i < image.first; ++i)
                    state.failed += image.levels[i].fails > 0 && !image.levels[i].done;
                state.failed += frame < image.until;
            }
        if (watched)
            state.waiting += unknown();
        state.used = now;
        if (!state.failed && !trouble)
            state.error.clear();
    }
    // The same for a device that cannot take other levels.
    void refuse(const char* why) {
        ++frame;
        watched = std::exchange(looking, false);
        state = {.images = live, .waiting = live, .error = why};
    }
    [[nodiscard]] const ImageState& report() const { return state; }

  private:
    struct Level { // One that is not in the texture yet.
        std::vector<std::uint32_t> got;  // From the file.
        std::vector<std::uint8_t> bytes; // What is converted, for a device that needs it.
        std::size_t at = 0;              // How much of `got` that was.
        std::uint32_t words = 0;
        bool reading = false, done = false;
        std::uint32_t fails = 0;
        std::uint64_t again = 0;
        [[nodiscard]] std::span<const std::uint8_t> ready() const {
            return bytes.empty() ? std::span(reinterpret_cast<const std::uint8_t*>(got.data()), got.size() * 4) : std::span<const std::uint8_t>(bytes);
        }
    };
    struct Image {
        std::uint32_t slot = NONE;       // Its texture in the scene. NONE for a free entry.
        render::Texture tail;            // As it was loaded.
        std::uint32_t first = 0;         // The first level that the texture has.
        std::uint32_t goal = 0, aim = 0; // What the views ask for, and what there is room for.
        std::uint32_t held = 0;          // Frames in which some levels waited for finer ones.
        std::uint32_t finest = 0;        // The device refused what is finer than this level,
        std::uint32_t refusals = 0;      // so many times,
        std::uint64_t until = 0;         // and is asked again at this frame.
        std::uint32_t looks = 0;         // Frames in which a view looked, up to a whole round. Before that nobody knows the goal.
        float round = 0, want = 0;       // Texels for a unit of UV, in this round and in the last whole one.
        bool viewed = false, inView = false;
        bool direct = false; // Reads blocks that need no conversion.
        std::vector<Level> levels;
    };
    std::vector<Image> images;
    std::vector<std::uint32_t> order;
    std::vector<std::pair<std::uint64_t, std::uint32_t>> ranked; // What goes first has the smallest number.
    std::uint32_t live = 0;
    std::uint64_t frame = 0;
    bool looking = false, watched = false; // A view has looked since the last turn(), and before it.
    ImageState state;

    // Those that would not count as waiting although a view may still ask for more.
    [[nodiscard]] std::uint32_t unknown() const {
        return std::uint32_t(std::ranges::count_if(images, [](const Image& i) { return i.slot != NONE && i.looks < ROUND && i.aim >= i.first; }));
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
        return render::textureByteSize(render::selectTextureFormat(finer.format, support), finer.width >> first, finer.height >> first, finer.levels - first);
    }
    // The finest level that the limits allow.
    std::uint32_t finest(const Image& image, const ImageLimits& limits, render::CompressionSupport support) const {
        const auto& finer = *image.tail.finer;
        const auto last = std::uint32_t(image.levels.size());
        auto level = frame < image.until ? image.finest : 0;
        while (level < last && ((std::max)(finer.width, finer.height) >> level > limits.side || bytes(image, level, support) > limits.edit))
            ++level;
        return level;
    }
    // The coarsest level with a texel for every pixel.
    static std::uint32_t level(const Image& image, float texels) {
        const auto& finer = *image.tail.finer;
        const auto last = std::uint32_t(image.levels.size());
        if (!(texels > 0))
            return last;
        const double ratio = std::sqrt(double(finer.width) * finer.height) / texels;
        return ratio >= 1 ? (std::min)(last, std::uint32_t(std::log2(ratio))) : 0;
    }
    static void place(Image& image, render::Texture& texture, std::uint32_t first) {
        const auto& finer = *image.tail.finer;
        texture.width = finer.width >> first;
        texture.height = finer.height >> first;
        texture.levels = finer.levels - first;
        image.first = first;
        image.held = 0;
    }
    // Let go of what was read of the levels before this one.
    static void forget(Image& image, std::uint32_t end) {
        for (std::uint32_t i = 0; i < end; ++i) {
            auto& level = image.levels[i];
            if (level.reading)
                image.tail.finer->source->drop(source(image)[i].at);
            Level next;
            next.fails = level.fails, next.again = level.again;
            level = std::move(next);
        }
    }
    // Take what the file gave. Returns whether nothing went wrong.
    bool arrive(Level& level, const render::clusters::Away& away, render::clusters::Source& source) {
        using State = render::clusters::Source::State;
        const auto got = source.take(away.at, level.got);
        if (got == State::reading)
            return true;
        level.reading = false;
        if (got == State::none)
            return true; // Another stage took it.
        if (got == State::ready && level.got.size() == away.words && render::clusters::checksum(level.got) == away.sum)
            return true;
        state.error = got == State::failed ? source.error() : "The mip levels of an image belong to another import";
        level.got = {};
        level.again = frame + (RETRY << (std::min)(level.fails++, 5u));
        return false;
    }
    // Returns whether the blocks could be converted.
    template <class Prepare>
    bool convert(Level& level, const render::FinerLevels& finer, std::uint32_t number, render::Format target,
                 const Prepare& prepare, std::uint64_t& converted) {
        if (target != finer.format) {
            // In bands of whole rows of blocks, so that a large image takes a few frames and none of them waits.
            const std::span from(reinterpret_cast<const std::uint8_t*>(level.got.data()), level.got.size() * 4);
            const std::uint32_t across = finer.width >> number;
            const std::size_t row = std::size_t(across / 4) * 16, rows = (std::max)(std::size_t(1), (std::size_t(128) << 10) / row);
            try {
                while (level.at < from.size() && converted < CONVERT) {
                    const auto part = from.subspan(level.at, (std::min)(row * rows, from.size() - level.at));
                    const auto band = prepare(render::Texture{"band", across, std::uint32_t(part.size() / row * 4), 1, finer.format,
                                                              std::vector<std::uint8_t>(part.begin(), part.end())});
                    level.bytes.insert(level.bytes.end(), band.bytes.begin(), band.bytes.end());
                    level.at += part.size();
                    converted += part.size();
                }
            } catch (const std::exception& error) {
                state.error = error.what();
                level.got = {};
                level.bytes = {};
                level.at = 0;
                level.again = frame + (RETRY << (std::min)(level.fails++, 5u));
                return false;
            }
            if (level.at < from.size())
                return true;
            level.got = {};
        }
        level.done = true;
        level.fails = 0;
        return true;
    }
    // What the views ask for, and what of it there is room for.
    void choose(const ImageLimits& limits, render::CompressionSupport support) {
        const auto room = limits.room;
        const bool whole = frame % ROUND == 0;
        std::uint64_t total = 0;
        for (auto& image : images) {
            if (image.slot == NONE)
                continue;
            if (whole) {
                image.want = std::exchange(image.round, 0.f);
                image.inView = std::exchange(image.viewed, false);
            }
            const float texels = (std::max)(image.want, image.round);
            image.inView |= image.viewed;
            // Finer at once and coarser a little later, so that a small move back and forth changes nothing.
            image.goal = (std::min)(level(image, texels), (std::max)(image.goal, level(image, texels * 1.25f)));
            image.goal = (std::max)(image.goal, finest(image, limits, support));
            image.aim = (std::min)(image.goal, image.first);
            total += bytes(image, image.aim, support);
        }
        const auto lower = [&](Image& image, std::uint32_t to) {
            total -= bytes(image, image.aim, support) - bytes(image, to, support);
            image.aim = to;
        };
        // First what nobody asks for any more, out of view before in view.
        for (const bool seen : {false, true})
            for (auto& image : images)
                if (image.slot != NONE && total > room && image.inView == seen && image.aim < image.goal)
                    lower(image, image.goal);
        // Then a level at a time from the largest, and of the same size from one that is still to be read.
        for (const bool seen : {false, true}) {
            const auto smaller = [&](std::uint32_t a, std::uint32_t b) {
                const auto x = bytes(images[a], images[a].aim, support), y = bytes(images[b], images[b].aim, support);
                const bool here = images[a].aim >= images[a].first, there = images[b].aim >= images[b].first;
                return x != y ? x < y : here != there ? here : a > b;
            };
            order.clear();
            for (std::uint32_t id = 0; id < images.size(); ++id)
                if (const auto& image = images[id]; image.slot != NONE && total > room && image.inView == seen && image.aim < image.levels.size())
                    order.push_back(id);
            std::ranges::make_heap(order, smaller);
            while (total > room && !order.empty()) {
                std::ranges::pop_heap(order, smaller);
                auto& image = images[order.back()];
                lower(image, image.aim + 1);
                if (image.aim < image.levels.size())
                    std::ranges::push_heap(order, smaller);
                else
                    order.pop_back();
            }
        }
    }
};
} // namespace detail
} // namespace engine::stage
