#include "map.hpp"
#include "notes.hpp"

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <numbers>
#include <stdexcept>
#include <system_error>
#include <utility>

namespace raysynapse::navigation {
namespace detail {
std::string number(double value) {
    char text[32];
    std::snprintf(text, sizeof text, "%.3g", value);
    return text;
}
namespace {
[[noreturn]] void refuse(const std::string& why) { throw std::invalid_argument("Navigation: " + why); }
bool finite(glm::vec3 p) { return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z) && std::abs(p.x) < 1e6f && std::abs(p.y) < 1e6f && std::abs(p.z) < 1e6f; }
// std::cos rounds differently between platforms.
double cosine(double x) {
    double term = 1, sum = 1;
    for (int i = 1; i < 14; ++i)
        term *= -x * x / ((2 * i - 1) * (2 * i)), sum += term;
    return sum;
}
// Rise of the steepest walkable ground over two cells, per metre of a cell.
double steepness(const Body& b) { return 2 * cosine(std::numbers::pi / 2 - double(b.slope)) / cosine(double(b.slope)); }
// All bodies share one size of cell, the smallest that any of them needs.
void measure(Settings& s, const Body& b, float& cell) {
    const auto positive = [](const char* name, float value, const char* unit) {
        if (!(value > 0) || !std::isfinite(value))
            refuse(std::string("Body::") + name + " is " + number(double(value)) + unit + ". It must be more than 0 and finite");
    };
    positive("radius", b.radius, " m"), positive("height", b.height, " m"), positive("step", b.step, " m");
    positive("runUp", b.runUp, " m/s"), positive("walking", b.walking, " m/s");
    if (!(b.crouched >= 0) || b.crouched > b.height)
        refuse("Body::crouched is " + number(double(b.crouched)) + " m. It can be from 0 to the height of " + number(double(b.height)) + " m");
    for (const auto& [name, metres] : {std::pair("jumpAcross", b.jumpAcross), std::pair("jumpDown", b.jumpDown), std::pair("jumpUp", b.jumpUp)})
        if (!(metres >= 0) || !std::isfinite(metres))
            refuse(std::string("Body::") + name + " is " + number(double(metres)) + " m. It must be 0 or more and finite");
    if (!(b.slope >= 0) || b.slope > 1.48f)
        refuse("Body::slope is " + number(double(b.slope)) + ". It is in radians, from 0 to 1.48, which is 85 degrees");
    float own = b.radius / 3;
    const double steep = steepness(b), most = s.rise > 0 ? (double(b.step) - double(s.rise)) / steep : double(b.step) / (steep + .5); // See the last check of recipeOf().
    if (most > 0)
        own = std::min(own, float(most * .99));
    cell = cell > 0 ? std::min(cell, own) : own;
}
Recipe recipeOf(const Settings& s, const Body& b) {
    for (const auto& [name, metres] : {std::pair("cell", s.cell), std::pair("rise", s.rise)})
        if (!(metres > 0) || !std::isfinite(metres))
            refuse(std::string("Settings::") + name + " is " + number(double(metres)) + " m. It must be more than 0 and finite, or 0 to choose it");
    if (s.tile < 16 || s.tile > 96)
        refuse("Settings::tile is " + std::to_string(s.tile) + ". It can be from 16 to 96 cells");
    if (!(s.smallest >= 0))
        refuse("Settings::smallest must be 0 or more");
    Recipe r;
    r.cell = s.cell, r.rise = s.rise, r.side = s.tile;
    const auto count = [](double cells) { return int(std::min(cells, 1e6)); }; // Beyond every limit below, and safe to convert.
    r.radius = count(std::ceil(double(b.radius) / double(s.cell) - 1e-3));
    r.height = count(std::ceil(double(b.height) / double(s.rise) - 1e-3));
    r.step = count(std::floor(double(b.step) / double(s.rise) + 1e-3));
    if (b.crouched > 0)
        r.low = std::max(count(std::ceil(double(b.crouched) / double(s.rise) - 1e-3)), 1);
    if (r.low == r.height)
        r.low = 0;
    if (r.radius < 2)
        refuse("Settings::cell is " + number(double(s.cell)) + " m. It can be up to half of the radius of the body, " + number(double(b.radius) / 2) + " m, so that separate floors stay apart");
    if (r.radius > 64 || r.height > 1000 || r.step < 1)
        refuse(r.step < 1 ? "Settings::rise is " + number(double(s.rise)) + " m. It can be up to Body::step, " + number(double(b.step)) + " m" : "Settings::cell is " + number(double(s.cell)) + " m and Settings::rise " + number(double(s.rise)) + " m, too small for the body with a radius of " + number(double(b.radius)) + " m and a height of " + number(double(b.height)) + " m, which can be up to 64 cells and 1000 voxels" + (s.others.empty() ? "" : ". Give the largest and the smallest body a map each"));
    if (r.low && r.height + r.step > 255)
        refuse("Settings::rise is " + number(double(s.rise)) + " m. A body of " + number(double(b.height)) + " m that crouches needs " + number((double(b.height) + double(b.step)) / 250) + " m or more");
    const double across = steepness(b) * double(s.cell) + double(s.rise);
    if (across > double(b.step) + 1e-4)
        refuse("Ground of " + number(double(b.slope) * 180 / std::numbers::pi) + " degrees rises " + number(across) + " m from one cell to the next but one, more than the step of " + number(double(b.step)) + " m, so it would have holes. Use a smaller Settings::cell, a higher step or a lower slope");
    r.steep = float(cosine(double(b.slope)));
    r.edge = r.radius + 3;
    if (std::max({b.jumpAcross, b.jumpDown, b.jumpUp}) > 0) {
        constexpr double tall = 8191; // Voxels in one column of a tile, RC_SPAN_MAX_HEIGHT. No jump goes further up or down.
        r.across = count(double(b.jumpAcross) / double(s.cell) + 1e-3), r.down = count(std::min(double(b.jumpDown) / double(s.rise) + 1e-3, tall)), r.up = count(std::min(double(b.jumpUp) / double(s.rise) + 1e-3, tall));
        r.run = b.runUp, r.walk = b.walking;
        // A jump from a ledge lands up to a metre away. The outline can be a cell from the ground at both ends.
        r.farthest = 2 * r.radius + std::max(r.across, count(std::min(1., double(b.jumpDown) / 2) / double(s.cell))) + 3;
        r.edge += r.farthest;
        if (r.edge > 200)
            refuse("A jump of " + number(double(b.jumpAcross)) + " m goes over " + std::to_string(r.across) + " cells. The maximum is about 180. Use a larger Settings::cell, or a Link for it");
    }
    r.outlineHeight = float(std::max(1, r.step / 2));
    r.smallest = count(double(s.smallest) / (double(s.cell) * double(s.cell)) + .5);
    return r;
}
std::vector<Recipe> recipesOf(Settings& s) {
    constexpr std::size_t most = std::numeric_limits<decltype(Who::body)>::max(); // Less than the 511 that the key of a tile has room for.
    static_assert(most <= mostSpaces);
    if (s.others.size() > most)
        refuse("Settings::others has " + std::to_string(s.others.size()) + " bodies. It can have up to " + std::to_string(most));
    float cell = 0;
    measure(s, s.body, cell);
    for (const auto& body : s.others)
        measure(s, body, cell);
    if (s.cell == 0)
        s.cell = cell;
    if (s.rise == 0)
        s.rise = s.cell / 2;
    std::vector<Recipe> out{recipeOf(s, s.body)};
    for (const auto& body : s.others)
        out.push_back(recipeOf(s, body));
    return out;
}
std::uint32_t nextMap() {
    static std::atomic<std::uint32_t> number = 0;
    return ++number;
}
} // namespace

// ---- Threads ----
Crew::Crew(unsigned count) {
#ifdef __EMSCRIPTEN__
    (void)count;
#else
    const auto run = [this] {
        std::unique_lock hold(lock);
        for (;;) {
            changed.wait(hold, [&] { return closing || !waiting.empty(); });
            if (closing)
                return;
            const auto work = std::move(waiting.front());
            waiting.pop_front();
            hold.unlock();
            work();
            hold.lock();
        }
    };
    try {
        threads.reserve(count); // Before the first one starts, since an exception later would end the program.
        for (unsigned i = 0; i < count; ++i)
            threads.emplace_back(run);
    } catch (const std::system_error&) {
        // The system has no more threads. Those that have started do the work, or the calling thread in help().
    }
#endif
}
Crew::~Crew() {
    {
        const std::scoped_lock hold(lock);
        closing = true;
    }
    changed.notify_all();
    for (auto& thread : threads)
        thread.join();
}
void Crew::add(std::function<void()> work) {
    {
        const std::scoped_lock hold(lock);
        waiting.push_back(std::move(work));
    }
    changed.notify_one();
}
bool Crew::help() {
    std::function<void()> work;
    {
        const std::scoped_lock hold(lock);
        if (waiting.empty())
            return false;
        work = std::move(waiting.front()), waiting.pop_front();
    }
    work();
    return true;
}

// ---- The world ----
World::World(const Settings& given) : settings(given), recipes(recipesOf(settings)), recipe(recipes[0]), id(nextMap()), crew(settings.threads) {
#ifndef __EMSCRIPTEN__
    if (crew.size() < settings.threads)
        problem("Only " + std::to_string(crew.size()) + " of " + std::to_string(settings.threads) + " worker threads could be started");
#endif
}

void checked(const World& world, const Who& who) {
    if (who.body >= world.recipes.size())
        refuse("Who::body is " + std::to_string(who.body) + ", and the last body of this map is " + std::to_string(world.recipes.size() - 1) + ". See Settings::others");
}
void World::problem(std::string text) {
    if (problems.size() < 100 && std::ranges::find(problems, text) == problems.end())
        problems.push_back(std::move(text));
}
void World::report() {
    std::string text;
    {
        const std::scoped_lock hold(scratchLock);
        text.swap(stopped);
    }
    if (!text.empty())
        problem(std::move(text));
}

void World::touch(glm::vec2 low, glm::vec2 high, std::uint32_t space_, const std::function<void(const Key&, Source&, bool)>& change) {
    for (std::uint32_t one = 0; one < recipes.size(); ++one) {
        const double more = (recipes[one].edge + 1) * double(recipe.cell), close = more - recipes[one].farthest * double(recipe.cell);
        const auto off = [&](int tile, float from, float to) { return tile < tileAt(double(from) - close) || tile > tileAt(double(to) + close); };
        for (int z = tileAt(double(low.y) - more); z <= tileAt(double(high.y) + more); ++z)
            for (int x = tileAt(double(low.x) - more); x <= tileAt(double(high.x) + more); ++x)
                if (const auto key = keyOf(x, z, space_, one); true)
                    change(key, sources[key], off(x, low.x, high.x) || off(z, low.y, high.y));
    }
}

void World::start(bool all) {
    if (!dirty.empty() && (all || batches.empty() || batches.back().due <= step + 8)) { // While building is behind, further changes are collected and built once.
        detail::sort(dirty);
        start(dirty, 0);
        dirty.clear();
    }
    // Jumps are built in portions of about five steps, one at a time, so that changes of the ground do not wait for long.
    while (dirty.empty() && !later.empty() && (all || (std::ranges::none_of(batches, [](const Batch& batch) { return batch.turn > 0; }) && (batches.empty() || step >= later.front().step + 60)))) {
        std::vector<Key> keys;
        std::map<Key, std::size_t> known;
        double cost = 0;
        std::uint64_t last = 0;
        while (!later.empty() && (all || cost < 5)) {
            const auto one = later.front();
            later.pop_front(), last = one.turn;
            const auto at = sources.find(one.key);
            if (at == sources.end() || at->second.waiting != Source::jumps || at->second.turn != one.turn)
                continue; // It is built with its ground.
            if (at->second.triangles.empty() && at->second.baked.empty()) { // There is no ground.
                at->second.waiting = Source::nothing;
                if (at->second.marks.empty())
                    sources.erase(at);
                continue;
            }
            keys.push_back(one.key), cost += costOf(one.key, at->second, known);
        }
        if (keys.empty() && batches.empty())
            took(last);
        else
            start(keys, last);
    }
}
void World::took(std::uint64_t turn_) {
    turnsDone = std::max(turnsDone, turn_);
    if (opensLater && turnsDone >= opensLater)
        opensLater = opensLast > turnsDone ? opensLast : 0, ++opened;
}
double World::costOf(const Key& key, const Source& source, std::map<Key, std::size_t>& known) const {
    // Estimate in steps of about a millisecond. It grows with the border of a wide body and with the number of polygons.
    const auto& own = recipes[bodyOf(key.first)];
    const double width = own.side + 2 * own.edge;
    const auto [polygons, fresh] = known.try_emplace(Key{inside(key.first), key.second});
    for (std::uint32_t body_ = 0; fresh && body_ < recipes.size(); ++body_) { // Maximum over all bodies, since they share the level.
        const auto slot = slotAt(key.second, inside(key.first) + int(body_) * spaceApart);
        polygons->second = std::max(polygons->second, slot == nobody || !slots[slot].tile ? 14 : slots[slot].tile->polygons.size());
    }
    return (.25 + .055 * double(polygons->second)) * width * width / 5776 + double(source.triangles.size()) / 8000;
}
void World::start(const std::vector<Key>& keys, std::uint64_t turn_) {
    Batch batch;
    batch.number = ++batchNumber, batch.turn = turn_;
    std::map<Key, std::size_t> known;
    double cost = 0;
    for (const auto& key : keys) {
        auto& source = sources[key];
        source.waiting = Source::nothing;
        std::vector<Triangle> triangles;
        triangles.reserve(source.triangles.size());
        for (const auto& [ground, index] : source.triangles)
            triangles.push_back(grounds.at(ground).triangles[index]);
        std::vector<Mark> stamps;
        for (const auto mark : source.marks)
            stamps.push_back(marks.at(mark).mark);
        cost += costOf(key, source, known);
        auto job = std::make_shared<Job>();
        job->x = key.second, job->z = key.first;
        job->builder = std::make_unique<Builder>(recipes[bodyOf(job->z)], inside(job->x), inside(job->z), std::move(triangles), std::move(stamps), source.baked);
        if (source.triangles.empty() && source.marks.empty() && source.baked.empty())
            sources.erase(key);
        batch.jobs.push_back(job);
        if (crew.size())
            crew.add([job] {
                while (!job->builder->step()) {}
                job->done = true;
            });
    }
    // Computed from the estimate and not from time, so that it is the same step on every computer.
    batch.due = std::max(step, batches.empty() ? 0 : batches.back().due) + std::uint64_t(std::ceil(cost));
    batches.push_back(std::move(batch));
}

void World::advance(bool all) {
    const bool more = newLinks;
    if (more && (batches.empty() || (!all && batches.front().due > step)))
        publish({});
    if (more)
        ++opened;
    using Clock = std::chrono::steady_clock;
    const auto until = Clock::now() + std::chrono::microseconds(1000);
    if (!crew.size())
        for (auto& batch : batches)
            for (auto& job : batch.jobs)
                while (!job->done && (all || batch.due <= step || Clock::now() < until))
                    job->done = job->builder->step();
    while (!batches.empty() && (all || batches.front().due <= step)) {
        std::vector<Laid> made;
        for (auto& job : batches.front().jobs) {
            while (!job->done)
                if (!crew.help())
                    std::this_thread::yield();
            if (auto tile = job->builder->result())
                made.push_back({std::move(tile), spaceOf(job->x), bodyOf(job->z)});
            else // What was there stays.
                problem("The ground of tile " + std::to_string(inside(job->x)) + ", " + std::to_string(inside(job->z)) + " around " + number((inside(job->x) + .5) * tileSize()) + ", " + number((inside(job->z) + .5) * tileSize()) + " could not be built: " + job->builder->why());
        }
        const auto number = batches.front().number, turn_ = batches.front().turn;
        batches.pop_front();
        publish(made);
        reached = number;
        if (opens && number >= opens)
            opens = 0, ++opened;
        took(turn_);
    }
    if (!recent.empty())
        std::erase_if(recent, [&](std::uint32_t ground) {
            const auto at = grounds.find(ground);
            return at == grounds.end() || (at->second.batch <= reached && at->second.turn <= turnsDone);
        });
}

// The tiles become ground, all in the same step.
void World::publish(std::span<const Laid> tiles) {
    if (tiles.empty() && !newLinks)
        return;
    std::vector<std::uint32_t> rings, turns;
    std::vector<std::uint32_t> again = loose, tied = std::exchange(loose, {}); // Polygons for blinds() and relabel().
    std::vector<Key> placed;
    for (const auto& tile : tiles) {
        placed.emplace_back(tile.z(), tile.x());
        for (const auto& [x, z] : {std::pair(0, 0), {-1, 0}, {1, 0}, {0, -1}, {0, 1}})
            if (const auto slot = slotAt(tile.x() + x, tile.z() + z); slot != nobody)
                for (std::uint32_t i = 0; i < slots[slot].polys.size(); ++i)
                    reopen(slot << 12 | i, again);
    }
    detail::sort(placed);
    for (const auto slot : jumpers(tiles))
        unleap(slot, again, tied);
    for (const auto& tile : tiles)
        place(tile);
    for (const auto& tile : tiles)
        for (int z = -2; z <= 2; ++z)
            for (int x = -2; x <= 2; ++x)
                if (const auto slot = slotAt(tile.x() + x, tile.z() + z); slot != nobody) {
                    if (std::abs(x) + std::abs(z) < 2)
                        rings.push_back(slot);
                    if (std::max(std::abs(x), std::abs(z)) < 2)
                        turns.push_back(slot);
                }
    const auto once = [](std::vector<std::uint32_t>& all) {
        detail::sort(all);
        all.erase(std::unique(all.begin(), all.end()), all.end());
    };
    once(rings), once(turns);
    for (const auto slot : rings)
        ring(slot);
    for (const auto slot : turns)
        turn(slot);
    for (const auto slot : jumpers(tiles))
        leap(slot, again, tied);
    anchor(placed, again, tied);
    std::vector<std::uint32_t> seeds;
    for (const auto slot : rings) {
        for (std::uint32_t i = 0; i < slots[slot].tile->pieces; ++i)
            seeds.push_back(slots[slot].firstPiece + i);
        for (std::uint32_t i = 0; i < slots[slot].polys.size(); ++i)
            again.push_back(slot << 12 | i);
    }
    for (const auto polygon : tied)
        if (there(polygon))
            seeds.push_back(poly(polygon).piece);
    relabel(seeds, true), relabel(seeds, false);
    blinds(std::move(again));
    newLinks = false, ++changes;
}

// Removes a tile, and frees its ranges of the long arrays.
void World::clear(std::uint32_t index) {
    auto& slot = slots[index];
    if (!slot.tile)
        return;
    leave(slot.sides);
    sideRanges.give(slot.firstSide, std::uint32_t(slot.sides.size())), besideRanges.give(slot.firstBeside, slot.besides), pieceRanges.give(slot.firstPiece, slot.tile->pieces);
    for (std::uint32_t i = 0; i < slot.tile->pieces; ++i)
        pieces[slot.firstPiece + i] = {};
    for (std::size_t kind = 0; kind < tilesOf.size(); ++kind)
        if (slot.kinds >> kind & 1 && !--tilesOf[kind])
            used &= ~(std::uint64_t(1) << kind);
    slot = {}, rows[index] = {};
}
void World::leave(std::span<const Side> sides) {
    for (const auto& side : sides)
        if (auto& corner = corners[side.vertex]; corner.walls -= side.to == nobody, !--corner.uses)
            vertices.erase(corner.key), freeCorners.push_back(side.vertex);
}

void World::place(const Laid& laid) {
    const auto& tile = laid.tile;
    auto index = slotAt(laid.x(), laid.z());
    if (tile->polygons.empty()) {
        if (index != nobody)
            clear(index), slots[index].version = changes + 1, freeSlots.push_back(index), places.erase(placeKey(laid.x(), laid.z()));
        return;
    }
    if (index == nobody) {
        if (!freeSlots.empty())
            index = freeSlots.back(), freeSlots.pop_back();
        else if (slots.size() >= (nobody >> 12)) // The number of a polygon has 20 bits for its tile.
            return problem("The map is full with " + std::to_string(slots.size()) + " tiles of all bodies, so further ground is left out. Use a larger Settings::tile, or a map for each body");
        else
            index = std::uint32_t(slots.size()), slots.emplace_back(), rows.emplace_back();
        places[placeKey(laid.x(), laid.z())] = index;
    }
    clear(index);
    auto& slot = slots[index];
    slot.firstPiece = pieceRanges.take(tile->pieces);
    if (pieces.size() < pieceRanges.end)
        pieces.resize(pieceRanges.end);
    slot.version = changes + 1;
    slot.x = laid.x(), slot.z = laid.z(), slot.space = laid.space, slot.body = laid.body;
    slot.originX = tile->x * tileSize(), slot.originZ = tile->z * tileSize(), slot.base = tile->base * double(recipe.rise);
    for (std::size_t i = 0; i < tile->polygons.size(); ++i) {
        const auto& from = tile->polygons[i];
        pieces[slot.firstPiece + from.piece].kind = from.area, pieces[slot.firstPiece + from.piece].door = from.door, pieces[slot.firstPiece + from.piece].slot = index;
        slot.kinds |= std::uint64_t(1) << from.area;
        for (int k = 0; k < from.count; ++k) {
            const auto across = from.beside[std::size_t(k)];
            if (across == wall || across < border)
                continue;
            const int side = across & 3;
            const auto a = tile->points[from.points[std::size_t(k)]], b = tile->points[from.points[std::size_t((k + 1) % from.count)]];
            const bool x = side & 1; // The edge runs along x.
            slot.borders[std::size_t(side)].push_back({x ? a.x : a.z, x ? b.x : b.z, double(a.y + tile->base), double(b.y + tile->base), std::uint16_t(i)});
        }
    }
    if (std::ranges::none_of(tilesOf, [](auto count) { return count > 0; }))
        used = 0;
    for (std::size_t kind = 0; kind < tilesOf.size(); ++kind)
        tilesOf[kind] += slot.kinds >> kind & 1;
    used |= slot.kinds;
    slot.tile = tile;
}

// The sides of all polygons, where those at the border are cut at every corner of the tile beside it.
void World::ring(std::uint32_t index) {
    auto& slot = slots[index];
    const auto& tile = *slot.tile;
    const auto& own = recipes[slot.body];
    std::array<const Slot*, 4> next{};
    std::array<std::uint32_t, 4> nextIndex{};
    for (int side = 0; side < 4; ++side) {
        nextIndex[std::size_t(side)] = slotAt(slot.x + (side == 0 ? -1 : side == 2), slot.z + (side == 3 ? -1 : side == 1));
        if (nextIndex[std::size_t(side)] != nobody)
            next[std::size_t(side)] = &slots[nextIndex[std::size_t(side)]];
        slot.alone = std::uint8_t((slot.alone & ~(1 << side)) | (next[std::size_t(side)] ? 0 : 1 << side));
    }
    const auto old = std::exchange(slot.sides, {});
    slot.polys.assign(tile.polygons.size(), {}), slot.sides.reserve(old.size());
    const auto add = [&](int x, int z, double y, std::uint32_t to) {
        Side s;
        s.y = float((y - .5) * double(recipe.rise));
        const auto gx = std::int64_t(tile.x) * recipe.side + x, gz = std::int64_t(tile.z) * recipe.side + z; // Equal in both tiles at a border.
        s.at = {float(double(gx) * double(recipe.cell)), float(double(gz) * double(recipe.cell))}, s.to = to;
        const auto key = ((std::uint64_t(gx) & 0xffffff) << 40 | (std::uint64_t(gz) & 0xffffff) << 16 | (std::uint64_t(std::int64_t(std::floor(y / own.height))) & 0xffff)) ^ (slot.space | slot.body << 16) * 0x9e3779b97f4a7c15ull;
        const auto [at, first] = vertices.try_emplace(key, freeCorners.empty() ? std::uint32_t(corners.size()) : freeCorners.back());
        if (first && freeCorners.empty())
            corners.emplace_back();
        else if (first)
            freeCorners.pop_back();
        auto& corner = corners[at->second];
        corner.key = key, ++corner.uses, corner.walls += to == nobody, s.vertex = at->second & 0x1fffffff;
        slot.sides.push_back(s);
    };
    struct Cut {
        int from, to;
        double y;
        std::uint32_t polygon;
    };
    std::vector<Cut> cuts;
    for (std::size_t i = 0; i < tile.polygons.size(); ++i) {
        const auto& from = tile.polygons[i];
        auto& poly = slot.polys[i];
        poly.first = std::uint32_t(slot.sides.size()), poly.kind = from.area, poly.door = from.door, poly.piece = slot.firstPiece + from.piece;
        poly.low = glm::vec2(1e9f), poly.high = glm::vec2(-1e9f), poly.bottom = 1e9f, poly.top = -1e9f;
        const auto range = [&](float y) { poly.bottom = std::min(poly.bottom, y), poly.top = std::max(poly.top, y); };
        for (std::uint32_t k = 0; k < from.extras; ++k)
            range(float(slot.base + double(tile.extras[from.firstExtra + k].y)));
        for (int k = 0; k < from.count; ++k) {
            const auto a = tile.points[from.points[std::size_t(k)]], b = tile.points[from.points[std::size_t((k + 1) % from.count)]];
            const auto across = from.beside[std::size_t(k)];
            range(float(slot.base + (a.y - .5) * double(recipe.rise)));
            if (across < border || across == wall || !next[across & 3]) {
                add(a.x, a.z, a.y + tile.base, across < border ? index << 12 | across : nobody);
                continue;
            }
            const int side = across & 3;
            const bool x = side & 1;
            const int start = x ? a.x : a.z, end = x ? b.x : b.z, way = end > start ? 1 : -1;
            const auto heightAt = [](int first, int last, double yFirst, double yLast, int at) { return yFirst + (yLast - yFirst) * double(at - first) / double(last - first); };
            cuts.clear();
            for (const auto& other : next[std::size_t(side)]->borders[std::size_t((side + 2) % 4)]) { // It runs the other way.
                const int first = way > 0 ? std::max(start, other.to) : std::min(start, other.to), last = way > 0 ? std::min(end, other.from) : std::max(end, other.from);
                if ((last - first) * way <= 0)
                    continue;
                double y = 0, apart = 0;
                for (const int at : {last, first}) {
                    const double mine = heightAt(start, end, a.y + tile.base, b.y + tile.base, at), theirs = heightAt(other.from, other.to, other.yFrom, other.yTo, at);
                    apart = std::max(apart, std::abs(mine - theirs)), y = std::min(mine, theirs);
                }
                if (apart <= own.step) // As inside a tile.
                    cuts.push_back({first, last, y, nextIndex[std::size_t(side)] << 12 | other.polygon});
            }
            detail::sort(cuts, [&](const Cut& p, const Cut& q) { return p.from != q.from ? (q.from - p.from) * way > 0 : p.polygon < q.polygon; });
            int at = start;
            const auto put = [&](int here, double y, std::uint32_t to) { add(x ? here : a.x, x ? a.z : here, y, to); };
            for (const auto& cut : cuts) {
                if ((cut.from - at) * way < 0)
                    continue; // Two floors within one step.
                if (cut.from != at)
                    put(at, heightAt(start, end, a.y + tile.base, b.y + tile.base, at), nobody);
                put(cut.from, cut.y, cut.polygon), at = cut.to;
            }
            if (at != end)
                put(at, heightAt(start, end, a.y + tile.base, b.y + tile.base, at), nobody);
        }
        poly.count = std::uint16_t(slot.sides.size() - poly.first);
        for (std::uint32_t k = poly.first; k < slot.sides.size(); ++k)
            slot.sides[k].length = length(slot.sides[k + 1 < slot.sides.size() ? k + 1 : poly.first].at - slot.sides[k].at), poly.low = glm::min(poly.low, slot.sides[k].at), poly.high = glm::max(poly.high, slot.sides[k].at);
    }
    leave(old);
    for (const auto* all : {&slot.outs, &slot.ins})
        for (const auto& [polygon, leap_] : *all)
            slot.polys[polygon].leaps = true;
    const auto count = std::uint32_t(slot.sides.size());
    if (sideRanges.size(count) != sideRanges.size(std::uint32_t(old.size())))
        sideRanges.give(slot.firstSide, std::uint32_t(old.size())), slot.firstSide = sideRanges.take(count);
    rows[index] = {slot.polys.data(), slot.sides.data()};
    // Which pieces touch.
    std::vector<std::pair<std::uint32_t, std::uint32_t>> pairs;
    for (const auto& p : slot.polys)
        for (std::uint32_t k = p.first; k < p.first + p.count; ++k)
            if (const auto to = slot.sides[k].to; to != nobody) {
                const auto& other = slots[to >> 12];
                if (const auto piece = other.firstPiece + other.tile->polygons[to & 0xfff].piece; piece != p.piece)
                    pairs.emplace_back(p.piece, piece);
            }
    detail::sort(pairs);
    pairs.erase(std::unique(pairs.begin(), pairs.end()), pairs.end());
    besideRanges.give(slot.firstBeside, slot.besides);
    slot.besides = std::uint32_t(pairs.size()), slot.firstBeside = besideRanges.take(slot.besides);
    if (beside.size() < besideRanges.end)
        beside.resize(besideRanges.end);
    for (std::uint32_t i = 0; i < tile.pieces; ++i)
        pieces[slot.firstPiece + i].count = 0;
    for (std::uint32_t i = 0; i < pairs.size(); ++i) {
        if (!pieces[pairs[i].first].count++)
            pieces[pairs[i].first].first = slot.firstBeside + i;
        beside[slot.firstBeside + i] = pairs[i].second;
    }
}

// Marks the corners that a path can bend around, where more than half of the circle around them is ground. Also marks those
// where walls or restricted ground can separate two polygons, so that a distance to the corner is not valid for both.
void World::turn(std::uint32_t index) {
    auto& slot = slots[index];
    for (std::uint32_t i = 0; i < slot.polys.size(); ++i) {
        const auto own = index << 12 | i;
        const auto mine = sides(own);
        for (std::size_t k = 0; k < mine.size(); ++k) {
            const auto here = mine[k].at;
            const auto differ = [&](std::uint32_t a, std::uint32_t b) { return poly(a).kind != poly(b).kind || poly(a).door != poly(b).door; };
            bool round = false;
            int others = 0;
            // To the right around the corner until a wall.
            auto polygon = own;
            std::size_t side = k;
            int steps = 0;
            for (; steps < 64; ++steps) {
                const auto to = sides(polygon)[side].to;
                if (to == nobody)
                    break;
                const auto theirs = sides(to);
                std::size_t j = 0;
                while (j < theirs.size() && !(theirs[j].to == polygon && theirs[(j + 1) % theirs.size()].at == here))
                    ++j;
                if (j == theirs.size()) { // They do not meet here.
                    steps = 64;
                    break;
                }
                others += differ(polygon, to), polygon = to, side = (j + 1) % theirs.size();
                if (polygon == own && side == k) {
                    round = true;
                    break;
                }
            }
            const bool apart = steps >= 64;
            bool corner = apart;
            const bool other = others;
            if (!round && !apart) { // From that wall to the left, until the other one.
                const auto first = sides(polygon)[(side + 1) % sides(polygon).size()].at - here;
                others = 2;
                for (steps = 0; steps < 64; ++steps) {
                    const auto all = sides(polygon);
                    const auto before = (side + all.size() - 1) % all.size();
                    const auto edge = all[before].at - here;
                    const float turned = cross(first, edge);
                    corner |= turned < 0 || (turned == 0 && dot(first, edge) > 0);
                    const auto to = all[before].to;
                    if (to == nobody)
                        break;
                    const auto theirs = sides(to);
                    std::size_t j = 0;
                    while (j < theirs.size() && !(theirs[j].to == polygon && theirs[j].at == here))
                        ++j;
                    if (j == theirs.size())
                        break;
                    others += differ(polygon, to), polygon = to, side = j;
                }
            }
            auto& mark = slot.sides[slot.polys[i].first + k];
            mark.corner = corner ? 1u : other ? 2u : 0u, mark.split = apart || others > 3 || corners[mark.vertex].walls > 1;
        }
    }
}
} // namespace detail

