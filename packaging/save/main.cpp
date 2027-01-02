#include <raysynapse/save/save.hpp>

#include <cstdio>
#include <vector>

struct Player {
    glm::vec3 at{0};
    std::vector<int> bag;
};
void fields(raysynapse::save::Fields& f, Player& p) {
    f("at", p.at);
    f("bag", p.bag);
}

int main() {
    using namespace raysynapse::save;
    Store saves({.game = "Consumer", .memory = true});
    Parts parts;
    parts.put("player", Player{{1, 2, 3}, {4, 5}});
    saves.save("slot-1", parts);
    Player back;
    saves.load("slot-1", [&](Loaded& loaded) { (void)loaded.parts.get("player", back); });
    saves.finish();
    Settings settings({.game = "Consumer", .memory = true});
    settings.set("volume", .5f);
    const bool good = back.at == glm::vec3(1, 2, 3) && back.bag == std::vector{4, 5} && settings.get("volume", 1.f) == .5f;
    std::puts(good ? "Saving with the installed SDK passed" : "Saving with the installed SDK failed");
    return good ? 0 : 1;
}
