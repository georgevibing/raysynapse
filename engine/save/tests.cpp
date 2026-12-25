// What the game's own types become when they are saved and loaded, and what damaged data does.
#include "fields.hpp"
#include "pack.hpp"

#include <cstdio>
#include <cstdlib>
#include <deque>
#include <list>
#include <map>
#include <random>
#include <set>
#include <unordered_map>

using namespace engine::save;

#define CHECK(...) \
    do { \
        if (!(__VA_ARGS__)) { \
            std::fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #__VA_ARGS__); \
            std::exit(1); \
        } \
    } while (false)

namespace {
enum class Mood { calm, angry };
struct Item {
    std::string name;
    int count = 1;
    bool operator==(const Item&) const = default;
};
void fields(Fields& f, Item& item) {
    f("name", item.name);
    f("count", item.count);
}
struct Everything {
    bool yes = false;
    char letter = 'a';
    std::int8_t small = 0;
    std::uint16_t middle = 0;
    std::int64_t large = 0;
    std::uint64_t largest = 0;
    float real = 0;
    double exact = 0;
    std::string text;
    Mood mood = Mood::calm, named = Mood::calm;
    glm::vec3 at{0};
    glm::dvec2 far{0};
    glm::ivec4 cells{0};
    glm::quat turn{1, 0, 0, 0};
    glm::mat4 pose{1};
    std::vector<float> heights;
    std::vector<glm::vec2> points;
    std::vector<bool> doors;
    std::vector<std::byte> blob;
    std::vector<Item> bag;
    std::array<int, 3> three{};
    std::array<Item, 2> pair;
    int plain[2]{};
    std::deque<int> queue;
    std::list<Item> chain;
    std::map<std::string, int> prices;
    std::unordered_map<int, Item> byNumber;
    std::set<std::string> seen;
    std::optional<Item> held, empty;
    std::pair<int, std::string> both;
    std::tuple<int, float, bool> trio;
    std::variant<std::monostate, int, Item> either;
    std::unique_ptr<Item> own;
    std::shared_ptr<Item> first, second, none;
    Value free;
};
void fields(Fields& f, Everything& e) {
    f("yes", e.yes), f("letter", e.letter), f("small", e.small), f("middle", e.middle), f("large", e.large), f("largest", e.largest);
    f("real", e.real), f("exact", e.exact), f("text", e.text), f("mood", e.mood), f("named", e.named, {"calm", "angry"});
    f("at", e.at), f("far", e.far), f("cells", e.cells), f("turn", e.turn), f("pose", e.pose);
    f("heights", e.heights), f("points", e.points), f("doors", e.doors), f("blob", e.blob), f("bag", e.bag);
    f("three", e.three), f("pair", e.pair), f("plain", e.plain), f("queue", e.queue), f("chain", e.chain);
    f("prices", e.prices), f("byNumber", e.byNumber), f("seen", e.seen), f("held", e.held), f("empty", e.empty);
    f("both", e.both), f("trio", e.trio), f("either", e.either), f("own", e.own);
    f("first", e.first), f("second", e.second), f("none", e.none), f("free", e.free);
}
Everything sample() {
    Everything e;
    e.yes = true, e.letter = 'z', e.small = -128, e.middle = 65535, e.large = INT64_MIN, e.largest = UINT64_MAX;
    e.real = -.1f, e.exact = 1e300, e.text = std::string("Ünder\0 the \"sea\"", 17), e.mood = e.named = Mood::angry;
    e.at = {1, -2, 3.5f}, e.far = {1e12, -1e-12}, e.cells = {1, -2, 3, INT32_MIN}, e.turn = glm::angleAxis(1.f, glm::vec3(0, 1, 0));
    e.pose[3] = {4, 5, 6, 1}, e.heights = {0, 1, -.5f}, e.points = {{1, 2}, {3, 4}}, e.doors = {true, false, true};
    e.blob = {std::byte(1), std::byte(255)}, e.bag = {{"rope", 2}, {"lamp"}}, e.three = {1, 2, 3}, e.pair = {{{"a", 1}, {"b", 2}}};
    e.plain[0] = 7, e.plain[1] = -7, e.queue = {5, 6}, e.chain = {{"c", 3}}, e.prices = {{"fish", 3}, {"net", 40}};
    e.byNumber[12] = {"twelve", 12}, e.seen = {"cave", "pier"}, e.held = Item{"key", 1}, e.both = {4, "four"}, e.trio = {1, 2.5f, true};
    e.either = Item{"either", 9}, e.own = std::make_unique<Item>(Item{"own", 8}), e.first = e.second = std::make_shared<Item>(Item{"shared", 5});
    e.free["a"]["b"] = std::string("deep");
    return e;
}
void check(const Everything& e, const Everything& s) {
    CHECK(e.yes == s.yes && e.letter == s.letter && e.small == s.small && e.middle == s.middle && e.large == s.large && e.largest == s.largest);
    CHECK(e.real == s.real && e.exact == s.exact && e.text == s.text && e.mood == s.mood && e.named == s.named);
    CHECK(e.at == s.at && e.far == s.far && e.cells == s.cells && e.turn == s.turn && e.pose == s.pose);
    CHECK(e.heights == s.heights && e.points == s.points && e.doors == s.doors && e.blob == s.blob && e.bag == s.bag);
    CHECK(e.three == s.three && e.pair == s.pair && e.plain[0] == s.plain[0] && e.plain[1] == s.plain[1] && e.queue == s.queue && e.chain == s.chain);
    CHECK(e.prices == s.prices && e.byNumber == s.byNumber && e.seen == s.seen && e.held == s.held && !e.empty && e.both == s.both);
    CHECK(e.trio == s.trio && e.either == s.either && *e.own == *s.own && *e.first == *s.first && e.first == e.second && !e.none && e.free == s.free);
}

void everyType() {
    const auto s = sample();
    Problems problems;
    const auto bytes = pack(s, &problems);
    Everything e;
    CHECK(unpack(bytes, e, &problems));
    CHECK(problems.empty());
    check(e, s);
    // The same through text without the types, where that keeps everything.
    const Value value = s;
    CHECK(value.find("bag")->size() == 2 && value.find("named")->get<std::string>() == "angry");
    check(value.get<Everything>(), s);
    CHECK(pack(value.get<Everything>()) == bytes);
    std::string problem;
    const auto parsed = fromJson(json(value), &problem);
    CHECK(parsed && problem.empty());
    auto again = parsed->get<Everything>();
    CHECK(again.at == s.at && again.pose == s.pose && again.bag == s.bag && again.points == s.points && again.largest == s.largest && again.large == s.large);
    CHECK(again.real == s.real && again.exact == s.exact && again.text == s.text && again.blob == s.blob && again.first == again.second);
    // Single values need no struct.
    CHECK(Value(3).get<int>() == 3 && Value("three").get<std::string>() == "three" && Value(3).get<std::string>("else") == "else");
    CHECK(Value(glm::vec3(1, 2, 3)).get<glm::vec3>() == glm::vec3(1, 2, 3) && Value(300).get<std::uint8_t>(7) == 7 && Value(2.f).get<int>() == 2);
}

// ---- An update of the game ----
struct Old {
    int hp = 80, coins = 3, gone = 5;
    float kmh = 36;
    std::vector<std::string> quests{"fish"};
};
void fields(Fields& f, Old& o) {
    f("gone", o.gone), f("hp", o.hp), f("coins", o.coins), f("kmh", o.kmh), f("quests", o.quests);
}
struct New {
    float health = 100, speed = 1;
    std::uint8_t coins = 0;
    std::string title = "nobody";
    std::vector<int> quests{1};
    Value rest;
    unsigned from = 0;
};
void fields(Fields& f, New& n) {
    n.from = f.version(3, [](Value& old, unsigned from) {
        CHECK(from == 0);
        if (from < 2 && old.find("kmh"))
            old["speed"] = old["kmh"].get<float>() / 3.6f, old.remove("kmh");
    });
    f("title", n.title), f("coins", n.coins), f("health", n.health).was("life").was("hp").within(0, 50), f("speed", n.speed);
    CHECK(bool(f("speed", n.speed)));
    CHECK(!f.loading() || !f("never", n.from));
    f("quests", n.quests);
    f.rest(n.rest);
}
void updates() {
    Problems problems;
    New n;
    CHECK(unpack(pack(Old{}), n, &problems));
    CHECK(n.health == 50 && std::abs(n.speed - 10) < 1e-5f && n.coins == 3 && n.title == "nobody" && n.from == 0);
    CHECK(n.quests == std::vector<int>{1} && problems.size() == 1 && problems[0].starts_with("quests"));
    CHECK(n.rest.size() == 1 && n.rest.find("gone")->get<int>() == 5);
    problems.clear();
    CHECK(unpack(pack(Old{.coins = 300}), n, &problems) && n.coins == 0 && problems.size() == 2 && problems[0] == "coins: this number does not fit");
    // An older game keeps what it does not know, and says so when the type is newer.
    Value newer = n;
    newer.raw() = [&] { auto all = std::get<Value::Object>(newer.raw()); all.version = 9; return all; }();
    newer["wings"] = 2;
    problems.clear();
    auto kept = newer.get<New>();
    CHECK(kept.rest.find("wings")->get<int>() == 2 && kept.rest.size() == 2 && Value(kept).find("wings"));
    CHECK(unpack(pack(newer), kept, &problems) && problems.size() == 1 && problems[0].contains("newer"));
}

// ---- Objects that know each other ----
struct Node {
    std::string name;
    Node* other = nullptr;
    std::vector<std::unique_ptr<Node>> children;
    int ready = 0;
};
void fields(Fields& f, Node& n) {
    f.self(&n);
    f("name", n.name);
    f.refer("other", n.other);
    f("children", n.children);
    f.after(n, [](Node& at) { at.ready = at.other ? int(at.other->name.size()) : -1; });
}
struct Enemy {
    float health = 10;
    virtual ~Enemy() = default;
};
struct Goblin : Enemy {
    int gold = 1;
};
struct Ghost : Enemy {};
void fields(Fields& f, Goblin& g) { f("health", g.health), f("gold", g.gold); }
void fields(Fields& f, Ghost& g) { f("health", g.health); }
struct Cave {
    std::vector<std::unique_ptr<Enemy>> enemies;
    std::unique_ptr<Enemy> boss;
    const Kinds<Enemy>* kinds = nullptr;
};
const auto both = Kinds<Enemy>().add<Goblin>("goblin").add<Ghost>("ghost");
const auto fewer = Kinds<Enemy>().add<Goblin>("gnome").was("goblin");
const auto known = Kinds<Enemy>().add<Goblin>("goblin").gone("ghost"); // Has the name of a variable in fields.hpp, and that is no warning.
const Kinds<Enemy>* use = &both;
void fields(Fields& f, Cave& c) { f("enemies", c.enemies, *use), f("boss", c.boss, *use); }

void pointers() {
    Node root{.name = "root", .other = nullptr, .children = {}, .ready = 0};
    for (const char* name : {"first", "second!"})
        root.children.push_back(std::make_unique<Node>(Node{.name = name, .other = &root, .children = {}, .ready = 0}));
    root.other = root.children[1].get();
    Problems problems;
    Node again;
    CHECK(unpack(pack(root, &problems), again, &problems) && problems.empty());
    CHECK(again.other == again.children[1].get() && again.children[0]->other == &again && again.ready == 7 && again.children[0]->ready == 4);
    Node stranger;
    root.other = &stranger;
    CHECK(unpack(pack(root, &problems), again, &problems) && problems.size() == 2 && !again.other);

    Cave cave;
    cave.enemies.push_back(std::make_unique<Goblin>());
    cave.enemies.push_back(std::make_unique<Ghost>());
    static_cast<Goblin&>(*cave.enemies[0]).gold = 12;
    cave.boss = std::make_unique<Ghost>();
    const auto bytes = pack(cave);
    Cave out;
    problems.clear();
    CHECK(unpack(bytes, out, &problems) && problems.empty() && out.enemies.size() == 2 && dynamic_cast<Ghost*>(out.boss.get()));
    CHECK(dynamic_cast<Goblin&>(*out.enemies[0]).gold == 12);
    use = &fewer;
    CHECK(unpack(bytes, out, &problems) && problems.size() == 2 && out.enemies.size() == 1 && !out.boss);
    CHECK(problems[0] == "enemies[1]: this version of the game has no \"ghost\"");
    use = &known, problems.clear();
    CHECK(unpack(bytes, out, &problems) && problems.empty() && out.enemies.size() == 1);
    use = &both;
}

// ---- Objects that stay where they are, and simple memory ----
struct World {
    explicit World(int size) : heights(std::size_t(size)) {}
    World(const World&) = delete;
    World& operator=(const World&) = delete;
    std::vector<float> heights;
    struct Grain {
        float x, y;
        int kind;
    };
    std::vector<Grain> sand;
    void fields(Fields& f) { f("heights", heights), f.raw("sand", sand); }
};
void inPlace() {
    World world(4), other(1);
    world.heights = {1, 2, 3, 4}, world.sand = {{1, 2, 3}, {4, 5, 6}};
    const auto bytes = pack(world);
    CHECK(unpack(bytes, other) && other.heights == world.heights && other.sand.size() == 2 && other.sand[1].kind == 6);
    auto cut = bytes;
    cut[20] ^= std::byte(255);
    CHECK(!unpack(std::span(bytes).first(bytes.size() - 3), other) && other.heights == world.heights);
}

// ---- What changed ----
struct Door {
    int id = 0;
    bool open = false;
    glm::vec3 at{0};
};
void fields(Fields& f, Door& d) { f("id", d.id), f("open", d.open), f("at", d.at); }
struct Level {
    std::string name = "harbour";
    std::vector<Door> doors;
    std::optional<int> tide;
};
void fields(Fields& f, Level& l) { f("name", l.name), f("doors", l.doors), f("tide", l.tide); }
void differences() {
    Level shipped;
    for (int i = 0; i < 1000; ++i)
        shipped.doors.push_back({i, false, {i, 0, 0}});
    auto now = shipped;
    now.doors[40].open = true, now.tide = 3;
    now.doors.erase(now.doors.begin() + 7);
    now.doors.push_back({5000, true, {}});
    std::swap(now.doors[0], now.doors[1]);
    const Value from = shipped, to = now;
    const auto change = changes(from, to);
    Problems problems;
    CHECK(changed(from, change, &problems) == to && problems.empty());
    std::swap(now.doors[0], now.doors[1]);
    const auto small = changes(from, Value(now));
    CHECK(pack(small).size() < 200 && changed(from, small) == Value(now));
    CHECK(!changes(from, from) && changed(from, Value()) == from && changed(from, changes(from, Value(3))) == Value(3));
    // The next version of the level has no door 40 and one more. What the player did to the others stays.
    auto next = shipped;
    next.name = "old harbour", next.doors.erase(next.doors.begin() + 40), next.doors.push_back({6000, false, {}});
    const auto result = changed(next, small, &problems).get<Level>();
    CHECK(problems.size() == 1 && problems[0].contains("doors[40]") && result.name == "old harbour" && result.tide == 3);
    CHECK(result.doors.size() == 1000 && result.doors.back().id == 5000);
}

void texts() {
    std::string problem;
    const auto bad = [&](std::string_view text, std::string_view why) {
        problem.clear();
        const bool refused = !fromJson(text, &problem);
        if (!refused || !problem.contains(why))
            std::fprintf(stderr, "%.*s gave: %s\n", int(text.size()), text.data(), problem.c_str());
        return refused && problem.contains(why);
    };
    CHECK(bad("", "too early") && bad("{\"a\": 1,}", "in quotes") && bad("[1 2]", "comma") && bad("{\"a\" 1}", "colon") && bad("\"a", "no end"));
    CHECK(bad("[1]]", "after the end") && bad("nope", "Unknown word") && bad("\"\\ud800\"", "Half") && bad("1e", "no number") && bad("{\n\n\"a\": ?}", "Line 3"));
    CHECK(bad(std::string(5000, '['), "brackets"));
    CHECK(fromJson("\"\\u00e4\\ud83d\\ude00\\n\"")->get<std::string>() == "ä😀\n");
    CHECK(json(*fromJson(" { \"a\" : [ 1, -2.5, true, null, \"x\\u0001\" ], \"b\" : { } } "), 0) == "{\"a\":[1,-2.5,true,null,\"x\\u0001\"],\"b\":{}}");
    CHECK(fromJson("18446744073709551615")->get<std::uint64_t>() == UINT64_MAX && fromJson("9007199254740993")->get<std::int64_t>() == 9007199254740993);
}

void sums() {
    const auto of = [](std::string_view text) { return fingerprint(std::as_bytes(std::span(text))); };
    CHECK(of("") == 0xEF46DB3751D8E999 && of("a") == 0xD24EC4F1A98C6E5B && of("abc") == 0x44BC2CF5AD770999);
    CHECK(of("Nobody inspects the spammish repetition") == 0xFBCEA83C8A378BF1);
}

// Whatever comes in, blocks come out as they were, and damaged ones are refused.
void blocks() {
    std::mt19937 random(7);
    for (int round = 0; round < 3000; ++round) {
        Bytes from(random() % (round % 50 ? 300 : 90000));
        const unsigned kinds = 1 + random() % 255, run = 1 + random() % 40;
        for (std::size_t i = 0; i < from.size(); ++i)
            from[i] = i && random() % run ? from[i - 1 - random() % std::min<std::size_t>(i, 4)] : std::byte(random() % kinds);
        const auto small = detail::press(from);
        if (small.empty())
            continue;
        CHECK(small.size() < from.size());
        Bytes to(from.size());
        CHECK(detail::unpress(small, to) && to == from);
        Bytes less(from.size() - 1), more(from.size() + 1);
        CHECK(!detail::unpress(small, less) && !detail::unpress(small, more));
        auto damaged = small;
        for (int i = 0; i < 20; ++i) {
            damaged[random() % damaged.size()] = std::byte(random());
            (void)detail::unpress(std::span(damaged).first(random() % (damaged.size() + 1)), to);
        }
    }
}
// Every cut and thousands of changed bytes: no crash, and what is refused leaves everything as it was.
void damage() {
    const auto bytes = pack(sample());
    for (std::size_t length = 0; length < bytes.size(); ++length) {
        Everything e;
        e.text = "before";
        Problems problems;
        CHECK(!unpack(std::span(bytes).first(length), e, &problems) && e.text == "before" && !problems.empty());
    }
    std::mt19937 random(3);
    unsigned loaded = 0;
    for (int round = 0; round < 60000; ++round) {
        auto damaged = bytes;
        for (auto n = 1 + random() % 4; n; --n)
            damaged[random() % damaged.size()] = std::byte(random());
        Everything e;
        e.text = "before";
        Problems problems;
        if (unpack(damaged, e, &problems))
            ++loaded, (void)pack(e);
        else
            CHECK(e.text == "before");
        Value value;
        if (unpack(damaged, value))
            (void)json(value), (void)changes(value, Value(1));
    }
    CHECK(loaded > 1000);
    // A count that asks for all of the memory.
    Node node;
    CHECK(!unpack(std::as_bytes(std::span("\1\7\0\0\0\11\2\0\0\0\377\177\0", 13)), node));
    // Too deep.
    auto chain = std::make_unique<Node>();
    for (int i = 0; i < 300; ++i) {
        auto next = std::make_unique<Node>();
        next->children.push_back(std::move(chain));
        chain = std::move(next);
    }
    Problems problems;
    CHECK(pack(*chain, &problems).empty() && problems.size() == 1 && problems[0].contains("levels deep"));
}
} // namespace

int main() {
    everyType();
    updates();
    pointers();
    inPlace();
    differences();
    texts();
    sums();
    blocks();
    damage();
    std::puts("save tests passed");
}