using namespace detail;

// ---- Shapes ----
Shape box(glm::vec3 size) {
    if (!finite(size) || !(size.x > 0 && size.y > 0 && size.z > 0))
        refuse("A box needs a size of more than 0");
    Shape out;
    for (int i = 0; i < 8; ++i)
        out.points.push_back(size * .5f * glm::vec3(i & 1 ? 1 : -1, i & 2 ? 1 : -1, i & 4 ? 1 : -1));
    return out;
}
Shape cylinder(float height, float radius) {
    if (!(height > 0 && radius > 0 && height < 1e6f && radius < 1e6f))
        refuse("A cylinder needs a height and a radius of more than 0");
    return {{}, radius, height};
}
Shape hull(std::span<const glm::vec3> points) {
    if (points.size() < 3 || !std::ranges::all_of(points, finite))
        refuse("A hull needs three or more points, all of them finite");
    return {{points.begin(), points.end()}, 0, 0};
}
const char* name(Is is) { return is == Is::complete ? "complete" : is == Is::ends ? "ends" : is == Is::notLoaded ? "not loaded" : "none"; }

namespace {
Mark markOf(const Shape& shape, const Pose& pose) {
    const float turned = pose.turn.w * pose.turn.w + pose.turn.x * pose.turn.x + pose.turn.y * pose.turn.y + pose.turn.z * pose.turn.z;
    if (!finite(pose.at) || !(std::abs(turned - 1) < 1e-3f))
        refuse("Pose::at must be a finite position within 1,000 km of the origin, and Pose::turn a unit quaternion");
    Mark out;
    auto points = shape.points;
    if (points.empty()) {
        if (!(shape.radius > 0 && shape.height > 0))
            refuse("The shape is empty. Make one with box(), cylinder() or hull()");
        const auto up = pose.turn * glm::vec3(0, 1, 0);
        if (std::abs(up.y) > .9999f) {
            out.centre = flat(pose.at), out.radius = shape.radius;
            out.low = pose.at.y - shape.height / 2, out.high = pose.at.y + shape.height / 2;
            return out;
        }
        constexpr float circle[8][2]{{1.0823922f, 0}, {.76536686f, .76536686f}, {0, 1.0823922f}, {-.76536686f, .76536686f}, {-1.0823922f, 0}, {-.76536686f, -.76536686f}, {0, -1.0823922f}, {.76536686f, -.76536686f}};
        for (const auto& p : circle) // Lying or leaning.
            for (const float end : {-.5f, .5f})
                points.emplace_back(p[0] * shape.radius, end * shape.height, p[1] * shape.radius);
    }
    std::vector<glm::vec2> ground;
    out.low = 1e9f, out.high = -1e9f;
    for (const auto p : points) {
        const auto at = pose.at + pose.turn * p;
        ground.push_back(flat(at)), out.low = std::min(out.low, at.y), out.high = std::max(out.high, at.y);
    }
    const auto less = [](glm::vec2 a, glm::vec2 b) { return a.x != b.x ? a.x < b.x : a.y < b.y; };
    detail::sort(ground, less);
    std::vector<glm::vec2> hull; // Its outline from above.
    for (int half = 0; half < 2; ++half) {
        const auto start = hull.size();
        for (const auto p : ground) {
            while (hull.size() >= start + 2 && cross(hull.back() - hull[hull.size() - 2], p - hull.back()) <= 0)
                hull.pop_back();
            hull.push_back(p);
        }
        hull.pop_back();
        std::ranges::reverse(ground);
    }
    if (hull.size() < 3)
        refuse("The shape has no area in x and z at this pose");
    out.outline = std::move(hull);
    return out;
}
std::pair<glm::vec2, glm::vec2> around(const Mark& mark) {
    if (mark.outline.empty())
        return {mark.centre - mark.radius, mark.centre + mark.radius};
    auto low = mark.outline[0], high = low;
    for (const auto p : mark.outline)
        low = glm::min(low, p), high = glm::max(high, p);
    return {low, high};
}
// What a message says of something that lies beyond World::range(). Empty within it.
std::string tooFar(const World& w, glm::vec2 low, glm::vec2 high) {
    const double most = w.range(), off = double(std::max({-low.x, -low.y, high.x, high.y}));
    if (off <= most)
        return {};
    char text[32]; // All digits, since both numbers can be close.
    std::snprintf(text, sizeof text, "%.0f", std::ceil(off));
    return " is up to " + std::string(text) + " m from the origin in x or z. The maximum is " + std::to_string(int(most)) + " m" + (most < 1e6 ? " with tiles of " + number(w.tileSize()) + " m. Use a larger Settings::cell or Settings::tile" : "");
}
Mark markOf(const World& w, const Shape& shape, const Pose& pose) {
    auto mark = markOf(shape, pose);
    const auto [low, high] = around(mark);
    if (const auto text = tooFar(w, low, high); !text.empty())
        refuse("The shape" + text);
    return mark;
}
constexpr std::size_t streamed = 3; // Tiles per update, and more when many wait.
constexpr std::uint32_t passing = 0x80000000; // Numbers from here on belong to obstacles that are not saved.
// Returns the turn from which its jumps are up to date, or 0 if they are built with the ground.
std::uint64_t soil(World& w, const Key& key, Source& source, bool far = false) {
    if (far && source.waiting == Source::nothing)
        source.waiting = Source::jumps, source.turn = ++w.lastTurn, w.later.push_back({key, source.turn, w.step});
    else if (!far && source.waiting != Source::ground)
        source.waiting = Source::ground, w.dirty.push_back(key);
    return source.waiting == Source::jumps ? source.turn : 0;
}
// A better route can exist once the change is built.
void opening(World& w) {
    w.opens = w.batchNumber + 1;
    if (w.lastTurn > w.turnsDone)
        w.opensLast = w.lastTurn, w.opensLater = w.opensLater ? w.opensLater : w.lastTurn;
}
std::uint32_t put(World& w, Mark mark, char what, std::uint32_t number, std::uint32_t keys, std::uint32_t space) {
    const auto [low, high] = around(mark);
    std::uint64_t turn = 0;
    w.touch(low, high, space, [&](const Key& key, Source& source, bool far) { // By number, so that the same one lies on top after a load.
        source.marks.insert(std::ranges::upper_bound(source.marks, number), number), turn = std::max(turn, soil(w, key, source, far));
    });
    ++w.edits;
    auto& data = w.marks[number];
    data.mark = std::move(mark), data.number = number, data.space = space, data.what = what, data.keys = keys, data.batch = w.batchNumber + 1, data.turn = turn;
    return number;
}
void lift(World& w, std::uint32_t number, std::uint32_t map, char what) {
    if (!number)
        return;
    const auto at = w.marks.find(number);
    if (map != w.id || at == w.marks.end() || at->second.what != what)
        return w.problem(std::string("remove() was given ") + (what == 'o' ? "an obstacle" : what == 'z' ? "a zone" : "a door") + (map != w.id && map ? " of another map" : " that is not in the map"));
    const auto [low, high] = around(at->second.mark);
    const auto space = at->second.space;
    w.marks.erase(at), ++w.edits;
    if (what == 'd' && !std::exchange(w.locks[number], {}).open) // Its ground is there already.
        ++w.changes, ++w.opened;
    w.touch(low, high, space, [&](const Key& key, Source& source, bool far) { std::erase(source.marks, number), soil(w, key, source, far); });
    opening(w);
}
} // namespace

