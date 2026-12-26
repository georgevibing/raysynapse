// Images that stream, on a stage without a graphics card: what a view asks for, what fits, and what goes wrong.
#include "stage.hpp"
#include "../render/renderer.hpp"

#include <glm/gtc/matrix_transform.hpp>

#include <cstdio>
#include <map>
#include <numeric>

namespace {
using namespace engine;
using render::clusters::Source;

void check(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}

// A .pages file in memory. A read takes `delay` calls of take().
struct Memory final : Source {
    std::vector<std::uint32_t> words = std::vector<std::uint32_t>(4);
    std::map<std::uint64_t, std::pair<std::uint32_t, int>> reads;
    int delay = 1, asked = 0;
    std::uint64_t most = 0; // Bytes on their way at the same time.
    bool broken = false;
    std::uint64_t hole = UINT64_MAX; // The read at this place fails.
    void ask(std::uint64_t at, std::uint32_t count) override {
        ++asked;
        reads.try_emplace(at, count, delay);
        std::uint64_t now = 0;
        for (const auto& [_, read] : reads)
            now += read.first * 4ull;
        most = std::max(most, now);
    }
    State take(std::uint64_t at, std::vector<std::uint32_t>& out) override {
        const auto read = reads.find(at);
        if (read == reads.end())
            return State::none;
        if (read->second.second-- > 0)
            return State::reading;
        const auto count = read->second.first;
        reads.erase(read);
        if (broken || at == hole)
            return State::failed;
        out.assign(words.begin() + std::ptrdiff_t(at), words.begin() + std::ptrdiff_t(at + count));
        return State::ready;
    }
    void drop(std::uint64_t at) override { reads.erase(at); }
    std::string error() const override { return "no such file"; }
};

std::vector<std::uint8_t> chain(std::uint32_t side, std::uint32_t levels, render::Format format, std::uint8_t seed) {
    std::vector<std::uint8_t> out(std::size_t(render::textureByteSize(format, side, side, levels)));
    for (std::size_t i = 0; i < out.size(); ++i)
        out[i] = std::uint8_t(i * 7 + (i >> 9) + seed);
    return out;
}
// An image of which `away` levels are in the file, and with `ready` also as Device::prepareTexture would make them.
render::Texture streamed(const std::shared_ptr<Memory>& file, std::uint32_t side, std::uint32_t away, render::Format format, std::uint8_t seed, bool ready = false) {
    const auto levels = std::uint32_t(std::bit_width(side));
    const auto all = chain(side, levels, format, seed);
    render::FinerLevels finer{side, side, levels, format, file, {}, {}};
    std::size_t at = 0;
    for (std::uint32_t i = 0; i < away; ++i) {
        const auto size = std::size_t(render::mipByteSize(format, side >> i, side >> i));
        std::vector<std::uint32_t> words(size / 4);
        std::memcpy(words.data(), all.data() + at, size);
        finer.away.push_back({file->words.size(), std::uint32_t(words.size()), render::clusters::checksum(words), 0});
        file->words.insert(file->words.end(), words.begin(), words.end());
        at += size;
        if (!ready)
            continue;
        for (auto& word : words)
            word = ~word;
        finer.bc7.push_back({file->words.size(), std::uint32_t(words.size()), render::clusters::checksum(words), 0});
        file->words.insert(file->words.end(), words.begin(), words.end());
    }
    return {"paint" + std::to_string(seed), side >> away, side >> away, levels - away, format, {all.begin() + std::ptrdiff_t(at), all.end()},
            std::make_shared<const render::FinerLevels>(std::move(finer))};
}
// A square of `size` metres that faces +Z, with its image repeated `repeat` times.
render::Scene square(render::Texture image, float size, float repeat) {
    render::Scene s;
    s.nodes.push_back({"root", -1});
    for (unsigned i = 0; i < 4; ++i) {
        render::Vertex v{};
        const glm::vec2 corner(i & 1, i >> 1);
        v.position = glm::vec3((corner - .5f) * size, 0);
        v.normal = {0, 0, 1};
        v.uv = corner * repeat;
        v.color = glm::vec4(1);
        s.vertices.push_back(v);
    }
    s.indices = {0, 1, 2, 2, 1, 3};
    render::Material m;
    m.name = "paint";
    m.albedo = 0;
    s.materials.push_back(m);
    s.textures.push_back(std::move(image));
    s.draws.push_back({0, 0, 0, 6, glm::vec3(-size / 2, -size / 2, 0), glm::vec3(size / 2, size / 2, 0)});
    return s;
}

struct Device {
    render::CompressionSupport support{};
    bool takes = true, converts = true;
    std::uint32_t side = 0;            // The largest image it takes, or 0 for any.
    std::size_t memory = SIZE_MAX;     // An edit with more bytes than this throws.
    std::size_t edits = 0, levelEdits = 0, images = 0, bytes = 0, mostBytes = 0;
    [[nodiscard]] render::CompressionSupport compressionSupport() const { return support; }
    [[nodiscard]] bool editable() const { return takes; }
    struct Limits {
        std::uint32_t texture = 0;
    };
    [[nodiscard]] Limits limits() const { return {side}; }
    // Stands for a conversion that keeps the size, as UASTC to BC7 does.
    [[nodiscard]] render::Texture prepareTexture(const render::Texture& image) const {
        if (!converts)
            throw std::runtime_error("bad blocks");
        auto out = image;
        out.format = render::selectTextureFormat(image.format, support);
        if (out.format != image.format)
            for (auto& b : out.bytes)
                b ^= 0xff;
        out.bytes.resize(std::size_t(render::textureByteSize(out.format, image.width, image.height, image.levels)));
        return out;
    }
    bool edit(const render::SceneEdit& change) {
        ++edits;
        levelEdits += change.levelsOnly;
        if (change.levelsOnly)
            check(change.vertices.empty() && change.indices.empty() && change.draws.empty() && !change.textures.empty(), "An edit of levels has images alone");
        std::size_t now = 0;
        for (const auto id : change.textures) {
            const auto& t = scene->textures[id];
            check(t.bytes.size() == render::textureByteSize(t.format, t.width, t.height, t.levels), "The device gets a whole image");
            now += t.bytes.size();
            ++images;
            check(!side || std::max(t.width, t.height) <= side, "No image is larger than the device takes");
        }
        if (now > memory)
            throw std::runtime_error("out of memory");
        bytes += now;
        mostBytes = std::max(mostBytes, now);
        return true;
    }
    const render::Scene* scene = nullptr;
};
struct View {
    stage::Stage& stage;
    Device device;
    render::Renderer<> renderer;
    float distance = 1;
    glm::vec3 look{0, 0, -1};
    explicit View(stage::Stage& s) : stage(s), renderer(s.scene()) { device.scene = &s.scene(); }
    void frames(int count) {
        for (int i = 0; i < count; ++i) {
            if (stage.sync(device))
                renderer.grow();
            // 1000 pixels high with 90 degrees: 500 pixels for a metre at a distance of one metre.
            const render::Perspective camera{{0, 0, distance}, look, glm::radians(90.f), 1, .01f, 5000};
            (void)renderer.prepare({camera, 1000, 1000}, {}, stage.policy());
            check(stage.stats().textureBytes <= budget, "The budget holds in every frame");
        }
    }
    std::uint64_t budget = UINT64_MAX;
};
const render::Texture& shown(const stage::Stage& stage, stage::Model model) {
    return stage.scene().textures[std::size_t(const_cast<stage::Stage&>(stage).material(model, "paint")->albedo)];
}

void density() {
    const auto measure = [](glm::vec2 repeat, float aspect) {
        auto mesh = square({"", 1, 1, 1, render::Format::srgb8, {0, 0, 0, 0}}, 2, 1);
        for (auto& v : mesh.vertices)
            v.uv *= repeat;
        return stage::detail::texelDensity(mesh.vertices, mesh.indices, aspect);
    };
    const auto near = [](float a, float b) { return std::abs(a - b) < 1e-4f * b; };
    check(near(measure({1, 1}, 1), .5f) && near(measure({4, 4}, 1), 2), "Copies of the image along a metre");
    check(near(measure({4, 1}, 1), .5f), "The direction in which it is stretched counts");
    check(near(measure({1, 4}, 4), 1), "An image four times as wide as high, on a square four times as dense, is even");
    check(measure({0, 0}, 1) == 0 && measure({1, 0}, 1) == 0, "No area in UV");
}

void follows() {
    const auto file = std::make_shared<Memory>();
    stage::Stage stage;
    View view(stage);
    const auto whole = chain(1024, 11, render::Format::srgb8, 1);
    const auto image = streamed(file, 1024, 3, render::Format::srgb8, 1);
    const auto model = stage.load(square(image, 1, 1), "wall");
    const auto object = stage.spawn(model);
    const auto small = stage.stats().textureBytes;
    check(small == render::textureByteSize(render::Format::srgb8, 128, 128, 8), "Only the last levels load");
    // 500 / 8 = 63 pixels for the whole image.
    view.distance = 8;
    view.frames(20);
    check(shown(stage, model).width == 128 && file->asked == 0 && stage.images().images == 1 && !stage.images().waiting, "Far away they are enough");
    const auto before = view.device.edits;
    view.distance = 1.5f; // 333 pixels: the level with 512.
    view.frames(20);
    check(shown(stage, model).width == 512 && file->asked == 2 && view.device.levelEdits == view.device.edits - before, "Closer it reads what the view needs");
    view.distance = .3f;
    view.frames(20);
    const auto& full = shown(stage, model);
    check(full.width == 1024 && full.levels == 11 && full.bytes == whole, "Close to it, it is the image that was imported");
    check(stage.stats().textureBytes == whole.size() && stage.images().used == whole.size(), "The stage counts what is there");
    view.distance = 50;
    view.frames(40);
    check(shown(stage, model).width == 1024, "With room it stays");
    const auto sent = view.device.edits;
    view.frames(20);
    check(view.device.edits == sent, "Nothing changes, nothing is sent");
    // A model with the same image shares it, whatever levels it has by now.
    const auto twin = stage.load(square(image, 1, 1), "twin");
    check(&shown(stage, twin) == &shown(stage, model) && stage.images().images == 1, "The same image is there once");
    check(stage.unload(twin) && shown(stage, model).width == 1024, "One of the two keeps it");
    // Another picture on the same wall. The old one waits for its return in its last levels when room is short.
    const auto slot = std::size_t(stage.material(model, "paint")->albedo);
    view.distance = .3f;
    check(stage.retexture(model, "paint", {"new", 1, 1, 1, render::Format::srgb8, {255, 0, 0, 255}}), "Paint it over");
    view.frames(20);
    check(stage.images().wanted == render::textureByteSize(render::Format::srgb8, 128, 128, 8) && stage.scene().textures[slot].finer, "Nobody asks for an image that is painted over");
    check(stage.remove(object) && stage.unload(model) && stage.stats().textureBytes == 0 && stage.images().images == 0, "All of it goes with the last model");
    view.frames(2);
}

// Nobody knows what a view needs before it has looked. A loading screen that waits for 0 must not open that early.
void begins() {
    const auto file = std::make_shared<Memory>();
    stage::Stage stage;
    View view(stage);
    view.distance = .3f;
    const auto until = [&](auto&& sharp) { // The first frame that says that nothing waits.
        int frames = 0;
        do {
            view.frames(1);
            check(++frames < 100, "It does not wait for ever");
        } while (stage.images().waiting);
        check(sharp(), "The state says that nothing waits, and the image is blurred");
    };
    const auto wall = stage.load(square(streamed(file, 1024, 3, render::Format::srgb8, 1), 1, 1), "wall");
    // Seven more copies far away. All of them wear the image, and a view looks at one of eight draws in a frame.
    for (int i = 0; i < 7; ++i)
        (void)stage.spawn(wall, glm::translate(glm::mat4(1), {0, 0, -400}));
    (void)stage.spawn(wall);
    for (int i = 0; i < 20; ++i)
        if (stage.sync(view.device))
            view.renderer.grow();
    check(!stage.images().waiting && !file->asked, "Without a view nothing is asked for, and nothing waits for ever");
    view.frames(1);
    check(stage.images().waiting == 1, "It counts from the first frame on");
    until([&] { return shown(stage, wall).width == 1024; });
    // One that is on the stage later than in memory, and one that nobody ever sees.
    const auto door = stage.load(square(streamed(file, 1024, 3, render::Format::srgb8, 2), 1, 1), "door");
    const auto spare = stage.load(square(streamed(file, 1024, 3, render::Format::srgb8, 3), 1, 1), "spare");
    view.frames(1);
    check(stage.images().waiting == 2, "New ones count beside those that are known");
    until([&] { return shown(stage, door).width == 128; });
    (void)stage.spawn(door);
    view.frames(1);
    check(stage.images().waiting == 1, "What wears it for the first time makes it count again");
    until([&] { return shown(stage, door).width == 1024 && shown(stage, spare).width == 128; });
    (void)stage.spawn(door);
    view.frames(1);
    check(!stage.images().waiting, "One more copy changes nothing");
}

void budgets() {
    const auto file = std::make_shared<Memory>();
    // Four images of 5.6 MB with room for about one and a half.
    stage::Budget budget;
    budget.textureBytes = 8ull << 20;
    stage::Stage stage(budget);
    View view(stage);
    view.budget = budget.textureBytes;
    std::vector<stage::Model> models;
    for (int i = 0; i < 4; ++i) {
        models.push_back(stage.load(square(streamed(file, 1024, 3, render::Format::srgb8, std::uint8_t(i)), 1, 1), "wall" + std::to_string(i)));
        (void)stage.spawn(models.back(), glm::translate(glm::mat4(1), glm::vec3(0, 0, i < 2 ? 0 : 1000)));
    }
    view.distance = .3f;
    view.frames(60);
    const auto side = [&](int i) { return shown(stage, models[std::size_t(i)]).width; };
    check(side(0) * side(1) == 1024 * 512 && side(2) == 128 && side(3) == 128, "What a view looks at gets the room, one level less for one of them");
    check(stage.images().waiting == 0 && stage.images().wanted > stage.images().used && stage.images().room == budget.textureBytes, "The state tells what is missing");
    const auto sent = view.device.edits;
    view.frames(40);
    check(view.device.edits == sent, "A full budget comes to rest");
    view.distance = 1000.3f; // The other two.
    view.frames(60);
    check(side(2) * side(3) == 1024 * 512 && side(0) == 128 && side(1) == 128, "The room moves with the view");
    // A lower quality setting takes room away, and gives it back.
    auto less = budget;
    less.textureBytes = 4ull << 20;
    stage.budget(less);
    view.budget = less.textureBytes;
    view.frames(40);
    check(side(2) + side(3) == 1024 && stage.images().waiting == 0, "Less room at once, and it comes to rest");
    stage.budget(budget);
    view.budget = budget.textureBytes;
    view.frames(60);
    check(side(2) * side(3) == 1024 * 512, "It uses the room again");
    // Its last levels stay below the budget, so a new model still loads.
    const auto big = stage.load(square({"whole", 1024, 1024, 1, render::Format::srgb8, chain(1024, 1, render::Format::srgb8, 9)}, 1, 1), "whole");
    (void)stage.spawn(big);
    view.budget = UINT64_MAX;
    view.frames(1);
    view.budget = budget.textureBytes; // At once.
    view.frames(60);
    check(side(2) + side(3) >= 512 && stage.stats().textureBytes <= budget.textureBytes, "Images that stream give way to a new model");
}

void failures() {
    const auto file = std::make_shared<Memory>();
    stage::Stage stage;
    View view(stage);
    const auto model = stage.load(square(streamed(file, 1024, 3, render::Format::srgb8, 3), 1, 1), "wall");
    const auto object = stage.spawn(model);
    view.distance = .3f;
    file->broken = true;
    view.frames(20);
    check(shown(stage, model).width == 128 && stage.images().failed == 3 && stage.images().waiting == 1 && stage.images().error == "no such file", "A failed read is reported");
    const auto asked = file->asked;
    view.frames(30);
    check(file->asked == asked, "It is not tried again at once");
    file->broken = false;
    view.frames(200);
    check(shown(stage, model).width == 1024 && !stage.images().failed && stage.images().error.empty(), "Later it is, and then all is well");
    // Another file at the same address.
    const auto other = std::make_shared<Memory>();
    const auto wrong = stage.load(square(streamed(other, 1024, 3, render::Format::srgb8, 4), 1, 1), "wrong");
    for (auto& word : other->words)
        ++word;
    (void)stage.spawn(wrong);
    view.frames(20);
    check(shown(stage, wrong).width == 128 && stage.images().error.find("another import") != std::string::npos, "A level of another import is not shown");
    // Gone while its levels are on their way.
    const auto slow = std::make_shared<Memory>();
    slow->delay = 1000;
    const auto late = stage.load(square(streamed(slow, 1024, 3, render::Format::srgb8, 5), 1, 1), "late");
    (void)stage.spawn(late);
    view.frames(20);
    check(!slow->reads.empty() && stage.unload(late) && slow->reads.empty(), "A model that goes takes its reads along");
    // A device that takes no edits.
    view.device.takes = false;
    view.frames(1);
    check(stage.images().waiting == stage.images().images && !stage.images().error.empty(), "A device without edits says so");
    (void)object;
}

// What the device and the host allow for one image or one edit.
void limits() {
    const auto file = std::make_shared<Memory>();
    {
        stage::Stage stage;
        View view(stage);
        view.device.side = 512;
        const auto model = stage.load(square(streamed(file, 1024, 3, render::Format::srgb8, 1), 1, 1), "wall");
        (void)stage.spawn(model);
        view.distance = .3f;
        view.frames(40);
        check(shown(stage, model).width == 512 && !stage.images().waiting && !stage.images().failed, "An image stops at the size that the device takes");
    }
    {
        stage::Budget budget;
        budget.editBytes = 2ull << 20; // The level with 1024 needs 5.6 MB, the one with 512 1.4.
        stage::Stage stage(budget);
        View view(stage);
        std::vector<stage::Model> models;
        for (int i = 0; i < 3; ++i) {
            models.push_back(stage.load(square(streamed(file, 1024, 3, render::Format::srgb8, std::uint8_t(i)), 1, 1), "wall" + std::to_string(i)));
            (void)stage.spawn(models.back());
        }
        view.distance = .3f;
        view.frames(60);
        for (const auto model : models)
            check(shown(stage, model).width == 512, "Budget::editBytes chooses the finest level");
        check(view.device.mostBytes <= budget.editBytes && !stage.images().waiting, "No edit is larger than it");
    }
    // Clothes change while the images that stream fill the budget.
    stage::Budget budget;
    budget.textureBytes = 6ull << 20;
    stage::Stage stage(budget);
    View view(stage);
    view.budget = budget.textureBytes;
    const auto model = stage.load(square(streamed(file, 1024, 3, render::Format::srgb8, 6), 1, 1), "wall");
    const auto other = stage.load(square({"plain", 1, 1, 1, render::Format::srgb8, {1, 2, 3, 255}}, 1, 1), "other");
    (void)stage.spawn(model);
    (void)stage.spawn(other);
    view.distance = .3f;
    view.frames(40);
    check(shown(stage, model).width == 1024, "The image fills the budget");
    check(stage.retexture(other, "paint", {"new", 512, 512, 1, render::Format::srgb8, chain(512, 1, render::Format::srgb8, 7)}), "It gives way to a new one");
    view.frames(40);
    check(shown(stage, model).width == 512 && shown(stage, other).width == 512, "Both are there");
}

void refusals() {
    const auto file = std::make_shared<Memory>();
    stage::Stage stage;
    View view(stage);
    const auto model = stage.load(square(streamed(file, 1024, 3, render::Format::srgb8, 1), 1, 1), "wall");
    (void)stage.spawn(model);
    view.frames(1);
    view.device.memory = 2ull << 20;
    view.distance = .3f;
    view.frames(20);
    check(shown(stage, model).width == 512 && stage.images().failed == 1 && stage.images().error == "out of memory" &&
              stage.stats().textureBytes == shown(stage, model).bytes.size(), "A device that refuses an image gets a smaller one");
    view.device.memory = SIZE_MAX;
    view.frames(200);
    check(shown(stage, model).width == 1024 && !stage.images().failed && stage.images().error.empty(), "Later it is asked again");
    // What the host loads is offered again as it is.
    view.device.memory = 0;
    const auto plain = stage.load(square({"plain", 1, 1, 1, render::Format::srgb8, {1, 2, 3, 255}}, 1, 1), "plain");
    bool threw = false;
    try {
        view.frames(1);
    } catch (const std::runtime_error&) {
        threw = true;
    }
    view.device.memory = SIZE_MAX;
    check(threw, "An edit of the host still throws");
    view.frames(200);
    check(stage.loaded(plain) && shown(stage, model).width == 1024, "And arrives with the next one");
    // One level that never comes holds nobody else up.
    stage::Budget budget;
    budget.textureBytes = 1ull << 30;
    stage::Stage crowd(budget);
    View wide(crowd);
    std::vector<stage::Model> models;
    for (int i = 0; i < 8; ++i) {
        const auto one = std::make_shared<Memory>();
        const auto image = streamed(one, 2048, 4, render::Format::srgb8, std::uint8_t(i));
        if (i < 5)
            one->hole = image.finer->away[1].at;
        models.push_back(crowd.load(square(image, 1, 1), "m" + std::to_string(i)));
        (void)crowd.spawn(models.back());
    }
    wide.distance = .1f;
    wide.frames(150);
    for (int i = 0; i < 8; ++i)
        check(shown(crowd, models[std::size_t(i)]).width == (i < 5 ? 512u : 2048u), "A level that fails keeps the coarser ones and holds nobody up");
    check(crowd.images().failed == 5 && crowd.images().error == "no such file", "And is reported");
    // Blocks that cannot be converted.
    stage::Stage bad;
    View odd(bad);
    odd.device.support = {.bc = true};
    const auto wall = bad.load(square(streamed(file, 1024, 3, render::Format::uastcsrgb, 2), 1, 1), "wall");
    (void)bad.spawn(wall);
    odd.frames(1);
    odd.device.converts = false;
    odd.distance = .3f;
    odd.frames(40);
    check(shown(bad, wall).width == 128 && bad.images().failed && bad.images().waiting == 1 && bad.images().error == "bad blocks", "Blocks that cannot be converted are reported");
    odd.device.converts = true;
    odd.frames(300);
    check(shown(bad, wall).width == 1024 && !bad.images().failed, "And tried again");
}

void converted() {
    for (const bool ready : {false, true}) {
        const auto file = std::make_shared<Memory>();
        stage::Stage stage;
        View view(stage);
        view.device.support = {.bc = true};
        const auto model = stage.load(square(streamed(file, 2048, 4, render::Format::uastcsrgb, 6, ready), 1, 1), "wall");
        (void)stage.spawn(model);
        view.distance = .1f;
        int frames = 0;
        const auto until = [&](std::uint32_t side) {
            for (frames = 0; shown(stage, model).width != side && frames < 200; ++frames)
                view.frames(1);
        };
        until(2048);
        const auto universal = chain(2048, 12, render::Format::uastcsrgb, 6);
        auto expected = universal;
        for (auto& b : expected)
            b ^= 0xff;
        check(shown(stage, model).format == render::Format::bc7srgb && shown(stage, model).bytes == expected, "Universal blocks are converted in bands and join without a seam");
        check(ready ? frames < 20 : frames >= 42, "Few of them are converted in a frame, and none where the file has them ready");
        view.device.support = {};
        view.frames(1);
        check(shown(stage, model).width == 128, "Another device starts again");
        until(2048);
        check(shown(stage, model).format == render::Format::srgb8 && shown(stage, model).bytes.size() == render::textureByteSize(render::Format::srgb8, 2048, 2048, 12), "Without BC7 it converts the universal ones");
    }
    // Many at once stay below the limit for reads.
    const auto many = std::make_shared<Memory>();
    stage::Budget budget;
    budget.textureBytes = 1ull << 30;
    stage::Stage crowd(budget);
    View wide(crowd);
    for (int i = 0; i < 12; ++i)
        (void)crowd.spawn(crowd.load(square(streamed(many, 2048, 4, render::Format::srgb8, std::uint8_t(i)), 1, 1), "m" + std::to_string(i)));
    wide.distance = .1f;
    wide.frames(150);
    check(crowd.images().waiting == 0 && many->most <= stage::detail::ImageLevels::FLIGHT, "Reads stay below their limit");
    check(wide.device.mostBytes <= 2 * render::textureByteSize(render::Format::srgb8, 2048, 2048, 12), "A frame sends one large image, not all");
}
} // namespace

int main() {
    try {
        density();
        follows();
        begins();
        budgets();
        failures();
        limits();
        refusals();
        converted();
        std::puts("images that stream: passed");
    } catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
}
