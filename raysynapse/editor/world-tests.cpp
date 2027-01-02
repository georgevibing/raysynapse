#include "world.hpp"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <limits>
#include <stdexcept>

namespace {
using namespace raysynapse::editor;
using raysynapse::world::Cell;
using raysynapse::world::Grid;
using Kind = WorldEdit::Kind;
using Json = nlohmann::json;

void check(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}
template <typename F> void reject(F attempt) {
    try {
        attempt();
    } catch (const std::exception&) {
        return;
    }
    throw std::runtime_error("Invalid edit accepted");
}

WorldObject sample(std::uint64_t id, Cell cell = {}) {
    return {id,
            19,
            {cell, {.125, 1.2, 0.}},
            glm::angleAxis(.42, glm::dvec3(0, 1, 0)),
            {2., .5, 1.},
            {{"tint", .625}}};
}

void compose() {
    // Regenerate new source records on each load. No address or slot is stable.
    const Grid grid(32);
    WorldDocument doc("museum", "exhibit.v3", grid);
    const Cell floor{-1, 0, 1}, gallery{1, 1, -1};
    auto load = [&](Cell here, std::vector<std::uint64_t> ids) {
        auto result = doc.cell(here);
        for (auto id : ids)
            if (!doc.modified(id))
                result.push_back(sample(id, here));
        std::ranges::sort(result, {}, &WorldObject::id);
        return result;
    };
    auto changed = sample(12, gallery);
    changed.position = grid.translate(changed.position, {1., 0., .5});
    changed.scale.y = 1.5;
    changed.properties.emplace("roughness", .4);
    auto created = sample(UINT64_MAX, floor);
    check(!doc.undo() && !doc.redo() && !doc.size(), "new document");
    doc.apply(std::array{WorldEdit{Kind::Replace, changed}, WorldEdit{Kind::Remove, sample(13)},
                         WorldEdit{Kind::Add, created}});
    check(doc.revision() == 1 && doc.size() == 3 && doc.removed(13) && doc.modified(12) && !doc.find(13),
          "overlay records");
    auto verify = [&] {
        check(load(floor, {13, 11, 12}) == std::vector{sample(11, floor), created},
              "source suppressed after unload");
        check(load(gallery, {14}) == std::vector{changed, sample(14, gallery)},
              "moved object missing or duplicated");
    };
    verify();
    auto exported = doc.serialize();
    check(doc.undo() && !doc.canUndo() && doc.size() == 0, "atomic undo");
    check(load(floor, {11, 12, 13}).size() == 3 && load(gallery, {14}).size() == 1, "stale index");
    check(doc.redo() && doc.revision() == 3 && doc.serialize() == exported, "exact redo");
    verify();
    WorldDocument restored("museum", "exhibit.v3", grid);
    restored.load(exported);
    check(restored.serialize() == exported && !restored.canUndo() && !restored.canRedo(), "reload root");
    check(restored.cell(gallery) == std::vector{changed} && restored.removed(13), "saved edits");
    created.position.cell = gallery;
    restored.replace(created);
    check(restored.cell(floor).empty() && restored.cell(gallery).size() == 2, "move addition");
    restored.remove(created.id);
    check(!restored.modified(created.id) && restored.size() == 2, "addition cancellation");
    restored.restore(12);
    restored.restore(13);
    check(restored.size() == 0 && restored.cell(gallery).empty(), "source restore");
    check(restored.undo() && restored.canRedo(), "undo restore");
    auto rev = restored.revision();
    restored.remove(13);
    check(restored.revision() == rev && restored.canRedo(), "no-op destroyed redo");
    restored.add(created);
    check(!restored.canRedo() && restored.revision() == rev + 1, "redo branch");
    check(doc.serialize() == exported, "isolated documents");
    WorldDocument reordered("museum", "exhibit.v3", grid);
    reordered.add(sample(UINT64_MAX, floor));
    reordered.remove(13);
    reordered.replace(changed);
    check(reordered.serialize() == exported, "insertion order changed serialization");
    for (std::size_t n = 1; n < 100; n++)
        restored.remove(n + 100);
    std::size_t undos = 0;
    while (restored.undo())
        ++undos;
    check(undos == WorldDocument::MAX_HISTORY, "history cap");
}

void validate() {
    WorldDocument doc("terrain", "cells");
    auto placement = sample(UINT64_MAX, {INT64_MIN, INT64_MAX, 9007199254740993LL});
    placement.prototype = UINT32_MAX;
    doc.add(placement);
    const std::string snapshot = doc.serialize();
    WorldDocument clone("terrain", "cells");
    clone.load(snapshot);
    check(clone.find(UINT64_MAX) && *clone.find(UINT64_MAX) == placement, "64-bit round trip");
    auto verify = [&] {
        check(doc.revision() == 1 && doc.canUndo() && doc.size() == 1 && doc.serialize() == snapshot,
              "failure changed history, revision or data");
    };
    reject([&] { doc.add(placement); });
    reject([&] { doc.remove(0); });
    reject([&] {
        doc.apply(std::array{WorldEdit{Kind::Add, sample(1)}, WorldEdit{Kind::Remove, sample(1)}});
    });
    reject([&] { doc.apply(std::array{WorldEdit{Kind::Add, sample(1)}, WorldEdit{Kind::Add, placement}}); });
    reject([&] { doc.apply(std::array{WorldEdit{Kind(123), sample(1)}}); });
    auto bad = [&](auto modify) {
        auto copy = placement;
        modify(copy);
        reject([&] { doc.replace(copy); });
        verify();
    };
    bad([](auto& v) { v.position.local.y = -1.; });
    bad([](auto& v) { v.position.local.y = 64.; });
    bad([](auto& v) { v.rotation.w = 0.; });
    bad([](auto& v) { v.scale.x = 0; });
    bad([](auto& v) { v.scale.z = std::numeric_limits<double>::quiet_NaN(); });
    bad([](auto& v) { v.properties["brightness"] = std::numeric_limits<double>::infinity(); });
    bad([](auto& v) { v.properties[""] = .5; });
    bad([](auto& v) {
        for (int i = 0; i < 32; ++i)
            v.properties["x" + std::to_string(i)] = 1.;
    });
    auto invalid = [&](std::string value) {
        reject([&] { doc.load(value); });
        verify();
    };
    invalid(snapshot + "!");
    invalid(snapshot.substr(0, snapshot.size() - 1));
    invalid("{\"version\":1," + snapshot.substr(1));
    auto duplicateKey = [&](std::string_view key, std::string_view duplicate) {
        std::string text = snapshot;
        text.insert(text.find(key), duplicate);
        invalid(text);
    };
    duplicateKey(R"("kind":)", R"("k\u0069nd":"remove",)");
    duplicateKey(R"("tint":)", R"("tint":0.1,)");
    invalid(std::string(64, '[') + std::string(64, ']'));
    invalid("[]");
    auto change = [&](auto modify) {
        Json j = Json::parse(snapshot);
        modify(j);
        invalid(j.dump());
    };
    change([](auto& j) { j["edits"].push_back(nullptr); });
    change([](auto& j) { j["edits"].push_back(Json::array()); });
    change([](auto& j) { j["version"] = 2; });
    change([](auto& j) { j["version"] = true; });
    change([](auto& j) { j["scene"] = "other"; });
    change([](auto& j) { j["project"] = "other"; });
    change([](auto& j) { j["cellSize"] = 128; });
    change([](auto& j) { j["extra"] = 1; });
    change([](auto& j) {
        auto element = j["edits"][0];
        j["edits"].push_back(element);
    });
    change([](auto& j) { j["edits"][0]["id"] = 1; });
    change([](auto& j) { j["edits"][0]["id"] = "01"; });
    change([](auto& j) { j["edits"][0]["id"] = "18446744073709551616"; });
    change([](auto& j) { j["edits"][0]["cell"][0] = "-9223372036854775809"; });
    change([](auto& j) { j["edits"][0]["cell"][2] = 10.; });
    change([](auto& j) { j["edits"][0]["rotation"] = {1, 0}; });
    change([](auto& j) { j["edits"][0]["scale"][1] = "3"; });
    change([](auto& j) { j["edits"][0]["prototype"] = 4294967296ULL; });
    change([](auto& j) { j["edits"][0]["kind"] = "unknown"; });
    change([](auto& j) { j["edits"][0]["kind"] = "remove"; });
    change([](auto& j) { j["edits"][0]["properties"] = Json::array(); });
    change([](auto& j) { j["edits"][0]["properties"]["tint"] = {}; });
    change([](auto& j) { j["edits"][0]["properties"]["tint"] = {1, 2, 3}; });
    change([](auto& j) { j["edits"][0]["local"] = {1, 2, 3, 4}; });
    change([](auto& j) { j["edits"][0]["scale"] = {1, true, 3}; });
    change([](auto& j) { j["edits"][0]["cell"] = {"-0", "0", "0"}; });
    change([](auto& j) { j["edits"][0]["prototype"] = 1.; });
    change([](auto& j) { j["edits"][0]["properties"]["tint"] = nullptr; });
    change([](auto& j) { j["edits"][0].erase("rotation"); });
    check(doc.undo() && doc.size() == 0, "failed import damaged prior history");
}

void reorderedFields() {
    WorldDocument doc("test", "gallery");
    // Field order is arbitrary on input. Convert integer-valued JSON numbers to doubles
    // without losing negative zero. Preserve the v1 emitter's key and number formatting.
    doc.load(R"({"version":1,"scene":"gallery","cellSize":64,"project":"test","edits":[)"
             R"({"kind":"remove","id":"99"},)"
             R"({"properties":{"z":-1,"a":-0.0},"scale":[2,1,-1],"rotation":[1,0,0,0],)"
             R"("prototype":0,"local":[0,1.25,2],"kind":"replace","id":"7","cell":["1","0","-1"]}]})");
    check(doc.serialize() == R"({"cellSize":64.0,"edits":[)"
                             R"({"cell":["1","0","-1"],"id":"7","kind":"replace","local":[0.0,1.25,2.0],)"
                             R"("properties":{"a":-0.0,"z":-1.0},"prototype":0,"rotation":[1.0,0.0,0.0,0.0],)"
                             R"("scale":[2.0,1.0,-1.0]},{"id":"99","kind":"remove"}],)"
                             R"("project":"test","scene":"gallery","version":1})",
          "v1 byte compatibility");
}

void mixedStroke() {
    WorldDocument doc("test", "gallery");
    const Cell floor{}, balcony{1, 0, 0};
    doc.add(sample(1));
    doc.replace(sample(2));
    doc.remove(3);
    doc.replace(sample(4));
    doc.add(sample(5));
    const auto original = doc.serialize();
    auto retinted = sample(1);
    retinted.properties["tint"] = -.375;
    doc.apply(std::array{WorldEdit{Kind::Replace, retinted}, WorldEdit{Kind::Replace, sample(2, balcony)},
                         WorldEdit{Kind::Replace, sample(3)}, WorldEdit{Kind::Remove, sample(4)},
                         WorldEdit{Kind::Remove, sample(5)}, WorldEdit{Kind::Add, sample(6)}});
    const auto edited = doc.serialize();
    auto verify = [&] {
        check(doc.cell(floor) == std::vector{retinted, sample(3), sample(6)} &&
                  doc.cell(balcony) == std::vector{sample(2, balcony)} && doc.removed(4) && !doc.modified(5),
              "inconsistent spatial or ID index");
    };
    verify();
    check(doc.undo() && doc.serialize() == original && doc.cell(balcony).empty() && doc.removed(3) &&
              doc.cell(floor) == std::vector{sample(1), sample(2), sample(4), sample(5)},
          "mixed stroke undo");
    check(doc.redo() && doc.serialize() == edited, "mixed stroke redo");
    verify();
}

using Clock = std::chrono::steady_clock;
template <class F> double timed(F&& op) {
    auto start = Clock::now();
    op();
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

// Exercise the full edit and history limits separately from the interactive benchmark.
void scale() {
    constexpr std::size_t count = WorldDocument::MAX_OBJECTS;
    std::vector<WorldEdit> initial;
    initial.reserve(count);
    for (std::uint64_t i = 0; i < count; ++i) {
        const auto id = (i & 1) ? i : UINT64_MAX - i;
        auto object = sample(id, {INT64_MIN + std::int64_t(i % 512), 0, INT64_MAX});
        object.prototype = UINT32_MAX - std::uint32_t(i);
        object.rotation = glm::dquat(1., 0., 0., 0.);
        object.properties["exposure"] = (double(i) - 128.) * 1.234567890123e-24;
        if (i % 16 == 0)
            for (std::size_t n = 2; n < WorldDocument::MAX_PROPERTIES; ++n)
                object.properties["property_" + std::to_string(n)] = double(i + n);
        const auto kind = i % 5 == 0 ? Kind::Remove : ((i & 1) ? Kind::Replace : Kind::Add);
        initial.push_back({kind, std::move(object)});
    }

    WorldDocument doc("stress", "districts");
    doc.apply(initial);
    std::string text;
    const auto write = timed([&] { text = doc.serialize(); });
    const auto read = timed([&] { doc.load(text); });
    std::uint64_t digest = 14695981039346656037ULL;
    for (unsigned char c : text)
        digest = (digest ^ c) * 1099511628211ULL;
    std::printf("mixed=%zu bytes=%zu fnv=%016llx export=%.4f import=%.4f\n", count, text.size(),
                static_cast<unsigned long long>(digest), write, read);
    check(digest == 0x4a1a7e2b80ad7552ULL, "mixed v1 wire format changed");
    check(doc.size() == count && doc.serialize() == text && doc.changedIds().empty() && !doc.canUndo(),
          "full document round trip");
    for (auto& [kind, object] : initial) {
        if (kind == Kind::Remove)
            check(doc.removed(object.id), "missing tombstone");
        else
            check(doc.find(object.id) && *doc.find(object.id) == object, "wrong placement");
        kind = Kind::Restore;
    }
    doc.apply(initial);
    check(!doc.size() && doc.undo() && !doc.canUndo() && doc.canRedo(), "full stroke rollback");
    auto verify = [&] {
        auto ids = doc.changedIds();
        check(doc.revision() == 4 && doc.canRedo() && doc.size() == count && ids.size() == count &&
                  std::ranges::equal(ids, initial, {}, {}, [](const auto& e) { return e.object.id; }),
              "failed edit changed revision, order or redo");
    };
    reject([&] { doc.add(sample(2)); });
    verify();
    const auto lastId = initial.back().object.id;
    initial.back().object.id = initial.front().object.id;
    reject([&] { doc.apply(initial); });
    initial.back().object.id = lastId;
    verify();
    // Fail after parsing all objects, once on the final ID and once on the trailing scope.
    auto bad = text;
    bad.replace(bad.rfind(R"("18446744073709551615")"), 22, R"("1")");
    reject([&] { doc.load(bad); });
    verify();
    bad = text;
    bad.replace(bad.rfind("districts"), 9, "other");
    reject([&] { doc.load(bad); });
    verify();
    check(doc.serialize() == text && doc.redo() && !doc.size() && doc.undo(), "full redo damaged");
    doc.remove(1);
    check(!doc.canRedo() && doc.undo() && !doc.canUndo() && doc.serialize() == text,
          "oversized history retained or wrong redo branch");
}

void benchmark() {
    constexpr std::size_t N = 16384;
    std::vector<WorldEdit> initial;
    for (std::size_t n = 0; n < N; ++n)
        initial.push_back({Kind::Add, sample(1 + n, {std::int64_t(n % 256), 0, 1})});
    for (int run = 0; run < 3; ++run) {
        WorldDocument doc("benchmark", "placements");
        double build = timed([&] { doc.apply(initial); });
        std::array<std::vector<double>, 3> timings;
        for (int tick = -10; tick < 100; ++tick) {
            const Cell cell{(tick + 10) * 11 % 256, 0, 1};
            std::vector<WorldObject> scan, index;
            auto slow = [&] {
                return timed([&] {
                    for (const auto& item : initial)
                        if (item.object.position.cell == cell)
                            scan.push_back(item.object);
                });
            };
            auto fast = [&] { return timed([&] { index = doc.cell(cell); }); };
            double a = 0, b = 0;
            if ((tick + run) % 2) {
                a = slow();
                b = fast();
            } else {
                b = fast();
                a = slow();
            }
            check(index == scan && index.size() == 64, "unequal query results");
            std::vector<WorldEdit> batch;
            for (auto& obj : index) {
                obj.properties["tint"] = .85;
                batch.push_back({Kind::Replace, obj});
            }
            double edit = timed([&] { doc.apply(batch); });
            check(doc.undo(), "brush rollback");
            if (tick >= 0) {
                timings[0].push_back(a);
                timings[1].push_back(b);
                timings[2].push_back(edit);
            }
        }
        std::string json;
        double encode = timed([&] { json = doc.serialize(); });
        double decode = timed([&] { doc.load(json); });
        check(doc.serialize() == json, "bulk load mismatch");
        std::printf("run=%d build=%.4f bytes=%zu export=%.4f import=%.4f\n", run, build, json.size(), encode,
                    decode);
        for (auto& values : timings) {
            std::sort(values.begin(), values.end());
            std::printf("p50=%.6f p95=%.6f p99=%.6f max=%.6f\n", values[49], values[94], values[98],
                        values.back());
        }
    }
}
} // namespace

int main(int argc, char** argv) try {
    compose();
    validate();
    reorderedFields();
    mixedStroke();
    if (argc > 1 && std::string_view(argv[1]) == "--benchmark")
        benchmark();
    if (argc > 1 && std::string_view(argv[1]) == "--scale")
        scale();
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr, "World editor test failed: %s\n", error.what());
    return 1;
}
