#include <raysynapse/world/residency.hpp>
#include <raysynapse/world/coordinates.hpp>
#include <chrono>
#include <filesystem>
#include <fstream>
#ifndef __EMSCRIPTEN__
#include <future>
#endif
#include <iostream>
#include <array>
#include <bit>
#include <string_view>
#include <string>
#include <utility>
#include <vector>
#include <limits>
#include <stdexcept>
using namespace raysynapse::world;
namespace {
void experiment(const std::filesystem::path& output);
void require(bool ok) {
    if (!ok)
        throw std::runtime_error("Residency invariant violated");
}
template <typename F> void rejects(F run) {
    try {
        run();
    } catch (const std::invalid_argument&) {
        return;
    }
    require(false);
}
} // namespace
int main(int argc, char** argv) {
    std::filesystem::path output;
    if (argc == 3 && std::string_view(argv[1]) == "--packet") {
#ifdef __EMSCRIPTEN__
        std::cerr << "Use the native executable to save a packet.\n";
        return 1;
#endif
        output = argv[2];
        if (output.empty() || std::filesystem::exists(output)) {
            std::cerr << "Use a new packet path.\n";
            return 1;
        }
    } else if (argc != 1) {
        std::cerr << "raysynapse-residency-tests [--packet new-file.bin]\n";
        return argc == 2 && std::string_view(argv[1]) == "--help" ? 0 : 1;
    }
    rejects([] { Residency bad(0, 1, 1); });
    Residency cache(2, 1, 100);
    std::array requests{Demand{17, 30, 1}, Demand{27, 60, 2}, Demand{9, 10, 5}, Demand{17, 30, 0}};
    cache.select(requests);
    require(cache.desired() == 2 && cache.bytes() == 90);
    auto old = cache.issue();
    require(old && old->id == 17 && !cache.issue() && !cache.resident(17));
    // Cut to an unrelated source during the first read. A late response cannot resurrect the old cell.
    std::array far{Demand{99, 44, 0}, Demand{100, 49, 1}};
    cache.select(far);
    require(!cache.issue() && !cache.current(*old));
    require(!cache.complete(*old) && cache.pending() == 0 && cache.bytes() == 93);
    auto now = cache.issue();
    require(now && now->id == 99 && !cache.complete(*old));
    auto fake = *now;
    ++fake.id;
    require(!cache.complete(fake) && cache.current(*now));
    require(cache.complete(*now) && cache.resident(99) && !cache.complete(*now));
    auto second = cache.issue();
    require(second && cache.fail(*second) && cache.failed() == 1 && !cache.issue());
    cache.retry();
    second = cache.issue();
    require(second && cache.complete(*second) && cache.ready() == 2);
    // Capacity and byte pressure are independent. Retain the old slot when priorities change.
    const std::array heavy{Demand{99, 44, 1}, Demand{101, 90, 2}, Demand{102, 5, 3}};
    cache.select(heavy);
    require(cache.resident(99) == now->slot && cache.bytes() == 49 && !cache.resident(100));
    auto small = cache.issue();
    require(small && small->id == 102 && cache.complete(*small));
    for (auto invalid :
         {Demand{0, 1, 1}, Demand{1, 0, 1}, Demand{1, 1, std::numeric_limits<double>::quiet_NaN()}}) {
        rejects([&] { cache.select(std::array{invalid}); });
        require(cache.ready() == 2);
    }
    rejects([&] { cache.select(std::array{Demand{99, 88, 0}}); });
    rejects([&] { cache.select(std::array{Demand{7, 1, 0}, Demand{7, 2, 1}}); });
    for (int i = 0; i < 2000; ++i) {
        cache.select(i % 2 ? std::span<const Demand>(requests) : std::span<const Demand>(far));
        while (auto token = cache.issue())
            require(cache.complete(*token));
        require(cache.ready() == 2 && cache.pending() == 0 && cache.bytes() <= 100);
    }
    cache.select({});
    require(!cache.issue() && cache.ready() == 0 && cache.bytes() == 0);
    // Regression: many-demand selection, priority changes, eviction, retry, and stale-ticket safety.
    {
        Residency planner(4, 2, 100);
        std::vector<Demand> wave1{{50, 120, 0.0}, {20, 40, 2.0}, {30, 40, 2.0}, {10, 35, 5.0},
                                  {10, 35, 1.0},  {40, 20, 3.0}, {60, 10, 4.0}, {70, 5, 5.0}};
        for (uint64_t k = 0; k < 12; ++k)
            wave1.push_back({100 + k, 10, 10.0 + double(k)});
        planner.select(wave1);
        require(planner.desired() == 4 && planner.bytes() == 100);
        auto t1 = planner.issue(), t2 = planner.issue();
        require(t1 && t1->id == 10 && t1->slot == 0 && t2 && t2->id == 20 && t2->slot == 1 && !planner.issue());
        require(planner.complete(*t1) && planner.resident(10) == 0 && planner.ready() == 1);
        require(planner.fail(*t2) && planner.failed() == 1);
        auto t3 = planner.issue();
        require(t3 && t3->id == 40 && t3->slot == 2 && planner.pending() == 1);
        std::vector<Demand> badSorted;
        for (uint64_t id = 1; id <= 20; ++id)
            badSorted.push_back({id, id == 10 ? 36u : 10u, double(id)});
        rejects([&] { planner.select(badSorted); });
        // Non-adjacent conflicting duplicates, oversized resident size change, duplicate changed resident size,
        // and large zero-size demand must preserve residency state cleanly.
        rejects([&] {
            planner.select(std::array{Demand{999, 10, 1.0}, Demand{10, 35, 1.0}, Demand{999, 12, 0.5}});
        });
        rejects([&] { planner.select(std::array{Demand{10, 200, 0.0}}); });
        rejects([&] { planner.select(std::array{Demand{10, 36, 2.0}, Demand{10, 36, 1.0}}); });
        std::vector<Demand> largeZero;
        largeZero.reserve(256);
        for (uint64_t id = 1; id <= 255; ++id)
            largeZero.push_back({id, id == 10 ? 35u : 10u, double(id)});
        largeZero.push_back({256, 0, 256.0});
        rejects([&] { planner.select(largeZero); });
        require(planner.ready() == 1 && planner.failed() == 1 && planner.pending() == 1 && planner.bytes() == 100 &&
                planner.resident(10) == 0 && planner.current(*t3));
        std::vector<Demand> wave2{{10, 35, 4.0}, {70, 5, 0.5}, {80, 30, 1.0}, {90, 20, 2.0}};
        for (uint64_t k = 0; k < 16; ++k)
            wave2.push_back({101 + k, 10, 10.0 + double(k)});
        planner.select(wave2);
        require(planner.desired() == 4 && planner.bytes() == 90 && planner.ready() == 1 && planner.failed() == 0 &&
                planner.pending() == 1 && planner.resident(10) == 0 && !planner.current(*t3));
        auto t4 = planner.issue();
        require(t4 && t4->id == 70 && t4->slot == 3 && !planner.issue());
        require(!planner.complete(*t3) && planner.pending() == 1 && planner.ready() == 1);
        auto t5 = planner.issue();
        require(t5 && t5->id == 80 && t5->slot == 1 && planner.fail(*t5) && planner.failed() == 1);
        require(planner.complete(*t4) && planner.resident(70) == 3 && planner.ready() == 2);
        auto t6 = planner.issue();
        require(t6 && t6->id == 90 && t6->slot == 2 && !planner.issue());
        planner.retry();
        require(planner.failed() == 0);
        auto t7 = planner.issue();
        require(t7 && t7->id == 80 && t7->slot == 1);
        require(planner.complete(*t6) && planner.complete(*t7) && planner.ready() == 4 && planner.pending() == 0);
    }
    // Mixed deficit pre-insert + evicted-node recycling, full-cache recycle, and shrink.
    {
        Residency cache2(4, 2, 100);
        cache2.select(std::array{Demand{10, 20, 1.0}, Demand{20, 20, 2.0}});
        auto a = cache2.issue(), b = cache2.issue();
        require(a && a->id == 10 && a->slot == 0 && b && b->id == 20 && b->slot == 1);
        require(cache2.complete(*a) && cache2.fail(*b));
        cache2.select(std::array{Demand{30, 20, 0.5}, Demand{40, 20, 1.0}, Demand{50, 20, 1.5}, Demand{10, 20, 2.0}});
        require(cache2.desired() == 4 && cache2.bytes() == 80 && cache2.ready() == 1 && cache2.failed() == 0 &&
                cache2.resident(10) == 0);
        auto c = cache2.issue(), d = cache2.issue();
        require(c && c->id == 30 && c->slot == 1 && d && d->id == 40 && d->slot == 2);
        require(cache2.complete(*c) && cache2.complete(*d) && cache2.ready() == 3);
        auto e = cache2.issue();
        require(e && e->id == 50 && e->slot == 3 && cache2.complete(*e) && cache2.ready() == 4);
        cache2.select(std::array{Demand{60, 25, 1.0}, Demand{70, 25, 2.0}, Demand{80, 25, 3.0}, Demand{90, 25, 4.0}});
        require(cache2.desired() == 4 && cache2.bytes() == 100 && cache2.ready() == 0 && !cache2.resident(10));
        while (auto t = cache2.issue())
            require(cache2.complete(*t));
        require(cache2.ready() == 4 && cache2.resident(60) == 0 && cache2.resident(90) == 3);
        cache2.select(std::array{Demand{90, 25, 2.0}, Demand{95, 15, 1.0}});
        require(cache2.desired() == 2 && cache2.bytes() == 40 && cache2.ready() == 1 && cache2.resident(90) == 3);
        auto f = cache2.issue();
        require(f && f->id == 95 && f->slot == 0 && cache2.complete(*f) && cache2.ready() == 2);
    }
    try {
        experiment(output);
    } catch (const std::exception& error) {
        std::cerr << "Residency replay failed. " << error.what() << '\n';
        return 1;
    }
}

