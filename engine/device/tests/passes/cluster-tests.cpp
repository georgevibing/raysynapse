// SPDX-License-Identifier: MIT
// Quality::virtualGeometry without a graphics card: the pool of the clusters, and all that picks from it in a frame.
#include "recorded.hpp"
#include "../../passes/cluster-pool.hpp"
#include <cstring>
#include <iostream>
#include <map>

namespace {
using namespace engine::gpu;
using test::Recorded;
using Pool = passes::selection::ClusterPool<Recorded>;
using rhi::Fit;

void require(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}

// A mesh with so many words in each of its pages, enough for a list. Only render::clusters::check() looks closer.
std::shared_ptr<const engine::render::clusters::Data> mesh(unsigned words, unsigned pages = 1) {
    static unsigned value = 0;
    auto made = std::make_shared<engine::render::clusters::Data>();
    made->head.roots = made->head.depth = 1;
    made->head.pages = pages;
    made->records.resize(3);
    for (unsigned p = 0; p < pages; ++p) {
        for (unsigned i = 0; i < words; ++i)
            made->words.push_back(++value);
        made->pages.push_back(unsigned(made->words.size()));
    }
    return made;
}

// What the buffers hold after the frames that were sent.
class Memory {
  public:
    void run(const std::vector<Recorded::Recorder::Work>& work, const Recorded& gpu) {
        for (const auto& one : work) {
            for (const auto id : one.writes)
                held[id].resize(std::size_t(gpu.world->items.at(id).bytes));
            if (one.kernel == "zero")
                std::ranges::fill(held[one.writes[0]], std::byte());
            for (const auto& piece : one.pieces) {
                const auto from = piece.from ? std::span<const std::byte>(held.at(piece.from)).first(std::size_t(piece.size)) : std::span(piece.bytes);
                std::ranges::copy(std::vector(from.begin(), from.end()), held[one.writes[0]].begin() + std::ptrdiff_t(piece.at));
            }
        }
    }
    [[nodiscard]] std::vector<std::byte> at(int id, std::uint64_t first, std::uint64_t count) const {
        const auto from = held.at(id).begin() + std::ptrdiff_t(first);
        return {from, from + std::ptrdiff_t(count)};
    }

  private:
    std::map<int, std::vector<std::byte>> held;
};

// A scene whose meshes come and go, on a card that a test can fill.
struct Residency {
    Recorded gpu;
    Pool pool;
    clusters::Store store;
    engine::render::clusters::Set set;
    Memory memory;
    std::vector<Recorded::Recorder::Work> work;
    explicit Residency(std::uint64_t most = 64ull << 20) : store(most, 16) {}