// ---- The map ----
Map::Map(const Settings& settings) : world(std::make_unique<World>(settings)) {}
Map::~Map() = default;
Map::Map(Map&&) noexcept = default;
Map& Map::operator=(Map&&) noexcept = default;

Ground Map::add(const Triangles& triangles, const Pose& pose, float scale, Platform on) {
    auto& w = *world;
    const auto space = w.indexOf(on, "add");
    if (space == nobody)
        return {};
    const auto count = triangles.indices.empty() ? triangles.points.size() : triangles.indices.size();
    if (count % 3 || !count)
        refuse("add() needs three corners for each triangle, and got " + std::to_string(count));
    if (triangles.kind >= kinds)
        refuse("The kind of ground is " + std::to_string(triangles.kind) + ". It can be from 0 to " + std::to_string(kinds - 1));
    if (!(scale > 0) || !finite(pose.at))
        refuse("add() needs a pose with a finite position, and a scale of more than 0");
    GroundData data;
    data.space = space, data.triangles.reserve(count / 3);
    for (std::size_t i = 0; i < count; i += 3) {
        Triangle t;
        t.area = triangles.walkable ? std::uint8_t(triangles.kind + 1) : 0;
        for (std::size_t k = 0; k < 3; ++k) {
            const auto index = triangles.indices.empty() ? i + k : std::size_t(triangles.indices[i + k]);
            if (index >= triangles.points.size())
                refuse("Triangle " + std::to_string(i / 3) + " uses point " + std::to_string(index) + ", and there are " + std::to_string(triangles.points.size()));
            t.points[k] = pose.at + pose.turn * (triangles.points[index] * scale);
            if (!finite(t.points[k]))
                refuse("Point " + std::to_string(index) + " is not a number, or more than 1,000 km away");
            if (const auto text = tooFar(w, flat(t.points[k]), flat(t.points[k])); !text.empty())
                refuse("Point " + std::to_string(index) + text);
        }
        data.triangles.push_back(t);
    }
    const auto number = ++w.numbers;
    std::uint32_t index = 0;
    data.low = glm::vec3(1e9f), data.high = glm::vec3(-1e9f);
    for (const auto& t : data.triangles) {
        const auto [a, b, c] = t.points;
        data.low = glm::min(data.low, glm::min(a, glm::min(b, c))), data.high = glm::max(data.high, glm::max(a, glm::max(b, c)));
        w.touch(flat(glm::min(a, glm::min(b, c))), flat(glm::max(a, glm::max(b, c))), space, [&](const Key& key, Source& source, bool far) { source.triangles.emplace_back(number, index), data.turn = std::max(data.turn, soil(w, key, source, far)); });
        ++index;
    }
    data.batch = w.batchNumber + 1;
    w.grounds.emplace(number, std::move(data)), w.recent.push_back(number), ++w.edits;
    opening(w);
    return {number, w.id};
}
void Map::remove(Ground ground) {
    auto& w = *world;
    if (!ground)
        return;
    if (ground.map != w.id || !w.grounds.contains(ground.number))
        return w.problem(std::string("remove() was given ground") + (ground.map != w.id && ground.map ? " of another map" : " that is not in the map"));
    for (auto& [key, source] : w.sources)
        if (std::erase_if(source.triangles, [&](const auto& one) { return one.first == ground.number; }))
            soil(w, key, source);
    w.grounds.erase(ground.number), ++w.edits;
}
void Map::update() {
    ++world->step;
    world->start(false);
    world->advance(false);
    if (!world->running || ++world->paused > 10)
        world->paused = 0, world->stream(streamed + world->coming.size() / 64);
    world->serve();
    for (auto* one : world->followers)
        one->follow(false);
    world->report();
}
void Map::finish() {
    world->stream(~std::size_t(0));
    world->start(true);
    world->advance(true);
    for (auto* one : world->followers)
        one->follow(true);
    world->report();
}

