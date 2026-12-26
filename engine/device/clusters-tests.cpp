// CPU checks for Quality::virtualGeometry: room on the graphics card, the lists of a frame, the measure of an
// error that shaders/clusters.slang uses, and what follows when a frame needs more than there is.
#include "clusters.hpp"
#include <glm/ext/matrix_clip_space.hpp>
#include <glm/ext/matrix_transform.hpp>
#include <cstdio>
#include <map>
#include <random>
#include <utility>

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
    // One too many. Its draws keep their detail levels until another one leaves.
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
    // The copies outlive the scene that asked for them, and leave with their mesh. No frame may come that takes them.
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
        store.turn(0);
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
    const auto queue = [&](std::size_t seeds) { return Room(lists.least(seeds)).queue; };
    expect(lists.least(0) == Room::LEAST && lists.least(queue(0)) == Room::LEAST && lists.least(queue(0) + 1) == 2 * Room::LEAST && queue(100000) >= 100000 &&
               lists.least(1ull << 40) == Room::MOST,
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
// A file that takes its time. Some reads fail and some return the words of something else.
struct Slow : render::clusters::Source {
    struct Read {
        int left;
        bool fails, wrong;
        std::uint32_t words;
    };
    std::vector<std::uint32_t> file;
    std::map<std::uint64_t, Read> reads;
    std::mt19937 random{9};
    int wait = 3; // Frames on average, or exactly so many when negative.
    unsigned bad = 0, asked = 0, most = 0; // Of a hundred, reads so far, and how many at once.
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
    std::vector<std::shared_ptr<const Data>> drawn; // What the last frame knew. Only of that can it say what it looked for.
    std::size_t copied = 0; // Words into the pool by the last frame.
    std::mt19937 random{5};
    // Like Direct3D 12: all buffers are made before a frame looks at the copies, and memory can be short.
    std::optional<std::uint64_t> memory;
    unsigned longer = 0; // How often a turn asked for a longer pool.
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
            for (const auto& [from, end] : written[c.pool]) // A device may do them in any order.
                expect(c.to >= end || c.to + c.bytes.size() <= from, "no two copies of a frame meet");
            written[c.pool].emplace_back(c.to, c.to + c.bytes.size());
            std::memcpy(reinterpret_cast<std::byte*>(to.data()) + c.to, c.bytes.data(), c.bytes.size());
            copied += c.pool ? c.bytes.size() / 4 : 0;
        }
        store.copies.clear();
        drawn = set.meshes;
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
    // A step in time brings no more than it may, and the rest a little later.
    test.frame(branch(2, 80), 1);
    expect(test.store.waiting() == 2 && test.copied < 30000, "a frame takes no more than it may");
    for (int i = 0; i < 4; ++i)
        test.frame(branch(2, 80), 1);
    expect(test.at(2, 80) != NONE && !test.store.waiting(), "the rest follows");
    // It travels through all models. What nobody looks at makes room.
    for (unsigned step = 0; step < 400; ++step) {
        const unsigned leaf = 21 + step / 6 % 64;
        test.frame(branch(step / 130 % 3, leaf));
        if (step % 6 == 5)
            expect(test.at(step / 130 % 3, leaf) != NONE, "the view gets what it needs all the way");
    }
    // It wants four times what fits. The pages that show most stay, and nothing swaps while it stands still.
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
    // Random views, models that come and go, and any budget for a frame.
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
    // A pool that grows in the middle of a frame, on a device that has made its buffers by then.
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
    const auto poor = apart(3ull << 20); // About 10 MB want to come.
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
    // A browser may draw a frame before the graphics card has answered for the last ones, and a second view starts its own
    // turn in the same frame. Neither says that all is there.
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
    // One that no view looks for any more is not placed, and a model that leaves takes its reads along.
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
    // A file that fails says so, the coarser version stays, and later it is tried again.
    slow->wait = 0;
    slow->bad = 50; // Every read fails or is wrong.
    for (int i = 0; i < 50; ++i)
        file.frame(branch(0, 40));
    expect(file.store.waiting() == 3 && file.store.failed() == 3 && !file.store.error().empty() && slow->asked < 20, "a broken file is not read again every frame");
    slow->bad = 0;
    for (int i = 0; i < 300; ++i)
        file.frame(branch(0, 40));
    expect(!file.store.waiting() && !file.store.failed() && file.at(0, 40) != NONE, "it recovers");
    // Four times the budget: the journey and the random views of before, now from a disk that also fails.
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
    // When a model leaves and the others fit, all of them come.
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
    expect(f.lists.crowded == 2, "and says how many the view has to draw from their triangles");
    f.lists.page(0, 10, 1000);
    expect(f.add({4, 5}, 0) == std::vector<unsigned>{4, 5} && f.lists.crowded == 2, "a shadow page does not count");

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

// The same mesh for a body with so many joints. Each of its three records follows one of them.
std::shared_ptr<const Data> bodyMesh(unsigned words, unsigned joints) {
    auto made = std::make_shared<Data>(*mesh(words));
    made->body = joints;
    made->joints = {3u | 1u << 24, 3u | 1u << 24, 4u | 1u << 24, 0, joints - 1};
    return made;
}

// A body draws its detail levels until all its pages are there, so they need not come in one frame.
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
    // One that leaves while it waits.
    set.meshes[1] = bodyMesh(2000, 7);
    store.follow(set);
    expect(!store.settled(1) && store.owes(), "another one in its place waits again");
    set.meshes[1] = nullptr;
    store.follow(set);
    store.turn(1 << 20);
    expect(!store.owes() && !pages() && store.used() == 4 * 1500, "nothing waits for a body that left");
    // With too little room for all of them a view asks for what it needs, so nothing waits here.
    set.meshes = {bodyMesh(3000, 7), bodyMesh(2500, 7)};
    store.follow(set);
    expect(store.streams() && store.has(0) && store.settled(0) && !store.owes() && !store.has(1), "a pool that is too small does not wait");
}

