#pragma once
#include "shadow-pages.hpp"

namespace raysynapse::render::shadows::detail {
struct ScrollAccess {
    static bool& forceFullRedrawForTest() {
        static thread_local bool redraw = false;
        return redraw;
    }
};

// Each array layer is a complete tile with its own guard.
// Keep the original Set for edits, draw ranges, cluster feedback, eviction and submission.
struct SunTiles {
    static constexpr unsigned NEAR_LEVELS = 5, LEVELS = NEAR_LEVELS + 2;
    static constexpr unsigned RECORD = 5, FIRST = 28, ADMIT = 3;
    static constexpr float FINE = 1.f / 128, FOOTPRINT = 1.25f;

    // Signed 22-bit coordinates. The upper tag separates this cache from ordinary pages.
    static uint64_t key(unsigned level, int x, int y, unsigned view = 0) {
        constexpr uint64_t mask = (1ull << 22) - 1;
        return (view ? OFFSCREEN : 0) | (1ull << 62) | (uint64_t(view) << 47) |
               (uint64_t(level) << 44) | ((uint64_t(x) & mask) << 22) | (uint64_t(y) & mask);
    }

    // An incoming caster in this column can outgrow its previous depth span.
    static bool clips(const Slot& slot, const Change& edit) {
        const auto axes = glm::transpose(slot.matrix);
        auto h = edit.bounds.half;
        if (edit.dynamic)
            h += std::max({h.x, h.y, h.z});
        const auto radius = [&](glm::vec4 a) { return glm::dot(glm::abs(glm::vec3(a)), h); };
        const auto center = [&](glm::vec4 a) { return glm::dot(a, glm::vec4(edit.bounds.center, 1)); };
        return (center(axes[2]) - radius(axes[2]) <= 0 || center(axes[2]) + radius(axes[2]) >= 1) &&
               std::abs(center(axes[0])) <= 1 + radius(axes[0]) &&
               std::abs(center(axes[1])) <= 1 + radius(axes[1]);
    }

    // Keep individual page substitutions separate from the choice of technique.
    static void fellBack(Set& set, SunFallback reason = SunFallback::none) {
        set.info.sunFallback = reason == SunFallback::none ? set.decline : reason;
    }

