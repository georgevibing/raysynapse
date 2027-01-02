// CPU checks for Quality::virtualGeometry: GPU memory of the store, the lists of a frame, the error metric of
// shaders/clusters.slang, and the handling of frames that exceed the lists or the pool.
#include "clusters.hpp"
#include "passes/cluster-walk.hpp"
#include <glm/ext/matrix_clip_space.hpp>
#include <glm/ext/matrix_transform.hpp>
#include <cstdio>
#include <map>
#include <random>
#include <utility>

namespace {
using namespace raysynapse::gpu::clusters;
using raysynapse::render::clusters::Data;
namespace render = raysynapse::render;
int failures = 0;
void expect(bool ok, const char* what) {
    if (!ok) {
        std::fprintf(stderr, "clusters: FAILED %s\n", what);
        ++failures;
    }
}

// A mesh of one group with `words` in its page, enough for a list. Only render::clusters::check() validates more.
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
    // Compared with a plain map of the same allocations.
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
    const auto follow = [&] {
        store.follow(set);
        store.turn(0);
    };
    follow();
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
    follow();
    expect(store.copies.empty(), "nothing copies twice");
    expect(store.poolBytes() == 4 * 5000 && store.mostBytes() == 4 * 5000, "the pool stays below its limit");
    // One mesh more than fits. Its draws keep their detail levels until another one leaves.
    set.meshes[2] = mesh(2500);
    follow();
    expect(!store.has(2) && store.missing() == 1 && store.copies.empty(), "a mesh that does not fit stays out");
    set.meshes[1] = nullptr;
    follow();
    expect(!store.has(1) && store.has(2) && !store.missing() && store.used() == 4 * 3500, "a gap makes room");
    // The same place with other contents is another mesh.
    store.copies.clear();
    set.meshes[0] = mesh(1500);
    follow();
    expect(store.has(0) && store.used() == 4 * 4000 && store.copies.size() == 4, "a new mesh takes the place of the old one");
    // The copies outlive the scene that requested them and are released with their mesh, because no frame may ever
    // consume them.
    const auto bytes = std::ranges::find(store.copies, true, &Store::Copy::pool)->bytes;
    set.meshes.clear();
    expect(bytes.size() == 4 * 1500 && !std::to_integer<int>(bytes.front()), "a copy keeps its mesh");
    for (int i = 0; i < 20; ++i) {
        follow();
        expect(!store.has(0) && !store.used() && store.copies.empty(), "nothing waits for a mesh that left");
        set.meshes = {mesh(1500), mesh(800, 2)};
        follow();
        expect(store.copies.size() == 9, "a mesh that comes back copies once");
        set.meshes.clear();
    }
}