// Sparse industrial telemetry fixture. Geometry and texture have separate page
// IDs, sizes and delivery ticks. The owner must see either the entire fine pair
// or a permanent coarse pair. This is a byte-level CPU test, not a render.
namespace {
using Payload = std::vector<uint32_t>;
struct Pair {
    Payload mesh, map;
};
struct Instrument {
    Cell cell;
    uint64_t mesh;
    uint64_t map;
    Pair proxy;
};
// Check a submitted frame in cell order against the original footprint and
// page association. An incomplete pair cannot silently become visible.
struct Draw {
    const Payload* mesh;
    const Payload* map;
};
bool covers(std::span<const Instrument* const> visible, std::span<const Draw> draws) {
    if (draws.size() != visible.size())
        return false;
    for (size_t i = 0; i < visible.size(); ++i) {
        const auto& coarse = visible[i]->proxy;
        const auto& [mesh, map] = draws[i];
        if (!mesh || !map || mesh->size() < 18 || map->empty())
            return false;
        if ((mesh->size() == 18) != (map->size() == 1))
            return false;
        if (mesh->at(mesh->size() - 3) != coarse.mesh[15] || map->front() != coarse.map.front())
            return false;
    }
    return true;
}
struct Archive {
    struct Page {
        std::streamoff offset;
        Payload words;
        uint64_t bytes() const { return words.size() * sizeof(uint32_t); }
    };
    std::vector<Page> pages{{}}; // ID zero is reserved.
    std::vector<Instrument> objects;
    uint64_t bytes{};

