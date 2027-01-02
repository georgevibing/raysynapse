// SPDX-License-Identifier: MIT
#include "../../passes/forward-device.hpp"
#include "recorded-draws.hpp"
#include "recorded.hpp"
#include <algorithm>
#include <iostream>
#include <string>

// The frames of a gpu::Device on an adapter that only writes down what it was asked for.
namespace {
using namespace raysynapse;
namespace fw = gpu::passes::forward;
using gpu::test::Recorded;
using gpu::test::RecordedDraws;
using Steps = std::vector<std::string>;

void require(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}
template<class Error, class Call> void refuses(Call call, const char* message) {
    try {
        call();
    } catch (const Error&) {
        return;
    }
    throw std::runtime_error(message);
}

struct Diary { // Outlives the device.
    Steps steps;
    long alive = -1; // What was there when the device ended.
};

// `Together` as in Direct3D 12: the views of a frame go to the queue with its HUD.
template<bool Together>
struct Adapter {
    using Gpu = Recorded;
    using Recorder = RecordedDraws;
    static constexpr bool together = Together, late = false;
    static constexpr auto numbering = gpu::cull::FIRST_INSTANCE_ID;
    struct Feed {
        gpu::RenderTarget shape;
        gpu::rhi::Image identity{};
    };
    enum class Queue { shows, hides, refuses, loses }; // The last one accepts the work and fails after that.

    Diary& diary;
    const render::Scene& scene;
    std::vector<Feed> feeds;
    std::vector<render::Format> textures{render::Format::rgba8};
    std::array<fw::Lease, 4> flights;
    unsigned views = 0;
    bool maps, canvases = true, recording = false;
    Queue queue = Queue::shows;
    std::string breaks; // A step that fails once.
    gpu::rhi::Extent extent;
    Recorded* card = nullptr;
    gpu::cull::Plan plan;
    std::uint64_t serial = 0;

    static inline Diary* next = nullptr;
    static inline gpu::cull::Limits limits{};
    Adapter(render::Scene& from, const gpu::Config& config) : diary(*next), scene(from), maps(config.materialMaps) {}

    void note(std::string step) {
        diary.steps.push_back(step);
        if (step == breaks) {
            breaks.clear();
            throw std::runtime_error(step + " fails");
        }
    }
    struct Follow : Recorded::Recorder {
        Adapter& to;
        Follow(Recorded& gpu, Adapter& adapter) : Recorded::Recorder(gpu), to(adapter) {}
        ~Follow() {
            for (const auto& each : work)
                to.diary.steps.push_back(each.kernel);
        }
    };

    [[nodiscard]] Recorded effects() const { return {}; }
    [[nodiscard]] static gpu::cull::Limits cullLimits() { return limits; }
    [[nodiscard]] static std::uint64_t number(const Recorded::Buffer& buffer) { return 100 + std::uint64_t(buffer.id); }
    [[nodiscard]] gpu::rhi::Extent size() const { return extent; }
    [[nodiscard]] bool mapped() const { return maps; }
    [[nodiscard]] const auto& formats() const { return textures; }
    [[nodiscard]] std::size_t materialCount() const { return scene.materials.size(); }
    [[nodiscard]] unsigned limit() const { return 4096; }
    [[nodiscard]] static std::optional<std::uint64_t> free() { return {}; }
    [[nodiscard]] unsigned firstSkinned() const { return UINT32_MAX; }
    [[nodiscard]] fw::Mesh mesh() const { return {scene.draws, false, {1, 4096}, {2, 4096}, 3}; }
    [[nodiscard]] fw::Material<RecordedDraws> material(bool blended, unsigned slot, bool monitored) const {
        const int program = 10 + blended, table = 20 + int(slot) + 100 * monitored;
        return {false, std::uint64_t(program), std::uint64_t(table), {{program, 1}, {table, 1}}};
    }
    [[nodiscard]] static Recorded::Source picture(const Recorded&, const Feed& feed) { return {.id = -100 - int(feed.identity.id.slot)}; }
    [[nodiscard]] static Recorded::Source texture(const Recorded&, unsigned index) { return {.id = -200 - int(index)}; }