// The buffers grow with the meshes. This device preserves the pool when it grows, as every backend does.
void growth() {
    Store store(64ull << 20, 16);
    render::clusters::Set set;
    store.follow(set);
    expect(!store.poolBytes() && store.copies.empty(), "a scene without clusters takes nothing");
    std::vector<unsigned> pool, tree;
    unsigned moves = 0;
    const auto run = [&] {
        store.follow(set);
        store.turn(0);
        if (tree.size() * 4 < store.treeBytes())
            tree.assign(store.treeBytes() / 4, 0xdeadu); // The old contents are discarded.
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
    expect(lists.before(0, 0, UINT64_MAX / 2 + 1, {UINT32_MAX, UINT32_MAX}) == Room::MOST &&
               lists.before(Room::LEAST, SIZE_MAX / 4 + 1, 0, {1, 1}) == Room::MOST,
           "oversized inputs saturate before scaling");
    const auto queue = [&](std::size_t seeds) { return Room(lists.least(seeds)).queue; };
    expect(lists.least(0) == Room::LEAST && lists.least(queue(0)) == Room::LEAST && lists.least(queue(0) + 1) == 2 * Room::LEAST && queue(100000) >= 100000 &&
               lists.least(SIZE_MAX) == Room::MOST,
           "without memory to spare it is just long enough");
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

// A model whose finer pages hang below coarser ones, FAN below each, and a device that holds a part of them.
// A file with delayed reads. Some reads fail and some return other data.
struct Slow : render::clusters::Source {
    struct Read {
        int left;
        bool fails, wrong;
        std::uint32_t words;
    };
    std::vector<std::uint32_t> file;
    std::map<std::uint64_t, Read> reads;
    std::mt19937 random{9};
    int wait = 3; // Mean delay in frames, or the exact delay when negative.
    unsigned bad = 0, asked = 0, most = 0; // Failure rate in percent, reads so far, and the most at once.
    void ask(std::uint64_t at, std::uint32_t words) override {
        const unsigned luck = random() % 100;
        asked += reads.try_emplace(at, Read{wait > 0 ? int(random() % unsigned(2 * wait)) : -wait, luck < bad, luck >= bad && luck < 2 * bad, words}).second;
        most = (std::max)(most, unsigned(reads.size()));
    }
    State take(std::uint64_t at, std::vector<std::uint32_t>& out) override {
        const auto read = reads.find(at);
        if (read == reads.end())
            return State::none;
        if (read->second.left-- > 0)
            return State::reading;
        const auto [left, fails, wrong, words] = read->second;
        reads.erase(read);
        if (fails)
            return State::failed;
        out.assign(file.begin() + std::ptrdiff_t(at), file.begin() + std::ptrdiff_t(at + words));
        out[0] += wrong;
        return State::ready;
    }
    void drop(std::uint64_t at) override { reads.erase(at); }
    std::string error() const override { return "the disk is gone"; }
};
struct Streamed {
    static constexpr unsigned FAN = 4;
    std::map<const Data*, std::shared_ptr<const Data>> wholes; // Of a mesh that keeps pages in `slow`.
    // Leaves only the simplest page of a mesh in memory.
    void apart(unsigned mesh, const std::shared_ptr<Slow>& slow) {
        const auto whole = set.meshes[mesh];
        auto made = std::make_shared<Data>();
        made->head = whole->head;
        made->records = whole->records;
        made->source = slow;
        made->above = render::clusters::coarser(*whole);
        for (unsigned p = 0; p < whole->head.pages; ++p) {
            const auto words = whole->page(p);
            if (!p)
                made->words.assign(words.begin(), words.end());
            made->pages.push_back(unsigned(made->words.size()));
            made->away.push_back({slow->file.size(), unsigned(words.size()), render::clusters::checksum(words), 0});
            slow->file.insert(slow->file.end(), words.begin(), words.end());
        }
        wholes[made.get()] = whole;
        set.meshes[mesh] = made;
    }
    render::clusters::Set set;
    Store store;
    std::vector<unsigned> pool, tree;
    std::vector<std::shared_ptr<const Data>> drawn; // Meshes known to the last frame. Its feedback refers only to these.
    std::size_t copied = 0; // Words into the pool by the last frame.
    std::mt19937 random{5};
    // As on Direct3D 12, all buffers are created before a frame reads the copies, and memory can be limited.
    std::optional<std::uint64_t> memory;
    unsigned longer = 0; // How often a turn asked for a longer pool.
    std::size_t joints = 0; // Of the bodies in view.
    Streamed(unsigned models, unsigned pages, std::uint64_t budget) : store(budget, 4) {
        for (unsigned m = 0; m < models; ++m) {
            auto made = std::make_shared<Data>();
            made->head.roots = made->head.depth = 1;
            made->head.pages = pages;
            for (unsigned p = 0; p < pages; ++p) {
                std::vector<render::clusters::Cluster> heads(FAN);
                for (unsigned k = 0; k < FAN; ++k)
                    heads[k].finer = FAN * p + k + 1 < pages ? FAN * p + k + 1 : NONE;
                made->records.push_back({.count = FAN | render::clusters::GROUP, .to = p});
                const auto from = made->words.size();
                made->words.resize(from + 6000 + random() % 9000, 1000 * m + p);
                std::memcpy(made->words.data() + from, heads.data(), FAN * sizeof(heads[0]));
                made->pages.push_back(unsigned(made->words.size()));
            }
            set.meshes.push_back(made);
        }
    }
    [[nodiscard]] unsigned at(unsigned mesh, unsigned page) const {
        render::clusters::Mesh head;
        std::memcpy(&head, tree.data() + 4 * (store.meshBase() + 3 * mesh), sizeof(head));
        return tree[4 * store.pageBase() + head.page + page];
    }
    [[nodiscard]] unsigned there() const {
        unsigned count = 0;
        for (unsigned m = 0; m < set.meshes.size(); ++m)
            for (unsigned p = 0; set.meshes[m] && p < set.meshes[m]->head.pages; ++p)
                count += at(m, p) != NONE;
        return count;
    }
    // One frame that looks for `wants`, by model and page.
    void frame(const std::map<std::pair<unsigned, unsigned>, unsigned>& wants, std::uint64_t bytes = 1 << 20, unsigned view = 0) {
        store.follow(set);
        std::vector<unsigned> asked(store.pageCount());
        for (const auto& [which, want] : wants)
            if (which.first < drawn.size() && drawn[which.first] && drawn[which.first] == set.meshes[which.first] && which.second < drawn[which.first]->head.pages) {
                render::clusters::Mesh head;
                std::memcpy(&head, tree.data() + 4 * (store.meshBase() + 3 * which.first), sizeof(head));
                asked[head.page + which.second] = want;
            }
        store.asked(asked, view);
        store.hold(joints);
        if (memory) {
            pool.resize(store.poolBytes() / 4);
            store.turn(bytes, [&](std::uint64_t all) {
                expect(all > pool.size() * 4 && all <= store.mostBytes(), "a turn asks for more, inside the budget");
                ++longer;
                if (all > *memory)
                    return false;
                pool.resize(all / 4);
                return true;
            });
            expect(pool.size() * 4 == store.poolBytes(), "the pool is as long as the store says");
        } else {
            store.turn(bytes);
            pool.resize(store.poolBytes() / 4);
        }
        if (tree.size() * 4 < store.treeBytes())
            tree.assign(store.treeBytes() / 4, 0xdeadu);
        copied = 0;
        std::vector<std::pair<std::uint64_t, std::uint64_t>> written[2];
        for (const auto& c : store.copies) {
            auto& to = c.pool ? pool : tree;
            const bool inside = c.to + c.bytes.size() <= to.size() * 4;
            expect(inside, "a copy stays inside its buffer");
            if (!inside)
                continue;
            for (const auto& [from, end] : written[c.pool]) // A device may execute them in any order.
                expect(c.to >= end || c.to + c.bytes.size() <= from, "no two copies of a frame meet");
            written[c.pool].emplace_back(c.to, c.to + c.bytes.size());
            std::memcpy(reinterpret_cast<std::byte*>(to.data()) + c.to, c.bytes.data(), c.bytes.size());
            copied += c.pool ? c.bytes.size() / 4 : 0;
        }
        store.copies.clear();
        drawn = set.meshes;
        for (unsigned m = 0; m < drawn.size(); ++m)
            if (!store.has(m))
                drawn[m] = nullptr;
        expect(store.poolBytes() <= store.mostBytes() && store.used() <= store.poolBytes(), "the pool stays inside its budget");
        for (unsigned m = 0; m < set.meshes.size(); ++m)
            for (unsigned p = 0; store.has(m) && p < set.meshes[m]->head.pages; ++p) {
                const auto place = at(m, p);
                if (place == NONE) {
                    expect(p > 0, "the simplest version never leaves");
                    continue;
                }
                const auto& data = set.meshes[m];
                const auto words = (data->away.empty() ? data : wholes.at(data.get()))->page(p);
                expect(place + words.size() <= pool.size() && std::ranges::equal(words, std::span(pool).subspan(place, words.size())), "a page that is there has its words");
                expect(!p || at(m, (p - 1) / FAN) != NONE, "a page is never there without its coarser one");
            }
    }
};

void streaming() {
    using Wants = std::map<std::pair<unsigned, unsigned>, unsigned>;
    constexpr unsigned PAGES = 1 + 4 + 16 + 64;
    Streamed all(2, PAGES, 64ull << 20);
    all.frame({});
    expect(!all.store.streams() && all.there() == 2 * PAGES, "what fits is there at once");

    // Three models with about 10 MB in 2 MB.
    Streamed test(3, PAGES, 2ull << 20);
    test.frame({});
    expect(test.store.streams() && test.store.has(0) && test.store.has(2) && !test.store.missing(), "models that do not fit still draw their simplest version");
    // A view that needs a branch down to its finest page.
    const auto branch = [](unsigned model, unsigned leaf, unsigned want = 1000) {
        Wants wants;
        for (unsigned p = leaf;; p = (p - 1) / Streamed::FAN, want *= 2) {
            wants[{model, p}] = want;
            if (!p)
                return wants;
        }
    };
    for (int i = 0; i < 3; ++i)
        test.frame(branch(1, 60));
    expect(test.at(1, 60) != NONE && !test.store.waiting() && !test.copied, "what a view needs comes in, once");
    // A frame with a time budget uploads no more than that, and the rest follows later.
    test.frame(branch(2, 80), 1);
    expect(test.store.waiting() == 2 && test.copied < 30000, "a frame takes no more than it may");
    for (int i = 0; i < 4; ++i)
        test.frame(branch(2, 80), 1);
    expect(test.at(2, 80) != NONE && !test.store.waiting(), "the rest follows");
    // The view moves through all models. Pages that are no longer requested are evicted.
    for (unsigned step = 0; step < 400; ++step) {
        const unsigned leaf = 21 + step / 6 % 64;
        test.frame(branch(step / 130 % 3, leaf));
        if (step % 6 == 5)
            expect(test.at(step / 130 % 3, leaf) != NONE, "the view gets what it needs all the way");
    }
    // The requests are four times the pool size. The pages with the largest screen size stay, without swapping while
    // the view is static.
    Wants far;
    for (unsigned m = 0; m < 3; ++m)
        for (unsigned p = 0; p < PAGES; ++p)
            far[{m, p}] = (p < 1 ? 64000 : p < 5 ? 16000 : p < 21 ? 4000 : 1000) + 7 * p + m;
    for (int i = 0; i < 80; ++i)
        test.frame(far);
    expect(!test.copied && test.store.waiting() > 100, "a view that needs too much comes to rest");
    bool coarse = true;
    for (unsigned m = 0; m < 3; ++m)
        for (unsigned p = 0; p < PAGES; ++p)
            coarse &= (p >= 5 && p < 21) || (test.at(m, p) != NONE) == (p < 5);
    expect(coarse && test.store.used() > test.store.mostBytes() * 7 / 10, "with the coarser pages first, in a full pool");
    // Random views, changing models and random frame budgets.
    for (int i = 0; i < 600; ++i) {
        Wants wants;
        for (unsigned k = 0; k < test.random() % 5; ++k)
            for (const auto& [which, want] : branch(test.random() % 3, test.random() % PAGES, 1 + test.random() % 5000))
                wants[which] = (std::max)(wants[which], want);
        if (i % 40 == 20)
            test.set.meshes[i / 40 % 3] = nullptr;
        if (i % 40 == 30)
            test.set.meshes[i / 40 % 3] = Streamed(1, PAGES - test.random() % 40, 1).set.meshes[0];
        test.frame(wants, test.random() % (1 << 20));
    }
    // The pool grows during a frame on a device that has already created its buffers.
    Wants every;
    for (unsigned m = 0; m < 3; ++m)
        for (unsigned p = 0; p < PAGES; ++p)
            every[{m, p}] = 1000 + PAGES - p;
    const auto apart = [&](std::uint64_t memory) {
        auto test = std::make_unique<Streamed>(3, PAGES, 64ull << 20);
        for (unsigned m = 0; m < 3; ++m)
            test->apart(m, std::make_shared<Slow>());
        test->memory = memory;
        test->frame({});
        return test;
    };
    const auto rich = apart(1ull << 40);
    for (int i = 0; i < 200 && rich->there() < 3 * PAGES; ++i)
        rich->frame(every);
    expect(rich->there() == 3 * PAGES && rich->longer > 2, "a pool grows with what comes from files");
    const auto poor = apart(3ull << 20); // About 10 MB are requested.
    for (int i = 0; i < 200; ++i)
        poor->frame(every);
    const auto held = poor->there();
    expect(held > 3 && held < 3 * PAGES && poor->store.waiting() && poor->pool.size() * 4 <= *poor->memory && poor->store.has(0) && poor->store.has(2),
           "without memory for more the coarser pages draw and the rest waits");
    poor->memory = 1ull << 40;
    for (int i = 0; i < 200 && poor->there() < 3 * PAGES; ++i)
        poor->frame(every);
    expect(poor->there() == 3 * PAGES, "and comes once there is some");
    // The same from a file, with room for everything: only what a view needs is read, once.
    // Two off-camera casters share one turn. Only one of their meshes gets finer.
    // Its one request needs several polls, with no further feedback from the camera.
    {
        auto source = std::make_shared<Slow>();
        source->wait = -3;
        Streamed tiles(2, 21, 2ull << 20);
        tiles.apart(0, source);
        tiles.apart(1, source);
        tiles.store.trackTiles();
        tiles.frame({});
        PageWatch watch;
        Lists lists;
        lists.begin(2, 0);
        const Choice choices[]{{.mesh = 0}, {.mesh = 1}};
        for (unsigned i = 0; i < 2; ++i) {
            lists.changes.push_back({.slot = i, .draws = {i}, .key = i + 1ull});
            watch.casters(lists.changes.back(), choices);
            lists.page(i, 10, 1000);
        }
        Counts answer{};
        answer[PICTURE][SERIAL] = watch.drew(lists, tiles.store.arrivals());
        answer[SHADOWS][LACKED] = 1;
        answer[SHADOWS][TRIANGLES] = 20;
        // A newer mover-only draw must not discard that layer's delayed reply.
        lists.begin(2, 0);
        lists.changes = {{.slot = 1, .still = render::shadows::Still::load, .movers = {0}, .key = 2}};
        watch.casters(lists.changes.front(), choices);
        lists.page(0, 10, 1000);
        (void)watch.drew(lists);
        tiles.frame(branch(1, 12));
        expect(tiles.store.owes() && watch.again({&answer, 1}, 1000, 0, false, &tiles.store).empty(),
               "pending reads keep the store working without invalidating tiles");
        for (int i = 0; i < 8 && tiles.store.owes(); ++i)
            tiles.store.turn(1 << 20);
        auto redraw = watch.again({}, 1000, tiles.store.arrivals(), false, &tiles.store);
        expect(!tiles.store.owes() && tiles.store.arrival(1) && !tiles.store.arrival(0) &&
                   redraw.size() == 1 && redraw.front() == 1,
               "only the tile of the mesh that arrived needs a fresh draw");
    }
    const auto slow = std::make_shared<Slow>();
    Streamed file(3, PAGES, 64ull << 20);
    for (unsigned m = 0; m < 3; ++m)
        file.apart(m, slow);
    file.store.follow(file.set);
    expect(!file.store.waiting(), "nobody waits for models that no frame draws");
    file.store.looks();
    expect(file.store.waiting() == 3 * PAGES - 3, "until the first answer a view waits for all that is not there");
    file.frame({});
    expect(!file.store.waiting() && file.store.streams() && file.there() == 3 && !slow->asked, "nothing is read before a view looks for it");
    int frames = 0;
    for (; frames < 40 && file.at(1, 60) == NONE; ++frames)
        file.frame(branch(1, 60));
    expect(frames > 1 && frames < 12 && slow->asked == 3 && slow->reads.empty(), "a branch is read together and not one after the other");
    for (int i = 0; i < 100; ++i)
        file.frame({});
    expect(file.at(1, 60) != NONE && slow->asked == 3, "what has room stays");
    // A browser may draw a frame before the GPU has answered for the previous ones, and a second view starts its own
    // turn in the same frame. Neither means that all pages are resident.
    slow->wait = -20;
    file.frame(branch(0, 70));
    expect(file.store.waiting() == 3, "a slow disk keeps the view waiting");
    file.store.turn(1 << 20);
    expect(file.store.waiting() == 3, "a frame without an answer does not end the wait");
    file.frame(branch(1, 60), 1 << 20, 1);
    expect(file.store.waiting() == 3, "nor does a second view that has all it needs");
    file.frame(branch(0, 70), 1 << 20, 1);
    expect(file.store.waiting() == 3, "two views that need the same count it once");
    file.frame(branch(1, 60), 1 << 20, 1);
    file.frame(branch(1, 60));
    expect(!file.store.waiting(), "a view that has moved on needs no more");
    file.frame(branch(0, 70), 1 << 20, 1);
    for (int i = 0; i < 70; ++i)
        file.frame({});
    expect(!file.store.waiting(), "nor does one that no longer draws");
    const auto had = file.there();
    // A page that no view requests any more is not placed, and a removed model cancels its reads.
    slow->wait = -200;
    file.frame(branch(2, 80));
    expect(slow->reads.size() == 3 && file.store.waiting() && !file.store.quiet(), "it is on its way");
    for (int i = 0; i < 70; ++i)
        file.frame({});
    expect(slow->reads.empty() && file.there() == had, "and is dropped when the view has moved on");
    file.frame(branch(2, 80));
    file.set.meshes[2] = nullptr;
    file.frame({});
    expect(slow->reads.empty(), "reads of a model that left are dropped");
    // A failed read is reported, the coarser version stays, and the read is retried later.
    slow->wait = 0;
    slow->bad = 50; // Every read fails or is wrong.
    for (int i = 0; i < 50; ++i)
        file.frame(branch(0, 40));
    expect(file.store.waiting() == 3 && file.store.failed() == 3 && !file.store.error().empty() && slow->asked < 20, "a broken file is not read again every frame");
    slow->bad = 0;
    for (int i = 0; i < 300; ++i)
        file.frame(branch(0, 40));
    expect(!file.store.waiting() && !file.store.failed() && file.at(0, 40) != NONE, "it recovers");
    // Four times the budget: the moving and random views from above, with failing reads.
    const auto disk = std::make_shared<Slow>();
    disk->bad = 2;
    Streamed far4(3, PAGES, 2ull << 20);
    for (unsigned m = 0; m < 3; ++m)
        far4.apart(m, disk);
    for (int i = 0; i < 200; ++i)
        far4.frame(far);
    const auto before = disk->asked;
    for (int i = 0; i < 200; ++i)
        far4.frame(far);
    expect(far4.store.waiting() > 100 && disk->asked == before && far4.store.used() > far4.store.mostBytes() * 7 / 10, "a view that needs too much stops reading");
    for (int i = 0; i < 60 && far4.at(2, 84) == NONE; ++i)
        far4.frame(branch(2, 84, 200000));
    expect(far4.at(2, 84) != NONE, "and what shows more still gets through");
    for (int i = 0; i < 600; ++i) {
        Wants wants;
        for (unsigned k = 0; k < far4.random() % 5; ++k)
            for (const auto& [which, want] : branch(far4.random() % 3, far4.random() % PAGES, 1 + far4.random() % 5000))
                wants[which] = (std::max)(wants[which], want);
        if (i % 40 == 20)
            far4.set.meshes[i / 40 % 3] = nullptr;
        if (i % 40 == 30) {
            far4.set.meshes[i / 40 % 3] = Streamed(1, PAGES - far4.random() % 40, 1).set.meshes[0];
            far4.apart(unsigned(i / 40 % 3), disk);
        }
        far4.frame(wants, far4.random() % (1 << 20));
    }
    expect(disk->most <= 64, "at most so many reads at once");
    // When a model is removed and the others fit, all of them become resident.
    test.set.meshes = {test.set.meshes[1] ? test.set.meshes[1] : test.set.meshes[2]};
    Streamed small(1, 21, 2ull << 20);
    small.set.meshes.push_back(test.set.meshes[0]);
    small.frame({});
    expect(small.store.streams() && small.there() < 21 + small.set.meshes[1]->head.pages, "two are too many");
    small.set.meshes[1] = nullptr;
    small.frame({});
    expect(!small.store.streams() && small.there() == 21, "one fits whole again");
}

struct Frame {
    render::Scene scene;
    std::vector<render::Instance> instances;
    std::vector<Choice> choices;
    Store store;
    Lists lists;
    explicit Frame(unsigned entries = 6) : store(1 << 20, entries) {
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
    std::vector<render::Draw> draws(8, render::Draw{.indexCount = 30});
    draws[7].indexCount = 300;
    expect(f.lists.plain(draws, std::vector<unsigned>{0, 1, 7}) == 100, "and only the draw without clusters counts with its triangles");
    expect(f.lists.plain(draws, {}) == 0, "never less than none");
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
    expect(f.store.needs(0).places == 1.5f && picture.places == 0, "a small mesh takes places for its three records");
    expect(f.add({0, 1, 2, 3}, 12) == std::vector<unsigned>{0, 1, 2, 3} && picture.seeds.size() == 2 && picture.places == 3 && picture.wants() == 3 && !shadows.active(),
           "a short queue leaves the rest, so that the simplest versions of all that it takes fit");
    expect(f.lists.crowded == 2, "and says how many the view has to draw from their triangles");
    f.lists.page(0, 10, 1000);
    expect(f.add({4, 5}, 0) == std::vector<unsigned>{4, 5} && f.lists.crowded == 2, "a shadow page does not count");

    Current now;
    now.enter(f.lists, 0, 8, Current::Rounds::first);
    expect(now.any() && now.bin(0) == 0 && now.bin(1) == 1 && now.bin(2) == NONE, "a device finds the bin of a draw");
    const std::array<unsigned, 4> selectedIds{2, 1, 3, 0};
    std::vector<unsigned> ordinary, selected;
    const auto split = [&](Current::Rounds rounds, bool testing) {
        now.rounds = rounds;
        return raysynapse::gpu::passes::selection::split(now, selectedIds, testing, ordinary, selected);
    };
    expect(split(Current::Rounds::first, false) && ordinary == std::vector<unsigned>{2, 3} &&
               selected == std::vector<unsigned>{1, 0}, "split preserves run order");
    expect(!split(Current::Rounds::second, false) && ordinary.empty() && selected.size() == 2,
           "without an object test only clusters repeat");
    expect(split(Current::Rounds::none, true) && selected.empty() && ordinary.size() == 2,
           "object recovery does not repeat finished clusters");
    try {
        now.enter(f.lists, 0, 1, Current::Rounds::first);
        expect(false, "a smaller scene cannot reuse another turn's bins");
    } catch (const std::invalid_argument&) {
        expect(now.rounds == Current::Rounds::none && now.bin(1) == 1, "failed entry preserved the current turn");
    }
    auto& bins = f.lists.parts[PICTURE].bins;
    const auto tail = bins.back();
    bins.pop_back();
    try {
        now.enter(f.lists, 0, 8, Current::Rounds::both);
        expect(false, "truncated bin storage cannot be viewed");
    } catch (const std::invalid_argument&) {
        expect(now.bin(1) == 1, "truncated bin storage preserved the current turn");
    }
    bins.push_back(tail);
    now.enter(f.lists, 0, 8, Current::Rounds::both);
    expect(now.bin(0) == 0 && now.bin(1) == 1, "entry can retry without stale bins");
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

// The same mesh for a body with so many joints. Each of its three records follows one of them.
std::shared_ptr<const Data> bodyMesh(unsigned words, unsigned joints) {
    auto made = std::make_shared<Data>(*mesh(words));
    made->body = joints;
    made->joints = {3u | 1u << 24, 3u | 1u << 24, 4u | 1u << 24, 0, joints - 1};
    return made;
}

// A body draws its detail levels until all its pages are resident, so they can arrive over several frames.
void portions() {
    render::clusters::Set set;
    set.meshes = {mesh(1000), bodyMesh(1000, 7), bodyMesh(500, 7)};
    Store store(4 * 5000, 16);
    const auto pages = [&] { return std::ranges::count_if(store.copies, &Store::Copy::pool); };
    store.follow(set);
    expect(store.settled(0) && !store.settled(1) && !store.settled(2) && store.owes() && pages() == 1, "a body waits for its pages, and nothing else does");
    store.turn(0);
    expect(!store.settled(1) && pages() == 1, "nothing comes without a turn for it");
    store.turn(1);
    expect(store.settled(1) && !store.settled(2) && store.owes() && pages() == 2, "a turn brings what it may and the rest of a page");
    store.follow(set);
    store.turn(4000);
    expect(store.settled(2) && !store.owes() && pages() == 3 && store.used() == 4 * 2500, "the next one brings the rest");
    store.copies.clear();
    // Removed while it waits.
    set.meshes[1] = bodyMesh(2000, 7);
    store.follow(set);
    expect(!store.settled(1) && store.owes(), "another one in its place waits again");
    set.meshes[1] = nullptr;
    store.follow(set);
    store.turn(1 << 20);
    expect(!store.owes() && !pages() && store.used() == 4 * 1500, "nothing waits for a body that left");
    // When not all of them fit, pages are streamed by view requests, so nothing waits here.
    set.meshes = {bodyMesh(3000, 7), bodyMesh(2500, 7)};
    store.follow(set);
    expect(store.streams() && store.has(0) && store.settled(0) && !store.owes() && !store.has(1), "a pool that is too small does not wait");
}

// Bodies alone wait for a view with enough of them, so that a scene does not compile the programs for them.
void alone() {
    render::clusters::Set set;
    expect(!stands(set), "a scene without clusters starts nothing");
    set.meshes = {bodyMesh(1000, 7), nullptr};
    Store store(4 * 5000, 16);
    store.follow(set);
    expect(!stands(set) && store.bodiesAlone() && store.has(0), "nor do bodies alone");
    set.meshes[1] = mesh(1000);
    store.follow(set);
    expect(stands(set) && !store.bodiesAlone(), "a mesh that stands still does");
}

// The joints of a mesh are stored behind the page list and are released with it.
void names() {
    render::clusters::Set set;
    set.meshes = {mesh(100), bodyMesh(100, 7)};
    Store store(4 * 5000, 16);
    std::vector<unsigned> tree;
    const auto follow = [&] {
        store.follow(set);
        store.turn(0);
        tree.resize(store.treeBytes() / 4);
        for (const auto& copy : store.copies)
            if (!copy.pool)
                std::memcpy(reinterpret_cast<std::byte*>(tree.data()) + copy.to, copy.bytes.data(), copy.bytes.size());
        store.copies.clear();
    };
    const auto joints = [&](unsigned i) { return tree[4 * (store.meshBase() + 3 * i) + 11]; };
    follow();
    expect(joints(0) == 0, "a mesh without joints says so");
    const auto at = joints(1);
    expect(at >= 4 * store.nameBase() && at + 6 <= tree.size() && tree[at] == 7 && std::equal(set.meshes[1]->joints.begin(), set.meshes[1]->joints.end(), tree.begin() + at + 1),
           "a body has how many joints it has, and then those of its records");
    // The matrices of a frame have their own range, beside that of every entry.
    const auto base = store.meshBase();
    expect(base == 2 * store.entries() && !store.joints(), "without bodies in view they take none");
    store.hold(1500);
    expect(store.joints() >= 1500 && store.meshBase() == base + store.joints() * JOINT_ROWS, "room for the joints in view");
    follow();
    expect(joints(0) == 0 && tree[joints(1)] == 7 && std::equal(set.meshes[1]->joints.begin(), set.meshes[1]->joints.end(), tree.begin() + joints(1) + 1),
           "what lies behind them moves on");
    const auto room = store.joints();
    store.hold(200);
    expect(store.joints() == room, "a smaller crowd keeps the room");
    store.hold(1u << 30);
    expect(store.joints() == MOST_JOINTS, "which has a limit");
    for (int i = 0; i < 3000; ++i) { // Exceeds the range if any allocation leaked.
        set.meshes[1] = i % 2 ? bodyMesh(100, 7) : nullptr;
        store.follow(set);
        store.turn(0);
        store.copies.clear();
        expect(store.has(1) == (i % 2 == 1), "a body that left makes room");
    }
}

void bodies() {
    const auto moved = [](float x) { return glm::translate(glm::mat4(1), glm::vec3(x, 0, 0)); };
    std::vector<glm::mat4> hero{moved(1), moved(2)}, crowd{moved(5)};
    Bodies all;
    // Where a joint takes the origin along x, in this frame and before.
    const auto now = [&](unsigned joint) { return all.rows[joint * Bodies::ROWS].w; };
    const auto before = [&](unsigned joint) { return all.rows[joint * Bodies::ROWS + 3].w; };
    all.begin(4, 100);
    expect(all.add(0, hero, false) == 0u && all.add(1, hero, false) == 0u && all.add(2, crowd, false) == 2u && all.rows.size() == 3 * Bodies::ROWS,
           "the draws of one body share its matrices");
    expect(now(1) == 2 && before(1) == 2 && now(2) == 5 && before(2) == 5, "a body that was not there does not move");
    all.drew();
    hero = {moved(3), moved(4)};
    const auto next = [&](bool fresh = false) {
        all.begin(4, 100);
        (void)all.add(2, crowd, false);
        return all.add(0, hero, fresh).value_or(NONE);
    };
    expect(next() == 1 && now(1) == 3 && before(1) == 1 && now(2) == 4 && before(2) == 2, "it moves from the frame before, wherever that lay");
    all.begin(0, 0);
    expect(next() == 1 && before(1) == 1, "a frame that begins without draws forgets nothing");
    // This frame was not drawn.
    hero = {moved(6), moved(7)};
    expect(next() == 1 && now(2) == 7 && before(2) == 2, "a lost frame changes nothing");
    expect(next(true) == 1 && before(1) == 6, "a restart has no motion");
    all.drew();
    hero.push_back(moved(9));
    expect(next() == 1 && now(3) == 9 && before(1) == 6 && before(3) == 9, "another body in its place has none either");
    all.drew();
    all.begin(4, 100);
    all.drew();
    expect(next() == 1 && before(1) == 6 && now(1) == 6, "and neither has one that comes back");
    // Two draws of one body. The first was outside the last view, regardless of their order now.
    for (const unsigned seen : {0u, 1u}) {
        all.begin(4, 100);
        (void)all.add(seen, crowd, false);
        all.drew();
        crowd = {moved(crowd[0][3].x + 1)};
        all.begin(4, 100);
        expect(all.add(0, crowd, false) == 0u && all.add(1, crowd, false) == 0u && now(0) == before(0) + 1 && all.rows.size() == Bodies::ROWS, "one draw that was in view knows the earlier pose for all");
    }
    all.begin(4, 3);
    expect(all.add(0, hero, false) == 0u && !all.add(2, crowd, false) && all.add(1, hero, false) == 0u, "one that finds no room is left out");
}

void posed() {
    Frame f(100);
    f.scene.clusters.meshes[1] = bodyMesh(100, 2);
    f.store.follow(f.scene.clusters);
    for (unsigned id = 4; id < 7; ++id)
        f.choices[id].joints = true;
    std::vector<glm::mat4> palette(2, glm::mat4(1)), other = palette;
    const auto pose = [&](unsigned id, std::span<const glm::mat4> joints) { return f.lists.pose(f.store, id, f.choices[id], joints, false); };
    f.lists.begin(8, 2, 100);
    expect(!pose(4, palette) && !pose(5, other), "a body takes its matrices");
    expect(pose(6, std::span(palette).first(1)) && pose(0, palette), "with one for each joint, and only a body");
    expect(f.add({0, 1, 4, 5, 6}) == std::vector<unsigned>{0, 1, 6}, "a body without matrices draws its triangles");
    expect(f.lists.parts[PICTURE].hides, "a still model may be hidden");
    const auto& entries = f.lists.entries;
    expect(entries.size() == 4 && entries[2].place.z == 0 && entries[3].place.z == 2 * JOINT && entries[0].place.z == 0, "an entry knows its first joint");
    Constants all;
    f.lists.describe(all, PICTURE, f.store, Room{}, {1920, 1080, 1, 0}, 1);
    expect(all.asks.y == 8, "the matrices lie behind the entries");
    f.lists.page(0, 10, 1000);
    expect(f.add({4, 5, 6}) == std::vector<unsigned>{4, 5, 6} && !f.lists.of(1).size(), "its shadow is the one of its triangles");
    const auto weight = [&](std::vector<unsigned> ids) { return f.lists.weight(f.store, f.choices, ids); };
    expect(!weight({4, 5}).draws && !weight({4, 5}).triangles, "and counts as such");
    // Shadow pages can draw bodies too. One outside the camera view gets its matrices after the camera's view.
    f.lists.casts = true;
    expect(!pose(6, other) && weight({4, 5, 6, 7}).draws == 3 && weight({4, 5, 6, 7}).triangles == 3 * f.store.triangles(1), "a page counts the bodies that it takes, and no draw without clusters");
    const auto cast = f.add({4, 5, 6});
    expect(cast == std::vector<unsigned>{4, 5} && f.lists.of(2).size() == 2 && entries.size() == 5, "its shadow comes from clusters");
    expect(entries[4].place.x == 6 && entries[4].place.z == 2 * JOINT, "with the matrices that the camera's view has");
    f.lists.begin(8, 2, 100);
    expect(!f.lists.casts && !pose(4, palette) && f.add({0}) == std::vector<unsigned>{0}, "each frame says so again");
    f.lists.page(0, 10, 1000);
    expect(f.add({4}) == std::vector<unsigned>{4} && !f.lists.of(1).size(), "or its triangles cast");
    f.lists.begin(8, 2, 100);
    expect(!pose(4, palette) && f.add({4}).size() == 1 && f.lists.parts[PICTURE].seeds.size() == 1 && !f.lists.parts[PICTURE].hides, "nothing hides a body, so a view of bodies needs no second look");
    // No matrices, although its mesh follows joints.
    f.choices[4].joints = false;
    f.lists.begin(8, 2, 100);
    expect(f.add({4}) == std::vector<unsigned>{4}, "no body draws unposed");
    // Room for two joints.
    f.choices[4].joints = true;
    f.lists.begin(8, 2, 2);
    expect(!pose(4, palette) && pose(5, other) && f.add({0, 4, 5}) == std::vector<unsigned>{0, 5} && f.lists.entries.size() == 2,
           "a body too many draws its triangles, and the rest go on");
}

// The shader uses View and the Pipeline uses ErrorScale for detail levels. Both must give the same size in pixels.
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
        // The error allowed by a sphere must not exceed that of any sphere inside it.
        const float inside = any(0, radius), all = allowed(view, {center, radius}, 3);
        const auto away = (radius - inside) * .999f * glm::normalize(glm::vec3(any(-1, 1), any(-1, 1), any(-1, 1)));
        expect(std::abs(all * 3 * view.depths.z - depth) <= 1e-4f * depth && all <= 1.0001f * allowed(view, {center + away, inside}, 3), "the nearest place allows the least");
    }
    expect(most < 1e-3, "a pixel is a pixel");
}

// A mesh whose groups are simplified repeatedly. `made` holds the source group of each cluster.
struct Tree {
    Data data;
    std::vector<unsigned> made, group;
    // `grows` gives the first simplified version of each group more triangles than its source.
    Tree(std::mt19937& random, unsigned finest, bool grows = false) {
        const auto any = [&](unsigned lo, unsigned hi) { return lo + unsigned(random() % (hi - lo + 1)); };
        struct Piece {
            unsigned triangles, made;
            float error;
            glm::vec4 sphere;
        };
        std::vector<Piece> level;
        for (unsigned i = 0; i < finest; ++i)
            level.push_back({any(20, 128), NONE, 0, {0, 0, 0, 0}});
        data.records.push_back({.sphere = {0, 0, 0, 5}, .error = 1e30f, .count = 0, .to = 1});
        std::vector<Piece> all;
        while (!level.empty()) {
            std::vector<Piece> next;
            for (std::size_t from = 0; from < level.size();) {
                const auto count = (std::min)(std::size_t(any(3, 16)), level.size() - from);
                unsigned triangles = 0;
                float error = .001f * float(any(1, 5));
                for (std::size_t i = from; i < from + count; ++i) {
                    triangles += level[i].triangles;
                    error = (std::max)(error, level[i].error * (1 + .1f * float(any(0, 9))));
                    all.push_back(level[i]);
                    group.push_back(unsigned(data.records.size()));
                }
                const bool stuck = level.size() < 4 || any(0, 9) == 0;
                const glm::vec4 sphere(float(data.records.size()), 0, 0, 1);
                data.records.push_back({.sphere = sphere, .error = stuck ? 1e30f : error, .count = GROUP_BIT | unsigned(count), .to = 0, .at = unsigned(all.size() - count)});
                const unsigned share = grows && level[from].made == NONE ? any(110, 130) : any(35, 105); // In percent.
                for (unsigned rest = stuck ? 0 : triangles * share / 100; rest;) {
                    const unsigned part = (std::min)(rest, any(60, 128));
                    next.push_back({part, unsigned(data.records.size() - 1), error, sphere});
                    rest -= part;
                }
                from += count;
            }
            level = std::move(next);
        }
        data.records[0].count = unsigned(data.records.size() - 1);
        data.head.roots = data.head.pages = 1;
        for (const auto& piece : all) {
            render::clusters::Cluster c;
            c.size = piece.triangles | 3u << 16;
            c.error = piece.error;
            c.sphere = piece.sphere;
            c.finer = piece.made == NONE ? NONE : 0;
            made.push_back(piece.made);
            data.words.resize(data.words.size() + 16);
            std::memcpy(data.words.data() + data.words.size() - 16, &c, sizeof(c));
        }
        data.pages.push_back(unsigned(data.words.size()));
    }
    static constexpr unsigned GROUP_BIT = render::clusters::GROUP;
    // The triangles selected with a different error threshold at every group, each at least `least`.
    Need take(std::mt19937& random, float least) const {
        const auto count = data.records.size();
        std::vector<bool> simple(count);
        for (std::size_t g = 1; g < count; ++g)
            simple[g] = data.records[g].error <= least * std::exp2(std::uniform_real_distribution<float>(0, 6)(random));
        // Thresholds are monotonic: when a simplified version is accepted, its sources are too.
        for (std::size_t i = made.size(); i--;)
            if (made[i] != NONE && simple[group[i]])
                simple[made[i]] = true;
        Need out{.nodes = 1};
        for (std::size_t g = 1; g < count; ++g)
            out.groups += !simple[g];
        for (std::size_t i = 0; i < made.size(); ++i)
            if (!simple[group[i]] && (made[i] == NONE || simple[made[i]])) {
                ++out.clusters;
                out.triangles += render::clusters::cluster(data.page(0), unsigned(i)).triangles();
            }
        return out;
    }
};

// No view selects more than the CPU estimate, so a turn whose lists hold the estimate never repeats.
void needs() {
    std::mt19937 random(11);
    double close = 0;
    for (int i = 0; i < 40; ++i) {
        const bool grows = i % 4 == 3;
        const Tree tree(random, 1 + 37 * unsigned(i), grows);
        const Needs needs(tree.data);
        expect(needs.sphere == glm::vec4(0, 0, 0, 5), "it knows where an error is measured");
        for (const float least : {0.f, .0005f, .002f, .01f, .04f, .3f, 1e6f})
            for (int k = 0; k < 8; ++k) {
                const auto most = needs.most(least), took = tree.take(random, k ? least : (std::min)(least, 1e-9f));
                const auto bound = k ? most : needs.most(0);
                expect(took.triangles <= bound.triangles && took.clusters <= bound.clusters && took.groups <= bound.groups && took.nodes <= bound.nodes,
                       "no view takes more than its mesh may need");
                if (!k && i && !grows)
                    close = (std::max)({close, double(bound.triangles) / double(took.triangles), double(bound.clusters) / double(took.clusters)});
            }
        expect(needs.most(1e6f).triangles <= needs.most(0).triangles && needs.most(.04f).clusters <= needs.most(.002f).clusters, "more error takes less");
    }
    expect(close < 1.1, "and a view that asks for everything takes about that");
    // Two distant objects fit the lists of a turn. The same number close to the camera does not.
    Tree tree(random, 200);
    Frame f(100);
    f.scene.clusters.meshes[0] = std::make_shared<Data>(tree.data);
    f.store.follow(f.scene.clusters);
    const std::vector<View> views(3, View(glm::perspectiveRH_ZO(1.f, 1.f, .1f, 1000.f), {1000, 1000}));
    const auto tries = [&](float away, unsigned turn, unsigned triangles) {
        f.instances[0].world = f.instances[1].world = glm::translate(glm::mat4(1), glm::vec3(0, 0, -away));
        f.lists.begin(8, 2);
        (void)f.add(turn == PICTURE ? std::vector<unsigned>{0, 1} : std::vector<unsigned>{});
        f.lists.page(0, 10, 1000);
        (void)f.add(turn == PICTURE ? std::vector<unsigned>{} : std::vector<unsigned>{0, 1});
        return f.lists.tries(turn, f.store, Room(triangles), views);
    };
    const auto all = unsigned(2 * Needs(tree.data).most(0).triangles);
    for (const unsigned turn : {PICTURE, SHADOWS}) {
        const unsigned room = turn == PICTURE ? all / 3 * 4 + 200 : all + 200; // Each list entry is sized for 64 triangles.
        expect(tries(3, turn, 4 * room) == 0 && tries(3, turn, all / 2) == RETRIES + (turn == PICTURE) && tries(900, turn, all / 2) == 0,
               "a turn begins again only where its lists may be too short, and the picture once more");
        for (auto& choice : f.choices)
            choice.texels = .5f * SHADOW;
        expect(tries(3, turn, 4 * room) == 0 && tries(3, turn, all / 2) == RETRIES + 1, "shadows of finer detail have one more try");
        for (auto& choice : f.choices)
            choice.texels = SHADOW;
    }
    // The last retry of the main view uses an error that is guaranteed to fit and close to the minimum. Here only the
    // last group has no simpler version.
    const auto simpler = [](Tree of) {
        for (auto& record : of.data.records)
            if (record.group() && record.error > 1e20f && &record != &of.data.records.back())
                record.error = .05f;
        return of.data;
    };
    Tree lean = tree;
    lean.data = simpler(tree);
    f.scene.clusters.meshes[0] = std::make_shared<Data>(lean.data);
    f.store.follow(f.scene.clusters);
    const auto sure = [&](float away, unsigned triangles) {
        (void)tries(away, PICTURE, triangles);
        return f.lists.sure(f.store, Room(triangles), views);
    };
    const auto needed = [&](float away, float error) { return 2 * Needs(lean.data).most(.99f * error * allowed(views[0], {0, 0, -away, 5}, 1 / f.choices[0].pixels)).triangles; };
    expect(sure(8, 8 * all).first == 1 && sure(8, 8 * all).second == 1, "where all of it fits no try needs more");
    for (const unsigned part : {2u, 4u, 8u}) {
        const auto most = sure(8, all / part);
        expect(most.first > 1 && most.first < 1e6f && 4 * needed(8, most.first) <= 3 * (all / part), "what it takes fits the first round");
        expect(most.second >= most.first && most.second < 1e6f && 4 * needed(8, most.second) <= all / part, "and once more the second");
    }
    expect(sure(2, all / 4).first == LAST && sure(2, all / 4).second == LAST, "around an eye inside a model only the simplest of everything is sure to fit");
    // The initial error of the main view after a frame without feedback.
    const auto plan = [&](float away, unsigned triangles, float used = 0) {
        (void)tries(away, PICTURE, triangles);
        std::vector<unsigned> last(BINS);
        last[COARSER] = std::bit_cast<unsigned>(used), last[SEEDS] = 2, last[TRIANGLES] = triangles * 3 / 4;
        return f.lists.plan(PICTURE, f.store, Room(triangles), views, last);
    };
    const auto most = sure(8, all / 4);
    const auto cold = plan(8, all / 4), warm = plan(8, all / 4, 1.5f), full = plan(8, all / 4, 2 * most.first), roomy = plan(8, 8 * all);
    expect(cold.error == 1 && cold.tries == RETRIES + 1 && cold.sure.first == most.first && cold.sure.second == most.second && !cold.triangles, "it asks for all detail and has three more tries");
    expect(warm.error == 1.5f && warm.tries == RETRIES + 1, "or goes on with the error of the last frame");
    expect(full.error == most.first && !full.tries && !full.sure.first, "with an error that is sure to fit it needs no other try, and never takes more");
    expect(roomy.error == 1 && !roomy.tries, "nor where all of it fits");
    // A quarter of these lists does not hold the simplest version of both, so no error is guaranteed to fit the second
    // round. The main view still starts with full detail, and the lists grow immediately.
    const auto simplest = 2 * Needs(lean.data).simplest().triangles;
    const auto tight = unsigned(4 * simplest - 4);
    const auto far = plan(8, tight), eye = plan(2, tight);
    for (const auto& one : {far, eye})
        expect(one.error == 1 && one.tries == RETRIES + 1 && one.sure.second == LAST && one.triangles > tight && 4 * simplest <= one.triangles, "longer lists hold the simplest of everything once more");
    expect(far.sure.first < LAST && eye.sure.first == LAST, "the first round has an error that is sure to fit, but not around an eye");
    expect(4 * Needs(tree.data).places >= float(Needs(tree.data).simplest().triangles) / 24 && Needs(lean.data).places < 4, "the places of a mesh stand for its simplest version");
    // Joints can stretch a body to any size, so only its simplest version is guaranteed to fit.
    Tree own = lean;
    own.data.body = 2;
    own.data.joints.assign(own.data.records.size(), unsigned(own.data.records.size()) | 1u << 24);
    own.data.joints.push_back(1);
    Frame g(100);
    g.scene.clusters.meshes[1] = std::make_shared<Data>(own.data);
    g.store.follow(g.scene.clusters);
    g.lists.begin(8, 2, 100);
    for (unsigned id = 4; id < 6; ++id) {
        g.choices[id].joints = true, g.instances[id].world = glm::translate(glm::mat4(1), glm::vec3(0, 0, -8));
        expect(!g.lists.pose(g.store, id, g.choices[id], std::vector<glm::mat4>(2, glm::mat4(1)), false), "it takes its matrices");
    }
    (void)g.add({4, 5});
    expect(g.lists.parts[PICTURE].seeds.size() == 2, "both draw from clusters");
    expect(g.lists.sure(g.store, Room(all / 4), views).first == LAST && g.lists.sure(g.store, Room(8 * all), views).second == 1, "a body may need all it has");
    // Grouping many objects gives the same result as evaluating each one separately.
    std::mt19937 dice(7);
    const auto any = [&](float from, float to) { return std::uniform_real_distribution<float>(from, to)(dice); };
    unsigned known = 0, unknown = 0;
    for (unsigned round = 0; round < 60; ++round) {
        constexpr unsigned MANY = 300;
        Store store(1ull << 30, MANY);
        render::Scene scene;
        scene.materials.resize(1);
        for (unsigned m = 0; m < 3; ++m)
            scene.clusters.meshes.push_back(std::make_shared<Data>(simpler(Tree(dice, 40 + 90 * m))));
        store.follow(scene.clusters);
        std::vector<render::Instance> many(MANY);
        std::vector<Choice> choices(MANY);
        std::vector<unsigned> ids(MANY);
        std::vector<std::pair<const Needs*, float>> each;
        std::uint64_t whole = 0;
        for (unsigned id = 0; id < MANY; ++id) {
            const auto mesh = choices[id].mesh = dice() % 3;
            choices[id].pixels = std::exp2(any(-5, 1)), choices[id].texels = SHADOW;
            scene.draws.push_back({.node = id, .material = 0});
            many[id].world = many[id].previous = glm::translate(glm::mat4(1), {any(-9, 9), any(-9, 9), -std::exp2(any(round % 4 ? 5.f : 2.f, 9))});
            const auto& needs = store.needs(mesh);
            each.push_back({&needs, .99f * allowed(views[0], {glm::vec3(many[id].world * glm::vec4(glm::vec3(needs.sphere), 1)), needs.sphere.w + choices[id].reach}, 1 / choices[id].pixels)});
            whole += needs.most(0).triangles;
            ids[id] = id;
        }
        const Room lists(unsigned(std::exp2(any(-7, 1)) * float(whole)));
        Lists crowd;
        crowd.begin(MANY, 1, 0);
        crowd.add(store, 1u << 20, scene, many, choices, ids, [](unsigned) { return 0u; });
        expect(crowd.parts[PICTURE].seeds.size() == MANY, "all of them draw from clusters");
        const auto fits = [&](float error, unsigned quarters) {
            Need sum;
            for (const auto& [needs, limit] : each)
                sum += needs->most(limit * error);
            return holds(lists, sum, MANY, quarters, lists.triangles);
        };
        const auto find = [&](float from, unsigned quarters) {
            for (float error = from; error < 1 << 20; error *= 2)
                if (fits(error, quarters)) {
                    for (const float step : {.70710678f, .84089642f})
                        if (error > from && fits(step * error, quarters))
                            error *= step;
                    return error;
                }
            return LAST;
        };
        const auto fast = crowd.sure(store, lists, views);
        const float first = find(1, 3), second = first < LAST ? find(first, 1) : LAST;
        const auto same = [](float a, float b) { return std::abs(a - b) < 1e-5f * b; };
        expect(same(fast.first, first) && same(fast.second, second), "a group of objects needs what they need one by one");
        known += first > 1 && second < LAST, unknown += second == LAST;
    }
    expect(known > 5 && unknown > 5, "both kinds of sets are there");
    // With more groups than MOST_ALIKE the search would take too long, and the last retry uses the simplest version of
    // everything.
    const auto kinds = [&](unsigned many, unsigned triangles) { // This many objects at one distance, each with its own mesh.
        Store store(1ull << 30, many);
        render::Scene scene;
        scene.materials.resize(1);
        scene.clusters.meshes.assign(many, std::make_shared<Data>(lean.data));
        store.follow(scene.clusters);
        std::vector<render::Instance> each(many);
        std::vector<Choice> choices(many);
        std::vector<unsigned> ids(many);
        for (unsigned id = 0; id < many; ++id) {
            scene.draws.push_back({.node = id, .material = 0});
            each[id].world = each[id].previous = glm::translate(glm::mat4(1), {0, 0, -8});
            choices[id].mesh = ids[id] = id;
        }
        Lists crowd;
        crowd.begin(many, 1, 0);
        crowd.add(store, 1u << 20, scene, each, choices, ids, [](unsigned) { return 0u; });
        expect(crowd.parts[PICTURE].seeds.size() == many, "all of them draw from clusters");
        return crowd.plan(PICTURE, store, Room(triangles), views, std::vector<unsigned>(BINS));
    };
    const auto many = unsigned(MOST_ALIKE), room = many * unsigned(simplest); // Twice the simplest version of everything, so a quarter is too small.
    const auto few = kinds(many, 8 * room), above = kinds(many + 1, 8 * room), tightly = kinds(many + 1, room);
    expect(few.sure.first < LAST && few.tries == RETRIES + 1, "so many groups can be searched");
    expect(above.sure.first == LAST && above.sure.second == LAST && above.tries == RETRIES + 1 && above.error == few.error && !above.triangles, "with one more only the last try changes");
    expect(tightly.triangles > room && 2 * std::uint64_t(many + 1) * simplest <= tightly.triangles, "and a quarter of the lists still has to hold the simplest of everything");
    // The triangle count of a page that is still in a file is unknown.
    const auto here = Needs(tree.data).most(0);
    tree.data.words.clear();
    tree.data.pages = {0, 0};
    tree.data.away.resize(1);
    const auto away = Needs(tree.data).most(0);
    expect(away.triangles >= here.triangles && away.clusters >= here.clusters, "a page in a file counts as full");
}

// A view without hidden objects runs the second test occasionally, one with many hidden objects every frame.
void second() {
    Second view;
    std::vector<unsigned> last(BINS);
    const auto looks = [&](int frames, bool streams = false) {
        std::vector<int> found;
        for (int i = 0; i < frames; ++i)
            if (view.looks(streams))
                found.push_back(i);
        return found;
    };
    expect(looks(40).size() == 40, "a view looks until it knows more");
    last[LATER_CLUSTERS] = 5000, last[DRAWN_FROM] = 900, last[DRAWN_TAIL] = 1900;
    view.saw(last, 1920 * 1080, view.cuts());
    expect(looks(40).size() == 40, "and while something is hidden");
    last[DRAWN_TAIL] = 5800;
    view.saw(last, 1920 * 1080, view.cuts());
    const auto found = looks(1 + 2 * int(Second::rest));
    expect(found.size() == 5 && found[1] == int(Second::rest) - 1 && found[2] == int(Second::rest), "what the second round draws was not hidden, so the view rests, and looks in two frames that follow each other");
    expect(looks(40, true).size() == 40, "while pieces stream it looks in every frame, or hidden ones take their room");
    last[LATER_RECORDS] = 1000;
    view.saw(last, 1920 * 1080, view.cuts());
    expect(looks(40).size() == 40, "something hidden wakes it");
    last[LATER_RECORDS] = 0;
    view.saw(last, 1920 * 1080, view.cuts());
    expect(looks(4).size() == 1, "it rests again");
    const unsigned before = view.cuts();
    view.forget();
    view.saw(last, 1920 * 1080, before);
    expect(looks(40).size() == 40, "and looks after a cut until it knows the new place, whatever a frame before it says");
    view.saw(last, 1920 * 1080, view.cuts());
    expect(looks(4).size() == 1, "then it rests there");
    last[DRAWN_TAIL] += 2000;
    view.drew(last, 1920 * 1080, view.cuts());
    expect(looks(4).empty(), "also where a little more is drawn");
    last[DRAWN_TAIL] += 100;
    view.drew(last, 1920 * 1080, before);
    expect(looks(4).empty(), "or a frame before the cut drew more");
    view.drew(last, 1920 * 1080, view.cuts());
    expect(looks(40).size() == 40, "much more wakes it before the next look");
    view.saw(last, 1920 * 1080, view.cuts());
    view.sees(500000, 1920 * 1080);
    expect(looks(2).size() == 2, "so do many triangles without clusters, in the frame that has them");
    view.saw(last, 1920 * 1080, view.cuts());
    (void)looks(1);
    view.sees(700000, 1920 * 1080);
    expect(looks(4).empty(), "a few more do not");
    view.sees(710000, 1920 * 1080);
    expect(looks(1).size() == 1, "what counts is how many more there are than in the last look");
}

void room() {
    const Room room;
    std::array<unsigned, BINS> last{};
    // Feedback of a frame with this error and this list occupancy.
    const auto next = [&](float used, float full, unsigned seeds = 100) {
        last[COARSER] = std::bit_cast<unsigned>(used);
        last[TRIANGLES] = unsigned(full * float(room.triangles));
        last[SEEDS] = 100;
        return coarser(last, room, seeds);
    };
    expect(coarser(std::array<unsigned, BINS>{}, room, 9) == 1, "a view that never drew asks for all detail");
    expect(next(1, .6f) == 1 && next(1, .74f) == 1 && next(6, .72f) == 6, "a steady scene keeps its error");
    expect(next(6, .1f) == 1 && next(6, .5f) < 6 && next(6, .5f) > 3, "room to spare brings detail back at once");
    // The occupancy is not meaningful when only the simplest version of everything was left.
    last[TRIED] = std::bit_cast<unsigned>(7.f);
    expect(next(LAST, .001f) == 14 && next(LAST, .9f) == 14, "after the last resort a view goes on from the error before it");
    expect(aim(PICTURE, room) == room.triangles && aim(SHADOWS, room) == AIM && aim(TURNS - 1, Room(Room::LEAST)) == Room::LEAST, "each turn has its aim");
    Frame early; // The first frame of a browser plans its pages before there are lists.
    early.lists.begin(8, 2);
    early.lists.page(0, 100'000, aim(SHADOWS, Room(0)));
    early.lists.page(1, 100'000, aim(SHADOWS, Room(0)));
    expect(early.lists.turns() == SHADOWS + 1 && early.lists.parts[SHADOWS].error == 1, "shadows start with the error asked for before there are lists");
    // A scene whose triangle count falls with the error converges instead of oscillating.
    const auto need = [](float error) { return 2.4f / error; };
    const auto turn = [&](float error) { // Emulates the GPU retries.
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
        std::uint64_t key = 1; // Of the pages that the next frame draws.
        unsigned aimed = AIMED;
        // The next frame draws these pages, as the pipeline groups them.
        unsigned drew(std::initializer_list<unsigned> slots, float guess = 10) {
            lists.begin(0, 0);
            lists.changes.assign(slots.size(), {});
            std::ranges::transform(slots, lists.changes.begin(), [this](unsigned slot) { return render::shadows::Update{.slot = slot, .key = key}; });
            for (std::size_t i = 0; i < slots.size(); ++i)
                lists.page(i, watch.expects(lists.changes[i].slot, guess), aimed, begins(lists.changes[i].slot));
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
        [[nodiscard]] float begins(unsigned slot) const { return watch.begins(slot, key); }
        std::vector<unsigned> done(std::initializer_list<Counts> answers) {
            const auto again = watch.again({answers.begin(), answers.size()}, aimed);
            return {again.begin(), again.end()};
        }
        std::vector<unsigned> done(unsigned serial, std::initializer_list<Took> turns = {}) {
            return done({answer(serial, turns)});
        }
    };
    using Slots = std::vector<unsigned>;
    // Pages share a turn while they fit.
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
    // The number of turns is limited.
    (void)share.drew({10, 11, 12, 13, 14, 15, 16, 17, 18}, 900);
    expect(share.lists.turns() == TURNS && share.lists.changed(TURNS - 1).size() == 4 && share.lists.parts[TURNS - 1].error == SPARED, "the last one takes the rest");
    // A page requests a redraw once and waits for the result. Another page can request one meanwhile.
    Test once;
    (void)once.done(once.drew({1, 2}), {{3, 900}});
    const auto calm = once.drew({}), next = once.drew({}), later = once.drew({});
    expect(once.done(calm) == Slots{1}, "the first asks");
    const auto redrawn = once.drew({1});
    expect(once.done(next) == Slots{2} && once.done(later).empty(), "and nobody asks twice");
    expect(once.done(redrawn, {{2, 200}}) == Slots{1}, "before the answer is there");
    // A page with slightly too much error also requests a redraw.
    Test little;
    expect(little.done(little.drew({7}), {{1.1f, 500}}).empty() && little.done(little.drew({})) == Slots{7}, "a little too much is too much");
    // A page that cannot improve does not request a redraw, and the number of requests is bounded.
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
    // It continues from its last error until everything fits, even when that takes more attempts than a refinement is
    // allowed.
    const auto asks = [](Test& test, Took took) { // After that frame, or after the next one without pages.
        const auto now = test.done(test.drew({4}), {took});
        return !now.empty() || !test.done(test.drew({})).empty();
    };
    Test torn;
    int holes = 0;
    for (float error = 3; error < 100'000 && holes < 20; ++holes) { // Each frame ends with 2.5 times its initial error.
        expect(asks(torn, {error, 1000, true}) && torn.watch.torn(4) && torn.begins(4) == (std::min)(2 * error, PageWatch::LIMIT), "a page with holes begins with more error");
        error = 2.5f * torn.begins(4);
    }
    expect(!asks(torn, {80'000, 400}) && holes == 7 && !torn.watch.torn(4) && torn.watch.error(4) == 80'000, "until it has none");
    // The pages of a turn share its error, so a page with a large initial error gets its own turn, whatever its
    // triangle count.
    Test among;
    (void)asks(among, {40, 10, true});
    (void)among.drew({5, 4, 6, 7});
    const auto& parts = among.lists.parts;
    expect(among.watch.expects(4, 0) == 80 && among.lists.turns() == SHADOWS + 3 && among.lists.changed(SHADOWS + 1).size() == 1 &&
               among.lists.changed(SHADOWS + 2).size() == 2 && parts[SHADOWS].error == 1 && parts[SHADOWS + 1].error == 80 && parts[SHADOWS + 2].error == 1,
           "which costs no other page its detail");
    // A page of another light, cascade or position in the same slot is unrelated, also when the result arrives later.
    Test other;
    (void)asks(other, {40, 1000, true});
    const auto before = other.drew({4});
    other.key = 2;
    expect(other.begins(4) == 1, "another page in its slot begins with all its detail");
    const auto behind = other.drew({4});
    expect(!other.watch.torn(4) && other.done(before, {{200, 1000, true}}).empty() && !other.watch.torn(4) && other.begins(4) == 1, "and learns nothing from the one before");
    expect(other.done(behind, {{1, 400}}).empty() && other.watch.error(4) == 1, "but from its own answer");
    Test roomy;
    (void)asks(roomy, {40, 1000, true});
    (void)asks(roomy, {80, 125});
    expect(roomy.begins(4) == 20, "a page that takes little comes back to its detail");
    int finer = 0;
    while (finer < 40 && asks(roomy, {2 * roomy.begins(4), 400}))
        ++finer;
    expect(finer <= 8 && !roomy.watch.torn(4), "it does not ask for ever, and does not end with a hole");
    // When even the coarsest version does not fit, the error stops at LIMIT and is retried at intervals.
    Test hollow;
    int hopeless = 0;
    for (float error = 3; hopeless < 100 && asks(hollow, {error, 1000, true}); ++hopeless)
        error = 1e4f * hollow.begins(4);
    int still = 0;
    while (still < 1000 && hollow.done(hollow.drew({})).empty())
        ++still;
    expect(hopeless < 3 && still > 200 && still < 400 && hollow.watch.torn(4) && hollow.begins(4) == PageWatch::LIMIT, "one that fits with no error rests, and says that a part is missing");
    for (int i = 0; i < 20; ++i)
        (void)asks(hollow, {1e30f, 1000, true});
    // Then most of the geometry is removed. Doubling the error halves the triangles.
    const auto draws = [&](Test& test, float triangles) {
        int count = 0;
        for (bool more = true; more && count < 40; ++count)
            more = asks(test, {test.begins(4), unsigned(triangles / test.begins(4))});
        return count;
    };
    (void)asks(hollow, {hollow.begins(4), 1});
    const int back = 1 + draws(hollow, 600);
    expect(back <= 6 && hollow.begins(4) == 1 && hollow.watch.error(4) == 1, "and one that fits again has all its detail after a few draws");
    // Longer lists reduce the error again.
    Test grows;
    (void)asks(grows, {32, 1000, true});
    expect(draws(grows, 32'000) == 1 && grows.watch.error(4) == 64, "a page rests with the error that fits");
    grows.aimed = 8 * AIMED;
    expect(grows.done(grows.drew({})) == Slots{4} && grows.begins(4) == 8, "and draws again when there is more room");
    expect(draws(grows, 32'000) < 4 && grows.watch.error(4) <= 8, "with that much less error");
    // After a stall a browser reports several frames at once.
    Test several;
    const auto slow = several.drew({3}), after = several.drew({6});
    expect(several.done({Test::answer(slow, {{3, 300}}), Test::answer(after, {{1, 100}})}) == Slots{3}, "and every answer counts");
    // A page drawn from a coarser version waits until more clusters are resident, and no longer than necessary.
    const auto lacks = [](unsigned serial, bool lacked) {
        auto answer = Test::answer(serial, {{1, 100}});
        answer[SHADOWS][LACKED] = lacked;
        return answer;
    };
    Test coarse;
    const auto turn = [&](std::uint64_t arrivals, bool quiet, std::initializer_list<unsigned> slots, bool lacked) {
        coarse.lists.begin(0, 0);
        coarse.lists.changes.assign(slots.size(), {});
        std::ranges::transform(slots, coarse.lists.changes.begin(), [](unsigned slot) { return render::shadows::Update{.slot = slot}; });
        if (slots.size())
            coarse.lists.page(0, 10, AIMED);
        const auto answer = lacks(coarse.watch.drew(coarse.lists, arrivals), lacked);
        const auto again = coarse.watch.again({&answer, 1}, AIMED, arrivals, quiet);
        return Slots(again.begin(), again.end());
    };
    expect(turn(5, true, {3}, true).empty() && turn(5, true, {}, false).empty(), "nothing new came, so nothing draws again");
    expect(turn(6, false, {}, false).empty(), "more is coming");
    expect(turn(7, true, {}, false) == Slots{3}, "all of it is there");
    expect(turn(7, true, {3}, false).empty() && turn(9, true, {}, false).empty(), "a page with all its detail stays");
    expect(turn(9, false, {4}, true).empty(), "another one waits");
    int waited = 0;
    while (turn(std::uint64_t(10 + waited), false, {}, false).empty() && waited < 100)
        ++waited;
    expect(waited > 20 && waited < 40, "but not while a world never stops loading");
    Test silent;
    (void)silent.drew({2});
    for (int i = 0; i < 16; ++i)
        (void)silent.drew({});
    expect(silent.watch.again({}, AIMED).size() == 1, "a page whose answer never came draws again");
}
// A device that confirms allocations some frames later, like a browser.
struct Asked {
    Fit answer = Fit::yes; // Result of the current request.
    unsigned asks = 0;
    std::uint64_t tree = 0, pool = 0; // Last confirmed sizes.
    void of(Store& store) {
        store.fits = [this](std::uint64_t treeBytes, std::uint64_t poolBytes) {
            ++asks;
            if (answer == Fit::yes)
                tree = treeBytes, pool = poolBytes;
            return answer;
        };
    }
    // Whether the store is within the confirmed sizes.
    [[nodiscard]] bool holds(const Store& store) const { return store.treeBytes() <= tree && store.poolBytes() <= pool; }
};

// Estimates available before the first frame. A stage names no draws in the scene.
void crowded() {
    render::Scene scene;
    const auto dense = [](unsigned words, unsigned triangles) {
        auto made = std::make_shared<Data>(*mesh(words));
        made->head.triangles = triangles;
        return made;
    };
    scene.clusters.meshes = {dense(2800000, 80000), nullptr, dense(70000, 9000)};
    for (const unsigned triangles : {80000u, 1u, 9000u, 80000u, 12u, 500000u, 80000u})
        scene.draws.push_back({.indexCount = 3 * triangles});
    Store store(64ull << 20, 16);
    expect(!crowd(scene, store).objects, "nothing counts before its clusters are there");
    store.follow(scene.clusters);
    const auto all = crowd(scene, store);
    expect(scene.clusters.draws.empty() && all.objects == 6 && all.detail == 3 * store.triangles(0) + store.triangles(2),
           "every object as large as a mesh with clusters counts with its 1.5 places, and nothing else");
    // Lists that are too short would omit whole models when an occluder in front of them is removed.
    const auto first = Growth().before(0, all.objects, all.detail, {960, 540});
    expect(first > Room::LEAST && first == Growth().before(0, 6, 3 * store.triangles(0) + store.triangles(2), {960, 540}),
           "the first lists are as long as those of a frame that sees all of it");
    scene.draws.clear();
    expect(!crowd(scene, store).objects && !crowd({}, store).detail, "an empty scene asks for the shortest lists");
}

void askedHeader() {
    render::clusters::Set set;
    set.meshes = {mesh(1000)};
    Store store(64ull << 20, 16);
    Asked device;
    device.of(store);
    store.follow(set);
    store.copies.clear();
    // The pool has room but header 64 would overwrite the records of the first model.
    set.meshes.resize(65);
    set.meshes[64] = mesh(100);
    device.answer = Fit::later;
    store.follow(set);
    expect(store.has(0) && !store.has(64) && store.coming() == 1 && store.copies.empty(), "a model waits for its header");
    device.answer = Fit::no;
    store.follow(set);
    expect(store.has(0) && !store.has(64) && store.missing() == 1 && store.copies.empty(), "no header leaves the first model alone");
    set.meshes[1] = mesh(100);
    device.answer = Fit::yes;
    store.follow(set);
    expect(store.has(0) && store.has(1) && store.has(64) && !store.missing() && device.holds(store), "a scene edit can bring all three in");
}

void asked() {
    render::clusters::Set set;
    set.meshes = {mesh(200000), mesh(1000, 2)};
    Store store(64ull << 20, 16);
    Asked device;
    device.of(store);
    const auto follow = [&] {
        store.follow(set);
        store.turn(PACE);
        const bool copies = !store.copies.empty();
        store.copies.clear();
        return copies;
    };
    follow();
    expect(store.has(0) && store.has(1) && !store.coming() && !store.missing() && device.holds(store), "with a yes everything moves in");
    // More than half of the current size, so that the pool has to grow.
    const auto tree = store.treeBytes(), pool = store.poolBytes();
    device.answer = Fit::later;
    set.meshes.push_back(mesh(400000));
    expect(!follow() && store.has(0) && store.has(1) && !store.has(2) && store.coming() == 1 && !store.missing() && !store.streams() &&
               store.treeBytes() == tree && store.poolBytes() == pool && device.holds(store),
           "a new model waits for the answer, and the others go on");
    auto asks = device.asks;
    follow();
    expect(device.asks > asks && store.coming() == 1, "the next frame asks again");
    device.answer = Fit::yes;
    expect(follow() && store.has(2) && !store.coming() && !store.missing() && store.used() == 4 * 602000 && device.holds(store), "and has it after a yes");
    asks = device.asks;
    follow();
    expect(device.asks == asks, "nothing asks for what is there");
    // Deferred and then refused, while a second request is pending.
    device.answer = Fit::later;
    set.meshes.push_back(mesh(900000));
    follow();
    set.meshes.push_back(mesh(900000, 3));
    follow();
    expect(store.coming() == 2 && !store.missing(), "both wait");
    set.meshes.push_back(mesh(20000));
    follow();
    expect(store.has(5) && store.coming() == 2, "a small one that has room does not wait with them");
    device.answer = Fit::no;
    set.meshes.push_back(mesh(20000));
    follow();
    expect(!store.coming() && store.missing() == 2 && !store.has(3) && !store.has(4) && store.has(0) && store.has(2) && store.has(5) && store.has(6) && device.holds(store),
           "a no leaves out those that have no room");
    asks = device.asks;
    follow();
    expect(device.asks == asks && store.missing() == 2, "and nobody asks again until models come or go");
    // One is removed. The other fits after a confirmation.
    device.answer = Fit::yes;
    const auto changes = store.changes();
    set.meshes[3] = nullptr;
    follow();
    expect(store.changes() == changes + 1 && !store.missing() && store.has(4) && !store.has(3), "then it does");
    // One that is removed before the result arrives.
    device.answer = Fit::later;
    set.meshes[3] = mesh(3000000);
    follow();
    expect(store.coming() == 1, "a large one waits");
    set.meshes[3] = nullptr;
    asks = device.asks;
    follow();
    expect(!store.coming() && !store.missing() && device.asks == asks && !store.has(3) && store.has(4), "a model that left waits for nothing");
    // Joints in view.
    Lists lists;
    const std::vector<glm::mat4> pose(7, glm::mat4(1));
    set.meshes = {bodyMesh(1000, 7)};
    follow();
    const auto why = [&] {
        store.hold(7);
        lists.begin(1, 1, store.joints());
        const char* const said = lists.pose(store, 0, {.mesh = 0, .joints = true}, pose, true);
        return std::string(said ? said : "");
    };
    expect(!store.joints() && why() == COMING && !store.joints(), "a body without room for its joints waits");
    device.answer = Fit::no;
    expect(why() == SHORT, "or says why it cannot");
    device.answer = Fit::yes;
    expect(why().empty() && store.joints() >= 7 && device.holds(store), "and has them after a yes");
}

// A model whose simplest page fits while the rest waits for the confirmation.
void askedWhole() {
    Streamed test(3, 30, 64ull << 20);
    Asked device;
    device.of(test.store);
    std::array<std::shared_ptr<const Data>, 2> later{std::exchange(test.set.meshes[1], nullptr), std::exchange(test.set.meshes[2], nullptr)};
    test.frame({});
    const auto first = test.store.used();
    const auto bytes = [](const Data& data) { return 4ull * data.words.size(); };
    expect(first == bytes(*test.set.meshes[0]) && first + bytes(*later[0]) > test.store.poolBytes() && test.store.poolBytes() > first + 4 * 15000, "there is room for a piece");
    device.answer = Fit::later;
    test.set.meshes[1] = later[0];
    for (int i = 0; i < 3; ++i)
        test.frame({});
    expect(!test.store.has(1) && test.store.coming() == 1 && !test.store.streams() && test.store.used() == first, "it waits as a whole, so nobody sees it coarse");
    device.answer = Fit::yes;
    test.frame({});
    const auto both = first + bytes(*later[0]);
    expect(test.store.has(1) && !test.store.coming() && !test.store.streams() && test.store.used() == both, "and comes as a whole, so no view has to ask for pieces");
    device.answer = Fit::no;
    test.set.meshes[2] = later[1];
    test.frame({});
    expect(!test.store.has(2) && test.store.missing() == 1 && !test.store.coming() && !test.store.streams() && test.store.used() == both, "after a no it keeps its simpler versions, and the others stay whole");
    device.answer = Fit::yes; // A change of the scene can free memory.
    test.set.meshes.push_back(mesh(100));
    test.frame({});
    expect(!test.store.coming() && !test.store.streams() && test.store.used() == both + bytes(*later[1]) + 400, "and in the end all of it is there");

    // Two models while the result is pending, then a refusal, then memory is available again.
    Streamed two(3, 30, 64ull << 20);
    Asked other;
    other.of(two.store);
    later = {std::exchange(two.set.meshes[1], nullptr), std::exchange(two.set.meshes[2], nullptr)};
    two.frame({});
    const auto alone = two.store.used();
    other.answer = Fit::later;
    for (unsigned m = 0; m < 2; ++m) {
        two.set.meshes[1 + m] = later[m];
        two.frame({});
    }
    expect(!two.store.has(1) && !two.store.has(2) && two.store.coming() == 2 && !two.store.streams() && two.store.used() == alone, "both wait as a whole");
    other.answer = Fit::no;
    two.frame({});
    expect(!two.store.coming() && two.store.missing() == 2 && !two.store.streams() && two.store.used() == alone, "after a no nobody waits, and none shows pieces of itself");
    std::map<std::pair<unsigned, unsigned>, unsigned> every;
    for (unsigned m = 0; m < 3; ++m)
        for (unsigned p = 0; p < 30; ++p)
            every[{m, p}] = 1000 - p;
    for (int i = 0; i < 20; ++i)
        two.frame(every); // Continues without the additional memory.
    expect(!two.store.coming() && other.holds(two.store) && two.store.has(0), "and what there is goes on");
    other.answer = Fit::yes;
    two.set.meshes.push_back(mesh(100)); // In a browser only an added or removed model repeats the request.
    two.frame(every);
    expect(two.store.has(1) && two.store.has(2) && !two.store.coming() && !two.store.missing() && !two.store.streams() &&
               two.store.used() == alone + bytes(*later[0]) + bytes(*later[1]) + 400,
           "and neither stays coarse once there is memory");
}

// Pages that arrive and leave while the pool cannot grow yet, or at all.
void askedStreams() {
    constexpr unsigned PAGES = 1 + 4 + 16 + 64;
    std::map<std::pair<unsigned, unsigned>, unsigned> every;
    for (unsigned m = 0; m < 3; ++m)
        for (unsigned p = 0; p < PAGES; ++p)
            every[{m, p}] = 1000 + PAGES - p;
    Streamed test(3, PAGES, 64ull << 20);
    for (unsigned m = 0; m < 3; ++m)
        test.apart(m, std::make_shared<Slow>());
    Asked device;
    device.of(test.store);
    test.frame({});
    device.answer = Fit::later;
    std::map<std::pair<unsigned, unsigned>, unsigned> near, nearer; // The last model fills the pool, then another one needs more.
    for (unsigned p = 0; p < PAGES; ++p)
        near[{2, p}] = 100, nearer[{2, p}] = 100, nearer[{0, p}] = 9000;
    for (int i = 0; i < 60; ++i)
        test.frame(near);
    std::vector<unsigned> held;
    for (unsigned p = 0; p < PAGES; ++p)
        if (test.at(2, p) != NONE)
            held.push_back(p);
    expect(held.size() > 10 && held.size() < PAGES && test.store.waiting() && device.holds(test.store), "what has no room waits");
    const auto stays = [&] { return std::ranges::all_of(held, [&](unsigned p) { return test.at(2, p) != NONE; }); };
    for (int i = 0; i < 60; ++i)
        test.frame(nearer);
    expect(stays() && test.at(0, 1) == NONE, "nothing leaves while the room is on its way");
    device.answer = Fit::no;
    for (int i = 0; i < 60; ++i)
        test.frame(nearer);
    expect(!stays() && test.at(0, 1) != NONE && test.store.waiting() && test.store.has(0) && test.store.has(1) && test.store.has(2) && device.holds(test.store),
           "without memory for more what shows least leaves");
    // Any result in any frame, while models are added and removed.
    std::mt19937 random{9};
    for (int i = 0; i < 600; ++i) {
        device.answer = Fit(random() % 3);
        if (i % 40 == 20)
            test.set.meshes[i / 40 % 3] = nullptr;
        if (i % 40 == 30)
            test.set.meshes[i / 40 % 3] = Streamed(1, PAGES - random() % 40, 1).set.meshes[0];
        test.joints = random() % 3000;
        test.frame(every, random() % (1 << 20));
        expect(device.holds(test.store), "the store never takes more than the device has");
    }
    device.answer = Fit::yes;
    test.set.meshes.push_back(mesh(100));
    for (int i = 0; i < 200; ++i)
        test.frame(every);
    unsigned all = 1;
    for (unsigned m = 0; m < 3; ++m)
        all += test.set.meshes[m] ? test.set.meshes[m]->head.pages : 0;
    expect(test.there() == all && !test.store.waiting() && !test.store.missing() && !test.store.coming(), "and in the end all of it is there");
}
} // namespace

int main() {
    places();
    store();
    growth();
    streaming();
    lists();
    portions();
    alone();
    crowded();
    asked();
    askedHeader();
    askedWhole();
    askedStreams();
    names();
    bodies();
    posed();
    measure();
    needs();
    second();
    room();
    watch();
    return failures != 0;
}