Obstacle Map::block(const Shape& shape, const Pose& pose, bool saved, Platform on) {
    const auto space = world->indexOf(on, "block");
    if (space == nobody)
        return {};
    auto mark = markOf(*world, shape, pose);
    return {put(*world, std::move(mark), 'o', saved ? 0x10000 + ++world->numbers : passing + ++world->passed, 0, space), world->id};
}
Obstacle Map::settle(const Shape& shape, const Pose& pose) {
    try {
        return block(shape, pose, false);
    } catch (const std::invalid_argument& error) {
        world->problem(std::string("A body at rest is no obstacle. ") + error.what());
        return {};
    }
}
void Map::remove(Obstacle obstacle) { lift(*world, obstacle.number, obstacle.map, 'o'); }
Zone Map::mark(const Shape& shape, const Pose& pose, std::uint8_t kind, Platform on) {
    if (kind >= kinds)
        refuse("The kind of ground is " + std::to_string(kind) + ". It can be from 0 to " + std::to_string(kinds - 1));
    const auto space = world->indexOf(on, "mark");
    if (space == nobody)
        return {};
    auto mark = markOf(*world, shape, pose);
    mark.area = std::uint8_t(kind + 1);
    return {put(*world, std::move(mark), 'z', 0x10000 + ++world->numbers, 0, space), world->id};
}
void Map::remove(Zone zone) { lift(*world, zone.number, zone.map, 'z'); }
Door Map::door(const Shape& shape, const Pose& pose, std::uint32_t keys, Platform on) {
    if (world->doors >= 0xffff)
        refuse("A map can have 65,535 doors");
    const auto space = world->indexOf(on, "door");
    if (space == nobody)
        return {};
    auto mark = markOf(*world, shape, pose);
    mark.door = std::uint16_t(++world->doors);
    world->locks.push_back({keys, false});
    return {put(*world, std::move(mark), 'd', world->doors, keys, space), world->id};
}
void Map::open(Door door, bool open) {
    const auto at = world->marks.find(door.number);
    if (door.map != world->id || at == world->marks.end() || at->second.what != 'd')
        return world->problem("open() was given a door that is not in the map");
    if (std::exchange(world->locks[door.number].open, open) != open)
        ++world->changes, ++world->edits, world->opened += open;
}
bool Map::isOpen(Door door) const {
    const auto at = world->marks.find(door.number);
    return door.map == world->id && at != world->marks.end() && at->second.what == 'd' && world->locks[door.number].open;
}
void Map::remove(Door door) { lift(*world, door.number, door.map, 'd'); }