    void check() const {}
    void finish() noexcept { diary.alive = card ? card->alive() : 0; }
    bool resize(unsigned width, unsigned height, const glm::vec4&) {
        if (!width)
            throw std::invalid_argument("No width");
        if (extent == gpu::rhi::Extent{width, height})
            return false;
        extent = {width, height};
        note("resize");
        return true;
    }
    [[nodiscard]] Feed feed(const gpu::RenderTarget& shape) {
        note("image");
        return {shape};
    }
    void replace(std::vector<Feed> list, bool monitored) {
        note(monitored ? "monitors" : "targets");
        feeds = std::move(list);
    }

    bool turn(Recorded& gpu, bool window) {
        card = &gpu;
        note("turn");
        if (window && !canvases)
            return false;
        if (recording && views && Together)
            return true;
        if (std::exchange(recording, false))
            gpu.abandon();
        for (auto& lease : flights)
            fw::retire(lease, serial);
        views = 0;
        return true;
    }
    void open(Recorded&) {
        if (!std::exchange(recording, true))
            note("list");
    }
    [[nodiscard]] fw::Upload<Recorded> write(Recorded& gpu, const fw::View& view) {
        note("write");
        open(gpu);
        const auto rows = view.instances.size_bytes();
        return {{4, sizeof(view.uniforms), 0}, {5, rows, 0}, {.id = -5}};
    }
    [[nodiscard]] Follow recorder(Recorded& gpu, render::ProfileName) { return {gpu, *this}; }
    [[nodiscard]] Recorded::Target canvas(const glm::vec4&) {
        note("canvas");
        return {.id = -1, .format = gpu::rhi::Format::display};
    }
    template<class Record>
    void pass(Feed* feed, const fw::View& view, const Recorded::Buffer* arguments, Record record) {
        note(feed ? "view " + std::to_string(feed - feeds.data()) : "window");
        require(!view.indirect() || (arguments && plan.build(scene.draws, view.opaque, false, scene.draws.size())), "Nothing counts the draws");
        RecordedDraws to = view.indirect() ? RecordedDraws(plan) : RecordedDraws();
        record(to);
        to.done();
        for (const auto& call : to.calls)
            if (call.kind == RecordedDraws::Kind::table)
                diary.steps.push_back("table " + std::to_string(call.what));
            else if (call.kind == RecordedDraws::Kind::scene || call.kind == RecordedDraws::Kind::counted)
                diary.steps.push_back(call.kind == RecordedDraws::Kind::scene ? "draw" : "counted");
        ++views;
    }
    [[nodiscard]] fw::Lease& lease() { return flights.at(views); }
    [[nodiscard]] std::span<fw::Lease> leases() { return std::span(flights).first(views); }
    template<class Accepted>
    bool send(bool window, Accepted accepted) {
        note(window ? "present" : "send");
        const auto how = std::exchange(queue, Queue::shows);
        if (how == Queue::refuses) {
            for (auto& lease : leases())
                require(lease.rejected(), "A view that nobody sent");
            card->abandon(), recording = false;
            throw std::runtime_error("The queue took nothing");
        }
        recording = false;
        const auto ticket = accepted(++serial);
        require(ticket.serial == (views ? serial : 0), "The views have another ticket");
        if (how == Queue::loses)
            throw std::runtime_error("The window is gone");
        return how != Queue::hides;
    }
    void failed() noexcept { diary.steps.push_back("failed"); }
};

template<bool Together>
struct Device {
    using Frames = fw::Frames<Adapter<Together>>;
    using Queue = typename Adapter<Together>::Queue;
    Diary diary;
    render::Scene scene;
    render::FramePacket<> packet;
    std::optional<Frames> frames;

