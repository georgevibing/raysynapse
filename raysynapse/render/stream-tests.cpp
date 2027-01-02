// SPDX-License-Identifier: MIT
#include "stream.hpp"
#include "gameplay.hpp"
#include "primitives.hpp"
#include <cstring>
#include <iostream>
#include <limits>

namespace {
using namespace raysynapse::render;
constexpr std::size_t triangle = 3 * sizeof(Vertex);

void require(bool condition, const char* error) {
    if (!condition)
        throw std::runtime_error(error);
}
template <class Error = std::invalid_argument> void rejects(auto action) {
    try {
        action();
    } catch (const Error&) {
        return;
    }
    throw std::runtime_error("Expected request to fail");
}

Geometry face(float x = 0) {
    return triangles(std::array{glm::vec3(x - 1, -1, 0), glm::vec3(x + 1, -1, 0), glm::vec3(x, 1, 0)});
}
glm::mat4 at(float x) {
    return glm::translate(glm::mat4(1), glm::vec3(x, 0, 0));
}
const ViewInput testView{{{0, 0, 5}, {0, 0, -1}, 1, 1, .1f, 100}, 320, 320};
const Ray ray{{0, 0, 5}, {0, 0, -1}, 100};

void pages() {
    Scene scene;
    MeshStream stream(scene, {.capacity = 2, .triangles = 12});
    Renderer<1> camera(scene), other(scene);
    const auto frame = [&](Renderer<1>& r) -> const auto& {
        return r.prepare(testView, {ShadowView{glm::mat4(1), true}}, stream.policy());
    };
    const auto vertices = scene.vertices.data();
    const auto indices = scene.indices;
    require(indices.size() == 3 * 36 && scene.deform.firstDraw == 0 && scene.deform.firstVertex == 0,
            "Suffix");
    for (std::size_t i = 0; i < indices.size(); ++i)
        require(indices[i] == i, "Fixed page indices");
    auto id = stream.add(box(1, 1, 1));
    require(stream.live() == 1 && !stream.ready(id) && frame(camera).opaque.empty(),
            "Hidden before publication");
    rejects([&] { (void)stream.draw(id); });
    const auto blocked = stream.flush(triangle - 1);
    require(!blocked.bytes && blocked.required == triangle && !scene.deform.revision, "Blocked geometry");
    const auto part = stream.flush(5 * triangle + 1);
    require(part.bytes == 5 * triangle && !part.published && !stream.ready(id), "Partial geometry");
    const auto& deform = scene.deform;
    const auto span = deform.history[Scene::Deformation::index(deform.revision)];
    require(span.firstVertex == 0 && span.count == 15 && deform.revision == deform.recorded, "Dirty range");
    const auto done = stream.flush(7 * triangle);
    require(done.published == 1 && done.pending == 0 && stream.ready(id), "First publication");
    const auto old = stream.draw(id);
    require(frame(camera).opaque == std::vector{old} && frame(other).shadows[0] == std::vector{old},
            "Visible");
    stream.move(id, at(.2f));
    require(frame(camera).instances[old].previous == at(0), "Continuous motion");
    stream.replace(id, face(8));
    stream.material(id, {.base = {1, .5f, .2f, .4f}, .blend = true});
    stream.flush(11 * triangle);
    require(stream.draw(id) == old && frame(camera).opaque == std::vector{old} &&
                !scene.materials[scene.draws[old].material].blend,
            "Preserve old version");
    // Discard the partial eight-unit-offset geometry and restart its upload.
    auto triangleSoup = face();
    triangleSoup.indices.clear();
    stream.replace(id, triangleSoup);
    stream.flush(11 * triangle);
    require(stream.draw(id) == old, "Superseded upload");
    stream.move(id, at(.1f));
    stream.flush(triangle);
    const auto current = stream.draw(id);
    require(current != old && stream.live() == 1 && !scene.nodes[scene.draws[old].node].visible, "Swap");
    const auto& published = frame(camera);
    require(published.opaque.empty() && published.shadows[0].empty() &&
                published.transparent == std::vector{current} &&
                published.instances[current].previous == at(.1f),
            "Blend and motion reset");
    require(frame(other).instances[current].previous == at(.1f), "Independent histories");
    const auto& d = scene.draws[current];
    require(d.minimum == glm::vec3(-1, -1, 0) && d.maximum == glm::vec3(1, 1, 0), "Replacement bounds");
    for (unsigned i = 3; i < d.indexCount; ++i)
        require(scene.vertices[indices[d.firstIndex + i]].position == triangleSoup.vertices[0].position,
                "Nondegenerate stale triangle");
    stream.replace(id, face(10));
    stream.flush(12 * triangle);
    require(frame(camera).transparent.empty(), "New culling bounds");
    stream.remove(id);
    require(!stream.alive(id) && !stream.ready(id) && !stream.live(), "Removed");
    auto next = stream.add(face(), {}, at(.5f));
    stream.flush(12 * triangle);
    require(next != id && frame(other).instances[stream.draw(next)].previous == at(.5f), "Fresh generation");
    require(scene.vertices.data() == vertices && indices == scene.indices, "Stable geometry storage");
}

void pressure() {
    Scene scene;
    MeshStream stream(scene, {3, 1});
    auto a = stream.add(face()), b = stream.add(face()), c = stream.add(face());
    rejects<std::length_error>([&] { (void)stream.add(face()); });
    const auto batch = stream.flush(3 * triangle);
    require(batch.published == 2 && batch.vertexBytes == 2 * triangle && batch.pending == 1,
            "Avoid budget promotion");
    stream.flush(triangle);
    stream.replace(a, face(1));
    stream.replace(b, face(2));
    stream.replace(c, face(3));
    const auto full = stream.flush(4 * triangle);
    require(full.published == 3 && full.vertexBytes == 4 * triangle && !full.pending,
            "Promoted complete tail");
    for (auto [id, x] : std::array{std::pair{a, 0.f}, std::pair{b, 1.f}, std::pair{c, 2.f}}) {
        const auto& d = scene.draws[stream.draw(id)];
        require(scene.nodes[d.node].visible && d.minimum.x == x, "Multiple swaps share one spare");
    }
    const auto late = stream.request(a);
    const auto first = stream.request(a);
    require(!stream.complete(late, {}) && stream.complete(first, face(4)) && !stream.complete(first, face(5)),
            "Reordered and duplicate decode");
    auto cancelled = stream.request(b);
    stream.remove(b);
    auto replacement = stream.add(face());
    require(!stream.complete(cancelled, {}) && !stream.alive(b) && stream.alive(replacement),
            "Late eviction");
    Scene large;
    MeshStream many(large, {20, 1});
    for (int i = 0; i < 20; ++i)
        (void)many.add(face());
    for (unsigned count : {8u, 8u, 4u}) {
        auto start = large.deform.revision;
        const auto stats = many.flush(100 * triangle);
        require(stats.published == count && stats.vertexBytes == count * triangle &&
                    large.deform.revision == start + count,
                "Bound the number of copies");
    }
}

struct Sink {
    enum class Channel : unsigned { albedo, normal, orm };
    struct Map {
        unsigned material;
        Channel channel;
        const Texture* pixels;
    };
    struct Entry {
        unsigned material;
        Channel channel;
        unsigned value;
    };
    std::vector<Entry> bound;
    unsigned submitted = 0;
    bool reject = false, rejectBC = false;
    void setMaterialMaps(std::span<const Map> maps) {
        if (reject)
            throw std::length_error("In-flight map limit");
        for (const auto& map : maps) {
            if (rejectBC && map.pixels->format == Format::bc7srgb)
                throw std::invalid_argument("Unsupported BC7");
            (void)map_detail::charge(*map.pixels);
        }
        ++submitted;
        bound.clear();
        for (const auto& m : maps)
            bound.push_back({m.material, m.channel, m.pixels->bytes[0]});
    }
};
Texture tex(std::uint8_t code, Format format = Format::srgb8) {
    return {"map", 1, 1, 1, format, {code, 0, 0, 255}};
}
void textures() {
    Scene scene;
    MeshStream stream(scene, {2, 1, 12});
    Sink sink;
    auto a = stream.add(face(), {.normalScale = .7f}), b = stream.add(face());
    auto input = tex(9);
    stream.maps(a, {.albedo = input, .normal = tex(128, Format::rgba8)});
    input.bytes[0] = 10;
    stream.maps(b, {.orm = tex(43, Format::rgba8)});
    rejects<std::length_error>([&] { stream.maps(b, {.albedo = input, .normal = tex(40, Format::rgba8)}); });
    rejects<std::logic_error>([&] { stream.flush(500); });
    require(!scene.deform.revision && !stream.ready(a), "Missing map device is atomic");
    sink.reject = true;
    rejects<std::length_error>([&] { stream.flush(500, sink); });
    require(!scene.deform.revision && stream.pending() == 2 && !stream.ready(a), "Admission failure");
    sink.reject = false;
    const auto first = stream.flush(500, sink);
    require(first.bytes == 2 * triangle + 12 && first.textureBytes == 12 && sink.bound.size() == 3 &&
                sink.bound[0].value == 9 && sink.bound[1].channel == Sink::Channel::normal &&
                sink.submitted == 1,
            "Grouped map upload with copied pixels");
    auto mat = [&](auto id) { return scene.draws[stream.draw(id)].material; };
    require(scene.materials[mat(a)].surfaceFactors().z == .7f &&
                scene.materials[mat(b)].surfaceFactors().z == 0,
            "Initial flat normal enabled only when mapped");
    stream.maps(a, {.albedo = tex(35)});
    auto insufficient = stream.flush(7, sink);
    require(insufficient.required == 8 && !insufficient.bytes && sink.submitted == 1, "Charge retained maps");
    const auto update = stream.flush(8, sink);
    require(!update.vertexBytes && update.bytes == 8 && sink.bound.size() == 2 && sink.bound[0].value == 35 &&
                scene.materials[mat(a)].surfaceFactors().z == 0,
            "Map-only edit");
    const auto before = stream.draw(a);
    stream.replace(a, face(5));
    const auto staged = stream.flush(triangle, sink);
    require(staged.bytes == triangle && staged.required == 8 && !staged.published &&
                stream.draw(a) == before && scene.draws[before].minimum.x == -1,
            "Hold until maps fit");
    const auto activated = stream.flush(8, sink);
    require(activated.bytes == 8 && activated.published == 1 && stream.draw(a) != before &&
                sink.bound[0].material == mat(a) && sink.bound[0].value == 35 &&
                scene.draws[stream.draw(a)].minimum.x == 4,
            "Rebind when physical page changes");
    stream.remove(a);
    const auto removal = stream.flush(4, sink);
    require(removal.bytes == 4 && sink.bound.size() == 1 && sink.bound[0].material == mat(b),
            "Unbind on remove");
    stream.rebind();
    require(stream.flush(4, sink).bytes == 4, "Restore lost device bindings");
    stream.maps(b, {});
    require(stream.flush(0, sink).published == 1 && sink.bound.empty(), "Clear all maps");
    stream.maps(b, {.albedo = input});
    stream.maps(b, {});
    require(!stream.pending() && !stream.flush(0).bytes, "Cancel unpublished map");
}

void mapLimits() {
    Scene scene;
    MeshStream stream(scene, {2050, 1, 8192}); // textureBytes holds 2,048 maps of four bytes.
    const auto mesh = face();
    Sink sink;
    const auto tiny = tex(4);
    require(map_detail::charge(tiny) == 65536, "Minimum committed resource");
    Texture tall{"tall", 1, 257, 1, Format::srgb8, std::vector<std::uint8_t>(257 * 4)};
    require(map_detail::charge(tall) == 2 * 65536, "Rows pad to 256 bytes");
    std::vector<MeshStream::Handle> ids;
    for (unsigned i = 0; i < 2048; ++i) {
        ids.push_back(stream.add(mesh));
        stream.maps(ids.back(), {.albedo = tiny});
    }
    const auto extra = stream.add(mesh);
    rejects<std::length_error>([&] { stream.maps(extra, {.albedo = tiny}); });
    rejects<std::length_error>([&] { stream.maps(ids.front(), {.albedo = tall}); });
    const auto unrelated = stream.add(mesh);
    for (unsigned i = 0; i < 257; ++i)
        stream.flush(16384, sink);
    require(!stream.pending() && stream.ready(extra) && stream.ready(unrelated) && sink.bound.size() == 2048,
            "Only textureBytes limits the maps of a stream, and a refused one leaves unrelated geometry live");
    stream.maps(ids.front(), {});
    rejects<std::length_error>([&] { stream.maps(extra, {.albedo = tiny}); });
    stream.flush(8192, sink);
    stream.maps(extra, {.albedo = tiny});
    stream.maps(extra, {});
    stream.maps(ids.front(), {.albedo = tiny});
    stream.remove(ids.front());
    stream.maps(extra, {.albedo = tiny});
    stream.flush(8192, sink);
    require(sink.bound.size() == 2048, "Cancellation and eviction return reserved bytes");

    Texture block{"BC7", 4, 4, 1, Format::bc7srgb, std::vector<std::uint8_t>(16)};
    rejects([&] { stream.maps(extra, {.albedo = block}); });
    Scene foreign;
    MeshStream other(foreign, {.capacity = 2, .triangles = 1, .textureBytes = 32,
                               .maxTextureDimension2D = 128, .bc7 = true});
    auto a = other.add(mesh), b = other.add(mesh);
    rejects([&] { other.maps(a, {.albedo = tall}); });
    other.maps(a, {.albedo = block, .normal = tex(4, Format::rgba8)});
    other.flush(1024, sink);
    other.maps(a, {.albedo = block});
    other.replace(b, face(2));
    sink.rejectBC = true;
    other.rebind();
    rejects([&] { other.flush(1024, sink); });
    sink.reject = true;
    rejects<std::length_error>([&] { other.clearMaps(sink); });
    require(other.pending() == 3 && sink.bound.size() == 2, "Failed reset is atomic");
    sink.reject = false;
    other.clearMaps(sink);
    require(other.pending() == 1 && sink.bound.empty() &&
                foreign.materials[foreign.draws[other.draw(a)].material].normalScale == 0,
            "Unsupported-device fallback drops only map edits");
    require(other.flush(1024, sink).published == 1 && !other.pending(), "Geometry resumes after rejection");
    other.maps(a, {.albedo = tiny});
    require(other.flush(4, sink).textureBytes == 4, "Portable maps can be installed after reset");
}

void validation() {
    Scene scene;
    rejects([&] { MeshStream invalid(scene, {0, 1}); });
    rejects([&] { MeshStream invalid(scene, {4, UINT32_MAX}); });
    rejects([&] { MeshStream invalid(scene, {UINT32_MAX, 1}); });
    require(scene.nodes.empty() && scene.indices.empty() && scene.vertices.empty(), "Invalid reservation");
    MeshStream stream(scene, {1, 2, 8});
    rejects([&] { MeshStream duplicate(scene, {1, 1}); });
    Scene foreign;
    MeshStream other(foreign, {1, 1});
    auto stale = other.add(face());
    require(!stream.alive(stale), "Foreign instance");
    rejects([&] { stream.remove(stale); });
    rejects([&] { (void)stream.add({}, {}); });
    rejects([&] { (void)stream.add(box()); });
    rejects([&] { (void)stream.add(face(), {.doubleSided = true}); });
    rejects([&] { (void)stream.add(face(), {.wireframe = true}); });
    rejects([&] { (void)stream.add(face(), {.albedo = 0}); });
    rejects([&] { (void)stream.add(face(), {.roughness = -1}); });
    rejects([&] { (void)stream.add(face(), {}, glm::mat4(0)); });
    auto id = stream.add(face());
    auto bad = face();
    bad.indices[2] = UINT32_MAX;
    rejects([&] { stream.replace(id, bad); });
    bad = face();
    bad.vertices[0].position.x = std::numeric_limits<float>::quiet_NaN();
    rejects([&] { stream.replace(id, bad); });
    bad = face();
    bad.vertices[0].tangent.w = 0;
    rejects([&] { stream.replace(id, bad); });
    rejects([&] { stream.maps(id, {.orm = tex(5)}); });
    auto image = tex(5);
    image.bytes.pop_back();
    rejects([&] { stream.maps(id, {.albedo = image}); });
    rejects([&] { stream.move(id, glm::scale(at(1e12f), glm::vec3(1e8f, 1, 1))); });
    stream.flush(triangle);
    stream.remove(id);
    rejects([&] { stream.move(id, at(1)); });
    rejects([&] { stream.material(id, {}); });
    require(!stream.pending() && stream.flush(1000).bytes == 0, "Remove cancels partial upload");
    auto newId = stream.add(face(1));
    scene.draws[0].node++;
    rejects([&] { stream.flush(1000); });
    --scene.draws[0].node;
    ++scene.deform.revision;
    rejects([&] { stream.flush(1000); });
    --scene.deform.revision;
    scene.indices.pop_back();
    rejects([&] { stream.replace(newId, face()); });
}

void animatedPrefix() {
    MeshBuilder builder;
    const auto look = builder.material({});
    for (float x : {-4.f, 0.f, 4.f})
        builder.mesh(face(x), look);
    auto scene = builder.finish();
    // Keep draw zero static. The two animated draws have disjoint local bounds.
    constexpr MeshStream::Prefix prefix{1, 3};
    constexpr MeshStream::Limits limits{1, 2};
    std::vector<Vertex> pose(scene.vertices.begin() + 3, scene.vertices.end());
    {
        auto copy = scene;
        MeshStream ordinary(copy, limits);
        rejects([&] { ordinary.publishVertices(pose); });
        require(!copy.deform.revision, "Ordinary stream accepted animated vertices");
    }
    const MeshStream::Prefix malformed[]{{3, 9}, {3, 3}, {1, 9}, {1, 2}, {1, 4}};
    for (const auto bad : malformed) {
        rejects([&] { MeshStream invalid(scene, limits, bad); });
        require(scene.draws.size() == 3 && scene.vertices.size() == 9 && scene.indices.size() == 9 &&
                    scene.deform.firstVertex == UINT32_MAX && scene.deform.firstDraw == UINT32_MAX,
                "Failed prefix reservation changed the scene");
    }
    auto crossed = scene;
    crossed.indices[2] = 3; // A static draw reads the animated range.
    rejects([&] { MeshStream invalid(crossed, limits, prefix); });
    crossed = scene;
    crossed.indices[3] = 2; // An animated draw reads the static range.
    rejects([&] { MeshStream invalid(crossed, limits, prefix); });

    MeshStream stream(scene, limits, prefix);
    const auto* storage = scene.vertices.data();
    const auto indices = scene.indices;
    const auto& d = scene.deform;
    require(d.firstDraw == 1 && d.firstVertex == 3 && !d.revision, "Wrong combined upload suffix");
    auto expected = d.history;
    std::uint64_t revision = 0;
    const auto changed = [&](unsigned first, unsigned count) {
        expected[Scene::Deformation::index(++revision)] = {first, count};
        require(d.revision == revision && d.recorded == revision && d.history == expected,
                "Page and animation publication must share one ordered history");
    };
    const auto id = stream.add(face());
    require(!stream.flush(triangle).published && !stream.ready(id), "Page should still be partial");
    changed(9, 3);
    const auto before = scene.vertices;
    pose[0].position.y = -.5f; // A partial copy would already change the first vertex.
    pose[2].uv = {.75f, .5f};
    pose[5].color.x = .25f;
    rejects([&] { stream.publishVertices(std::span(pose).first(5)); });
    rejects([&] { stream.publishVertices(before); });
    const auto invalid = [&](auto edit) {
        auto bad = pose;
        edit(bad.back());
        rejects([&] { stream.publishVertices(bad); });
    };
    invalid([](Vertex& v) { v.position.x = 0; }); // Inside the union but outside this draw.
    invalid([](Vertex& v) { v.position.z = std::numeric_limits<float>::quiet_NaN(); });
    invalid([](Vertex& v) { v.uv.y = std::numeric_limits<float>::infinity(); });
    invalid([](Vertex& v) { v.color.w = 1.1f; });
    invalid([](Vertex& v) { v.normal = glm::vec3(v.tangent); });
    invalid([](Vertex& v) { v.tangent.w = 0; });
    require(scene.vertices.data() == storage && !std::memcmp(storage, before.data(), before.size() * sizeof(Vertex)) &&
                d.history == expected && d.revision == revision && d.recorded == revision && stream.pending() == 1,
            "Rejected pose changed geometry, upload history or pending pages");

    stream.publishVertices(pose);
    changed(3, 6);
    require(scene.vertices.data() == storage && !std::memcmp(storage, before.data(), triangle) &&
                !std::memcmp(storage + 3, pose.data(), 2 * triangle) && !std::memcmp(storage + 9, before.data() + 9, 4 * triangle),
            "Pose did not replace exactly the animated prefix");
    require(stream.flush(triangle).published == 1 && stream.draw(id) == 3, "Lost partial page across pose");
    changed(12, 3);
    stream.replace(id, face(8));
    for (unsigned i = 0; i < Scene::Deformation::HISTORY; ++i) {
        pose[0].position.y = i % 2 ? -.5f : -.25f;
        require(scene.vertices[3].position.y != pose[0].position.y, "Stream borrowed the caller's vertex array");
        stream.publishVertices(pose);
        changed(3, 6);
    }
    require(stream.flush(2 * triangle).published == 1 && stream.draw(id) == 4, "Page swap after history wrap");
    changed(15, 6);
    require(scene.vertices.data() == storage && scene.indices == indices &&
                !std::memcmp(storage + 3, pose.data(), 2 * triangle), "Page swap damaged the animated prefix");
    ++scene.deform.revision;
    rejects([&] { stream.publishVertices(pose); });
    --scene.deform.revision;
    scene.indices.pop_back();
    rejects([&] { stream.publishVertices(pose); });
}

void gameplay() {
    MeshBuilder builder;
    builder.mesh(face(), builder.material({}));
    Scene scene = builder.finish();
    MeshStream stream(scene, {1, 1});
    game::World world(scene, 1);
    auto pool = world.pool(std::array{0u});
    auto actor = world.spawn(pool, at(.3f), {.layers = 2});
    auto mesh = stream.add(face());
    stream.flush(triangle);
    world.update();
    game::Picker picker(world);
    picker.refit();
    const auto fixed = picker.raycast(ray, 1), pooled = picker.raycast(ray, 2);
    require(fixed && pooled && fixed->draw == stream.draw(mesh) && pooled->draw == 0,
            "Layer picking");
    Renderer<> renderer(scene);
    auto prepare = [&](unsigned mask) -> const auto& {
        return renderer.prepare(testView, {}, stream.policy(world.policy(mask)));
    };
    require(prepare(1).opaque == std::vector{stream.draw(mesh)} && prepare(2).opaque == std::vector{0u},
            "Layer policy");
    world.move(actor, at(.7f), game::Motion::teleport);
    world.update();
    stream.replace(mesh, face(8));
    stream.flush(triangle);
    world.touch();
    require(picker.stale() && prepare(2).instances[0].previous == at(.7f), "Forward base history");
    picker.refit();
    require(!picker.raycast(ray, 1) && prepare(1).opaque.empty(), "Picker and culling after relocation");
}

// Verify multi-word bitset traversal (dirty/mapped across 64-slot boundaries),
// inline vs heap map submission, and unpadded staging across partial uploads.
void sparseAndStaging() {
    Scene scene;
    constexpr unsigned capacity = 195, maxTriangles = 6;
    MeshStream stream(scene, {capacity, maxTriangles, 4096});
    Sink sink;
    const auto mesh1 = face();
    std::vector<MeshStream::Handle> ids;
    ids.reserve(capacity);
    for (unsigned i = 0; i < capacity; ++i)
        ids.push_back(stream.add(mesh1));
    while (stream.pending())
        stream.flush(8 * maxTriangles * triangle, sink);
    require(stream.live() == capacity && !stream.pending(), "Initial multi-word fill");

    // Advance cursor to 65, then dirty sparse slots wrapping around word boundaries.
    stream.replace(ids[64], face(2));
    require(stream.flush(maxTriangles * triangle, sink).published == 1, "Advance cursor past word 0");
    stream.replace(ids[0], face(10));
    stream.replace(ids[63], face(11));
    stream.replace(ids[64], face(12));
    stream.replace(ids[194], face(13));
    const auto firstHalf = stream.flush(2 * maxTriangles * triangle, sink);
    require(firstHalf.published == 2 && firstHalf.pending == 2 &&
                scene.draws[stream.draw(ids[194])].minimum.x == 12.f &&
                scene.draws[stream.draw(ids[0])].minimum.x == 9.f &&
                scene.draws[stream.draw(ids[63])].minimum.x == -1.f &&
                scene.draws[stream.draw(ids[64])].minimum.x == 1.f,
            "Cyclic wrap-around across 64-slot bitset words");
    const auto secondHalf = stream.flush(2 * maxTriangles * triangle, sink);
    require(secondHalf.published == 2 && !secondHalf.pending &&
                scene.draws[stream.draw(ids[63])].minimum.x == 10.f &&
                scene.draws[stream.draw(ids[64])].minimum.x == 11.f,
            "Remaining sparse slots publish in order");

    // Sparse mapped slots: ascending order, page swap + clear + update in one flush.
    stream.maps(ids[194], {.albedo = tex(194)});
    stream.maps(ids[0], {.albedo = tex(1)});
    stream.maps(ids[64], {.albedo = tex(64)});
    stream.maps(ids[127], {.albedo = tex(127)});
    require(stream.flush(4096, sink).published == 4 && sink.bound.size() == 4 && sink.bound[0].value == 1 &&
                sink.bound[1].value == 64 && sink.bound[2].value == 127 && sink.bound[3].value == 194,
            "Sparse mapped bindings stay ordered");
    const auto mat64Before = scene.draws[stream.draw(ids[64])].material;
    stream.maps(ids[0], {});
    stream.replace(ids[64], face(15));
    stream.maps(ids[194], {.albedo = tex(200)});
    require(stream.flush(maxTriangles * triangle + 4096, sink).published == 3 && sink.bound.size() == 3 &&
                sink.bound[0].value == 64 && sink.bound[0].material != mat64Before &&
                sink.bound[0].material == scene.draws[stream.draw(ids[64])].material &&
                sink.bound[1].value == 127 && sink.bound[2].value == 200,
            "Merged edits update swapped page, clear and replace maps atomically");
    stream.remove(ids[127]);
    require(stream.flush(4096, sink).bytes == 8 && sink.bound.size() == 2 && sink.bound[0].value == 64 &&
                sink.bound[1].value == 200,
            "Removing a sparse mapped slot updates mapped bitset");

    // Exceed the inline binding buffer (> 64 maps) and verify clearMaps keeps geometry pending.
    for (unsigned i = 1; i <= 25; ++i)
        stream.maps(ids[i], {.albedo = tex(static_cast<std::uint8_t>(i)),
                             .normal = tex(static_cast<std::uint8_t>(100 + i), Format::rgba8),
                             .orm = tex(static_cast<std::uint8_t>(200 + i), Format::rgba8)});
    while (stream.pending())
        stream.flush(8 * maxTriangles * triangle + 4096, sink);
    require(sink.bound.size() == 77 && sink.bound[0].value == 1 && sink.bound[1].value == 101 &&
                sink.bound[2].value == 201 && sink.bound[75].value == 64 && sink.bound[76].value == 200,
            "Vector fallback preserves ascending map binding order");
    stream.maps(ids[1], {.albedo = tex(99)});
    stream.replace(ids[65], face(20));
    stream.clearMaps(sink);
    require(sink.bound.empty() && stream.pending() == 1 &&
                stream.flush(maxTriangles * triangle, sink).published == 1 && !stream.pending() &&
                scene.draws[stream.draw(ids[65])].minimum.x == 19.f,
            "clearMaps resets multi-word mapped state without dropping geometry");

    // Partial upload straddling the actual-vertex / padding boundary, plus size superseding.
    Geometry three = triangles(std::array{
        glm::vec3(0, 0, 0), glm::vec3(1, 0, 0), glm::vec3(0, 1, 0), glm::vec3(2, 0, 0), glm::vec3(3, 0, 0),
        glm::vec3(2, 1, 0), glm::vec3(4, 0, 0), glm::vec3(5, 0, 0), glm::vec3(4, 1, 0)});
    stream.replace(ids[65], three);
    require(!stream.flush(2 * triangle).published && !stream.flush(2 * triangle).published &&
                stream.flush(2 * triangle).published == 1,
            "Straddled partial copy and padding publish on final chunk");
    const auto& d = scene.draws[stream.draw(ids[65])];
    for (unsigned i = 0; i < 9; ++i)
        require(scene.vertices[scene.indices[d.firstIndex + i]].position == three.vertices[i].position,
                "Copied vertices across partial chunks");
    for (unsigned i = 9; i < d.indexCount; ++i)
        require(scene.vertices[scene.indices[d.firstIndex + i]].position == three.vertices[0].position,
                "Padded tail vertices match first vertex");

    // Supersede small -> larger and larger -> smaller in-flight staging buffers.
    Geometry six = triangles(std::array{
        glm::vec3(0, 0, 0), glm::vec3(1, 0, 0), glm::vec3(0, 1, 0), glm::vec3(1, 0, 0), glm::vec3(2, 0, 0),
        glm::vec3(1, 1, 0), glm::vec3(2, 0, 0), glm::vec3(3, 0, 0), glm::vec3(2, 1, 0), glm::vec3(3, 0, 0),
        glm::vec3(4, 0, 0), glm::vec3(3, 1, 0), glm::vec3(4, 0, 0), glm::vec3(5, 0, 0), glm::vec3(4, 1, 0),
        glm::vec3(5, 0, 0), glm::vec3(6, 0, 0), glm::vec3(5, 1, 0)});
    stream.replace(ids[65], face(3));
    (void)stream.flush(triangle);
    stream.replace(ids[65], six);
    require(stream.flush(maxTriangles * triangle).published == 1, "Grow superseded staging buffer");
    const auto& dLarge = scene.draws[stream.draw(ids[65])];
    for (unsigned i = 0; i < 18; ++i)
        require(scene.vertices[scene.indices[dLarge.firstIndex + i]].position == six.vertices[i].position,
                "Grown superseded mesh matches");
    stream.replace(ids[65], six);
    (void)stream.flush(triangle);
    stream.replace(ids[65], face(7));
    require(stream.flush(maxTriangles * triangle).published == 1, "Reuse larger staging buffer for smaller mesh");
    const auto& dSmall = scene.draws[stream.draw(ids[65])];
    for (unsigned i = 3; i < dSmall.indexCount; ++i)
        require(scene.vertices[scene.indices[dSmall.firstIndex + i]].position == glm::vec3(6, -1, 0),
                "Shrunk superseded mesh pads cleanly");
}

// Thirty simulated minutes of updates at 60 ticks/second. No GPU or timing
// claims. Every edit replaces one page while another version stays visible.
void churn() {
    Scene scene;
    MeshStream stream(scene, {16, 2, 4});
    auto small = face(), large = plane(1, 1);
    std::array<MeshStream::Handle, 16> ids;
    for (auto& id : ids)
        id = stream.add(large);
    while (stream.pending())
        stream.flush(16 * triangle);
    const auto* data = scene.vertices.data();
    const auto* indices = scene.indices.data();
    const auto* materials = scene.materials.data();
    Sink sink;
    for (unsigned tick = 0; tick < 30 * 60 * 60; ++tick) {
        auto& id = ids[tick % ids.size()];
        const auto& part = (tick / ids.size()) % 2 ? large : small;
        if (tick % 17 == 0) {
            stream.remove(id);
            id = stream.add(part);
        } else
            stream.replace(id, part);
        if (tick % ids.size() == 0)
            stream.maps(id, {.albedo = tex(static_cast<std::uint8_t>(tick / ids.size()))});
        const auto budget = 2 * triangle + 4;
        auto stats = stream.flush(budget, sink);
        require(stats.bytes <= budget && stats.published == 1 && !stats.pending &&
                    stream.live() == ids.size() && stream.ready(id) && scene.vertices.data() == data &&
                    scene.indices.data() == indices && scene.materials.data() == materials &&
                    scene.nodes.size() == ids.size() + 1 && sink.bound.size() == 1 &&
                    sink.bound[0].material == scene.draws[stream.draw(ids[0])].material,
                "Unbounded or stale residency under churn");
    }
}
} // namespace

int main() try {
    pages();
    pressure();
    textures();
    mapLimits();
    validation();
    animatedPrefix();
    gameplay();
    sparseAndStaging();
    churn();
    std::cout << "Live mesh stream: budgets, pages, maps, policy and 108000 simulated ticks passed\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << "Live mesh stream failed: " << e.what() << '\n';
    return 1;
}
