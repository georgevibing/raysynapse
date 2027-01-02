// Models that follow joints and have simpler versions: what the reader gives, what
// a stage draws, and damage. raysynapse/animation/body-tests.mjs writes the files
// and passes their folder.
#include "../assets/pages.hpp"
#include "../render/renderer.hpp"
#include "stage.hpp"
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <optional>
#include <random>
#include <set>
#include <thread>

namespace {
using namespace raysynapse;
namespace clusters = render::clusters;
using Bytes = std::vector<std::byte>;

void check(bool ok, const std::string& what) {
    if (!ok)
        throw std::runtime_error(what);
}
Bytes read(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    check(file.good(), "No file " + path.string());
    Bytes out(std::size_t(file.tellg()));
    file.seekg(0);
    file.read(reinterpret_cast<char*>(out.data()), std::streamsize(out.size()));
    return out;
}
// Empty when the bytes load, and else what the reader says.
std::string refusal(const Bytes& bytes, std::shared_ptr<clusters::Source> pages = {}) {
    try {
        render::Scene scene;
        (void)animation::appendActor(scene, bytes, {.sourceName = "hero.rig", .pages = std::move(pages)});
        return {};
    } catch (const std::runtime_error& error) {
        return error.what();
    }
}
std::uint32_t word(const Bytes& bytes, std::size_t at) {
    std::uint32_t out = 0;
    std::memcpy(&out, bytes.data() + at, 4);
    return out;
}
// Where the payload of a chunk starts.
std::size_t chunk(const Bytes& bytes, const char (&tag)[5], std::uint32_t version) {
    for (std::size_t at = bytes.size() - 16; at > 0; --at)
        if (!std::memcmp(bytes.data() + at, tag, 4) && word(bytes, at + 4) == version && word(bytes, at + 12) <= bytes.size() - at - 16)
            return at + 16;
    throw std::runtime_error(std::string("No chunk ") + tag);
}

// The joints and weights of a corner, in any order.
using Follows = std::set<std::pair<std::uint32_t, std::uint32_t>>;

void reader(const std::filesystem::path& dir, const char* name) {
    const auto plain = read(dir / (std::string(name) + "-plain.rig")), full = read(dir / (std::string(name) + ".rig"));
    render::Scene before, after;
    animation::ActorDetail none, detail;
    const auto a = animation::appendActor(before, plain, {.sourceName = name, .detail = &none});
    const auto b = animation::appendActor(after, full, {.sourceName = name, .detail = &detail});
    check(none.levels.empty() && none.levelIndices.empty() && none.clusters.empty(), "A model without the option has no versions");
    check(before.indices.size() == after.indices.size() && before.draws.size() == after.draws.size() && a.rig.vertices.size() == b.rig.vertices.size() &&
              after.levels.empty() && after.clusters.empty(),
          "The scene is the one of a model without the option");
    // Its vertices are in another order, and its weights are rounded. Every corner is still the one that it was.
    const auto weight = [](const animation::Influence& f, std::uint32_t joint) {
        float sum = 0;
        for (std::size_t i = 0; i < f.weights.size(); ++i)
            sum += f.bindings[i] == joint ? f.weights[i] : 0;
        return sum;
    };
    for (std::size_t i = 0; i < before.indices.size(); ++i) {
        const auto v = before.indices[i], w = after.indices[i];
        check(!std::memcmp(&a.rig.vertices[v], &b.rig.vertices[w], sizeof(render::Vertex)), "Every corner is the one of a model without the option");
        for (const auto joint : a.rig.influences[v].bindings)
            check(std::abs(weight(a.rig.influences[v], joint) - weight(b.rig.influences[w], joint)) < .002f, "It follows the same joints");
    }
    if (!std::strcmp(name, "small")) {
        check(detail.levels.empty() && detail.clusters.empty(), "A few triangles need no versions");
        return;
    }
    check(!detail.levels.empty() && !detail.clusters.empty(), "The versions are there");
    // To a reader that does not know this version of the clusters they are not
    // there, and all else is the same.
    auto later = full;
    const std::uint32_t version = 9;
    std::memcpy(later.data() + chunk(full, "CLUS", 3) - 12, &version, 4);
    render::Scene seen;
    animation::RigPackInfo info;
    animation::ActorDetail rest;
    const auto same = animation::appendActor(seen, later, {.sourceName = name, .info = &info, .detail = &rest});
    check(info.mesh.skippedOptionalExtensions == 1 && rest.clusters.empty() && rest.levelIndices == detail.levelIndices &&
              seen.indices == after.indices && same.rig.vertices.size() == a.rig.vertices.size(),
          "A reader that does not know the clusters passes over them");
    int corners = 0, meshes = 0;
    for (std::size_t draw = 0; draw < after.draws.size(); ++draw) {
        const auto number = detail.clusters.draws.at(draw);
        if (number == clusters::NONE)
            continue;
        ++meshes;
        const auto& mesh = *detail.clusters.meshes.at(number);
        check(mesh.body == b.rig.bindings.size() && mesh.joints.size() > mesh.records.size() && mesh.head.joints == 0, "The mesh knows its body");
        std::map<std::tuple<int, int, int>, std::vector<Follows>> known;
        const auto place = [&](glm::vec3 p) { // On the grid of the clusters.
            const auto n = (glm::dvec3(p) - glm::dvec3(mesh.head.origin)) / double(mesh.head.step);
            return std::tuple(int(std::lround(n.x)), int(std::lround(n.y)), int(std::lround(n.z)));
        };
        const auto& d = after.draws[draw];
        for (auto i = d.firstIndex; i < d.firstIndex + d.indexCount; ++i) {
            const auto v = after.indices[i];
            Follows own;
            for (int k = 0; k < 8; ++k)
                if (const auto w = std::uint32_t(std::lround(b.rig.influences[v].weights[k] * float(clusters::WHOLE))))
                    own.emplace(b.rig.influences[v].bindings[k], w);
            known[place(b.rig.vertices[v].position)].push_back(own);
        }
        std::uint32_t finest = 0;
        for (std::size_t r = 0; r < mesh.records.size(); ++r) {
            const auto& record = mesh.records[r];
            check(clusters::joints(mesh, r).size() <= clusters::JOINTS, "Joints of a record");
            for (std::uint32_t k = 0; record.group() && k < (record.count & ~clusters::GROUP); ++k) {
                const auto page = mesh.page(record.to);
                const auto c = clusters::cluster(page, record.at + k);
                if (c.finer != clusters::NONE)
                    continue;
                finest += c.triangles();
                const auto names = clusters::numbers(page, c.own & 0xffff, c.own >> 16);
                const std::uint32_t most = c.skin >> 16;
                for (std::uint32_t i = 0; i < c.corners(); i += 7, ++corners) {
                    Follows own;
                    for (const auto n : clusters::numbers(page, (c.skin & 0xffff) + i * ((most + 1) / 2), most))
                        if (n >> 5)
                            own.emplace(names[n & 31], n >> 5);
                    const auto at = known.find(place(clusters::corner(mesh.head, page, c, i).position));
                    check(at != known.end() && std::ranges::find(at->second, own) != at->second.end(), "A corner lost its place or its joints");
                }
            }
        }
        check(finest * 3 == d.indexCount, "The finest clusters hold the triangles of the draw");
    }
    check(corners > 1000 && meshes == (std::strcmp(name, "body") ? 1 : 2), "Not all draws have clusters");
}

void damage(const std::filesystem::path& dir) {
    const auto good = read(dir / "body.rig");
    check(refusal(good).empty(), "The file itself is fine");
    const auto said = [](const std::string& error, std::string_view reason) {
        check(error.find("hero.rig") != std::string::npos && error.find(reason) != std::string::npos,
              "Expected the name of the model and '" + std::string(reason) + "' in: " + error);
    };
    const auto start = chunk(good, "CLUS", 3), levels = chunk(good, "LODS", 1);
    const auto with = [&](std::size_t at, std::uint32_t value) {
        auto copy = good;
        std::memcpy(copy.data() + at, &value, 4);
        return copy;
    };
    // The parts of the chunk, as cluster-pack.mjs describes them.
    const auto at = [&](std::size_t w) { return start + 4 * w; };
    const auto w = [&](std::size_t n) { return word(good, at(n)); };
    const std::size_t draws = 1, heads = draws + 1 + w(draws) + 1, meshes = w(heads - 1), records = heads + 12 * meshes + 1, count = w(records - 1);
    const std::size_t table = records + 12 * count + 1, names = w(table - 1), sizes = table + names + 1, pages = sizes + w(sizes - 1);
    const auto body = std::uint32_t([&] {
        render::Scene s;
        return animation::appendActor(s, good).rig.bindings.size();
    }());
    said(refusal(with(start, 7)), "invalid layout of the clusters");
    said(refusal(with(at(heads + 11), 1)), "the joints of a mesh outside the list");
    said(refusal(with(at(heads + 12 + 11), std::uint32_t(names))), "joints that no record follows");
    said(refusal(with(at(heads + 12 + 11), std::uint32_t(names + 1))), "the joints of a mesh outside the list");
    said(refusal(with(at(heads + 12 + 11), clusters::NONE)), "joints that no record follows");
    said(refusal(with(at(table), 40u << 24 | (w(table) & 0xffffff))), "the joints of a record outside its mesh");
    said(refusal(with(at(table), (w(table) & 0xff000000) | 0xffffff)), "the joints of a record outside its mesh");
    const auto list = table + (w(table) & 0xffffff); // Joints of the first record.
    said(refusal(with(at(list), w(list) | 0xffff)), "a record that follows a missing joint");
    // One joint fewer than what is below: a cluster would leave the box that it
    // is tested with.
    if ((w(table) >> 24) > 1)
        said(refusal(with(at(table), w(table) - (1u << 24))), "does not know");
    const auto head = [&](std::size_t field) { return pages + field; };
    said(refusal(with(at(head(13)), 9u << 16 | (w(head(13)) & 0xffff))), "the weights of a cluster outside its page");
    said(refusal(with(at(head(13)), 0xffffu | (w(head(13)) & 0xffff0000))), "the weights of a cluster outside its page");
    said(refusal(with(at(head(13)), w(head(13)) - 1)), "the weights of a cluster in another place"); // Where the shaders would not look.
    said(refusal(with(at(head(14)), w(head(14)) & 0xffff)), "the joints of a cluster outside its page");
    said(refusal(with(at(head(15)), 33u << 16 | (w(head(15)) & 0xffff))), "the joints of a cluster outside its page");
    const auto skin = pages + (w(head(13)) & 0xffff), own = pages + (w(head(14)) & 0xffff);
    said(refusal(with(at(skin), w(skin) ^ 1u << 5)), "a corner whose weights do not add up");
    said(refusal(with(at(skin), w(skin) | 31)), "a corner that follows a missing joint");
    said(refusal(with(at(own), (w(own) & 0xffff0000) | body)), "a cluster that follows a missing joint");
    said(refusal(with(levels + 4, 99)), "Invalid simpler version");
    said(refusal(with(levels + 16, 0x7fc00000)),
         "Invalid simpler version"); // An error that is no number.

    // Cut off anywhere, a file is refused and says which one it is.
    int cuts = 0;
    for (std::size_t length = 0; length < good.size(); length += 1 + good.size() / 400, ++cuts)
        check(refusal(Bytes(good.begin(), good.begin() + std::ptrdiff_t(length))).find("hero.rig") != std::string::npos,
              "A cut file is refused by name");
    // So is a chunk that is cut while the file around it says so.
    for (const auto keep : {0u, 3u, 4u, 8u, 40u, 1000u, 100000u}) {
        Bytes copy(good.begin(), good.begin() + std::ptrdiff_t(start + keep));
        std::memcpy(copy.data() + start - 4, &keep, 4);
        said(refusal(copy), "'CLUS' v3");
    }
    // Random damage is either harmless or refused by name. Nothing reads outside
    // its list.
    std::mt19937 random(7);
    int refused = 0;
    for (int i = 0; i < 600; ++i) {
        auto copy = good;
        const auto inside = i % 2 ? start + random() % (4 * (pages + 400)) : start + random() % (good.size() - start);
        copy[inside] = std::byte(random());
        if (const auto error = refusal(copy); !error.empty()) {
            check(error.find("hero.rig") != std::string::npos, "Refused without a name: " + error);
            ++refused;
        }
    }
    check(refused > 100, "Random damage goes unseen");
    std::printf("%d cuts and %d of 600 damaged files refused by name\n", cuts, refused);

    // A stage keeps what it had.
    stage::Stage stage;
    const auto kept = stage.load(good, "kept");
    try {
        (void)stage.load(with(at(skin), w(skin) ^ 1u << 5), "broken");
        check(false, "A stage must refuse a damaged model");
    } catch (const std::runtime_error& error) {
        check(std::string(error.what()).starts_with("broken: "), std::string("The stage names the model: ") + error.what());
    }
    check(stage.stats().models == 1 && stage.loaded(kept), "And keeps the others");
}

// Pages in the file beside the model.
void apart(const std::filesystem::path& dir) {
    const auto rig = read(dir / "apart.rig");
    check(refusal(rig).find("openPages()") != std::string::npos, "Without its pages the model says what to do");
    const auto source = assets::openPages(dir / "apart.pages");
    render::Scene scene;
    animation::ActorDetail detail;
    (void)animation::appendActor(scene, rig, {.sourceName = "apart.rig", .pages = source, .detail = &detail});
    int read = 0;
    for (const auto& mesh : detail.clusters.meshes)
        for (std::uint32_t page = 0; page < mesh->head.pages; ++page) {
            if (mesh->here(page))
                continue;
            const auto& away = mesh->away[page];
            source->ask(away.at, away.words);
            std::vector<std::uint32_t> words;
            auto state = clusters::Source::State::reading;
            for (int i = 0; i < 5000 && state == clusters::Source::State::reading; ++i) {
                state = source->take(away.at, words);
                if (state == clusters::Source::State::reading)
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            check(state == clusters::Source::State::ready, "A page did not come");
            clusters::check(*mesh, page, words);
            ++read;
            // A page with the right sum can still be wrong.
            auto broken = *mesh;
            const auto c = clusters::cluster(words, 0);
            words[c.skin & 0xffff] ^= 1u << 5;
            broken.away[page].sum = clusters::checksum(words);
            try {
                clusters::check(broken, page, words);
                check(false, "A page with wrong weights passes");
            } catch (const std::runtime_error& error) {
                check(std::string(error.what()).find("do not add up") != std::string::npos, error.what());
            }
        }
    check(read > 0, "No page is in the other file");
}

glm::mat4 at(float z, float scale = 1) {
    return glm::scale(glm::translate(glm::mat4(1), {0, 0, z}), glm::vec3(scale));
}

// The clusters of a copy, moved by the matrices that its style has, end where its own triangles are. Returns how far
// from its place at rest the farthest corner is.
float posed(const render::Scene& scene, const render::Draw& whole, const render::DrawStyle& style, const render::Scene& plain, const render::Draw& draw,
           const animation::Rig& rig) {
    const auto& mesh = *scene.clusters.meshes.at(style.clusters);
    const auto place = [&](glm::vec3 p) {
        const auto n = (glm::dvec3(p) - glm::dvec3(mesh.head.origin)) / double(mesh.head.step);
        return std::tuple(int(std::lround(n.x)), int(std::lround(n.y)), int(std::lround(n.z)));
    };
    std::map<std::tuple<int, int, int>, std::vector<glm::vec3>> moved;
    for (std::uint32_t i = 0; i < draw.indexCount; ++i)
        moved[place(rig.vertices[plain.indices[draw.firstIndex + i]].position)].push_back(scene.vertices[scene.indices[whole.firstIndex + i]].position);
    float most = 0, turned = 0;
    for (const auto& record : mesh.records)
        for (std::uint32_t k = 0; record.group() && k < (record.count & ~clusters::GROUP); ++k) {
            const auto page = mesh.page(record.to);
            const auto c = clusters::cluster(page, record.at + k);
            if (c.finer != clusters::NONE)
                continue;
            const auto names = clusters::numbers(page, c.own & 0xffff, c.own >> 16);
            const std::uint32_t wide = c.skin >> 16;
            for (std::uint32_t i = 0; i < c.corners(); ++i) {
                const glm::vec4 rest(clusters::corner(mesh.head, page, c, i).position, 1);
                glm::vec3 at(0);
                for (const auto n : clusters::numbers(page, (c.skin & 0xffff) + i * ((wide + 1) / 2), wide))
                    if (n >> 5)
                        at += glm::vec3(style.joints[names[n & 31]] * rest) * (float(n >> 5) / float(clusters::WHOLE));
                float nearest = 1;
                for (const auto p : moved.at(place(rest)))
                    nearest = std::min(nearest, glm::distance(p, at));
                most = std::max(most, nearest);
                turned = std::max(turned, glm::distance(at, glm::vec3(rest)));
            }
        }
    check(most < 1e-4f, "The matrices put a corner " + std::to_string(most) + " m away from its triangle");
    return turned;
}

void drawn(const std::filesystem::path& dir, stage::Skin skin) {
    const auto bytes = read(dir / "body.rig");
    stage::Stage stage({}, skin);
    const auto model = stage.load(bytes, "body");
    check(stage.scene().clusters.meshes.size() == 2, "Its clusters are there once, whatever copies come");
    check(stage.stats().indexBytes == 0, "Every copy pays for its own triangles");
    const auto near = stage.spawn(model, at(0)), far = stage.spawn(model, at(-8));
    const auto each = stage.stats().indexBytes / 2;
    render::Scene plain;
    animation::ActorDetail detail;
    const auto actor = animation::appendActor(plain, bytes, {.detail = &detail});
    check(each == (plain.indices.size() + detail.levelIndices.size()) * 4, "With the simpler versions");
    const auto small = stage.spawn(model, at(-8.5f, .05f));
    (void)stage.update(.5);
    std::optional<render::Renderer<1>> renderer(stage.scene());
    const render::Perspective camera{{0, 1, 1.5f}, {0, 0, -1}, glm::half_pi<float>(), 1, .1f, 5000};
    std::vector<render::Draw> ranges;
    const auto frame = [&] {
        const auto& packet = renderer->prepare({camera, 1000, 1000}, {}, stage.policy());
        ranges.assign(packet.ranges.begin(), packet.ranges.end());
        return stage.stats().simplified;
    };
    // The triangles that a copy draws, all of them over its own vertices.
    const auto triangles = [&](float z) {
        std::uint32_t count = 0;
        std::set<std::uint32_t> firsts;
        for (unsigned id = 0; id < stage.scene().draws.size(); ++id) {
            const auto& whole = stage.scene().draws[id];
            if (renderer->output().instances[id].world[3].z != z || whole.indexCount <= 3) // Not a free place.
                continue;
            const auto first = ranges.empty() ? whole.firstIndex : ranges[id].firstIndex,
                       size = ranges.empty() ? whole.indexCount : ranges[id].indexCount;
            const auto lowest = [&](std::uint32_t from, std::uint32_t n) {
                const auto part = std::span(stage.scene().indices).subspan(from, n);
                return std::pair(*std::ranges::min_element(part), *std::ranges::max_element(part));
            };
            const auto all = lowest(whole.firstIndex, whole.indexCount), some = lowest(first, size);
            check(some.first >= all.first && some.second <= all.second, "A version uses the vertices of another part");
            count += size / 3;
        }
        return count;
    };
    check(frame() > 0, "A distant body draws fewer triangles");
    const auto all = std::uint32_t(plain.indices.size() / 3), close = triangles(0), away = triangles(-8), tiny = triangles(-8.5f);
    check(close > all / 2 && away < all / 3 && tiny < away, "The nearer and larger, the more triangles: " + std::to_string(close) + ", " +
                                                                std::to_string(away) + " and " + std::to_string(tiny) + " of " + std::to_string(all));
    // Shadows use the same error and select their clusters separately.
    unsigned offered = 0, clustered = 0, shaped = 0;
    float turned = 0;
    for (unsigned id = 0; id < stage.scene().draws.size(); ++id) {
        render::DrawStyle style{};
        stage.policy().configure(id, stage.scene().materials[stage.scene().draws[id].material], style);
        const auto whole = stage.scene().draws[id];
        check((style.clusters != clusters::NONE) == !style.joints.empty(), "Clusters of a body come with its joints");
        shaped += style.unclustered != nullptr;
        if (!style.joints.empty()) {
            const auto from = std::ranges::find(detail.clusters.draws, style.clusters) - detail.clusters.draws.begin();
            check(style.joints.size() == actor.rig.bindings.size() && std::size_t(from) < plain.draws.size(), "One for each");
            if (++clustered && skin == stage::Skin::cpu)
                turned = std::max(turned, posed(stage.scene(), whole, style, plain, plain.draws[from], actor.rig));
        }
        if (style.levels.empty())
            continue;
        ++offered;
        check(style.levels[0].firstIndex + style.levelShift > whole.firstIndex && std::abs(style.levelError - 1) < 1e-3f,
              "Shadows get the versions of this copy");
    }
    check(offered == 3 * 3, "Three parts of every copy have versions");
    check(clustered == 2 * 3 && shaped == 3, "Two have clusters, and the one with shape keys says why it has none");
    check(turned > .1f || skin == stage::Skin::gpu, "They follow the pose");
    // A static model pushes the animated ones to later places. They keep their
    // versions.
    const auto before = triangles(-8);
    // Between two versions a picture keeps the one it had. The window came from near and a render target from far.
    const auto shown = [&](unsigned picture, float eye) {
        render::Renderer<1> view(stage.scene());
        view.output().view.picture = picture;
        const auto& packet = view.prepare({{{0, 1, eye}, {0, 0, -1}, glm::half_pi<float>(), 1, .1f, 5000}, 1000, 1000}, {}, stage.policy());
        std::uint32_t count = 0;
        for (unsigned id = 0; id < packet.instances.size(); ++id)
            if (packet.instances[id].world[3].z == -8 && stage.scene().draws[id].indexCount > 3)
                count += (packet.ranges.empty() ? stage.scene().draws : packet.ranges)[id].indexCount / 3;
        return count;
    };
    std::uint32_t window = 0, target = 0;
    float eye = -5;
    for (; window == target && eye < 60; eye += .25f) {
        (void)shown(0, -6), (void)shown(1, 2000);
        window = shown(0, eye), target = shown(1, eye);
    }
    eye -= .25f;
    check(window > target && shown(0, eye) == window && shown(1, eye) == target, "The window and a render target remember for themselves");
    render::Scene box;
    box.nodes.push_back({"box"});
    box.materials.emplace_back();
    box.vertices.resize(3);
    box.vertices[1].position = {1, 0, 0};
    box.vertices[2].position = {0, 1, 0};
    box.indices = {0, 1, 2};
    box.draws.push_back({0, 0, 0, 3, {0, 0, 0}, {1, 1, 0}});
    (void)stage.spawn(stage.load(std::move(box), "box"), at(-3));
    check(shown(0, eye) == window && shown(1, eye) == target, "In every picture they keep the version they had");
    (void)shown(0, -6);
    renderer.emplace(stage.scene());
    check(frame() > 0 && triangles(-8) == before, "They keep their versions");
    // A mirrored copy winds its versions the other way too.
    check(stage.move(far, glm::scale(at(-8), glm::vec3(-1, 1, 1))), "Mirrored");
    renderer.emplace(stage.scene());
    const auto& scene = stage.scene();
    const auto start = [&](stage::Object object) {
        for (unsigned id = 0; id < scene.draws.size(); ++id)
            if (stage.policy().world(scene, id) == stage.where(object) && scene.draws[id].indexCount > 3)
                return id;
        throw std::runtime_error("No such copy");
    };
    const auto one = start(near), other = start(far);
    const auto first = [&](unsigned id, std::uint32_t k) {
        render::DrawStyle style{};
        stage.policy().configure(id, scene.materials[scene.draws[id].material], style);
        const auto low = scene.indices[scene.draws[id].firstIndex];
        return std::int64_t(scene.indices[style.levels[0].firstIndex + style.levelShift + k]) - low;
    };
    check(first(one, 0) == first(other, 0) && first(one, 1) == first(other, 2) && first(one, 2) == first(other, 1), "Its versions face out");
    stage.detail(0);
    check(frame() == 0 && triangles(0) == all, "Zero draws every triangle");
    check(stage.remove(near) && stage.remove(far) && stage.remove(small) && stage.stats().indexBytes == 12, "Copies give their room back");

    // Joints that make the mesh four times as large show its errors four times as
    // large.
    stage::Stage grown({}, skin);
    (void)grown.spawn(grown.load(read(dir / "large.rig"), "large"), at(-8));
    (void)grown.spawn(grown.load(bytes, "body"), at(-8, 4));
    render::Renderer<1> fifth(grown.scene());
    const auto& packet = fifth.prepare({camera, 1000, 1000}, {}, grown.policy());
    std::vector<std::uint32_t> counts;
    for (unsigned id = 0; id < grown.scene().draws.size(); ++id) {
        render::DrawStyle style{};
        grown.policy().configure(id, grown.scene().materials[grown.scene().draws[id].material], style);
        if (grown.scene().draws[id].indexCount == 24576 * 3) {
            counts.push_back(packet.ranges[id].indexCount);
            check(std::abs(style.levelError * (counts.size() == 1 ? 4.f : 1.f) - 1) < 1e-3f, "Shadows hear of joints that stretch the mesh");
        }
    }
    check(counts.size() == 3 && std::abs(int(counts[0]) - int(counts[1])) < 9 && counts[0] < 24576 * 3, "As large as a copy that is placed so");

    // Without room for the versions a copy still appears, in full.
    stage::Budget budget;
    budget.indexBytes = plain.indices.size() * 4 + 100;
    stage::Stage tight(budget, skin);
    (void)tight.spawn(tight.load(bytes, "body"), at(-60));
    render::Renderer<1> third(tight.scene());
    check(tight.stats().indexBytes == plain.indices.size() * 4 && third.prepare({camera, 1000, 1000}, {}, tight.policy()).ranges.empty() &&
              tight.stats().simplified == 0,
          "A tight budget leaves the versions out");
    for (unsigned id = 0, found = 0; id < tight.scene().draws.size() || !found; ++id) {
        check(id < tight.scene().draws.size(), "Clusters take no room of a copy");
        render::DrawStyle style{};
        tight.policy().configure(id, {}, style);
        found += !style.joints.empty() && style.levels.empty();
    }
    // A model without them draws its full triangles.
    stage::Stage old({}, skin);
    (void)old.spawn(old.load(read(dir / "body-plain.rig"), "body"), at(-60));
    render::Renderer<1> fourth(old.scene());
    check(fourth.prepare({camera, 1000, 1000}, {}, old.policy()).ranges.empty() && old.stats().simplified == 0, "Without versions nothing changes");
}
} // namespace

int main(int argc, char** argv) {
    try {
        check(argc == 2, "Pass the folder that raysynapse/animation/body-tests.mjs fills");
        const std::filesystem::path dir = argv[1];
        for (const auto* name : {"body", "hair", "small"})
            reader(dir, name);
        damage(dir);
        apart(dir);
        drawn(dir, stage::Skin::cpu);
        drawn(dir, stage::Skin::gpu);
    } catch (const std::exception& error) {
        std::cerr << "body tests failed: " << error.what() << '\n';
        return 1;
    }
    std::puts("body tests passed");
    return 0;
}