Link Map::link(const LinkSettings& settings) {
    if (!finite(settings.from) || !finite(settings.to))
        refuse("LinkSettings::from and to must be finite positions within 1,000 km of the origin");
    if (!(settings.seconds >= 0) || !std::isfinite(settings.seconds) || !(settings.reach > 0) || !std::isfinite(settings.reach) || settings.kind > 31 || !settings.room)
        refuse("A link needs seconds of 0 or more, a reach of more than 0, a kind below 32 and room for one or more");
    if (!(settings.gap >= 0) || !(settings.wait >= 0) || !std::isfinite(settings.wait))
        refuse("LinkSettings::gap and wait must be 0 or more");
    if (world->indexOf(settings.fromOn, "link") == nobody || world->indexOf(settings.toOn, "link") == nobody)
        return {};
    const auto number = ++world->linkNumbers;
    world->links[number].set = settings, world->newLinks = true;
    return {number, world->id};
}
void Map::open(Link link, bool open) {
    const auto at = world->links.find(link.number);
    if (link.map != world->id || at == world->links.end())
        return world->problem("open() was given a link that is not in the map");
    if (std::exchange(at->second.open, open) != open)
        ++world->changes, world->opened += open;
}
void Map::remove(Link link) {
    if (!link)
        return;
    if (link.map != world->id || !world->links.contains(link.number))
        return world->problem("remove() was given a link that is not in the map");
    const auto& data = world->links.at(link.number);
    for (const auto& one : data.anchors)
        if (one.from != nobody)
            world->loose.push_back(one.from), world->loose.push_back(one.to);
    for (auto* all : {&world->ends, &world->arrivals})
        std::erase_if(*all, [&](const End& end) { return end.link == link.number; });
    world->links.erase(link.number), world->newLinks = true;
}