    [[nodiscard]] Fit follow() {
        store.follow(set);
        return pool.reserve(gpu, store.treeBytes(), store.poolBytes());
    }
    void frame(bool lost = false, const clusters::Lists* lists = nullptr) {
        pool.turn(gpu, store);
        Recorded::Recorder recorder(gpu);
        pool.record(gpu, recorder, store, lists);
        recorder.done();
        work = std::move(recorder.work);
        if (lost)
            return gpu.abandon();
        memory.run(work, gpu);
        gpu.next();
        pool.submitted(gpu, store);
    }
    // Every page of every mesh lies where the table of the tree says.
    [[nodiscard]] bool whole() const {
        for (unsigned m = 0, page = 0; m < set.meshes.size(); ++m) {
            if (!set.meshes[m])
                continue;
            const auto& data = *set.meshes[m];
            engine::render::clusters::Mesh head;
            std::memcpy(&head, memory.at(pool.tree.buffer().id, 16ull * (store.meshBase() + 3 * m), sizeof(head)).data(), sizeof(head));
            for (unsigned p = 0; p < data.head.pages; ++p, ++page) {
                unsigned at = 0;
                std::memcpy(&at, memory.at(pool.tree.buffer().id, 16ull * store.pageBase() + 4ull * (head.page + p), 4).data(), 4);
                const auto words = std::as_bytes(data.page(p));
                if (at == clusters::NONE || !std::ranges::equal(words, memory.at(pool.pages.buffer().id, 4ull * at, words.size())))
                    return false;
            }
        }
        return true;
    }
};

void residency() {
    Residency all;
    auto& [gpu, pool, store, set, memory, work] = all;
    require(!pool.tree && !pool.pages && !pool.isShort() && !gpu.alive(), "A scene without clusters takes memory");
    set.meshes = {mesh(200000), mesh(1000, 3)};
    require(all.follow() == Fit::yes, "The first buffers");
    all.frame();
    require(work.size() == 4 && work[0].kernel == "zero" && work[1].kernel == "zero" && work[2].kernel == "load" && work[3].kernel == "load" && all.whole(),
            "The first frame does not bring everything");
    require(std::ranges::is_sorted(work[3].pieces, {}, [](const auto& piece) { return piece.at; }), "Pages in another order cost more");
    const auto requests = gpu.requests;
    require(all.follow() == Fit::yes, "A steady scene");
    all.frame();
    require(work.empty() && gpu.requests == requests && !gpu.waits, "A steady scene costs nothing");

    // The objects of a frame lie at the start of the tree. The pages rest where they are.
    clusters::Lists lists;
    lists.entries.resize(3);
    lists.entries[2].place.x = 7;
    lists.bodies.rows.assign(4, glm::vec4(5));
    all.frame(false, &lists);
    require(work.size() == 1 && work[0].pieces.size() == 2 && work[0].pieces[0].size == 96 && work[0].pieces[1].at == 96 && work[0].pieces[1].size == 64 && all.whole(),
            "The objects of a frame lie somewhere else");

    // Growth in play. The first frame with the longer pool is lost, and so is what it copied.
    const auto pages = pool.pages.buffer().id;
    set.meshes.push_back(mesh(300000, 2));
    require(all.follow() == Fit::yes && pool.pages.before() && pool.pages.buffer().id != pages, "A longer pool");
    all.frame(true);
    set.meshes.push_back(mesh(900000));
    require(all.follow() == Fit::yes && pool.pages.before()->buffer.id == pages, "The pages of the last frame that was sent went away");
    all.frame();
    require(std::ranges::contains(work.back().reads, pages) && all.whole() && !pool.pages.before(), "A longer pool lost pages");
    for (unsigned i = 0; i < Recorded::flights; ++i)
        all.frame();
    require(gpu.alive() == 2 && !gpu.waits && all.whole(), "Growth waits, or keeps old buffers");

    // Pages that come and go in one place, with a frame that is lost in between.
    set.meshes[1] = mesh(900, 3);
    require(all.follow() == Fit::yes, "A new mesh");
    all.frame(true);
    set.meshes[1] = mesh(800, 4);
    require(all.follow() == Fit::yes, "Another one");
    all.frame();
    require(all.whole(), "A lost frame took pages with it");

    // Without memory nothing changes, and nobody asks twice.
    gpu.world->room = pool.pages.bytes();
    const auto bytes = pool.pages.bytes();
    set.meshes.push_back(mesh(2000000));
    require(all.follow() == Fit::no && pool.isShort() && pool.pages.bytes() == bytes, "A full card");
    const auto asked = gpu.requests;
    require(all.follow() == Fit::no && gpu.requests == asked, "A full card is asked in every frame");
    gpu.world->room = UINT64_MAX;
    pool.retry();
    require(!pool.isShort() && all.follow() == Fit::yes, "Memory that came back");
    all.frame();
    require(all.whole(), "Pages got lost on a full card");

    pool.release(gpu);
    for (unsigned i = 0; i < Recorded::flights; ++i)
        gpu.next();
    require(!gpu.alive() && !pool.tree && !pool.pages, "Buffers that nobody needs stay");
}

// Pages that come when a view looks for them, so that the pool grows in the middle of a turn. Then the card is full.
void streaming() {
    Residency all(4 << 20);
    auto& [gpu, pool, store, set, memory, work] = all;
    // One simple page and a hundred finer ones, with more words than the pool may ever hold.
    constexpr unsigned WORDS = 20000, PAGES = 101;
    auto made = std::make_shared<engine::render::clusters::Data>();
    made->head.roots = made->head.depth = 1;
    made->head.pages = PAGES;
    for (unsigned p = 0; p < PAGES; ++p) {
        std::vector<engine::render::clusters::Cluster> heads(PAGES);
        for (unsigned k = 0; k < PAGES; ++k)
            heads[k].finer = !p && k ? k : clusters::NONE;
        made->records.push_back({.count = PAGES | engine::render::clusters::GROUP, .to = p});
        const auto from = made->words.size();
        made->words.resize(from + WORDS, p);
        std::memcpy(made->words.data() + from, heads.data(), heads.size() * sizeof(heads[0]));
        made->pages.push_back(unsigned(made->words.size()));
    }
    set.meshes = {made};
    require(all.follow() == Fit::yes && store.streams(), "The first buffers");
    all.frame();
    require(work.back().pieces.size() == 1 && work.back().pieces[0].size == 4 * WORDS, "Only the simplest page comes unasked");
    const auto look = [&](unsigned pages) {
        std::vector<unsigned> wants(store.pageCount());
        std::fill_n(wants.begin(), pages, 1000u);
        store.asked(wants);
        all.frame();
    };
    const auto bytes = pool.pages.bytes();
    gpu.world->room = bytes;
    look(20);
    const auto had = store.used();
    require(had > 4 * WORDS && had <= bytes && pool.pages.bytes() == bytes && pool.isShort(), "What still fits comes in on a full card");
    const auto requests = gpu.requests;
    look(20);
    require(store.used() == had && gpu.requests == requests, "A full card is asked again");
    gpu.world->room = UINT64_MAX;
    pool.retry();
    pool.turn(gpu, store, false);
    require(pool.pages.bytes() == bytes, "A frame that may not ask got a longer pool");
    const auto old = pool.pages.buffer().id;
    look(20);
    require(pool.pages.bytes() > bytes && store.used() == 4 * WORDS * 20 && work.back().pieces[0].from == old, "The pool did not grow in a turn");
    std::vector<std::byte> page(4 * WORDS);
    std::memcpy(page.data(), made->page(0).data(), page.size());
    require(memory.at(pool.pages.buffer().id, 0, page.size()) == page, "The simplest page got lost when the pool grew");

    // A page outside of its buffer would cost the device, so the frame does not begin.
    store.copies.push_back({.pool = true, .to = pool.pages.bytes(), .own = {1, 2}, .mesh = 3});
    store.copies.back().bytes = std::as_bytes(std::span(store.copies.back().own));
    try {
        all.frame();
    } catch (const std::logic_error& error) {
        require(std::string_view(error.what()) == "The clusters of mesh 3 lie outside their buffer", "Another mistake");
        return;
    }
    require(false, "A page outside of its buffer went through");
}

} // namespace

int main() try {
    residency();
    streaming();
    std::cout << "Cluster pages, growth, lost frames and full cards passed\n";
    return 0;
} catch (const std::exception& issue) {
    std::cerr << issue.what() << '\n';
    return 1;
}
