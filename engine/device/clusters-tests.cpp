// CPU checks for Quality::virtualGeometry: room on the graphics card, the lists of a frame, the measure of an
// error that shaders/clusters.slang uses, and what follows when a frame needs more than there is.
#include "clusters.hpp"
#include <glm/ext/matrix_clip_space.hpp>
#include <glm/ext/matrix_transform.hpp>
#include <cstdio>
#include <map>
#include <random>

namespace {
using namespace engine::gpu::clusters;
using engine::render::clusters::Data;
namespace render = engine::render;
int failures = 0;
void expect(bool ok, const char* what) {
    if (!ok) {
        std::fprintf(stderr, "clusters: FAILED %s\n", what);
        ++failures;
    }
}

// A mesh of one group with `words` in its page, enough for a list. Only render::clusters::check() looks closer.
std::shared_ptr<const Data> mesh(unsigned words, unsigned pages = 1) {
    auto made = std::make_shared<Data>();
    made->head.roots = made->head.depth = 1;
    made->head.pages = pages;
    made->records.resize(3);
    for (unsigned p = 0; p < pages; ++p) {
        made->words.resize(made->words.size() + words, p);
        made->pages.push_back(unsigned(made->words.size()));
    }
    return made;
}

void places() {
    Places free(100);
    const auto a = free.take(40), b = free.take(40), c = free.take(30);
    expect(a == 0u && b == 40u && !c, "a list gives what it has");
    free.give(*a, 40);
    expect(free.take(50) == std::nullopt && free.take(40) == 0u, "a gap serves what fits it");
    free.give(40, 40);
    expect(free.take(60) == 40u, "neighbours grow together");
    expect(!free.take(0) && !Places().take(1), "nothing comes from nothing");
    // Against a plain map of the same places.
    std::mt19937 random(3);
    Places list(512);
    std::vector<bool> used(512);
    std::vector<std::pair<unsigned, unsigned>> held;
    for (int i = 0; i < 4000; ++i) {
        if (held.empty() || random() % 5 < 3) {
            const unsigned count = 1 + random() % 40;
            if (const auto at = list.take(count)) {
                for (unsigned k = *at; k < *at + count; ++k) {
                    expect(k < 512 && !used[k], "a place belongs to one");
                    used[k] = true;
                }
                held.emplace_back(*at, count);
            }
        } else {
            std::swap(held[random() % held.size()], held.back());
            const auto [at, count] = held.back();
            held.pop_back();
            for (unsigned k = at; k < at + count; ++k)
                used[k] = false;
            list.give(at, count);
        }
    }
    for (const auto& [at, count] : held)
        list.give(at, count);
    expect(list.take(512) == 0u, "everything comes back in one piece");
}

void store() {
    render::clusters::Set set;
    set.meshes = {mesh(1000), mesh(1000, 2), nullptr};
    Store store(4 * 5000, 16);
    store.follow(set);
    expect(store.has(0) && store.has(1) && !store.has(2) && !store.has(9) && !store.missing() && store.used() == 4 * 3000,
           "meshes move in");
    // The head, the records and the page list go into the tree, and every page into the pool.
    unsigned pool = 0, heads = 0;
    for (const auto& copy : store.copies) {
        pool += copy.pool;
        heads += !copy.pool && copy.to >= 16ull * store.meshBase() && copy.to < 16ull * store.recordBase();
        expect(copy.to + copy.bytes.size() <= (copy.pool ? store.poolBytes() : store.treeBytes()), "a copy stays inside its buffer");
    }
    expect(store.copies.size() == 9 && pool == 3 && heads == 2, "each mesh copies its parts once");
    store.copies.clear();
    store.follow(set);
    expect(store.copies.empty(), "nothing copies twice");
    expect(store.poolBytes() == 4 * 5000 && store.mostBytes() == 4 * 5000, "the pool stays below its limit");
    // One too many. Its draws keep their detail levels until another one leaves.
    set.meshes[2] = mesh(2500);
    store.follow(set);
    expect(!store.has(2) && store.missing() == 1 && store.copies.empty(), "a mesh that does not fit stays out");
    set.meshes[1] = nullptr;
    store.follow(set);
    expect(!store.has(1) && store.has(2) && !store.missing() && store.used() == 4 * 3500, "a gap makes room");
    // The same place with other contents is another mesh.
    store.copies.clear();
    set.meshes[0] = mesh(1500);
    store.follow(set);
    expect(store.has(0) && store.used() == 4 * 4000 && store.copies.size() == 4, "a new mesh takes the place of the old one");
    // The copies outlive the scene that asked for them, and leave with their mesh. No frame may come that takes them.
    const auto bytes = std::ranges::find(store.copies, true, &Store::Copy::pool)->bytes;
    set.meshes.clear();
    expect(bytes.size() == 4 * 1500 && !std::to_integer<int>(bytes.front()), "a copy keeps its mesh");
    for (int i = 0; i < 20; ++i) {
        store.follow(set);
        expect(!store.has(0) && !store.used() && store.copies.empty(), "nothing waits for a mesh that left");
        set.meshes = {mesh(1500), mesh(800, 2)};
        store.follow(set);
        expect(store.copies.size() == 9, "a mesh that comes back copies once");
        set.meshes.clear();
    }
}

// The buffers follow the meshes. This device keeps the pool when it grows, as both backends do.
void growth() {
    Store store(64ull << 20, 16);
    render::clusters::Set set;
    store.follow(set);
    expect(!store.poolBytes() && store.copies.empty(), "a scene without clusters takes nothing");
    std::vector<unsigned> pool, tree;
    unsigned moves = 0;
    const auto run = [&] {
        store.follow(set);
        if (tree.size() * 4 < store.treeBytes())
            tree.assign(store.treeBytes() / 4, 0xdeadu); // Nothing of the old one stays.
        moves += pool.size() * 4 < store.poolBytes();
        pool.resize(store.poolBytes() / 4);
        for (const auto& c : store.copies) {
            auto& to = c.pool ? pool : tree;
            expect(c.to + c.bytes.size() <= to.size() * 4, "a copy stays inside its buffer");
            std::memcpy(reinterpret_cast<std::byte*>(to.data()) + c.to, c.bytes.data(), c.bytes.size());
        }
        store.copies.clear();
        for (unsigned i = 0; i < set.meshes.size(); ++i) {
            if (!set.meshes[i])
                continue;
            expect(store.has(i), "every mesh finds room");
            render::clusters::Mesh head;
            std::memcpy(&head, tree.data() + 4 * (store.meshBase() + 3 * i), sizeof(head));
            for (unsigned p = 0; p < head.pages; ++p) {
                const auto at = tree[4 * store.pageBase() + head.page + p];
                const auto want = set.meshes[i]->page(p);
                expect(at + want.size() <= pool.size() && std::ranges::equal(want, std::span(pool).subspan(at, want.size())), "a page keeps its words");
            }
        }
    };
    std::mt19937 random(11);
    for (int i = 0; i < 300; ++i) {
        if (set.meshes.size() < 8 || random() % 3)
            set.meshes.push_back(mesh(1000 + random() % 30000, 1 + random() % 4));
        else
            set.meshes[random() % set.meshes.size()] = nullptr;
        run();
    }
    expect(moves < 12 && store.poolBytes() <= store.mostBytes() && store.poolBytes() < 3 * store.used(), "a world that loads in pieces seldom moves");

    // The lists: a small scene keeps short ones, a large one gets long ones.
    Growth lists;
    expect(lists.before(0, 10, 20000, {1920, 1080}) == Room::LEAST && lists.before(0, 10, 1ull << 40, {1920, 1080}) == 3 * 1920 * 1080 &&
               lists.before(0, 10, 1ull << 40, {7680, 4320}) == Room::MOST,
           "the first frame guesses");
    expect(lists.before(Room::LEAST, 40000, 0, {1920, 1080}) == 8 * Room::LEAST, "the first queue holds every object");
    std::array<unsigned, BINS> last{};
    const Room room(Room::LEAST);
    const auto saw = [&](float used, float triangles, bool full = false, unsigned turn = PICTURE) {
        last[COARSER] = std::bit_cast<unsigned>(used);
        last[TRIANGLES] = unsigned(triangles * float(room.triangles));
        last[FULL] = full;
        return lists.saw(last, room, turn);
    };
    for (int i = 0; i < 100; ++i)
        expect(saw(1, .6f) == room.triangles, "lists that suffice stay");
    int waited = 1;
    while (saw(2, .9f, false, SHADOWS) == room.triangles && waited < 40)
        ++waited;
    expect(waited == 8 && saw(1, .1f, false, SHADOWS) == room.triangles, "shadows wait before the lists grow");
    unsigned grown = 0;
    for (waited = 1; (grown = saw(4, .9f)) == room.triangles && waited < 40;)
        ++waited;
    expect(waited == 4 && grown == 6 * Room::LEAST, "the picture waits less");
    for (int i = 0; i < 3; ++i)
        expect(saw(200, 1, true) == room.triangles, "a cut passes without growing them");
    (void)saw(1, .1f);
    for (int i = 0; i < 50; ++i)
        expect(saw(2, i % 4 ? .9f : .1f, false, SHADOWS) == room.triangles, "a short burst of shadows does not grow them");
    (void)saw(1, .1f);
    lists.most = 5u << 20;
    for (int i = 0; i < 4; ++i)
        grown = saw(60, 1);
    expect(grown == lists.most, "they end at the limit of the device");
    lists.most = Room::MOST;
    grown = 0;
    for (int i = 0; i < 16; ++i)
        grown = (std::max)(grown, saw(60, 1, true, SHADOWS));
    expect(grown == AIM, "shadows never ask for more than they aim for");
}

struct Frame {
    render::Scene scene;
    std::vector<render::Instance> instances;
    std::vector<Choice> choices;
    Store store{1 << 20, 6};
    Lists lists;
    Frame() {
        scene.materials.resize(2);
        scene.clusters.meshes = {mesh(100), mesh(100)};
        for (unsigned id = 0; id < 8; ++id) {
            scene.draws.push_back({.node = id, .material = id % 2});
            render::Instance at{};
            at.world = at.previous = glm::scale(glm::mat4(1), glm::vec3(id == 3 ? -2.f : 1.f, id == 3 ? 2.f : 1.f, id == 3 ? 2.f : 1.f));
            instances.push_back(at);
            choices.push_back({id == 7 ? NONE : id / 4, 2, 4});
        }
        store.follow(scene.clusters);
    }
    std::vector<unsigned> add(std::vector<unsigned> ids, std::size_t most = 1000, unsigned kinds = 1) {
        lists.add(store, most, scene, instances, choices, ids, [&](unsigned id) { return id / 4 % kinds; });
        return ids;
    }
};

void lists() {
    Frame f;
    f.lists.begin(8, 2);
    // Two materials: one draw of each stays for all with clusters, and so does the draw without any.
    expect(f.add({0, 1, 2, 3, 7}) == std::vector<unsigned>{0, 1, 7}, "one draw stands for its kind");
    f.lists.page(0, 10, 1000);
    expect(f.add({7}) == std::vector<unsigned>{7} && f.lists.of(1).empty(), "a view may hold no clusters");
    expect(f.add({2, 3, 4, 5}, 1000, 2) == std::vector<unsigned>{2, 3, 4, 5}, "kinds stay apart");
    const auto& picture = f.lists.parts[PICTURE];
    const auto& shadows = f.lists.parts[SHADOWS];
    expect(picture.views == 1 && shadows.views == 3 && f.lists.turns() == 2 && picture.bins.size() == 2 && shadows.bins.size() == 4 && f.lists.of(0).size() == 2 &&
               f.lists.first(2) == 0 && f.lists.of(2).size() == 4,
           "the shadows have lists of their own");
    expect(picture.seeds.size() == 4 && shadows.seeds.size() == 4 && f.lists.entries.size() == 6 && picture.steps == 1 && shadows.steps == 1,
           "a draw in two views is one entry");
    const auto& mirrored = f.lists.entries[3];
    expect(mirrored.place == glm::uvec4(3, 0, 1, 0) && mirrored.scale == glm::vec4(1, .5f, 2, 2), "an entry knows its size and its mirror");
    expect(picture.seeds[3].y == (0u << 16 | 1u) && shadows.seeds[0].y == (2u << 16 | 0u), "a seed names its view and its bin");
    // No room for more entries or a longer list: the detail levels draw.
    expect(f.add({6}) == std::vector<unsigned>{6} && shadows.seeds.size() == 4, "a full list leaves the draw as it is");
    f.lists.begin(8, 2);
    expect(!f.lists.active(), "a new frame begins without any");
    expect(f.add({0, 1, 2, 3}, 2) == std::vector<unsigned>{0, 1, 2, 3} && picture.seeds.size() == 2 && !shadows.active(), "a short queue leaves the rest");

    Current now;
    now.enter(f.lists, 0, 8, Current::Rounds::first);
    expect(now.any() && now.bin(0) == 0 && now.bin(1) == 1 && now.bin(2) == NONE, "a device finds the bin of a draw");
    now.leave();
    expect(!now.any() && now.bin(0) == NONE, "and forgets it");

    std::vector<unsigned> counters;
    f.lists.serial = 5;
    f.lists.start(counters, PICTURE, 1.5f, true);
    expect(!counters[SEEDS], "a cut leaves no guess behind");
    f.lists.start(counters, PICTURE, 1.5f, false);
    expect(counters.size() == BINS + 4 && counters[QUEUE_TAIL] == 2 && counters[QUEUE_BASE] == 2 && counters[SEEDS] == 2 && counters[SERIAL] == 5 &&
               std::bit_cast<float>(counters[COARSER]) == 1.5f,
           "the counters begin with the first queue");
    Constants all;
    f.lists.describe(all, PICTURE, f.store, Room{}, {1920, 1080, 1, 0}, 4);
    expect(all.sizes == glm::uvec4(2, Room{}.triangles, Room{}.drawn, 4) && all.lists.w == Room{}.items() && all.tree.x == 12 && all.tree.w == Room{}.triangles &&
               all.screen == glm::vec4(1920, 1080, 1, 0),
           "the shader learns the sizes");
    f.lists.side = 512;
    f.lists.describe(all, SHADOWS, f.store, Room{}, {1920, 1080, 1, 0}, 4);
    expect(all.sizes.x == 0 && all.sizes.w == 1 && all.tree.w == AIM && all.screen == glm::vec4(512, 512, 1, -1), "and those of the shadows");

    f.scene.materials[0].doubleSided = true;
    f.choices[2].reach = .5f;
    f.lists.begin(8, 2);
    (void)f.add({2, 3});
    expect(f.lists.entries[0].place.z == (BOTH_SIDES | WHOLE) && std::bit_cast<float>(f.lists.entries[0].place.w) == .5f && f.lists.entries[1].place.z == MIRRORED,
           "an entry says which triangles may be left out");
}

void pyramid() {
    const Pyramid shape({1919, 1080});
    expect(shape.mips[0] == glm::uvec4(0, 960, 540, 0) && shape.mips[1] == glm::uvec4(960 * 540, 480, 270, 0) && shape.levels == 11,
           "each level halves the last");
    unsigned texels = 0;
    for (unsigned i = 0; i < shape.levels; ++i)
        texels += shape.mips[i].y * shape.mips[i].z;
    expect(texels == shape.texels && shape.mips[shape.levels - 1].y == 1 && shape.mips[shape.levels - 1].z == 1, "it ends in one texel");
    const Pyramid one({1, 1});
    expect(one.levels == 1 && one.texels == 1, "a single pixel has one level");
}

// The shader measures with View what the Pipeline measures with ErrorScale for detail levels, so that a pixel
// means the same in both.
void measure() {
    std::mt19937 random(7);
    const auto any = [&](float lo, float hi) { return std::uniform_real_distribution<float>(lo, hi)(random); };
    const glm::vec2 pixels(1920, 1080);
    double most = 0;
    for (int i = 0; i < 500; ++i) {
        const auto projection = i % 2 ? glm::perspectiveRH_ZO(any(.3f, 2), pixels.x / pixels.y, .1f, 500.f) : glm::orthoRH_ZO(-30.f, 30.f, -20.f, 20.f, .1f, 500.f);
        const auto vp = projection * glm::lookAtRH(glm::vec3(any(-9, 9), any(-9, 9), any(-9, 9)), glm::vec3(0, 0, 40), glm::vec3(0, 1, 0));
        const View view(vp, pixels);
        const render::ErrorScale scale(vp, pixels);
        const glm::vec3 center(any(-30, 30), any(-30, 30), any(20, 90));
        const float radius = any(.1f, 6);
        // As in shaders/clusters.slang.
        const glm::vec4 row(vp[0][3], vp[1][3], vp[2][3], vp[3][3]);
        const float w = glm::dot(row, glm::vec4(center, 1)), spread = view.depths.w * radius;
        const float depth = w - spread > 0 ? w - spread : w + spread < 0 ? -(w + spread) : 0;
        const double wanted = scale.pixels(center, radius);
        if (depth > 0 && std::isfinite(wanted))
            most = (std::max)(most, std::abs(view.depths.z / depth / wanted - 1));
        else
            expect((depth > 0) == std::isfinite(wanted), "both see the eye plane");
    }
    expect(most < 1e-3, "a pixel is a pixel");
}

void room() {
    const Room room;
    std::array<unsigned, BINS> last{};
    // A picture with this much error whose lists were so full.
    const auto next = [&](float used, float full, unsigned seeds = 100) {
        last[COARSER] = std::bit_cast<unsigned>(used);
        last[TRIANGLES] = unsigned(full * float(room.triangles));
        last[SEEDS] = 100;
        return coarser(last, room, seeds);
    };
    expect(coarser(std::array<unsigned, BINS>{}, room, 9) == 1, "a view that never drew asks for all detail");
    expect(next(1, .6f) == 1 && next(1, .74f) == 1 && next(6, .72f) == 6, "a steady scene keeps its error");
    expect(next(6, .1f) == 1 && next(6, .5f) < 6 && next(6, .5f) > 3, "room to spare brings detail back at once");
    expect(aim(PICTURE, room) == room.triangles && aim(SHADOWS, room) == AIM && aim(TURNS - 1, Room(Room::LEAST)) == Room::LEAST, "each turn has its aim");
    // A scene whose need falls as the error grows comes to rest instead of swinging.
    const auto need = [](float error) { return 2.4f / error; };
    const auto turn = [&](float error) { // What the graphics card does with it.
        while (need(error) > 1)
            error *= 1.25f * need(error);
        return error;
    };
    float error = turn(1);
    for (int i = 0; i < 40; ++i)
        error = turn(next(error, need(error)));
    const float rest = error;
    for (int i = 0; i < 8; ++i)
        error = turn(next(error, need(error)));
    expect(error == rest && need(rest) <= 1, "it comes to rest where all of it fits");
}

void watch() {
    constexpr unsigned AIMED = 1000;
    struct Took {
        float error = 1;
        unsigned triangles = 0;
        bool full = false;
    };
    struct Test {
        PageWatch watch;
        Lists lists;
        // The next frame draws these pages, as the pipeline groups them.
        unsigned drew(std::initializer_list<unsigned> slots, float guess = 10) {
            lists.begin(0, 0);
            lists.changes.assign(slots.size(), {});
            std::ranges::transform(slots, lists.changes.begin(), [](unsigned slot) { return render::shadows::Update{.slot = slot}; });
            for (std::size_t i = 0; i < slots.size(); ++i)
                lists.page(i, watch.expects(lists.changes[i].slot, guess), AIMED);
            return watch.drew(lists);
        }
        static Counts answer(unsigned serial, std::initializer_list<Took> turns = {}) {
            Counts counts{};
            counts[PICTURE][SERIAL] = serial;
            for (std::size_t i = 0; const auto& took : turns) {
                auto& turn = counts[SHADOWS + i++];
                turn[COARSER] = std::bit_cast<unsigned>(took.error);
                turn[TRIANGLES] = took.triangles;
                turn[FULL] = took.full;
            }
            return counts;
        }
        std::vector<unsigned> done(std::initializer_list<Counts> answers) {
            const auto again = watch.again({answers.begin(), answers.size()}, AIMED);
            return {again.begin(), again.end()};
        }
        std::vector<unsigned> done(unsigned serial, std::initializer_list<Took> turns = {}) {
            return done({answer(serial, turns)});
        }
    };
    using Slots = std::vector<unsigned>;
    // Pages share a turn as long as they fit it.
    Test share;
    const auto first = share.drew({4, 5}), second = share.drew({});
    expect(first != second && share.lists.turns() == SHADOWS, "each frame has its number, and one without pages has no turn for them");
    expect(share.done(first, {{3, 900}}).empty() && share.watch.waiting() == 2, "a page with too much error waits while a frame is full");
    expect(share.done(first).empty(), "a frame counts once");
    expect(share.done(second) == Slots{4}, "it draws again when there is time");
    const auto third = share.drew({4, 5});
    expect(share.lists.turns() == SHADOWS + 2 && share.lists.changed(SHADOWS).size() == 1 && share.lists.changed(SHADOWS + 1)[0].slot == 5,
           "a large page gets a turn for itself");
    expect(share.lists.parts[SHADOWS].error > 1 && share.lists.parts[SHADOWS].error <= SPARED, "which starts where it will end");
    (void)share.done(third, {{1, 800}, {1, 700}});
    expect(!share.watch.waiting() && share.watch.expects(4, 0) == 800 && share.watch.expects(9, 7) == 7, "both have their detail");
    // There are only so many turns.
    (void)share.drew({10, 11, 12, 13, 14, 15, 16, 17, 18}, 900);
    expect(share.lists.turns() == TURNS && share.lists.changed(TURNS - 1).size() == 4 && share.lists.parts[TURNS - 1].error == SPARED, "the last one takes the rest");
    // It asks once and waits for the answer. Another one may go meanwhile.
    Test once;
    (void)once.done(once.drew({1, 2}), {{3, 900}});
    const auto calm = once.drew({}), next = once.drew({}), later = once.drew({});
    expect(once.done(calm) == Slots{1}, "the first asks");
    const auto redrawn = once.drew({1});
    expect(once.done(next) == Slots{2} && once.done(later).empty(), "and nobody asks twice");
    expect(once.done(redrawn, {{2, 200}}) == Slots{1}, "before the answer is there");
    // One with only a little too much error asks as well.
    Test little;
    expect(little.done(little.drew({7}), {{1.1f, 500}}).empty() && little.done(little.drew({})) == Slots{7}, "a little too much is too much");
    // One that cannot get better does not ask, and none asks for ever.
    Test large;
    (void)large.done(large.drew({4}), {{3.2f, 990}});
    expect(large.done(large.drew({})).empty() && large.watch.waiting() == 1, "a page that takes a turn alone stays as it is");
    Test never;
    const auto drawn = [&] { return !never.done(never.drew({4}), {{2, 300}}).empty(); };
    int tries = 0;
    for (bool asks = drawn(); tries < 40; ++tries, asks = drawn())
        if (!asks && never.done(never.drew({})).empty())
            break;
    expect(tries > 0 && tries <= 8 && never.watch.waiting() == 1, "no page asks for ever");
    expect(drawn(), "one that changed may ask again");
    Test lost;
    expect(lost.done(lost.drew({9}), {{40, 100, true}}) == Slots{9}, "a page with holes draws again");
    expect(share.watch.again({}, AIMED).empty() && share.done(0).empty(), "no answer, no work");
    // After a hitch a browser tells of several frames at once.
    Test several;
    const auto slow = several.drew({3}), after = several.drew({6});
    expect(several.done({Test::answer(slow, {{3, 300}}), Test::answer(after, {{1, 100}})}) == Slots{3}, "and every answer counts");
    Test silent;
    (void)silent.drew({2});
    for (int i = 0; i < 16; ++i)
        (void)silent.drew({});
    expect(silent.watch.again({}, AIMED).size() == 1, "a page whose answer never came draws again");
}
} // namespace

int main() {
    places();
    store();
    growth();
    lists();
    pyramid();
    measure();
    room();
    watch();
    return failures != 0;
}