    template<class Detail = std::nullptr_t>
    static bool build(Set& set, uint32_t count, uint32_t size, const Options& options, const Scene& scene,
                      std::span<const Instance> instances, std::span<const State> states, glm::vec3 sun,
                      const FrameView& view, const Perspective& camera, unsigned viewId = 0,
                      std::span<const lights::Light> sources = {}, Detail detail = nullptr,
                      glm::vec3 point = {}, Readers readers = Readers::anywhere) try {
        validate(count, size, options);
        if (!camera.valid() || camera.orthographic() || !(view.screen.y > 0) || !finite(sun) ||
            !(glm::length(sun) > 1.e-6f) || !(options.sunDistance > camera.nearClip))
            throw std::invalid_argument("Invalid sun tile camera, light or reach");
        const auto light = sun;
        sun = glm::normalize(sun);
        if (set.size != size || set.slots.size() != count) {
            set.reset();
            set.size = size;
            set.slots.resize(count);
        }
        auto& history = set.sunHistory[viewId != 0];
        if (history.viewId != viewId)
            history = {};
        history.viewId = viewId;
        if (history.seen && history.direction != sun)
            history.rest = 4;
        // A cut must cost only the original cascades for its first four frames.
        if (!history.seen || glm::distance(camera.eye, history.eye) > .25f * options.sunDistance ||
            glm::dot(camera.forward, history.forward) < .8f)
            history.start = 4;
        history.eye = camera.eye;
        history.forward = camera.forward;
        history.direction = sun;
        history.seen = true;
        // Double the linear density only with an explicit larger pool. The world
        // extent of a near tile stays almost the same apart from the guard.
        const float density = size == 512 && count > capacity(size) ? 2.f : 1.f;
        const float fine = FINE / density;
        // Once the precision allowance consumes half a fine texel, keep the
        // fitted projection. It rounds around the view rather than world zero.
        if (glm::length(camera.eye) * ROUNDING >= .5f * fine) {
            history.blend = 0;
            set.decline = SunFallback::precision;
            return false;
        }
        if (history.rest) {
            --history.rest;
            history.blend = 0;
            set.decline = SunFallback::movingSun;
            return false;
        }
        // Each moving caster can dirty several levels. With more than two per
        // cascade, stay on the fitted maps until twelve consecutive quiet frames.
        unsigned movers = 0;
        for (size_t i = 0; i < states.size(); ++i) {
            const auto& state = states[i];
            if (state.visible && state.castsShadow && (state.moves || state.dynamic || i >= scene.deform.firstDraw) &&
                ++movers > 2 * options.cascades) {
                history.calm = 13;
                break;
            }
        }
        if (history.calm || history.start) {
            set.decline = history.calm ? SunFallback::movingCasters : SunFallback::warming;
            history.calm -= history.calm > 0;
            history.start -= history.start > 0;
            history.blend = 0;
            return false;
        }
        set.decline = SunFallback::capacity;
        const auto x = right(-sun), y = glm::cross(x, -sun);
        const auto forward = camera.forward, side = glm::normalize(glm::cross(forward, camera.up));
        const auto up = glm::cross(side, forward);
        const float pixel = 2 * camera.halfExtent().y / view.screen.y, step = FOOTPRINT * pixel / density;
        const float distance = options.sunDistance;
        const float reach = options.sunReach > 0 ? options.sunReach
            : distance * std::max(2.f, camera.halfExtent().x + camera.halfExtent().y + 1);
        const float middle = std::sqrt(distance * reach);
        const float interior = float(size - 2 * GUARD);
        // Preflight before gathering edits. On a miss the existing cascades still need those edits.
        struct Rectangle {
            int left, rightmost, bottom, top;
            unsigned nx, ny, first;
            float pitch;
        };
        std::array<Rectangle, LEVELS> grid{};
        const unsigned maps = options.cascades + (options.sunReach > 0 ? WIDE_MAPS : 0u);
        const unsigned roots = requirePages(count, options, sources);
        unsigned divisions = options.point || !options.lights.empty() ? options.divisions : 1;
        for (auto n : options.localDivisions)
            divisions = std::max(divisions, n);
        const auto stride = FACE + (divisions == 1 ? 0 : divisions * divisions);
        const auto words = HEADER + sources.size() + SOURCE * (1 + options.point + options.lights.size()) + roots * stride;
        if (words + FIRST + RECORD * LEVELS + 5 * count > MAX_BYTES / 4)
            return false;
        // The corners of each receiver slice bound its projection, including the blend.
        // Include all levels needed by receivers outside the camera too.
        unsigned requests = 0;
        for (unsigned index = LEVELS; index-- > 0;) {
            const bool wide = index >= NEAR_LEVELS, root = index == LEVELS - 1;
            const float pitch = wide ? (root ? 2.f : 1.f) : std::ldexp(fine, int(index));
            const float width = pitch * interior;
            const float from = index ? .45f * pitch / step : camera.nearClip;
            const float to = wide ? (root ? reach : middle) * 1.1f
                                  : index == NEAR_LEVELS - 1 ? distance : std::min(distance, pitch / step);
            if (!wide && from > to)
                continue;
            const auto limits = [&](glm::vec3 axis) {
                const float eye = glm::dot(axis, camera.eye), along = glm::dot(axis, forward);
                const float span = pixel * ((.5f * view.screen.x + 2) * std::abs(glm::dot(side, axis)) +
                                            (.5f * view.screen.y + 2) * std::abs(glm::dot(up, axis)));
                const float a = wide ? -to : std::min((along - span) * from, (along - span) * to);
                const float b = wide ? to : std::max((along + span) * from, (along + span) * to);
                const float first = std::floor((eye + a) / width), last = std::floor((eye + b) / width);
                if (!(first >= -0x1p21f && last < 0x1p21f && last >= first))
                    return std::pair{0, -1};
                return std::pair{int(first), int(last)};
            };
            const auto [left, rightmost] = limits(x);
            const auto [bottom, top] = limits(y);
            const unsigned nx = unsigned(rightmost - left + 1), ny = unsigned(top - bottom + 1);
            if (!nx || !ny || uint64_t(nx) * ny > count - requests)
                return false;
            grid[index] = {left, rightmost, bottom, top, nx, ny, requests, pitch};
            requests += nx * ny;
        }

        // Reserve all spotlight, cube and cascade roots. Optional lamp detail
        // competes for the remaining slots using the existing overlap priorities.
        if (requests + roots > count)
            return false;
        constexpr unsigned FADE_FRAMES = 8;
        // Invert the small resident array into the request rectangles once.
        std::array<unsigned, 256> oldSlots;
        oldSlots.fill(UINT32_MAX);
        unsigned resident = 0;
        for (const auto& slot : set.slots) {
            if (!slot.tile || !slot.key || ((slot.key >> 47) & 0x7fff) != viewId)
                continue;
            const auto& g = grid[slot.key >> 44 & 7];
            const auto coord = [](uint64_t word) { return int((word & 0x3fffff) ^ 0x200000) - 0x200000; };
            const int i = coord(slot.key >> 22), j = coord(slot.key);
            if (g.nx && i >= g.left && i <= g.rightmost && j >= g.bottom && j <= g.top) {
                oldSlots[g.first + unsigned(j - g.bottom) * g.nx + unsigned(i - g.left)] =
                    unsigned(&slot - set.slots.data());
                resident += slot.center == sun;
            }
        }
        if (resident * 4 < requests * 3 || (view.reset && resident + ADMIT < requests))
            history.blend = 0;
        const bool warming = history.blend < FADE_FRAMES;
        set.prepare(count, size, options, scene, instances, states, sources, light, point, {},
                    distance, view, &camera, viewId, readers, warming);
        if constexpr (!std::is_same_v<Detail, std::nullptr_t>)
            for (unsigned i = 0; i < set.objects.size(); ++i) {
                auto& obj = set.objects[i];
                auto tag = detail(i);
                if (std::exchange(obj.detailKey, tag) != tag && obj.caster)
                    set.edits.push_back({obj.bounds, i, obj.dynamic, false, true, true, obj.moves, obj.rests});
            }
        auto& table = set.table;
        // The conventional faces come first. Use them until the tile table is complete.
        const unsigned base = unsigned(table.size());
        const unsigned depths = base + FIRST + RECORD * LEVELS;
        table.resize(depths + 4 * count);
        const unsigned cascades = table[4];
        table[base] = DIRECTIONAL;
        table[base + 2] = 1;
        table[base + 4] = options.sunReach > 0 ? 3 : 1;
        const auto row = [&](unsigned offset, glm::vec4 value) {
            std::memcpy(table.data() + base + offset, &value, sizeof(value));
        };
        table[base + 5] = std::bit_cast<uint32_t>(step);
        table[base + 6] = std::bit_cast<uint32_t>(distance);
        table[base + 7] = std::bit_cast<uint32_t>(TEXEL_BIAS);
        row(8, {forward, -glm::dot(forward, camera.eye)});
        row(12, {x, glm::dot(x, camera.eye)});
        row(16, {y, glm::dot(y, camera.eye)});

        // A hit retains its depth transform. Only a miss needs a new depth span.
        glm::vec4 z{};
        bool measured = false;
        const auto newDepth = [&] {
            if (measured)
                return z;
            float low = 0, high = 0;
            const auto az = glm::abs(sun);
            for (const auto& obj : set.objects)
                if (obj.caster) {
                    const auto box = padded(obj);
                    const auto center = glm::dot(sun, box.center), radius = glm::dot(az, box.half);
                    low = std::min(low, center - radius);
                    high = std::max(high, center + radius);
                }
            low = 32 * std::floor((low - 1) / 32);
            high = 32 * std::ceil((high + 1) / 32);
            measured = true;
            return z = glm::vec4(sun, -low) / (high - low);
        };
        row(24, {middle, options.sunReach > 0 ? reach : -reach, fine, 1 / interior});
        for (auto& slot : set.slots)
            if (slot.tile && slot.key && bool(slot.key & OFFSCREEN) == set.offscreen)
                for (const auto& edit : set.edits)
                    if (edit.caster && edit.added && clips(slot, edit)) {
                        slot.key = 0;
                        ++set.info.evictions;
                        break;
                    }

        // Spend a spare cascade update on one new tile. Never charge the cut
        // itself twice. Order candidates by the screen area near the lens axis.
        unsigned room = ADMIT;
        if (warming) {
            unsigned reused = 0;
            for (const auto& page : std::span(set.pending).first(maps)) {
                const auto old = std::ranges::find(set.slots, page.key, &Slot::key);
                reused += old != set.slots.end() && old->matrix == page.matrix && !old->again;
            }
            room = std::min(room, reused);
        }
        struct Candidate { Page page; float score; };
        std::array<Candidate, 256> queue;
        unsigned queued = 0;
        std::array<bool, 256> deferred{};
        for (unsigned index = LEVELS; index-- > 0;) {
            const auto [left, rightmost, bottom, top, nx, ny, first, pitch] = grid[index];
            if (!nx)
                continue;
            const auto start = uint32_t(table.size());
            const unsigned address = base + FIRST + index * RECORD;
            table[address] = uint32_t(left);
            table[address + 1] = uint32_t(bottom);
            table[address + 2] = nx;
            table[address + 3] = ny;
            table[address + 4] = start;
            table.resize(start + nx * ny);
            const auto axisRow = [=](glm::vec3 axis, int cell) {
                return glm::vec4(axis * (2 / (pitch * size)), -(2.f * cell + 1) * (interior / size));
            };
            for (int j = bottom; j <= top; ++j)
                for (int i = left; i <= rightmost; ++i) {
                    const auto id = key(index, i, j, viewId);
                    const auto cell = unsigned(j - bottom) * nx + unsigned(i - left);
                    unsigned old = oldSlots[first + cell];
                    if (old != UINT32_MAX && set.slots[old].key != id)
                        old = UINT32_MAX;
                    const bool hit = old != UINT32_MAX && set.slots[old].center == sun;
                    const auto depth = hit ? glm::transpose(set.slots[old].matrix)[2] : newDepth();
                    const auto matrix = glm::transpose(glm::mat4(axisRow(x, i), axisRow(y, j), depth, glm::vec4(0, 0, 0, 1)));
                    Page page{id, start + cell, matrix, UINT32_MAX, old, sun, true};
                    if (!hit || set.slots[old].matrix != matrix) {
                        const float far = std::min(distance, pitch / step);
                        const float width = pitch * interior;
                        const auto center = camera.eye + forward * (.75f * far);
                        const float dx = glm::dot(center, x) / width - (float(i) + .5f);
                        const float dy = glm::dot(center, y) / width - (float(j) + .5f);
                        const float area = width / far;
                        queue[queued++] = {page, index >= NEAR_LEVELS ? 0.f : area * area / (1 + dx * dx + dy * dy)};
                    } else {
                        set.pending.push_back(page);
                    }
                }
        }
        if (queued > room)
            std::sort(queue.begin(), queue.begin() + queued,
                      [](const Candidate& a, const Candidate& b) { return a.score > b.score; });
        unsigned admitted = 0;
        for (unsigned i = 0; i < queued; ++i) {
            const auto& page = queue[i].page;
            if (room || (!warming && (page.key >> 44 & 7) == LEVELS - 1)) {
                if (room)
                    --room;
                ++admitted;
                set.pending.push_back(page);
            }
        }
        for (const auto& page : set.pending)
            if (page.tile && page.old != UINT32_MAX && set.slots[page.old].again) {
                if (room)
                    --room;
                else {
                    deferred[page.old] = true;
                    set.slots[page.old].again = false;
                }
            }
        if (table.size() > MAX_BYTES / 4)
            throw std::length_error("Shadow table budget exhausted");
        set.schedule(!ScrollAccess::forceFullRedrawForTest(), false, true);
        set.guards(base);
        for (const auto& change : set.changes)
            deferred[change.slot] = false;
        for (size_t i = 0; i < set.slots.size(); ++i) {
            set.slots[i].again |= deferred[i];
            row(depths - base + unsigned(i) * 4, glm::transpose(set.slots[i].matrix)[2]);
        }
        if (warming && queued == admitted)
            ++history.blend;
        if (history.blend) {
            table[1] = 0;
            table[4] = base;
            set.info.sunTiles = true;
            set.info.sunBlend = float(history.blend) / FADE_FRAMES;
            table[base + 20] = history.blend == FADE_FRAMES ? 0 : cascades;
            table[base + 21] = std::bit_cast<uint32_t>(set.info.sunBlend);
        }
        if (history.blend < FADE_FRAMES)
            set.info.sunFallback = SunFallback::warming;
        else
            set.info.sunCascades = false;
        set.info.requests += queued - admitted;
        set.info.fallbacks = set.info.requests - set.info.pages;
        return true;
    } catch (...) {
        set.reset();
        throw;
    }
};
} // namespace raysynapse::render::shadows::detail