// ---- Platforms ----
namespace {
void drive(Space& space, const Pose& pose) {
    const auto& t = pose.turn;
    if (!finite(pose.at) || !(std::abs(t.w * t.w + t.x * t.x + t.y * t.y + t.z * t.z - 1) < 1e-3f))
        refuse("Pose::at must be a finite position within 1,000 km of the origin, and Pose::turn a unit quaternion");
    space.at = pose.at, space.turn = t;
}
std::uint32_t settleSpace(World& w, std::uint32_t number, const Pose& pose) {
    auto free = std::ranges::find(w.spaces, false, &Space::used);
    if (free == w.spaces.end() && w.spaces.size() > mostSpaces)
        refuse("A map can have " + std::to_string(mostSpaces) + " platforms at once");
    Space made{number, true, {}, {1, 0, 0, 0}};
    drive(made, pose);
    if (free == w.spaces.end())
        free = w.spaces.insert(free, made);
    else
        *free = made;
    return std::uint32_t(free - w.spaces.begin());
}
} // namespace
Platform Map::platform(const Pose& pose) {
    (void)settleSpace(*world, world->platforms + 1, pose);
    return {++world->platforms, world->id};
}
void Map::drive(Platform platform, const Pose& pose) {
    if (const auto index = world->indexOf(platform, "drive"); index && index != nobody)
        navigation::drive(world->spaces[index], pose);
}
Pose Map::pose(Platform platform) const {
    const auto index = platform.map == world->id ? world->indexOf(platform.number) : nobody;
    return index == nobody ? Pose{} : Pose{world->spaces[index].at, world->spaces[index].turn};
}
void Map::remove(Platform platform) {
    auto& w = *world;
    if (!platform)
        return;
    const auto index = w.indexOf(platform, "remove");
    if (index == nobody)
        return;
    std::vector<std::uint32_t> gone;
    for (const auto& [number, link] : w.links)
        if (link.set.fromOn == platform || link.set.toOn == platform)
            gone.push_back(number);
    for (const auto number : gone)
        remove(Link{number, w.id});
    gone.clear();
    for (const auto& [number, mark] : w.marks)
        if (mark.space == index)
            gone.push_back(number);
    for (const auto number : gone)
        lift(w, number, w.id, w.marks.at(number).what);
    std::vector<Key> keys;
    std::vector<Laid> tiles;
    for (const auto& [key, source] : w.sources)
        if (spaceOf(key.second) == index) {
            auto none = std::make_shared<Tile>();
            none->x = inside(key.second), none->z = inside(key.first);
            keys.push_back(key), tiles.push_back({std::move(none), index, bodyOf(key.first)});
        }
    for (const auto& key : keys)
        w.sources.erase(key), std::erase(w.dirty, key), std::erase_if(w.later, [&](const auto& one) { return one.key == key; });
    std::erase_if(w.grounds, [&](const auto& one) { return one.second.space == index; });
    w.bring(tiles);
    w.spaces[index] = {}, ++w.lost;
}
glm::vec3 Map::now(const Corner& corner) const {
    const auto index = corner.on.map == world->id ? world->indexOf(corner.on.number) : nobody;
    return !corner.on || index == nobody ? corner.at : World::outOf(world->spaces[index], corner.local);
}
std::uint32_t World::indexOf(std::uint32_t number_) const {
    if (!number_)
        return 0;
    const auto at = std::ranges::find(spaces, number_, &Space::number);
    return at == spaces.end() ? nobody : std::uint32_t(at - spaces.begin());
}
std::uint32_t World::indexOf(Platform platform, const char* what) {
    if (!platform)
        return 0;
    const auto index = platform.map == id ? indexOf(platform.number) : nobody;
    if (index == nobody)
        problem(std::string(what) + "() was given a platform " + (platform.map != id ? "of another map" : "that is not in the map"));
    return index;
}
bool World::together(const LinkData& link, std::uint32_t body_) const {
    const auto& on = link.of(body_);
    return on.startIn == on.endIn || between({on.start, on.startIn}, {on.end, on.endIn}) <= link.set.gap;
}
void World::show(Path& path) const {
    if (spaces.size() > 1)
        for (auto& corner : path.corners)
            if (corner.on)
                if (const auto index = indexOf(corner.on.number); index != nobody)
                    corner.at = outOf(spaces[index], corner.local);
}

const Settings& Map::settings() const { return world->settings; }
std::uint32_t Map::id() const { return world->id; }
Stats Map::stats() const {
    Stats out;
    out.step = world->step, out.searched = world->searched, out.waiting = unsigned(world->dirty.size() + world->later.size() + world->coming.size());
    for (const auto& batch : world->batches)
        out.waiting += unsigned(batch.jobs.size());
    const std::scoped_lock hold(world->scratchLock);
    if (world->countedAt == world->changes)
        return out.tiles = world->counted.tiles, out.polygons = world->counted.polygons, out.jumps = world->counted.jumps, out.bytes = world->counted.bytes, out.islands = world->counted.islands, out;
    for (const auto& slot : world->slots)
        if (slot.tile)
            ++out.tiles, out.polygons += unsigned(slot.polys.size()), out.jumps += unsigned(slot.made.size()), out.bytes += slot.made.size() * (sizeof(Leap) + 36) + slot.tile->jumps.capacity() * sizeof(Jump) + slot.sides.capacity() * sizeof(Side) + slot.polys.capacity() * sizeof(Poly) + slot.tile->points.capacity() * sizeof(Point) + slot.tile->polygons.capacity() * sizeof(Polygon) + slot.tile->extras.capacity() * sizeof(glm::vec3) + slot.tile->triangles.capacity() * 4;
    std::vector<std::uint32_t> all;
    for (const auto& piece : world->pieces)
        if (piece.island)
            all.push_back(piece.island);
    detail::sort(all);
    out.islands = unsigned(std::unique(all.begin(), all.end()) - all.begin());
    world->counted = out, world->countedAt = world->changes;
    return out;
}
std::span<const std::string> Map::problems() const { return world->problems; }

