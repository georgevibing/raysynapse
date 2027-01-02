// Images that stream, on a stage without a graphics card: what a view asks for, what fits, and what goes wrong.
#include "stage.hpp"
#include "../render/renderer.hpp"

#include <glm/gtc/matrix_transform.hpp>

#include <array>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <new>
#include <numeric>

#if defined(__SANITIZE_ADDRESS__)
#define RAYSYNAPSE_IMAGES_TEST_ASAN 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(memory_sanitizer) || __has_feature(thread_sanitizer)
#define RAYSYNAPSE_IMAGES_TEST_ASAN 1
#else
#define RAYSYNAPSE_IMAGES_TEST_ASAN 0
#endif
#else
#define RAYSYNAPSE_IMAGES_TEST_ASAN 0
#endif

#if !RAYSYNAPSE_IMAGES_TEST_ASAN
namespace {
bool g_countAllocs = false;
std::size_t g_allocCount = 0;
std::size_t g_largeThreshold = SIZE_MAX;
std::size_t g_largeAllocs = 0;
std::size_t g_failAboveBytes = SIZE_MAX;

struct AllocGuard {
    ~AllocGuard() {
        g_countAllocs = false;
        g_largeThreshold = SIZE_MAX;
        g_failAboveBytes = SIZE_MAX;
    }
};
} // namespace

void* operator new(std::size_t size) {
    if (g_failAboveBytes != SIZE_MAX && size >= g_failAboveBytes)
        throw std::bad_alloc();
    if (g_countAllocs)
        ++g_allocCount;
    if (g_largeThreshold != SIZE_MAX && size >= g_largeThreshold)
        ++g_largeAllocs;
    if (void* ptr = std::malloc(size ? size : 1))
        return ptr;
    throw std::bad_alloc();
}
void operator delete(void* ptr) noexcept { std::free(ptr); }
void operator delete(void* ptr, std::size_t) noexcept { std::free(ptr); }
void* operator new[](std::size_t size) { return ::operator new(size); }
void operator delete[](void* ptr) noexcept { std::free(ptr); }
void operator delete[](void* ptr, std::size_t) noexcept { std::free(ptr); }
#endif

