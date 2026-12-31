// SPDX-License-Identifier: MIT
// Loads and edits of a scene on a device that only remembers bytes. Each stream must hold what the scene says, and what
// nobody listed must stay. A refused edit must leave everything.
// Not covered: the skin rows of an edit, and an edit that the transport refuses after the adapter has prepared it.
#include "../../passes/scene-data.hpp"
#include <bit>
#include <functional>
#include <iostream>
#include <string>

namespace {
using namespace engine;
using gpu::passes::scene_data::Stream;
namespace data = gpu::passes::scene_data;
namespace baked = gpu::passes::baked;
using Range = render::SceneEdit::Range;
using Bytes = std::vector<std::byte>;

void require(bool condition, const std::string& message) {
    if (!condition)
        throw std::runtime_error(message);
}

enum class Path { direct, staged }; // Into the buffer itself, or by way of one staging buffer.
struct Device {
    data::Each<Bytes> buffers;
    data::Each<std::uint64_t> used;
    std::size_t draws = 0, materials = 0, textures = 0;
    bool light = false, split = false;
    unsigned carried = 0, opened = 0;

    void load(const render::Scene& scene, bool baked) {
        light = baked;
        split = baked && baked::splits(scene);
        for (const auto s : data::streams) {
            if (!baked && s >= Stream::light)
                continue;
            if (s == Stream::lamps && !split)
                continue;
            const auto rows = s == Stream::indices ? scene.indices.size() : s == Stream::lamps ? 1 : scene.vertices.size();
            buffers[s].resize(rows * data::stride(s, split));
            // In two pieces, as a large scene comes.
            const auto half = rows / 2;
            data::write(scene, s, split, 0, half, data::into(buffers[s].data()));
            data::write(scene, s, split, half, rows - half, data::into(buffers[s].data() + half * data::stride(s, split)));
            used[s] = buffers[s].size();
        }
        accept(scene);
    }
    void accept(const render::Scene& scene) {
        draws = scene.draws.size();
        materials = scene.materials.size();
        textures = scene.textures.size();
    }
    // `refused`: the adapter cannot make a buffer. `late`: a broken one that carries after it wrote.
    void edit(const render::Scene& scene, const render::SceneEdit& change, Path path, bool refused = false, bool late = false) {
        data::Held held{.draws = draws, .materials = materials, .textures = textures, .light = light, .split = split};
        for (const auto s : data::streams)
            held.bytes[s] = {used[s], buffers[s].size()};
        const data::Update update(scene, change, held);
        data::Each<Bytes> next;
        data::Each<std::uint64_t> prefix;
        const auto name = [](const Bytes& bytes) { return gpu::passes::stream::Allocation{reinterpret_cast<std::uintptr_t>(bytes.data()), bytes.size()}; };
        for (const auto s : data::streams) {
            if (update.grows(s)) {
                if (refused)
                    throw std::runtime_error("no memory");
                next[s].resize(std::bit_ceil(update.bytes[s]), std::byte{0xCD});
            }
            prefix[s] = update.carried(s, name(buffers[s]), name(next[s]));
        }
        Bytes staging(update.staged.bytes);
        for (const auto s : data::streams) {
            auto& to = update.grows(s) ? next[s] : buffers[s];
            const auto carry = [&] {
                std::memcpy(to.data(), buffers[s].data(), prefix[s]);
                carried += prefix[s] != 0;
                if (s == Stream::lamps && update.opens) {
                    std::memset(to.data(), 255, to.size());
                    ++opened;
                }
            };
            if (!late)
                carry();
            update.write(s, [&](gpu::rhi::CopyRegion region, const auto& rows) {
                require(region.fits(staging.size(), to.size()), "A range leaves its buffer");
                if (path == Path::direct)
                    return rows(data::into(to.data() + region.destination));
                rows(data::into(staging.data() + region.source));
                std::memcpy(to.data() + region.destination, staging.data() + region.source, region.bytes);
            });
            if (late)
                carry();
            if (update.grows(s))
                buffers[s] = std::move(next[s]);
            used[s] = update.bytes[s];
        }
        accept(scene);
    }
    [[nodiscard]] render::BakedLight lightAt(std::size_t row) const {
        render::BakedLight out{};
        const auto* rows = buffers[Stream::light].data();
        if (!split) {
            std::memcpy(&out, rows + row * sizeof out, sizeof out);
            return out;
        }
        baked::BounceSky plain;
        std::memcpy(&plain, rows + row * sizeof plain, sizeof plain);
        out.bounce = plain.bounce;
        out.sky = plain.sky;
        const auto each = used[Stream::lamps] == sizeof(baked::Lamps) ? 0 : row * sizeof(baked::Lamps);
        std::memcpy(&out.lamps, buffers[Stream::lamps].data() + each, sizeof(baked::Lamps));
        return out;
    }
    [[nodiscard]] bool holds(const render::Scene& scene) const {
        if (used[Stream::vertices] != scene.vertices.size() * sizeof(render::Vertex) || used[Stream::indices] != scene.indices.size() * 4 ||
            std::memcmp(buffers[Stream::vertices].data(), scene.vertices.data(), used[Stream::vertices]) ||
            std::memcmp(buffers[Stream::indices].data(), scene.indices.data(), used[Stream::indices]))
            return false;
        for (std::size_t i = 0; light && i < scene.vertices.size(); ++i) {
            const auto row = lightAt(i);
            if (std::memcmp(&row, &scene.baked[i], sizeof row))
                return false;
        }
        return true;
    }
};

// One more mesh: vertices, a triangle for each three of them, its light and a draw.
struct Added {
    std::array<Range, 1> vertices, indices;
    [[nodiscard]] render::SceneEdit edit() const { return {.vertices = vertices, .indices = indices}; }
};
Added add(render::Scene& scene, unsigned count, bool covered = true) {
    const Added out{{{{unsigned(scene.vertices.size()), count}}}, {{{unsigned(scene.indices.size()), count}}}};
    for (unsigned i = 0; i < count; ++i) {
        const auto n = unsigned(scene.vertices.size());
        render::Vertex v{};
        v.position = {float(n), 1, 2};
        scene.vertices.push_back(v);
        scene.indices.push_back(n);
        render::BakedLight light{};
        light.bounce = n;
        light.sky = float(n) / 7;
        if (covered)
            light.lamps = {{std::uint8_t(n), 1, 2, 3}};
        scene.baked.push_back(light);
    }
    scene.draws.push_back({0, 0, out.indices[0].first, count, {}, {}});
    return out;
}

void worlds(Path path, bool light) {
    render::Scene scene;
    add(scene, 24);
    Device device;
    device.load(scene, light);
    require(device.holds(scene), "A load lost rows");
    for (unsigned part = 0; part < 5; ++part) { // A world that streams in.
        const auto more = add(scene, 24 + 3 * part);
        device.edit(scene, more.edit(), path);
        require(device.holds(scene), "A streamed part is wrong");
    }
    require(device.carried >= 4 && device.carried < 5u * data::streams.size(), "Growth keeps some room");

    for (const unsigned row : {3u, 4u, 5u, 6u, 40u}) {
        scene.vertices[row].position.y = 9;
        scene.baked[row].sky = 77;
    }
    std::swap(scene.indices[50], scene.indices[52]);
    const std::array vertices{Range{5, 2}, Range{3, 3}, Range{40, 1}};
    const std::array indices{Range{50, 3}};
    device.edit(scene, {.vertices = vertices, .indices = indices}, path);
    require(device.holds(scene), "Rows that overlap are wrong");

    // Nobody lists this one. The graphics card keeps its own, through a larger buffer too.
    const auto known = scene.vertices[12];
    const auto knownLight = scene.baked[12];
    scene.vertices[12].position.z = -1;
    scene.baked[12].bounce = 5;
    device.edit(scene, add(scene, 300).edit(), path);
    require(!device.holds(scene), "A row that nobody listed was sent");
    scene.vertices[12] = known;
    scene.baked[12] = knownLight;
    require(device.holds(scene), "A larger buffer lost what was there");

    device.edit(scene, {}, path);
    require(device.holds(scene), "An edit of nothing changed something");
}

void lamps(Path path) {
    render::Scene scene;
    add(scene, 65536, false);
    Device device;
    device.load(scene, true);
    require(device.split && device.buffers[Stream::lamps].size() == 4 && device.holds(scene), "Open lamps share one value");
    scene.baked[7].sky = 5;
    device.edit(scene, {.vertices = std::array{Range{7, 1}}}, path);
    require(device.used[Stream::lamps] == 4 && device.holds(scene), "A row that stays open needs no more");
    scene.baked[9].lamps = {{1, 2, 3, 4}};
    device.edit(scene, {.vertices = std::array{Range{9, 1}}}, path);
    require(device.opened == 1 && device.used[Stream::lamps] == 65536 * 4 && device.holds(scene), "One covered lamp gives each vertex its own");
    device.edit(scene, add(scene, 24).edit(), path);
    require(device.opened == 1 && device.holds(scene), "The next growth keeps the covered lamp");
}

void refusals() {
    render::Scene start;
    add(start, 24);
    const auto refuse = [&](const char* what, const std::function<void(render::Scene&, Device&)>& edit) {
        auto scene = start;
        Device device;
        device.load(scene, true);
        bool thrown = false;
        try {
            edit(scene, device);
        } catch (const std::exception&) {
            thrown = true;
        }
        require(thrown && device.holds(start) && device.draws == 1, std::string("Not refused, or the last scene is gone: ") + what);
        scene = start;
        device.edit(scene, add(scene, 24).edit(), Path::staged);
        require(device.holds(scene), std::string("The next edit fails after: ") + what);
    };
    refuse("no memory", [](auto& scene, auto& device) { device.edit(scene, add(scene, 24).edit(), Path::direct, true); });
    refuse("a row outside", [](auto& scene, auto& device) {
        add(scene, 24);
        device.edit(scene, {.vertices = std::array{Range{24, 24}, Range{48, 1}}}, Path::direct);
    });
    refuse("an index without a vertex", [](auto& scene, auto& device) {
        const auto more = add(scene, 24);
        scene.indices.back() = 900;
        device.edit(scene, more.edit(), Path::direct);
    });
    refuse("a scene that shrank", [](auto& scene, auto& device) {
        scene.vertices.resize(12);
        device.edit(scene, {}, Path::direct);
    });
    refuse("two kinds of light", [](auto& scene, auto& device) {
        const auto more = add(scene, 24);
        scene.packedBaked = render::BakedStorage(scene.baked);
        device.edit(scene, more.edit(), Path::direct);
    });
}

void nothing() {
    render::Scene scene;
    Device device;
    device.load(scene, true);
    device.edit(scene, {}, Path::direct);
    device.edit(scene, add(scene, 24).edit(), Path::staged);
    require(device.holds(scene) && !device.carried, "An empty scene grows from nothing");
}

// The order matters, and this test sees it: whoever carries after the rows were written brings the earlier ones back.
void broken() {
    render::Scene scene;
    add(scene, 24);
    Device device;
    device.load(scene, false);
    const auto more = add(scene, 24);
    scene.vertices[3].position.y = 9;
    const std::array rows{more.vertices[0], Range{3, 1}};
    device.edit(scene, {.vertices = rows, .indices = more.indices}, Path::direct, false, true);
    require(!device.holds(scene), "The wrong order was not seen");
}
} // namespace

int main() try {
    for (const auto path : {Path::direct, Path::staged}) {
        worlds(path, false);
        worlds(path, true);
        lamps(path);
    }
    refusals();
    nothing();
    broken();
    std::cout << "Scene data: loads, edits and refusals on a device that remembers bytes\n";
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