    explicit Device(gpu::Config config = {}, bool empty = false) {
        if (!empty)
            fill();
        start(config);
    }
    void fill() {
        scene.draws = {{0, 0, 0, 3, {-.5f, -.5f, 0}, {.5f, .5f, 1}}, {0, 1, 3, 3, {-.5f, -.5f, 0}, {.5f, .5f, 1}}};
        scene.draws[1].material = 1;
        scene.materials.resize(2);
        packet.instances.resize(2);
        packet.opaque = {0}, packet.transparent = {1};
    }
    void start(gpu::Config config) {
        frames.reset();
        diary = {};
        config.width = 64, config.height = 32;
        Adapter<Together>::next = &diary;
        frames.emplace(scene, config);
        require(taken() == Steps{"resize"}, "A new device only sizes its window");
        sized(64, 32);
    }
    auto& operator*() { return *frames; }
    auto* operator->() { return &*frames; }
    [[nodiscard]] auto& adapter() { return frames->adapter; }
    void sized(unsigned width, unsigned height) { packet.view.screen = {float(width), float(height), 0, 0}; }
    [[nodiscard]] Steps taken() { return std::exchange(diary.steps, {}); }
    void render() { frames->render(packet, {}); }
    void view(unsigned id) {
        auto square = packet;
        square.view.screen = {16, 16, 0, 0};
        frames->renderTo(id, square, {});
    }
    void targets(unsigned material = UINT32_MAX) {
        const std::array list{gpu::RenderTarget{16, 16, material}, gpu::RenderTarget{16, 16}};
        frames->setTargets(list);
    }
};

const Steps drawn{"table 20", "draw", "table 21", "draw"};
Steps join(std::initializer_list<Steps> parts) {
    Steps all;
    for (const auto& part : parts)
        all.insert(all.end(), part.begin(), part.end());
    return all;
}

// The window alone. It takes nothing for the options that are off.
template<bool Together> void window() {
    Device<Together> device;
    require(!device->canCapture(), "A picture before the first frame");
    device.render();
    require(device.taken() == join({{"turn", "write", "list", "window"}, drawn, {"present"}}) && device->canCapture(), "One view of the window");
    require(!device.adapter().card->alive() && !device.adapter().card->kernels, "Culling and a HUD that are off take something");
    device->present({}, {0, 0, 0, 1});
    require(device.taken() == Steps{"turn", "list", "canvas", "open", "present"} && !device.adapter().card->kernels, "An empty HUD is a colour");

    device->resize(64, 32);
    require(device.taken().empty() && device->canCapture(), "The same size changes nothing");
    refuses<std::invalid_argument>([&] { device->resize(0, 32); }, "A window without a width");
    refuses<std::invalid_argument>([&] { device->resize(8, 8, {-1, 0, 0, 1}); }, "A colour below zero");
    require(device.taken().empty() && device->canCapture(), "A refused size left something");
    device->resize(32, 32);
    require(device.taken() == Steps{"resize"} && !device->canCapture(), "The old picture has the old size");
    refuses<std::invalid_argument>([&] { device.render(); }, "A view of the old size");
    require(device.taken().empty(), "A refused view reached the adapter");
    device.sized(32, 32);
    device.render();
    require(device->canCapture(), "The new size draws");
}

// The boxes are uploaded once, and again if their list was discarded.
template<bool Together> void culling() {
    Device<Together> device({.gpuCulling = true});
    device.packet.gpuDriven = true;
    const Steps rest{"window", "table 20", "counted", "table 21", "draw"};
    const auto with = join({{"turn", "write", "list", "load", "cull"}, rest, {"present"}}), without = join({{"turn", "write", "list", "cull"}, rest, {"present"}});
    device.render();
    require(device.taken() == with, "The first frame brings the boxes");
    device.render();
    require(device.taken() == without, "The next one has them");
    device.scene.draws[0].maximum.x = 2;
    device.adapter().queue = Device<Together>::Queue::refuses;
    refuses<std::runtime_error>([&] { device.render(); }, "A queue that takes nothing");
    require(device.taken() == join({with, {"failed"}}), "The adapter learns of it");
    device->present({}, {}); // Its list has no boxes, so it says nothing about them.
    (void)device.taken();
    device.render();
    require(device.taken() == with, "The boxes of a lost list come again");
    device.render();
    require(device.taken() == without, "Once");
    device.packet.gpuDriven = false;
    device.render();
    require(device.taken() == join({{"turn", "write", "list", "window"}, drawn, {"present"}}), "The processor's list needs no culling");
    device.frames.reset();
    require(device.diary.alive == 3, "The device waits for its work before it frees what that reads");
}

// Culling that the device does not support is not an error. The CPU culls the packets, and the device reports the reason.
template<bool Together> void withoutCulling() {
    const Steps plain = join({{"turn", "write", "list", "window"}, drawn, {"present"}});
    Device<Together> device({.gpuCulling = true}, true);
    device.packet.gpuDriven = true;
    device.render();
    require(device.taken() == Steps{"turn", "write", "list", "window", "present"} && device->canCapture(), "A game starts with nothing");
    require(device->cullingReason() == std::string_view("The scene has no draws") && !device.adapter().card->alive() && !device.adapter().card->kernels,
            "Nothing to cull takes nothing");
    device.fill(); // The first content needs another device, as every change of the number of draws does.
    device.start({.gpuCulling = true});
    device.render();
    const auto steps = device.taken();
    require(!*device->cullingReason() && std::ranges::count(steps, "cull") == 1 && std::ranges::count(steps, "counted") == 1, "The first content is culled there");

    glm::mat4 aside(1);
    aside[3].x = 100;
    for (const auto& [limits, why] : {std::pair{gpu::cull::Limits{.groups = 0}, "The scene has more draws than the GPU can cull"},
                                      std::pair{gpu::cull::Limits{.missing = "No such draws"}, "No such draws"}}) {
        Adapter<Together>::limits = limits;
        device.start({.gpuCulling = true});
        Adapter<Together>::limits = {};
        device.render();
        require(device.taken() == plain && device->cullingReason() == std::string_view(why), "The processor's list, and why");
        device.packet.instances[0].world = aside;
        device.render();
        require(device.taken() == Steps{"turn", "write", "list", "window", "table 21", "draw", "present"}, "What the view does not show is left out");
        device.packet.instances[0].world = glm::mat4(1);
    }
    Device<Together> off;
    require(!*off->cullingReason(), "Nobody asked");
    off.packet.gpuDriven = true;
    refuses<std::invalid_argument>([&] { off.render(); }, "Such a packet needs the option");
}

template<bool Together> void targets() {
    Device<Together> device;
    refuses<std::invalid_argument>([&] { device.view(0); }, "A view into nothing");
    device.targets(1);
    require(device.taken() == Steps{"image", "image", "monitors"}, "Both images before the old ones go away");
    device.targets(1);
    require(device.taken().empty(), "The same targets change nothing");

    gpu::Hud hud;
    hud.target(1, {0, 0, 8, 8}).rect({8, 0, 8, 8}, {1, 1, 1, 1});
    refuses<std::logic_error>([&] { device->present(hud, {}); }, "A HUD shows a target without a picture");
    require(device.taken().empty(), "A refused HUD reached the adapter");
    device.view(1); // It sees the other as a monitor.
    const Steps monitored{"view 1", "table 120", "draw", "table 121", "draw"};
    require(device.taken() == join({{"turn", "write", "list"}, monitored, Together ? Steps{} : Steps{"send"}}), "A view reads the monitors");
    refuses<std::logic_error>([&] { device.render(); }, "The window before the views were shown");
    refuses<std::logic_error>([&] { device->setTargets({}); }, "Other targets before the views were shown");
    device.view(0);
    require(device.taken() == join({{"turn", "write"}, Together ? Steps{} : Steps{"list"}, {"view 0"}, drawn, Together ? Steps{} : Steps{"send"}}),
            "The monitor itself reads the plain materials");

    // The HUD allocation fails. The views are kept, so the next call shows them.
    device.adapter().card->refuse = 1;
    refuses<std::runtime_error>([&] { device->present(hud, {}); }, "No memory for the quads");
    require(device.taken() == Steps{"turn", "failed"}, "Nothing was sent");
    device->present(hud, {});
    const auto shown = device.taken();
    require(std::ranges::count(shown, "present") == 1 && shown.back() == "present", "The HUD goes last");
    const auto stats = device->stats();
    require(stats.views == 2 && stats.quads == 2 && device->canCapture(), "Both views were shown");
    device->present(hud, {});
    require(!device->stats().views && std::ranges::count(device.taken(), "zero") == 0, "Old pictures are no new views, and the empty picture stays");

    // Other targets of the same shape have other images, so the HUD binds them.
    for (unsigned frame = 0; frame < Recorded::flights; ++frame)
        device->present(hud, {});
    const auto fills = device.adapter().card->fills;
    device->present(hud, {});
    require(device.adapter().card->fills == fills, "The HUD binds the same image again");
    device->setTargets({});
    device.targets(1);
    device.view(1);
    device->present(hud, {});
    require(device.adapter().card->fills > fills, "The HUD reads an image that is gone");

    (void)device.taken();
    device->setTargets({});
    require(device.taken() == Steps{"targets"}, "No targets");
    refuses<std::logic_error>([&] { device->present(hud, {}); }, "A HUD shows a target that is gone");
    refuses<std::invalid_argument>([&] { device.view(0); }, "A view into a target that is gone");
    device.render();
    require(device.taken() == join({{"turn", "write", "list", "window"}, drawn, {"present"}}), "The window goes on");
}

// What fails on the way leaves a device that can draw the next frame.
template<bool Together> void failures() {
    using Queue = typename Device<Together>::Queue;
    Device<Together> device;
    device.targets();
    (void)device.taken();
    for (const char* step : {"turn", "write", "window"}) {
        device.adapter().breaks = step;
        refuses<std::runtime_error>([&] { device.render(); }, step);
        require(device.taken().back() == "failed" && !device->canCapture(), "A failed frame is no picture");
    }
    device.adapter().breaks = "view 0";
    refuses<std::runtime_error>([&] { device.view(0); }, "A view fails");
    (void)device.taken();
    device.view(0);
    require(device.taken() == join({{"turn", "write", "list", "view 0"}, drawn, Together ? Steps{} : Steps{"send"}}), "The view comes again");
    device.adapter().breaks = "view 1";
    refuses<std::runtime_error>([&] { device.view(1); }, "The second view of a frame fails");
    device.view(1);
    device->present({}, {});
    require(device->stats().views == 2, "The failed views do not count");

    device.adapter().canvases = false;
    (void)device.taken();
    device->resize(64, 64), device.sized(64, 64);
    device.render();
    device->present({}, {});
    require(device.taken() == Steps{"resize", "turn", "turn"} && !device->canCapture(), "A page without a canvas records nothing");
    device.adapter().canvases = true;
    device->present({}, {});
    const auto before = device->stats();
    gpu::Hud hud;
    hud.rect({0, 0, 1, 1}, {1, 1, 1, 1});
    device->resize(64, 32), device.sized(64, 32);
    device.adapter().queue = Queue::hides;
    device->present(hud, {});
    require(device->stats().quads == before.quads && device->canCapture(), "A hidden window has a picture, but nobody saw its HUD");
    device->resize(64, 64), device.sized(64, 64);
    device.adapter().queue = Queue::loses;
    refuses<std::runtime_error>([&] { device->present(hud, {}); }, "The window goes away after the queue took the work");
    require(device->stats().quads == before.quads && !device->canCapture(), "Nobody saw that one either");
    device->present(hud, {});
    require(device->stats().quads == 1 && device->canCapture(), "The next one shows");
}

void maps() {
    Device<false> device({.materialMaps = true});
    refuses<std::logic_error>([&] { device->present({}, {}); }, "A HUD over maps that change");
    refuses<std::logic_error>([&] { device.targets(); }, "Targets beside maps that change");
    require(device.taken().empty(), "A refused option reached the adapter");
    device.render();
}
} // namespace

int main() try {
    window<true>(), window<false>();
    culling<true>(), culling<false>();
    withoutCulling<true>(), withoutCulling<false>();
    targets<true>(), targets<false>();
    failures<true>(), failures<false>();
    maps();
    std::cout << "Forward device tests passed\n";
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