// Where no view draws a body from clusters, as in a browser, it costs nothing.
void left() {
    render::clusters::Set set;
    set.meshes = {bodyMesh(1000, 7), bodyMesh(1000, 7)};
    Store store(4 * 5000, 16);
    store.follow(set, false);
    store.turn(PACE);
    expect(!store.has(0) && store.bodiesAlone() && !store.poolBytes() && !store.owes() && store.copies.empty() && !store.missing(), "bodies alone take nothing");
    const bool usual = std::exchange(Worth::chooses, false);
    expect(!draws(set), "and start nothing");
    set.meshes.push_back(mesh(1000));
    expect(draws(set), "a mesh that stands still does");
    store.follow(set, false);
    store.turn(PACE);
    expect(store.has(2) && !store.has(0) && !store.bodiesAlone() && store.used() == 4 * 1000 && !store.missing(), "beside it they still take no page");
    Worth::chooses = true;
    set.meshes.pop_back();
    expect(draws(set), "where a view chooses, bodies alone do as well");
    Worth::chooses = usual;
    store.follow(set, true);
    expect(store.has(0) && store.has(1) && !store.has(2) && store.owes(), "and come in later");
    store.follow(set, false);
    expect(!store.has(0) && !store.used() && !store.owes(), "or leave again");
}

// The joints of a mesh lie behind the page list, and leave with it.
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
    // The matrices of a frame have room of their own, beside that of every entry.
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
    for (int i = 0; i < 3000; ++i) { // More than its area holds, if any of it stayed behind.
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
    // This frame was never drawn.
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
    // Two draws of one body. The first was out of the last view, whichever of them comes first now.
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
    const auto& entries = f.lists.entries;
    expect(entries.size() == 4 && entries[2].place.z == 0 && entries[3].place.z == 2 * JOINT && entries[0].place.z == 0, "an entry knows its first joint");
    Constants all;
    f.lists.describe(all, PICTURE, f.store, Room{}, {1920, 1080, 1, 0}, 1);
    expect(all.asks.y == 8, "the matrices lie behind the entries");
    f.lists.page(0, 10, 1000);
    expect(f.add({4, 5, 6}) == std::vector<unsigned>{4, 5, 6} && !f.lists.of(1).size(), "its shadow is the one of its triangles");
    expect(Lists::weight(f.store, f.choices, std::vector<unsigned>{4, 5}) == 0, "and counts as such");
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
    // One that drew something coarser waits until more clusters have come, and no longer than it must.
    const auto lacks = [](Test& test, unsigned serial, bool lacked) {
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
        const auto answer = lacks(coarse, coarse.watch.drew(coarse.lists, arrivals), lacked);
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
} // namespace

int main() {
    places();
    store();
    growth();
    streaming();
    lists();
    portions();
    left();
    names();
    bodies();
    posed();
    measure();
    room();
    watch();
    return failures != 0;
}