namespace {
using namespace raysynapse;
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

// The needed levels are unknown until a view has visited every draw. `waiting` must not be 0 before that.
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
    // Seven more distant copies. All of them use the image, and a view visits one of eight draws in a frame.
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
    // One is spawned later than it is loaded, and one is never visible.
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
    // Materials change while the streamed images fill the budget.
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
    // A level that fails permanently does not block the others.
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

std::vector<std::uint8_t> chainRect(std::uint32_t width, std::uint32_t height, std::uint32_t levels, render::Format format, std::uint8_t seed) {
    std::vector<std::uint8_t> out(std::size_t(render::textureByteSize(format, width, height, levels)));
    for (std::size_t i = 0; i < out.size(); ++i)
        out[i] = std::uint8_t(i * 7 + (i >> 9) + seed);
    return out;
}

render::Texture streamedRect(const std::shared_ptr<Memory>& file, std::uint32_t width, std::uint32_t height, std::uint32_t away,
                             render::Format format, std::uint8_t seed) {
    const auto levels = std::uint32_t(std::bit_width((std::max)(width, height)));
    const auto all = chainRect(width, height, levels, format, seed);
    render::FinerLevels finer{width, height, levels, format, file, {}, {}};
    std::size_t at = 0;
    for (std::uint32_t i = 0; i < away; ++i) {
        const auto size = std::size_t(render::mipByteSize(format, (std::max)(width >> i, 1u), (std::max)(height >> i, 1u)));
        std::vector<std::uint32_t> words(size / 4);
        std::memcpy(words.data(), all.data() + at, size);
        finer.away.push_back({file->words.size(), std::uint32_t(words.size()), render::clusters::checksum(words), 0});
        file->words.insert(file->words.end(), words.begin(), words.end());
        at += size;
    }
    return {"rect" + std::to_string(seed), (std::max)(width >> away, 1u), (std::max)(height >> away, 1u), levels - away, format,
            {all.begin() + std::ptrdiff_t(at), all.end()}, std::make_shared<const render::FinerLevels>(std::move(finer))};
}

void steadyZeroAllocs() {
    const auto file = std::make_shared<Memory>();
    file->delay = 0;
    stage::detail::ImageLevels levels;
    constexpr std::uint32_t COUNT = 32;
    std::vector<render::Texture> textures(COUNT);
    std::vector<std::uint32_t> ids;
    ids.reserve(COUNT);
    for (std::uint32_t i = 0; i < COUNT; ++i) {
        textures[i] = streamed(file, 1024, 3, render::Format::srgb8, std::uint8_t(i));
        ids.push_back(levels.add(i, textures[i]));
        check(ids.back() != stage::detail::ImageLevels::NONE, "Streamed image registers");
    }
    const auto identity = [](const render::Texture& t) { return t; };
    std::vector<std::uint32_t> changed;
    changed.reserve(COUNT);
    const render::CompressionSupport support{};
    stage::detail::ImageLimits limits{.room = 512ull << 20};
    // Warm up until all images settle at 1024.
    for (int f = 0; f < 120; ++f) {
        levels.looked();
        for (const auto id : ids)
            levels.ask(id, 1200.f, true);
        changed.clear();
        levels.turn(textures, limits, support, false, identity, changed);
    }
    for (const auto& t : textures)
        check(t.width == 1024, "All images settled before steady-state check");
    check(levels.report().waiting == 0, "Nothing waits in unconstrained steady state");

#if !RAYSYNAPSE_IMAGES_TEST_ASAN
    const auto measure = [&](auto&& fn) -> std::size_t {
        g_allocCount = 0;
        g_countAllocs = true;
        fn();
        g_countAllocs = false;
        return g_allocCount;
    };
    // Negative control: verify the counter detects a real heap allocation.
    const auto probeAllocs = measure([] {
        volatile std::size_t n = 256;
        std::vector<std::uint8_t> probe(n);
        volatile const void* sink = probe.data();
        (void)sink;
    });
    check(probeAllocs > 0, "Allocation counter detects a real heap allocation");

    // 1) Unconstrained steady state: repeated turns allocate nothing.
    const auto steadyAllocs = measure([&] {
        for (int f = 0; f < 64; ++f) {
            levels.looked();
            for (const auto id : ids)
                levels.ask(id, 1200.f, true);
            changed.clear();
            levels.turn(textures, limits, support, false, identity, changed);
            check(changed.empty() && levels.used(support) == levels.report().used, "Unconstrained steady state stays quiet");
        }
    });
    check(steadyAllocs == 0, "Unconstrained steady-state turn() performs zero heap allocations");
#endif

    // 2) Tight budget steady state (total > room every turn): settle, then verify zero allocations.
    limits.room = 64ull << 20;
    for (int f = 0; f < 100; ++f) {
        levels.looked();
        for (const auto id : ids)
            levels.ask(id, 1200.f, true);
        changed.clear();
        levels.turn(textures, limits, support, false, identity, changed);
    }
    check(levels.used(support) <= limits.room && levels.report().waiting == 0, "Tight budget settled within room");
#if !RAYSYNAPSE_IMAGES_TEST_ASAN
    const auto tightAllocs = measure([&] {
        for (int f = 0; f < 64; ++f) {
            levels.looked();
            for (const auto id : ids)
                levels.ask(id, 1200.f, true);
            changed.clear();
            levels.turn(textures, limits, support, false, identity, changed);
            check(changed.empty() && levels.used(support) <= limits.room, "Tight budget stays settled");
        }
    });
    check(tightAllocs == 0, "Full-budget steady-state turn() performs zero heap allocations");
#endif

    // 3) Waiting on slow I/O (ranked non-empty every turn): persistent ranked/spare avoids per-turn allocs.
    file->delay = 1000;
    limits.room = 512ull << 20;
    for (int f = 0; f < 4; ++f) {
        levels.looked();
        for (const auto id : ids)
            levels.ask(id, 1200.f, true);
        changed.clear();
        levels.turn(textures, limits, support, false, identity, changed);
    }
    check(!file->reads.empty() && levels.report().waiting > 0, "Slow reads are in flight");
#if !RAYSYNAPSE_IMAGES_TEST_ASAN
    const auto waitingAllocs = measure([&] {
        for (int f = 0; f < 32; ++f) {
            levels.looked();
            for (const auto id : ids)
                levels.ask(id, 1200.f, true);
            changed.clear();
            levels.turn(textures, limits, support, false, identity, changed);
        }
    });
    check(waitingAllocs == 0, "Waiting-on-IO turn() with non-empty ranked performs zero heap allocations");
#endif

    // Negative control: once I/O completes, images genuinely sharpen to 1024 again.
    file->delay = 0;
    for (auto& [_, read] : file->reads)
        read.second = 0;
    for (int f = 0; f < 120; ++f) {
        levels.looked();
        for (const auto id : ids)
            levels.ask(id, 1200.f, true);
        changed.clear();
        levels.turn(textures, limits, support, false, identity, changed);
    }
    for (const auto& t : textures)
        check(t.width == 1024, "Images sharpen once I/O finishes");
}

void slotChurnAndRefusal() {
    const auto file = std::make_shared<Memory>();
    file->delay = 50;
    stage::detail::ImageLevels levels;
    constexpr auto NONE = stage::detail::ImageLevels::NONE;
    std::vector<render::Texture> textures(128, {"blank", 1, 1, 1, render::Format::srgb8, {0, 0, 0, 255}});

    // Negative controls on empty tracker.
    check(levels.add(NONE, streamed(file, 1024, 3, render::Format::srgb8, 99)) == NONE, "NONE slot is rejected");
    check(levels.add(1, textures[1]) == NONE, "Non-streaming image returns NONE");
    check(levels.find(NONE) == NONE && levels.find(0) == NONE && levels.find(1) == NONE && levels.find(500) == NONE, "Absent slots return NONE");
    check(levels.loaded(NONE) == nullptr && levels.loaded(1) == nullptr && levels.loaded(500) == nullptr, "Absent slots have null loaded()");
    levels.remove(NONE);
    levels.remove(0);
    levels.remove(500);
    check(levels.empty(), "Removing absent slots keeps tracker empty");

    // Add across sparse high slots.
    const std::array<std::uint32_t, 5> slots{2, 5, 11, 37, 99};
    std::array<std::uint32_t, 5> ids{};
    for (std::size_t i = 0; i < slots.size(); ++i) {
        textures[slots[i]] = streamed(file, 1024, 3, render::Format::srgb8, std::uint8_t(i + 1));
        ids[i] = levels.add(slots[i], textures[slots[i]]);
        check(ids[i] != NONE && levels.find(slots[i]) == ids[i], "Sparse slot resolves in O(1)");
        check(levels.loaded(slots[i]) != nullptr && levels.loaded(slots[i])->name == textures[slots[i]].name, "loaded() returns exact tail");
    }
    const render::CompressionSupport support{};
    const auto oneTail = render::textureByteSize(render::Format::srgb8, 128, 128, 8);
    check(levels.used(support) == 5 * oneTail && levels.least(support) == 5 * oneTail, "Initial used/least match 5 tails");

    // Start in-flight reads, then remove middle slots and verify cancellation + remaining lookups.
    const auto identity = [](const render::Texture& t) { return t; };
    std::vector<std::uint32_t> changed;
    const stage::detail::ImageLimits limits{.room = 512ull << 20};
    for (int f = 0; f < 3; ++f) {
        levels.looked();
        for (const auto id : ids)
            levels.ask(id, 1200.f, true);
        changed.clear();
        levels.turn(textures, limits, support, false, identity, changed);
    }
    const auto readsBefore = file->reads.size();
    check(readsBefore >= 5, "In-flight reads queued before removal");
    levels.remove(5);
    levels.remove(37);
    check(file->reads.size() < readsBefore, "Removed slots cancelled their in-flight reads");
    check(levels.find(5) == NONE && levels.loaded(5) == nullptr && levels.find(37) == NONE && levels.loaded(37) == nullptr, "Removed slots no longer resolve");
    check(levels.find(2) == ids[0] && levels.find(11) == ids[2] && levels.find(99) == ids[4], "Surviving slots keep their IDs");
    check(levels.used(support) == 3 * oneTail && levels.least(support) == 3 * oneTail, "Cached used/least updated on remove");

    // Reuse freed IDs on new adds (slot 5 reused + slot 40 new).
    textures[5] = streamed(file, 1024, 3, render::Format::srgb8, 20);
    textures[40] = streamed(file, 1024, 3, render::Format::srgb8, 21);
    const auto id5 = levels.add(5, textures[5]);
    const auto id40 = levels.add(40, textures[40]);
    check(id5 < 5 && id40 < 5 && id5 != id40, "Freed IDs are reused without unbounded growth");
    check(levels.find(5) == id5 && levels.find(40) == id40, "Re-added slots resolve to reused IDs");

    // Let all 5 live slots finish streaming to 1024.
    file->delay = 0;
    for (auto& [_, read] : file->reads)
        read.second = 0;
    const std::array<std::uint32_t, 5> liveSlots{2, 5, 11, 40, 99};
    const std::array<std::uint32_t, 5> liveIds{ids[0], id5, ids[2], id40, ids[4]};
    for (int f = 0; f < 40; ++f) {
        levels.looked();
        for (const auto id : liveIds)
            levels.ask(id, 1200.f, true);
        changed.clear();
        levels.turn(textures, limits, support, false, identity, changed);
    }
    const auto oneFull = render::textureByteSize(render::Format::srgb8, 1024, 1024, 11);
    for (const auto s : liveSlots)
        check(textures[s].width == 1024, "All live slots sharpened after churn");
    check(levels.used(support) == 5 * oneFull, "Cached used matches 5 full textures");

    // Refusal with duplicate slot, non-streaming slot, and out-of-range slot.
    const std::array<std::uint32_t, 4> badSlots{5, 5, 0, 500};
    levels.refused(textures, badSlots, "oom");
    check(textures[5].width == 128 && textures[2].width == 1024, "Only refused streaming slot reverts to tail");
    check(levels.used(support) == 4 * oneFull + oneTail, "Cached used updates immediately on refusal");
    for (int f = 0; f < 15; ++f) {
        levels.looked();
        for (const auto id : liveIds)
            levels.ask(id, 1200.f, true);
        changed.clear();
        levels.turn(textures, limits, support, false, identity, changed);
    }
    check(textures[5].width == 512 && levels.report().failed == 1, "Refused slot caps at 512 during first backoff");
    // First backoff is RETRY (60 frames), not 2*RETRY (proves duplicate slot 5 did not double-bump refusals).
    for (int f = 0; f < 60; ++f) {
        levels.looked();
        for (const auto id : liveIds)
            levels.ask(id, 1200.f, true);
        changed.clear();
        levels.turn(textures, limits, support, false, identity, changed);
    }
    check(textures[5].width == 1024 && levels.report().failed == 0, "Refused slot recovers after single backoff window");

    // Remove all live slots and verify clean empty reset + re-add.
    for (const auto s : liveSlots)
        levels.remove(s);
    check(levels.empty() && levels.used(support) == 0 && levels.least(support) == 0 && levels.find(99) == NONE, "Empty tracker clears all slots and bytes");
    textures[3] = streamed(file, 1024, 3, render::Format::srgb8, 30);
    const auto freshId = levels.add(3, textures[3]);
    check(freshId == 0 && levels.find(3) == 0, "Fresh add after full clear starts at ID 0");
    for (int f = 0; f < 25; ++f) {
        levels.looked();
        levels.ask(freshId, 1200.f, true);
        changed.clear();
        levels.turn(textures, limits, support, false, identity, changed);
    }
    check(textures[3].width == 1024 && levels.used(support) == oneFull, "Tracker streams cleanly after full clear");
}

void bandConversionEdgeCases() {
    // 1) Non-square UASTC texture converted to BC7 and then to sRGB8 (4x byte expansion).
    const auto file = std::make_shared<Memory>();
    file->delay = 0;
    stage::detail::ImageLevels levels;
    std::vector<render::Texture> textures{streamedRect(file, 1024, 256, 3, render::Format::uastcsrgb, 11)};
    const auto id = levels.add(0, textures[0]);
    const render::CompressionSupport bcSupport{.bc = true};
    const render::CompressionSupport rawSupport{};
    const auto makePrepare = [](render::CompressionSupport sup) {
        return [sup](const render::Texture& in) {
            auto out = in;
            out.format = render::selectTextureFormat(in.format, sup);
            if (out.format == render::Format::bc7srgb) {
                for (auto& b : out.bytes)
                    b ^= 0x5au;
            } else if (out.format == render::Format::srgb8) {
                const auto total = std::size_t(render::textureByteSize(out.format, in.width, in.height, in.levels));
                std::vector<std::uint8_t> expanded(total);
                for (std::size_t i = 0; i < total; ++i)
                    expanded[i] = std::uint8_t(in.bytes[i / 4 < in.bytes.size() ? i / 4 : 0] ^ std::uint8_t(0x11u * ((i & 3u) + 1u)));
                out.bytes = std::move(expanded);
            }
            return out;
        };
    };
    const stage::detail::ImageLimits limits{.room = 512ull << 20};
    std::vector<std::uint32_t> changed;
    for (int f = 0; f < 40 && textures[0].width != 1024; ++f) {
        levels.looked();
        levels.ask(id, 1200.f, true);
        changed.clear();
        levels.turn(textures, limits, bcSupport, true, makePrepare(bcSupport), changed);
    }
    auto expectedBc = chainRect(1024, 256, 11, render::Format::uastcsrgb, 11);
    for (auto& b : expectedBc)
        b ^= 0x5au;
    check(textures[0].width == 1024 && textures[0].height == 256 && textures[0].format == render::Format::bc7srgb && textures[0].bytes == expectedBc,
          "Non-square UASTC->BC7 matches exact byte chain");
    check(levels.used(bcSupport) == expectedBc.size(), "Non-square cached used matches BC7 byte size");

    // Switch support to uncompressed sRGB8 and verify exact 4x-expanded top 3 mip bytes.
    changed.clear();
    levels.reset(textures, changed);
    for (int f = 0; f < 40 && textures[0].width != 1024; ++f) {
        levels.looked();
        levels.ask(id, 1200.f, true);
        changed.clear();
        levels.turn(textures, limits, rawSupport, true, makePrepare(rawSupport), changed);
    }
    const auto expectedSrgbSize = render::textureByteSize(render::Format::srgb8, 1024, 256, 11);
    check(textures[0].width == 1024 && textures[0].height == 256 && textures[0].format == render::Format::srgb8 &&
              textures[0].bytes.size() == expectedSrgbSize,
          "Non-square UASTC->sRGB8 reaches exact expanded size");
    check(levels.used(rawSupport) == expectedSrgbSize, "Cached used updates across support switch");
    const auto srcRect = chainRect(1024, 256, 11, render::Format::uastcsrgb, 11);
    const auto top3Src = std::size_t(render::mipByteSize(render::Format::uastcsrgb, 1024, 256) +
                                     render::mipByteSize(render::Format::uastcsrgb, 512, 128) +
                                     render::mipByteSize(render::Format::uastcsrgb, 256, 64));
    for (std::size_t i = 0; i < top3Src * 4; ++i)
        check(textures[0].bytes[i] == std::uint8_t(srcRect[i / 4] ^ std::uint8_t(0x11u * ((i & 3u) + 1u))),
              "Expanded sRGB8 band bytes match without seams");

    // 2) Negative control: mid-band failure discards partial bytes and retries cleanly.
    stage::detail::ImageLevels faulty;
    std::vector<render::Texture> ftex{streamed(file, 2048, 4, render::Format::uastcsrgb, 12)};
    const auto fid = faulty.add(0, ftex[0]);
    int bandCalls = 0;
    bool injectFault = true;
    const auto flakyPrepare = [&](const render::Texture& in) {
        if (in.name == "band" && injectFault && ++bandCalls == 3)
            throw std::runtime_error("mid-band fault");
        auto out = in;
        out.format = render::selectTextureFormat(in.format, bcSupport);
        if (out.format != in.format)
            for (auto& b : out.bytes)
                b ^= 0xffu;
        return out;
    };
    for (int f = 0; f < 10; ++f) {
        faulty.looked();
        faulty.ask(fid, 2400.f, true);
        changed.clear();
        faulty.turn(ftex, limits, bcSupport, true, flakyPrepare, changed);
    }
    check(faulty.report().failed > 0 && faulty.report().error == "mid-band fault", "Mid-band conversion fault is reported");
    injectFault = false;
    for (int f = 0; f < 160 && ftex[0].width != 2048; ++f) {
        faulty.looked();
        faulty.ask(fid, 2400.f, true);
        changed.clear();
        faulty.turn(ftex, limits, bcSupport, true, flakyPrepare, changed);
    }
    auto expected2048 = chain(2048, 12, render::Format::uastcsrgb, 12);
    for (auto& b : expected2048)
        b ^= 0xffu;
    check(ftex[0].width == 2048 && ftex[0].bytes == expected2048, "Mid-band failure leaves no stale bytes on retry");

    // 3) Negative control: cancel mid-band conversion by dropping demand, then re-request cleanly.
    // Use away = 1 (2048x2048 -> 1024x1024 tail, 4 MiB / 32 bands at 128 KiB/frame) so the single missing mip stays
    // mid-band across the 2-round demand-drop window (ROUND = 8 latches want for up to 16 frames, outlasting the 6-frame
    // partial-level hold that would commit smaller mips when away > 1 under ample room).
    stage::detail::ImageLevels cancelled;
    std::vector<render::Texture> ctex{streamed(file, 2048, 1, render::Format::uastcsrgb, 13)};
    const auto cid = cancelled.add(0, ctex[0]);
    const int askedBeforeCancel = file->asked;
    for (int f = 0; f < 5; ++f) {
        cancelled.looked();
        cancelled.ask(cid, 2400.f, true);
        changed.clear();
        cancelled.turn(ctex, limits, bcSupport, true, flakyPrepare, changed);
    }
    check(file->asked == askedBeforeCancel + 1 && ctex[0].width == 1024 && cancelled.report().waiting == 1,
          "Mid-conversion image has not sharpened yet");
    // Drop demand for 2 rounds so want clears on frame 16, aim rises back to tail, and partial band state is forgotten.
    for (int f = 0; f < 20; ++f) {
        cancelled.looked();
        cancelled.ask(cid, 32.f, false);
        changed.clear();
        cancelled.turn(ctex, limits, bcSupport, true, flakyPrepare, changed);
    }
    check(ctex[0].width == 1024 && cancelled.report().waiting == 0, "Cancelled conversion returns to idle");
    for (int f = 0; f < 100 && ctex[0].width != 2048; ++f) {
        cancelled.looked();
        cancelled.ask(cid, 2400.f, true);
        changed.clear();
        cancelled.turn(ctex, limits, bcSupport, true, flakyPrepare, changed);
    }
    auto expectedCancel = chain(2048, 12, render::Format::uastcsrgb, 13);
    for (auto& b : expectedCancel)
        b ^= 0xffu;
    check(file->asked == askedBeforeCancel + 2 && ctex[0].width == 2048 && ctex[0].bytes == expectedCancel,
          "Re-requested image after mid-band cancel has exact bytes");
}

void prioritizationAndCancellation() {
    const auto file = std::make_shared<Memory>();
    file->delay = 0;
    stage::detail::ImageLevels levels;
    std::vector<render::Texture> textures(4);
    std::array<std::uint32_t, 4> ids{};
    for (std::uint32_t i = 0; i < 4; ++i) {
        textures[i] = streamed(file, 1024, 3, render::Format::srgb8, std::uint8_t(40 + i));
        ids[i] = levels.add(i, textures[i]);
    }
    const auto identity = [](const render::Texture& t) { return t; };
    const render::CompressionSupport support{};
    // Exact room for 2 full 1024 textures + 2 tails (11,359,568 B = ~10.83 MiB; 12 MiB left ~1.17 MiB spare,
    // which fits two 256x256 mips of 256 KiB each on the out-of-view textures).
    const auto fullBytes = render::textureByteSize(render::Format::srgb8, 1024, 1024, 11);
    const auto tailBytes = render::textureByteSize(render::Format::srgb8, 128, 128, 8);
    const auto tightRoom = 2 * fullBytes + 2 * tailBytes;
    stage::detail::ImageLimits limits{.room = tightRoom};
    std::vector<std::uint32_t> changed;
    for (int f = 0; f < 40; ++f) {
        levels.looked();
        for (std::uint32_t i = 0; i < 4; ++i)
            levels.ask(ids[i], 1200.f, i < 2);
        changed.clear();
        levels.turn(textures, limits, support, false, identity, changed);
    }
    check(textures[0].width == 1024 && textures[1].width == 1024 && textures[2].width == 128 && textures[3].width == 128 &&
              levels.used(support) == tightRoom && levels.report().waiting == 0,
          "In-view images win budget over out-of-view images");

    // Queue slow reads for out-of-view images under a large budget, then tighten budget and verify drop().
    file->delay = 100;
    limits.room = 64ull << 20;
    for (int f = 0; f < 3; ++f) {
        levels.looked();
        for (std::uint32_t i = 0; i < 4; ++i)
            levels.ask(ids[i], 1200.f, i < 2);
        changed.clear();
        levels.turn(textures, limits, support, false, identity, changed);
    }
    check(!file->reads.empty(), "Slow reads queued for previously starved images");
    limits.room = tightRoom;
    levels.looked();
    for (std::uint32_t i = 0; i < 4; ++i)
        levels.ask(ids[i], 1200.f, i < 2);
    changed.clear();
    levels.turn(textures, limits, support, false, identity, changed);
    check(file->reads.empty() && textures[0].width == 1024 && textures[1].width == 1024 &&
              textures[2].width == 128 && textures[3].width == 128,
          "Budget drop cancels unneeded in-flight reads immediately");
}

void safetyAndRollback() {
    const auto identity = [](const render::Texture& t) { return t; };
    const render::CompressionSupport raw{};
    const stage::detail::ImageLimits open{.room = 512ull << 20};
    constexpr auto NONE = stage::detail::ImageLevels::NONE;

    // 1) Replace live slot, exercise remove/worn unlooked transitions, and guard null refusal text.
    {
        const auto file = std::make_shared<Memory>();
        file->delay = 0;
        std::vector<render::Texture> textures{
            streamed(file, 1024, 3, render::Format::srgb8, 70),
            streamed(file, 1024, 3, render::Format::srgb8, 71),
        };
        std::vector<std::uint32_t> changed;
        stage::detail::ImageLevels levels;
        const auto id0 = levels.add(0, textures[0]);
        const auto id1 = levels.add(1, textures[1]);
        // Remove slot 1 while looks < ROUND, advance slot 0 past ROUND, then replace slot 0 in place.
        levels.remove(1);
        for (int f = 0; f < 16; ++f) {
            levels.looked();
            levels.ask(id0, 64.f, true);
            changed.clear();
            levels.turn(textures, open, raw, false, identity, changed);
        }
        check(levels.report().waiting == 0, "Removing unlooked slot keeps waiting accurate");
        textures[0] = streamed(file, 1024, 3, render::Format::srgb8, 72);
        const auto replaced = levels.add(0, textures[0]);
        check(replaced == id0 && levels.find(0) == id0 && levels.loaded(0)->name == textures[0].name,
              "Replacing a live slot updates tail in place");
        levels.worn(id0);
        levels.refuse(nullptr);
        check(levels.report().error.empty(), "Null refuse reason is handled safely");
        for (int f = 0; f < 20; ++f) {
            levels.looked();
            levels.ask(id0, 1200.f, true);
            changed.clear();
            levels.turn(textures, open, raw, false, identity, changed);
        }
        check(textures[0].width == 1024 && levels.report().waiting == 0 && id1 != NONE,
              "Replaced slot streams cleanly without unlooked underflow");
    }

#if !RAYSYNAPSE_IMAGES_TEST_ASAN
    // 2) Negative control (F1): mid-band failure, arrive checksum mismatch, and empty reset truly free heap storage.
    {
        const auto file = std::make_shared<Memory>();
        file->delay = 0;
        std::vector<render::Texture> textures{streamed(file, 2048, 1, render::Format::uastcsrgb, 73)};
        std::vector<std::uint32_t> changed;
        stage::detail::ImageLevels levels;
        const auto id = levels.add(0, textures[0]);
        int bandCalls = 0;
        bool failSecond = true;
        const auto flaky = [&](const render::Texture& in) {
            if (in.name == "band" && failSecond && ++bandCalls == 2)
                throw std::runtime_error("mid-band fault");
            auto out = in;
            out.format = render::selectTextureFormat(in.format, raw);
            if (out.format != in.format)
                out.bytes.assign(std::size_t(render::textureByteSize(out.format, in.width, in.height, in.levels)), 0x5au);
            return out;
        };
        // Frame 1: reads 4 MiB got and reserves 16 MiB bytes on band 1. Frame 2: band 2 throws and must release both.
        for (int f = 0; f < 2; ++f) {
            levels.looked();
            levels.ask(id, 4000.f, true);
            changed.clear();
            levels.turn(textures, open, raw, true, flaky, changed);
        }
        check(levels.report().failed == 1, "Mid-band fault enters backoff");
        failSecond = false;
        for (int f = 0; f < int(stage::detail::ImageLevels::RETRY) - 1; ++f) {
            levels.looked();
            levels.ask(id, 4000.f, true);
            changed.clear();
            levels.turn(textures, open, raw, true, flaky, changed);
        }
        // Retry frame must re-allocate both 4 MiB got and 16 MiB bytes (proving they were freed, not merely cleared).
        {
            AllocGuard guard;
            g_largeAllocs = 0;
            g_largeThreshold = 2ull << 20;
            levels.looked();
            levels.ask(id, 4000.f, true);
            changed.clear();
            levels.turn(textures, open, raw, true, flaky, changed);
        }
        check(g_largeAllocs >= 2, "Mid-band fault released both got and bytes capacities");
    }
    {
        const auto file = std::make_shared<Memory>();
        file->delay = 0;
        std::vector<render::Texture> textures{streamed(file, 2048, 1, render::Format::srgb8, 74)};
        const auto badWord = textures[0].finer->away[0].at;
        file->words[badWord] ^= 1u;
        std::vector<std::uint32_t> changed;
        stage::detail::ImageLevels levels;
        const auto id = levels.add(0, textures[0]);
        levels.looked();
        levels.ask(id, 4000.f, true);
        levels.turn(textures, open, raw, false, identity, changed);
        check(levels.report().failed == 1, "Checksum mismatch enters backoff");
        file->words[badWord] ^= 1u;
        for (int f = 0; f < int(stage::detail::ImageLevels::RETRY) - 1; ++f) {
            levels.looked();
            levels.ask(id, 4000.f, true);
            changed.clear();
            levels.turn(textures, open, raw, false, identity, changed);
        }
        {
            AllocGuard guard;
            g_largeAllocs = 0;
            g_largeThreshold = 8ull << 20;
            levels.looked();
            levels.ask(id, 4000.f, true);
            changed.clear();
            // now = 0 suppresses merge so only level.got (16 MiB) can trigger a >= 8 MiB allocation.
            levels.turn(textures, {.room = 512ull << 20, .now = 0}, raw, false, identity, changed);
        }
        check(g_largeAllocs >= 1, "Arrive checksum mismatch released level.got capacity");
    }
    {
        const auto file = std::make_shared<Memory>();
        const auto tiny = streamed(file, 16, 1, render::Format::srgb8, 75);
        stage::detail::ImageLevels levels;
        check(levels.add(2048, tiny) == 0, "High slot registers");
        levels.remove(2048);
        {
            AllocGuard guard;
            g_largeAllocs = 0;
            g_largeThreshold = 8000; // Only bySlot.resize(2049) (~8196 B) exceeds 8000 B for a 16x16 texture.
            check(levels.add(2048, tiny) == 0, "Re-adding high slot after empty reset succeeds");
        }
        check(g_largeAllocs >= 1, "Removing last image released internal vector capacities");
    }

    // 3) Negative control (F2/F3): OOM rollback in add(), reset(), refused(), and turn() preserves invariants.
    {
        const render::CompressionSupport bc{.bc = true};
        const auto file = std::make_shared<Memory>();
        file->delay = 0;
        std::vector<render::Texture> textures{streamed(file, 1024, 3, render::Format::srgb8, 76)};
        const auto extra = streamed(file, 1024, 3, render::Format::srgb8, 77);
        std::vector<std::uint32_t> changed;
        stage::detail::ImageLevels levels;
        const auto id0 = levels.add(0, textures[0]);
        for (int f = 0; f < 30 && textures[0].width != 1024; ++f) {
            levels.looked();
            levels.ask(id0, 2000.f, true);
            changed.clear();
            levels.turn(textures, open, raw, false, identity, changed);
        }
        const auto fullBytes = render::textureByteSize(render::Format::srgb8, 1024, 1024, 11);
        check(textures[0].width == 1024 && levels.used(raw) == fullBytes, "Precondition: slot 0 sharpened to 1024");

        // add() OOM on bySlot.resize() leaves no ghost entry and keeps cached/scanned used() equal.
        bool threw = false;
        {
            AllocGuard guard;
            g_failAboveBytes = 300000;
            try {
                (void)levels.add(100000, extra);
            } catch (const std::bad_alloc&) {
                threw = true;
            }
        }
        check(threw && levels.find(100000) == NONE && levels.used(raw) == levels.used(bc) && levels.least(raw) == levels.least(bc),
              "OOM during add() leaves no ghost entry or cache drift");

        // add() OOM when replacing an existing slot preserves the original entry.
        threw = false;
        {
            AllocGuard guard;
            g_failAboveBytes = 1;
            try {
                (void)levels.add(0, extra);
            } catch (const std::bad_alloc&) {
                threw = true;
            }
        }
        check(threw && levels.find(0) == id0 && levels.loaded(0)->name == textures[0].name && levels.used(raw) == fullBytes,
              "OOM during replacement add() preserves existing slot");

        // reset() OOM on empty changed preserves texture and cachedUsed.
        std::vector<std::uint32_t> emptyChanged;
        threw = false;
        {
            AllocGuard guard;
            g_failAboveBytes = 1;
            try {
                levels.reset(textures, emptyChanged);
            } catch (const std::bad_alloc&) {
                threw = true;
            }
        }
        check(threw && emptyChanged.empty() && textures[0].width == 1024 && levels.used(raw) == fullBytes,
              "OOM during reset() preserves texture and cachedUsed");

        // refused() OOM on tail copy preserves texture, failed count, and cachedUsed.
        const std::array<std::uint32_t, 1> slots{0};
        threw = false;
        {
            AllocGuard guard;
            g_failAboveBytes = 4096;
            try {
                levels.refused(textures, slots, "oom");
            } catch (const std::bad_alloc&) {
                threw = true;
            }
        }
        check(threw && textures[0].width == 1024 && levels.used(raw) == fullBytes && levels.report().failed == 0,
              "OOM during refused() preserves texture and failed count");

        // turn() shrink OOM preserves texture, cachedUsed, and report().used (never leaves report().used == 0).
        threw = false;
        {
            AllocGuard guard;
            g_failAboveBytes = 4096;
            try {
                levels.looked();
                levels.ask(id0, 2000.f, true);
                levels.turn(textures, {.room = 0}, raw, false, identity, emptyChanged);
            } catch (const std::bad_alloc&) {
                threw = true;
            }
        }
        check(threw && emptyChanged.empty() && textures[0].width == 1024 && levels.used(raw) == fullBytes && levels.report().used == fullBytes,
              "OOM during turn() shrink preserves texture and report().used");
    }
#endif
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
        steadyZeroAllocs();
        slotChurnAndRefusal();
        bandConversionEdgeCases();
        prioritizationAndCancellation();
        safetyAndRollback();
        std::puts("images that stream: passed");
    } catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
}