// ---- Saved games ----
namespace {
constexpr std::uint32_t mapSave = 0x324d4e52; // RNM2
void note(Notes& n, MarkData& data, bool& open) {
    auto& m = data.mark;
    n(data.number, data.space, data.what, data.keys, open, m.centre, m.radius, m.low, m.high, m.area, m.door);
    m.outline.resize(n.count(m.outline.size(), 8));
    for (auto& p : m.outline)
        n(p);
}
void note(Notes& n, std::uint32_t& number, LinkData& link) {
    auto& s = link.set;
    n(number, link.open, s.from, s.to, s.seconds, s.kind, s.both, s.room, s.reach, s.fromOn.number, s.toOn.number, s.gap, s.wait);
}
} // namespace
std::vector<std::byte> Map::save() const {
    const auto& w = *world;
    Notes n;
    auto kind = mapSave, numbers = w.numbers, doors = w.doors, links = w.linkNumbers, platforms = w.platforms;
    n(kind, numbers, doors, links, platforms);
    n.count(std::size_t(std::ranges::count(w.spaces, true, &Space::used)) - 1, 1);
    for (auto one : w.spaces)
        if (one.number)
            n(one.number, one.at, one.turn.w, one.turn.x, one.turn.y, one.turn.z);
    const auto kept = std::ranges::subrange(w.marks.begin(), w.marks.lower_bound(passing));
    n.count(std::size_t(std::ranges::distance(kept)), 1);
    for (const auto& [number, mark] : kept) {
        auto data = mark;
        data.space = w.spaces[mark.space].number; // Its index can be another one after a load.
        bool open = mark.what == 'd' && w.locks[number].open;
        note(n, data, open);
    }
    n.count(w.links.size(), 1);
    for (const auto& [number, link] : w.links) {
        auto data = link;
        auto own = number;
        note(n, own, data);
    }
    return n.sealed();
}
bool Map::restore(std::span<const std::byte> bytes) {
    auto& w = *world;
    Notes n(bytes);
    std::uint32_t kind = 0, numbers = 0, doors = 0, linkNumbers = 0, platforms = 0;
    n(kind, numbers, doors, linkNumbers, platforms);
    if (!n.good() || kind != mapSave || doors > 0xffff)
        return false;
    std::vector<std::pair<std::uint32_t, Pose>> spaces(n.count(0, 32));
    std::set<std::uint32_t> known{0};
    for (auto& [number, pose] : spaces) {
        auto& t = pose.turn;
        n(number, pose.at, t.w, t.x, t.y, t.z);
        if (!n.good() || !number || number > platforms || !known.insert(number).second || !finite(pose.at) || !(std::abs(t.w * t.w + t.x * t.x + t.y * t.y + t.z * t.z - 1) < 1e-3f))
            return false;
    }
    if (std::ranges::count_if(spaces, [&](const auto& one) { return w.indexOf(one.first) == nobody; }) + std::ranges::count(w.spaces, true, &Space::used) > mostSpaces)
        return false;
    std::vector<std::pair<MarkData, bool>> marks(n.count(0, 40));
    for (auto& [data, open] : marks) {
        note(n, data, open);
        const auto& m = data.mark;
        const bool door = data.what == 'd';
        if (!n.good() || !(door || data.what == 'o' || data.what == 'z') || !known.contains(data.space) || (door ? data.number != m.door || !m.door || m.door > doors : m.door != 0) || (data.what == 'z') != (m.area != 0) || m.area > kinds || data.number > (door ? doors : 0x10000 + numbers) ||
            !(std::isfinite(m.low) && std::isfinite(m.high) && std::isfinite(m.radius)) || m.radius < 0 || !finite({m.centre, 0}) || (m.outline.size() < 3 && !(m.outline.empty() && m.radius > 0)) || !std::ranges::all_of(m.outline, [](glm::vec2 p) { return finite({p, 0}); }))
            return false;
        const auto [low, high] = around(m);
        if (const auto text = tooFar(w, low, high); !text.empty())
            return w.problem("The saved map cannot be used: a shape in it" + text), false;
    }
    std::vector<std::pair<std::uint32_t, LinkData>> links(n.count(0, 40));
    for (auto& [number, link] : links) {
        note(n, number, link);
        const auto& s = link.set;
        if (!n.good() || !number || number > linkNumbers || !finite(s.from) || !finite(s.to) || !(s.seconds >= 0) || !std::isfinite(s.seconds) || !(s.reach > 0) || s.kind > 31 || !s.room || !known.contains(s.fromOn.number) || !known.contains(s.toOn.number) || !(s.gap >= 0) || !(s.wait >= 0) || !std::isfinite(s.wait))
            return false;
    }
    if (!n.done())
        return false;
    w.platforms = std::max(w.platforms, platforms);
    for (const auto& [number, pose] : spaces) // Those that are not there get their ground from the game.
        if (const auto index = w.indexOf(number); index == nobody)
            (void)settleSpace(w, number, pose);
        else
            navigation::drive(w.spaces[index], pose);
    // Only what is different is built again.
    const auto same = [](const Mark& a, const Mark& b) { return a.outline == b.outline && a.centre == b.centre && a.radius == b.radius && a.low == b.low && a.high == b.high && a.area == b.area && a.door == b.door; };
    std::vector<std::uint32_t> gone;
    for (const auto& [number, mark] : w.marks)
        if (number < passing && std::ranges::none_of(marks, [&](const auto& one) { return one.first.number == number && one.first.what == mark.what && w.indexOf(one.first.space) == mark.space && same(one.first.mark, mark.mark); }))
            gone.push_back(number);
    for (const auto number : gone)
        lift(w, number, w.id, w.marks.at(number).what);
    w.numbers = std::max(w.numbers, numbers), w.doors = std::max(w.doors, doors), w.linkNumbers = std::max(w.linkNumbers, linkNumbers);
    w.locks.resize(w.doors + std::size_t(1));
    for (auto& [data, open] : marks) {
        if (!w.marks.contains(data.number))
            put(w, data.mark, data.what, data.number, data.keys, w.indexOf(data.space));
        if (data.what == 'd')
            w.locks[data.number] = {data.keys, open};
    }
    for (const auto& [number, link] : w.links)
        for (const auto& on : link.anchors)
            if (on.from != nobody)
                w.loose.push_back(on.from), w.loose.push_back(on.to);
    w.ends.clear(), w.arrivals.clear(), w.links.clear();
    for (auto& [number, link] : links) {
        for (auto* on : {&link.set.fromOn, &link.set.toOn})
            on->map = on->number ? w.id : 0;
        w.links[number] = link;
    }
    w.newLinks = true, ++w.changes, ++w.edits;
    return true;
}