    struct Scratch {
        std::filesystem::path dir;
        Scratch() {
            const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
            dir = std::filesystem::temp_directory_path() / ("residency-" + std::to_string(stamp));
            require(std::filesystem::create_directory(dir));
        }
        Scratch(const Scratch&) = delete;
        Scratch& operator=(const Scratch&) = delete;
        ~Scratch() {
            std::error_code ec;
            std::filesystem::remove(dir / "archive", ec);
            std::filesystem::remove(dir, ec);
        }
    } scratch;
    Archive() {
        std::ofstream out(scratch.dir / "archive", std::ios::binary);
        auto add = [&](Payload data) {
            pages.push_back({std::streamoff(bytes), std::move(data)});
            const auto& p = pages.back();
            out.write(reinterpret_cast<const char*>(p.words.data()), std::streamsize(p.bytes()));
            bytes += p.bytes();
            return uint64_t(pages.size() - 1);
        };
        for (int z : {-17, 47})
            for (int x = -64; x <= 64; ++x) {
                const auto seed = uint32_t(x + 64 + 131 * (z + 17));
                if (seed % 5 == 1 || seed % 7 == 3)
                    continue;
                // Synthetic profile sampled as a triangle ribbon in millimetres.
                Payload triangles;
                const auto length = 8 + seed % 19;
                for (uint32_t i = 0; i < length; ++i) {
                    auto h = [seed](uint32_t u) { return 400 + (seed * 13 + u * 5) % 41; };
                    triangles.insert(triangles.end(), {i, 0, h(i), i, 16, h(i), i + 1, 0, h(i + 1), i + 1, 0,
                                                       h(i + 1), i, 16, h(i), i + 1, 16, h(i + 1)});
                }
                const auto side = 8u * (1u + seed % 4u);
                Payload texture(side * side);
                for (uint32_t i = 0; i < texture.size(); ++i)
                    texture[i] = 0xff000000u | ((seed << 9u) ^ i);
                Pair proxy{
                    {0, 0, 420, 0, 16, 420, length, 0, 420, length, 0, 420, 0, 16, 420, length, 16, 420},
                    {texture.front()}};
                objects.push_back(
                    {{x, 0, z}, add(std::move(triangles)), add(std::move(texture)), std::move(proxy)});
            }
        out.close();
        require(bool(out));
    }
    Payload read(uint64_t id) const {
        const auto& p = pages.at(size_t(id));
        Payload data(p.words.size());
        std::ifstream in(scratch.dir / "archive", std::ios::binary);
        in.seekg(p.offset);
        in.read(reinterpret_cast<char*>(data.data()), std::streamsize(p.bytes()));
        require(bool(in));
        return data;
    }
};

enum class Policy { Full, Uncached, Reactive, Ring, Lead };
struct Stats {
    uint64_t reads{}, traffic{}, peak{}, staging{}, visible{}, coarse{}, partial{}, stale{}, rejected{},
        cuts{}, reversal{}, recovery{};
};
struct Read {
    Ticket ticket;
    int due;
#ifdef __EMSCRIPTEN__
    Payload data;
    Payload take() { return std::move(data); }
#else
    std::future<Payload> data;
    Payload take() { return data.get(); }
#endif
};

// RMS1 stores accepted publications in owner order. It retains the page
// association for a device replay without replaying the IO threads.
struct Packet {
    Payload words;
    size_t count{};
    static uint32_t crc(const Payload& data) {
        uint32_t c = ~0u;
        for (auto word : data) {
            c ^= word;
            for (int i = 0; i < 32; ++i)
                c = (c >> 1) ^ ((c & 1u) ? 0xedb88320u : 0u);
        }
        return ~c;
    }
    void append(const Payload& values) { words.insert(words.end(), values.begin(), values.end()); }
    void catalogue(const Archive& archive, uint32_t slots, bool fine) {
        const auto start = slots + (fine ? uint32_t(archive.objects.size()) : 0u);
        uint32_t i = 0;
        for (const auto& item : archive.objects) {
            const auto& mesh = fine ? archive.pages.at(size_t(item.mesh)).words : item.proxy.mesh;
            const auto& map = fine ? archive.pages.at(size_t(item.map)).words : item.proxy.map;
            const auto side = uint32_t(std::sqrt(double(map.size())));
            require(side * side == map.size());
            append({start + i, i, uint32_t(mesh.size()), side, crc(mesh), crc(map)});
            append(mesh);
            append(map);
            ++i;
        }
    }
    void begin(const Archive& archive, uint32_t ticks, uint32_t slots, uint32_t reads) {
        append({0x31534d52, 2, ticks, slots, uint32_t(archive.objects.size()), reads});
        catalogue(archive, slots, false);
    }
    void frame(uint32_t tick, uint32_t visible) {
        count = words.size() + 1;
        append({tick, 0, visible});
    }
    void upload(Ticket t, const Payload& data) {
        ++words[count];
        const uint32_t page = uint32_t(t.id - 1);
        append({t.slot, page / 2, page % 2, uint32_t(data.size()), crc(data)});
        append(data);
    }
    void save(const std::filesystem::path& path) {
        if constexpr (std::endian::native == std::endian::big)
            for (auto& x : words)
                x = std::byteswap(x);
#ifdef __cpp_lib_ios_noreplace
        std::ofstream out(path, std::ios::binary | std::ios::noreplace);
#else
        std::ofstream out(path, std::ios::binary);
#endif
        out.write(reinterpret_cast<const char*>(words.data()), std::streamsize(4 * words.size()));
        out.close();
        if (!out)
            throw std::runtime_error("Cannot write packet to " + path.string());
    }
};
Stats traverse(const Archive& archive, Policy mode, Packet* packet = nullptr) {
    constexpr uint32_t slots = 18, reads = 6;
    constexpr uint64_t limit = 32 * 1024;
    Residency cache(slots, reads, limit);
    struct Slot {
        uint64_t id{};
        Payload payload;
    };
    std::array<Slot, slots> installed;
    std::vector<Read> pending;
    const auto& pages = archive.pages;
    Stats stats;
    auto readBytes = [&](uint64_t id) {
        ++stats.reads;
        stats.traffic += pages.at(size_t(id)).bytes();
    };
    std::vector<Payload> all;
    if (mode == Policy::Full) {
        all.resize(pages.size());
        for (uint64_t id = 1; id < pages.size(); ++id) {
            readBytes(id);
            all[size_t(id)] = archive.read(id);
        }
        stats.peak = archive.bytes;
    }
    const Grid grid(32.);
    auto camera = [&](int t) {
        if (t < 112)
            return grid.split({-1904. + 16. * t, 0., -528.});
        if (t < 180)
            return grid.split({-112. - 16. * (t - 112), 0., -528.});
        if (t < 296)
            return grid.split({-944. + 16. * (t - 180), 0., 1520.});
        return grid.split({-1904., 0., -528.});
    };
    const auto landing = camera(180).cell;
    const auto target = std::ranges::find(archive.objects, camera(296).cell, &Instrument::cell);
    require(target != archive.objects.end());
    constexpr int ticks = 328;
    if (packet)
        packet->begin(archive, ticks, slots, reads);
    for (int tick = 0; tick < ticks; ++tick) {
        const auto here = camera(tick);
        const auto dx = grid.delta(here, camera(std::max(0, tick - 1))).x;
        const double lead =
            mode == Policy::Lead && std::abs(dx) <= grid.cellSize() ? 6. * dx / grid.cellSize() : 0.;
        std::vector<Demand> demand;
        std::vector<const Instrument*> visible;
        auto request = [&](const Instrument& o, double priority) {
            for (auto id : {o.mesh, o.map})
                demand.push_back({id, pages.at(size_t(id)).bytes(), priority});
        };
        for (const auto& o : archive.objects) {
            if (o.cell.z == here.cell.z) {
                const auto offset = double(o.cell.x - here.cell.x);
                const auto d = std::abs(offset);
                if (d <= 1.) {
                    visible.push_back(&o);
                    request(o, d);
                } else if (mode != Policy::Reactive && std::abs(offset - lead) <= 8.) {
                    request(o, 8. + std::abs(offset - lead));
                }
            }
            // A second source announces the first teleport. The other cut
            // comes without warning while both queues still have work.
            if (mode != Policy::Reactive && tick >= 164 && tick < 180 && o.cell.z == landing.z &&
                std::abs(o.cell.x - landing.x) <= 1)
                request(o, 3.);
        }
        const bool streaming = mode != Policy::Full && mode != Policy::Uncached;
        if (packet)
            packet->frame(uint32_t(tick), uint32_t(visible.size()));
        if (streaming) {
            cache.select(demand);
            for (auto& slot : installed)
                if (slot.id && !cache.resident(slot.id))
                    slot = {};
            if (cache.failed())
                cache.retry();
            for (auto& read : pending) {
                if (read.due > tick)
                    continue;
                const Ticket t = read.ticket;
                auto bytes = read.take();
                if (!cache.current(t)) {
                    ++stats.stale;
                    require(!cache.complete(t));
                    continue;
                }
                // Deliberately break a texture at the unannounced landing.
                if (tick >= 296 && t.id == target->map && !stats.rejected)
                    bytes.back() ^= 1;
                if (bytes != pages.at(size_t(t.id)).words) {
                    ++stats.rejected;
                    require(cache.fail(t) && !cache.resident(t.id));
                } else {
                    require(!installed[t.slot].id);
                    if (packet)
                        packet->upload(t, bytes);
                    installed[t.slot] = {t.id, std::move(bytes)};
                    require(cache.complete(t) && cache.resident(t.id) == t.slot);
                }
            }
            std::erase_if(pending, [tick](const Read& read) { return read.due <= tick; });
            while (auto t = cache.issue()) {
                readBytes(t->id);
                const int due = tick + 2 + int(t->id % 4);
#ifdef __EMSCRIPTEN__
                pending.push_back({*t, due, archive.read(t->id)});
#else
                pending.push_back({*t, due, std::async(std::launch::async, &Archive::read, &archive, t->id)});
#endif
            }
            uint64_t staged = 0, live = 0;
            for (const auto& item : pending)
                staged += pages.at(size_t(item.ticket.id)).bytes();
            for (const auto& slot : installed)
                if (slot.id)
                    live += pages.at(size_t(slot.id)).bytes();
            stats.staging = std::max(stats.staging, staged);
            stats.peak = std::max(stats.peak, cache.bytes());
            require(cache.pending() == pending.size() && cache.pending() <= reads);
            require(live <= cache.bytes() && cache.bytes() <= limit && staged <= reads * 4096);
        }
        std::vector<Payload> transient;
        transient.reserve(2 * visible.size());
        auto sample = [&](uint64_t id) -> const Payload* {
            const Payload* data;
            if (mode == Policy::Uncached) {
                readBytes(id);
                data = &transient.emplace_back(archive.read(id));
            } else if (mode == Policy::Full)
                data = &all[size_t(id)];
            else {
                auto slot = cache.resident(id);
                if (!slot)
                    return nullptr;
                require(installed[*slot].id == id);
                data = &installed[*slot].payload;
            }
            require(*data == pages.at(size_t(id)).words);
            return data;
        };
        std::vector<Draw> draws;
        for (const auto* o : visible) {
            ++stats.visible;
            auto* geometry = sample(o->mesh);
            auto* texture = sample(o->map);
            if (packet) {
                const auto id = uint32_t(o - archive.objects.data());
                const auto mesh = geometry && texture ? *cache.resident(o->mesh) : slots + id;
                const auto map = geometry && texture ? *cache.resident(o->map) : slots + id;
                packet->append({id, mesh, map, uint32_t(o->cell.x), uint32_t(o->cell.z)});
            }
            if (bool(geometry) != bool(texture))
                ++stats.partial;
            if (geometry && texture) {
                draws.push_back({geometry, texture});
            } else {
                draws.push_back({&o->proxy.mesh, &o->proxy.map});
                ++stats.coarse;
                if (tick == 180)
                    ++stats.cuts;
                if (tick >= 112 && tick < 124)
                    ++stats.reversal;
                if (tick >= 296)
                    stats.recovery = tick - 295;
                require(tick < 324);
            }
        }
        require(covers(visible, draws));
        uint64_t scratch = 0;
        for (const auto& page : transient)
            scratch += page.size() * sizeof(uint32_t);
        stats.staging = std::max(stats.staging, scratch);
    }
    if (mode != Policy::Full && mode != Policy::Uncached) {
        require(pending.empty() && cache.ready() == cache.desired() && stats.rejected == 1);
        require(stats.stale && stats.partial && stats.recovery);
    }
    if (packet)
        packet->catalogue(archive, slots, true);
    return stats;
}
void experiment(const std::filesystem::path& output) {
    Archive archive;
    // Negative controls for omission, double submission, a stale texture
    // and an incomplete promotion to full detail.
    const std::array visible{&archive.objects[0]};
    const auto& proxy = visible.front()->proxy;
    Draw a{&proxy.mesh, &proxy.map};
    require(covers(visible, std::array{a}));
    require(!covers(visible, {}) && !covers(visible, std::array{a, a}));
    require(!covers(visible, std::array{Draw{&proxy.mesh, &archive.objects[1].proxy.map}}));
    require(!covers(visible, std::array{Draw{&archive.pages[1].words, &proxy.map}}));
    const auto full = traverse(archive, Policy::Full);
    const auto uncached = traverse(archive, Policy::Uncached);
    const auto reactive = traverse(archive, Policy::Reactive);
    Packet packet;
    const auto ring = traverse(archive, Policy::Ring, &packet);
    const auto lead = traverse(archive, Policy::Lead);
    std::cout << "records=" << archive.objects.size() << " samples=" << full.visible << '\n';
    for (auto [name, s] : {std::pair{"full", full},
                           {"uncached", uncached},
                           {"reactive", reactive},
                           {"ring", ring},
                           {"lead", lead}}) {
        std::cout << name << " reads=" << s.reads << " bytes=" << s.traffic << " peak=" << s.peak
                  << " staging=" << s.staging << " fallback=" << s.coarse << " partial=" << s.partial
                  << " stale=" << s.stale << " landing=" << s.cuts << " reversal=" << s.reversal
                  << " recover=" << s.recovery << '\n';
        require(s.visible == full.visible);
    }
    require(!full.coarse && !uncached.coarse && full.peak > ring.peak);
    for (auto s : {ring, lead})
        require(s.traffic < uncached.traffic && s.coarse < reactive.coarse && !s.cuts && !s.reversal);
    // Keep the replay independent of pointer width and worker scheduling.
    // Change the golden checksum only after inspecting both GPU replays.
    require(packet.words.size() == 240973 && Packet::crc(packet.words) == 0x911a31e1u);
    if (!output.empty())
        packet.save(output);
}
} // namespace