// ---- Files ----
namespace {
constexpr char magic[4]{'R', 'S', 'N', 'V'};
constexpr std::uint32_t fileVersion = 4;
struct FileHead {
    char magic[4];
    std::uint32_t version, tiles;
    Recipe recipe;
};
constexpr std::size_t olderHead = offsetof(FileHead, recipe) + offsetof(Recipe, run); // Bytes of the head in version 3, which is still read.
static_assert(sizeof(FileHead) == 96 && olderHead == 88);
struct TileHead {
    std::int32_t x, z;
    std::uint32_t size, ground;
    std::uint64_t sum;
};
bool within(const World& w, const Area& area, const Key& key) {
    const double x = (inside(key.second) + .5) * w.tileSize(), z = (inside(key.first) + .5) * w.tileSize();
    return x >= double(area.low.x) && x < double(area.high.x) && z >= double(area.low.y) && z < double(area.high.y);
}
// Validates a file, and returns its tiles with the offsets of their headers. A truncated file gives its complete tiles.
// It has one part per body, and only those that this map has are used.
std::vector<std::pair<Key, std::size_t>> table(World& w, std::span<const std::byte> bytes, Report& report) {
    std::vector<std::pair<Key, std::size_t>> out;
    const auto fail = [&](std::string text) {
        w.problem("The baked ground cannot be used: " + text);
        return report.why = std::move(text), std::move(out);
    };
    std::vector<bool> has(w.recipes.size());
    std::optional<Recipe> other; // Of a body that this map does not have.
    std::size_t at = 0, part = 0;
    for (; at < bytes.size() || !part; ++part) {
        FileHead head{{}, fileVersion, 0, {}};
        const auto rest = bytes.size() - at;
        if (part && std::memcmp(bytes.data() + at, magic, std::min<std::size_t>(rest, 4))) {
            out.clear();
            return fail("It has data after its last tile, so it is damaged.");
        }
        if (rest < olderHead)
            return fail("It is cut off or empty.");
        std::memcpy(static_cast<void*>(&head), bytes.data() + at, olderHead);
        if (std::memcmp(head.magic, magic, 4))
            return fail("It was not made by Map::bake().");
        if (head.version != fileVersion && head.version != 3)
            return fail("It has version " + std::to_string(head.version) + ", and this library reads 3 and " + std::to_string(fileVersion) + ". Bake it again.");
        const auto size = head.version == 3 ? olderHead : sizeof head;
        if (rest < size)
            return fail("It is cut off or empty.");
        std::memcpy(&head, bytes.data() + at, size);
        std::vector<std::uint32_t> bodies; // Bodies that the part is for. Two can be equal in cells.
        for (std::uint32_t body = 0; body < w.recipes.size(); ++body)
            if (w.recipes[body] == head.recipe && !has[body])
                bodies.push_back(body);
        if (!other && std::ranges::find(w.recipes, head.recipe) == w.recipes.end())
            other = head.recipe;
        at += size;
        TileHead one;
        for (std::uint32_t i = 0; i < head.tiles; ++i) {
            const auto cut = [&] { return fail("It is cut off after " + std::to_string(i) + " of " + std::to_string(head.tiles) + " tiles."); };
            if (bytes.size() - at < sizeof one)
                return cut();
            std::memcpy(&one, bytes.data() + at, sizeof one);
            if (std::uint64_t(one.size) + one.ground > bytes.size() - at - sizeof one)
                return cut();
            constexpr int half = spaceApart / 2; // Beyond it are the tiles of other bodies and platforms.
            if (one.x >= -half && one.x < half && one.z >= -half && one.z < half)
                for (const auto body : bodies)
                    out.push_back({keyOf(one.x, one.z, 0, body), at});
            else if (!bodies.empty()) {
                report.refused.push_back({one.x, one.z, "its position is out of range"});
                w.problem("Tile " + std::to_string(one.x) + ", " + std::to_string(one.z) + " of the baked ground was refused: " + report.refused.back().why);
            }
            at += sizeof one + one.size + one.ground;
        }
        for (const auto body : bodies)
            has[body] = true;
    }
    if (const auto none = std::ranges::find(has, false); none != has.end()) {
        out.clear();
        const auto index = std::uint32_t(none - has.begin());
        if (part > 1 || !other)
            return fail("It has no ground for the body with a radius of " + number(double(w.body(index).radius)) + " m. Bake it again with the same Settings.");
        const auto &its = *other, &own = w.recipes[index];
        const auto differs = [&](const char* what, double baked, double here) { return fail(std::string("It was baked for ") + what + " of " + number(baked) + ", and this map has " + number(here) + ". Bake it again, or use the same Settings."); };
        if (its.cell != own.cell)
            return differs("a Settings::cell", double(its.cell), double(own.cell));
        if (its.rise != own.rise)
            return differs("a Settings::rise", double(its.rise), double(own.rise));
        if (its.side != own.side)
            return differs("a Settings::tile", its.side, own.side);
        if (its.radius != own.radius)
            return differs("a radius", its.radius * double(its.cell), own.radius * double(own.cell));
        if (its.height != own.height)
            return differs("a height", its.height * double(its.rise), own.height * double(own.rise));
        if (its.step != own.step)
            return differs("a step", its.step * double(its.rise), own.step * double(own.rise));
        if (its.farthest && own.farthest && its.run != own.run)
            return differs("a Body::runUp", double(its.run), double(own.run));
        if (its.farthest && own.farthest && its.walk != own.walk)
            return differs("a Body::walking", double(its.walk), double(own.walk));
        return fail("It was baked with another slope or other Settings. Bake it again.");
    }
    return out;
}
} // namespace
std::vector<std::byte> Map::bake(const Area& area, Platform on) const {
    const auto& w = *world;
    const auto space = on ? on.map == w.id ? w.indexOf(on.number) : nobody : 0;
    std::vector<std::byte> out;
    for (std::uint32_t body = 0; body < w.recipes.size(); ++body) {
        if (std::ranges::find(w.recipes, w.recipes[body]) != w.recipes.begin() + body)
            continue; // Equal in cells to one before it.
        const auto start = out.size();
        FileHead head{{'R', 'S', 'N', 'V'}, fileVersion, 0, w.recipes[body]};
        out.resize(start + sizeof head);
        for (const auto& [key, source] : w.sources) {
            if (spaceOf(key.second) != space || bodyOf(key.first) != body || !within(w, area, key))
                continue;
            std::vector<Triangle> triangles;
            for (const auto& [ground, index] : source.triangles)
                triangles.push_back(w.grounds.at(ground).triangles[index]);
            Builder builder(w.recipes[body], inside(key.second), inside(key.first), std::move(triangles), {}, source.baked, true); // Without obstacles and doors: the game puts them there.
            while (!builder.step()) {}
            if (!builder.result() || builder.result()->polygons.empty())
                continue;
            const auto tile = bytesOf(*builder.result());
            const auto& ground = builder.ground();
            TileHead one{inside(key.second), inside(key.first), std::uint32_t(tile.size()), std::uint32_t(ground.size()), hash(ground, hash(tile))};
            const auto at = out.size();
            out.resize(at + sizeof one + tile.size() + ground.size());
            std::memcpy(out.data() + at, &one, sizeof one);
            std::ranges::copy(tile, out.begin() + std::ptrdiff_t(at + sizeof one));
            std::ranges::copy(ground, out.begin() + std::ptrdiff_t(at + sizeof one + tile.size()));
            ++head.tiles;
        }
        std::memcpy(out.data() + start, &head, sizeof head);
    }
    return out;
}
Laid detail::World::read(std::span<const std::byte> bytes, std::size_t at, std::uint32_t space_, std::uint32_t body_, std::vector<Refused>* refused) {
    TileHead one;
    std::memcpy(&one, bytes.data() + at, sizeof one);
    const auto tile = bytes.subspan(at + sizeof one, one.size), ground = bytes.subspan(at + sizeof one + one.size, one.ground);
    std::string why;
    std::shared_ptr<const Tile> made;
    if (hash(ground, hash(tile)) != one.sum)
        why = "its checksum does not match its data";
    else if (made = tileOf(tile, recipes[body_], why); made && (made->x != one.x || made->z != one.z))
        why = "its position does not match that in its header", made = nullptr;
    if (made)
        sources[keyOf(one.x, one.z, space_, body_)].baked.assign(ground.begin(), ground.end());
    else {
        problem("Tile " + std::to_string(one.x) + ", " + std::to_string(one.z) + " of the baked ground was refused: " + why);
        if (refused)
            refused->push_back({one.x, one.z, std::move(why)});
    }
    return {std::move(made), space_, body_};
}
void detail::World::bring(std::span<const Laid> tiles) {
    std::vector<Key> keys;
    for (const auto& tile : tiles)
        keys.emplace_back(tile.z(), tile.x());
    detail::sort(keys);
    for (auto& batch : batches) // Batches in progress were started before this change.
        std::erase_if(batch.jobs, [&](const auto& job) { return std::ranges::binary_search(keys, Key(job->z, job->x)); });
    publish(tiles);
    for (const auto& key : keys)
        if (const auto at = sources.find(key); at != sources.end() && (!at->second.baked.empty() || !at->second.triangles.empty())) {
            if (unloaded.erase(key); !at->second.marks.empty() || !at->second.triangles.empty()) // Obstacles and ground that were there before.
                soil(*this, key, at->second);
        } else if (at != sources.end() && at->second.marks.empty() && !at->second.waiting)
            sources.erase(at);
}
void detail::World::stream(std::size_t most) {
    std::vector<Laid> tiles;
    for (; most && !coming.empty(); --most) {
        const auto one = std::move(coming.front());
        coming.pop_front();
        if (one.bytes) {
            if (auto laid = read(*one.bytes, one.at, 0, bodyOf(one.key.first), nullptr); laid.tile)
                tiles.push_back(std::move(laid));
            continue;
        }
        const auto at = sources.find(one.key);
        if (at == sources.end() || at->second.baked.empty())
            continue;
        at->second.baked = {};
        unloaded.insert(one.key);
        auto none = std::make_shared<Tile>();
        none->x = one.key.second, none->z = inside(one.key.first);
        tiles.push_back({std::move(none), 0, bodyOf(one.key.first)});
    }
    if (!tiles.empty())
        bring(tiles), ++opened;
}
Report Map::load(std::span<const std::byte> bytes, Platform on) {
    auto& w = *world;
    Report out;
    const auto space = w.indexOf(on, "load");
    if (space == nobody)
        return out.why = "The platform is not in the map.", out;
    const auto all = table(w, bytes, out);
    std::vector<Laid> tiles;
    for (const auto& [key, at] : all) {
        if (!space)
            std::erase_if(w.coming, [&](const Coming& one) { return one.key == key; });
        if (auto laid = w.read(bytes, at, space, bodyOf(key.first), &out.refused); laid.tile)
            tiles.push_back(std::move(laid)), ++out.tiles;
    }
    if (!tiles.empty())
        w.bring(tiles), ++w.opened;
    return out;
}
Report Map::stream(std::vector<std::byte> bytes) {
    auto& w = *world;
    Report out;
    const auto all = table(w, bytes, out);
    const auto shared = std::make_shared<const std::vector<std::byte>>(std::move(bytes));
    std::set<Key> keys;
    for (const auto& [key, at] : all)
        keys.insert(key);
    std::erase_if(w.coming, [&](const Coming& one) { return keys.contains(one.key); });
    for (const auto& [key, at] : all) {
        w.coming.push_back({key, shared, at}), ++out.tiles;
        if (const auto source = w.sources.find(key); source == w.sources.end() || source->second.baked.empty())
            w.unloaded.insert(key);
    }
    return out;
}
void Map::unload(const Area& area) {
    auto& w = *world;
    std::erase_if(w.coming, [&](const Coming& one) { return within(w, area, one.key); });
    for (const auto& [key, source] : w.sources)
        if (!source.baked.empty() && !spaceOf(key.second) && within(w, area, key))
            w.coming.push_back({key, nullptr, 0});
}
bool Map::loaded(glm::vec3 point, float side) const {
    for (std::uint32_t body = 0; body < world->recipes.size(); ++body)
        if (world->missing(point, side, body))
            return false;
    return true;
}
} // namespace raysynapse::navigation
