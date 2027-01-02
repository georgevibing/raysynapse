// SPDX-License-Identifier: MIT
#include "../../passes/upscale-view.hpp"
#include "recorded.hpp"
#include <algorithm>
#include <iostream>

// What stands around FSR 3.1 in one view, from its programs to a refusal, without a graphics card. upscale-tests.cpp has the
// steps and fsr31-tests.cpp the programs of FSR.
namespace {
using namespace raysynapse::gpu;
namespace up = passes::upscale;
using test::Recorded;
using up::Picture, up::Resource;
using State = up::Status::State;
using Reason = UpscaleReason;

void require(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}
template<class Error>
void refuses(auto call, const char* message) {
    try {
        call();
    } catch (const Error&) {
        return;
    }
    throw std::runtime_error(message);
}

constexpr up::Extent small{640, 360}, middle{853, 480}, full{1280, 720};
constexpr std::uint64_t plenty = upscaling::viewBudget;
constexpr int id(Resource one) { return -1 - int(one); }
constexpr int mine(Picture one) { return -100 - int(one); }
[[nodiscard]] std::uint64_t taken(up::Extent render, bool compares = true) {
    return upscaling::memory(render, full, UpscaleFormatTier::narrow, compares).totalBytes;
}

// An adapter that keeps its images for two frames, as a fence would.
template<bool Overlaps>
struct Side {
    using Commands = Recorded::Recorder&;
    static constexpr bool overlaps = Overlaps;
    Recorded* gpu;
    void (*surprise)() = nullptr; // Instead of a cost.
    std::vector<std::pair<int, int>> places{}; // The number of each picture in the world, and the one that it is lent with.
    unsigned changes = 0;

    [[nodiscard]] static Recorded::Recorder& recorder(Commands to) { return to; }
    [[nodiscard]] static Recorded::Lent lent(Resource, Recorded::Source from, graph::State use) {
        require(use.access != graph::Access::storageWrite && use.access != graph::Access::color, "A step writes into the scene");
        require(from.id < 0, "The scene did not lend this");
        return {from};
    }
    [[nodiscard]] int place(const Recorded::Image& image) const {
        const auto found = std::ranges::find(places, image.id, &std::pair<int, int>::first);
        require(found != places.end(), "A picture that its adapter does not know");
        auto& world = *gpu->world;
        world.require(world.items.at(image.id).alive, "A picture that is gone");
        world.use(world.items.at(image.id));
        return found->second;
    }
    [[nodiscard]] Recorded::Lent lent(const Recorded::Image& image, graph::State use) const {
        const bool stores = use.access == graph::Access::storageWrite;
        return {{.id = place(image), .stored = stores ? rhi::Format::rgba16f : rhi::Format::none}, stores || use.access == graph::Access::color};
    }
    const up::Pictures<Recorded>* own = nullptr;
    [[nodiscard]] Recorded::Target target(Picture one) const { return {.id = place((*own)[one]), .format = up::images[unsigned(one)].format}; }
    void made(const up::Pictures<Recorded>& pictures) {
        ++changes, own = &pictures, places.clear();
        for (unsigned i = 0; i < unsigned(Picture::count); ++i)
            if (const auto& image = pictures[Picture(i)]; image.id)
                places.emplace_back(image.id, mine(Picture(i)));
        require(places.size() == (pictures.compares ? 4 : 3), "The pictures of a view");
    }
    [[nodiscard]] std::uint64_t cost(UpscaleFormatTier tier, up::Extent render, up::Extent output, bool compares) const {
        if (surprise)
            surprise();
        return upscaling::memory(render, output, tier, compares).totalBytes;
    }
    struct Held {
        std::shared_ptr<Recorded::World> world;
        long until;
        explicit operator bool() const { return world->frame < until; }
    };
    [[nodiscard]] Held leaves() const { return {gpu->world, gpu->world->frame + long(Recorded::flights)}; }
};

// A pipeline with one view.
template<bool Overlaps = false>
struct Case {
    Recorded gpu;
    up::Shared<Recorded> shared;
    std::optional<up::Upscaler<Recorded, Side<Overlaps>>> view;
    std::optional<Recorded::Recorder> list;
    const Recorded::Source frame{.id = id(Resource::frame)}, exposure{.id = id(Resource::exposure)};
    const up::Scene<Recorded> scene{{.id = id(Resource::colour)}, {.id = id(Resource::motion)}, {.id = id(Resource::depth)}, {.id = id(Resource::reflected)}, full};
    const Recorded::Target clean{.id = -200, .format = rhi::Format::rg8}, screen{.id = -201, .format = rhi::Format::display};

    explicit Case(bool ready = true) {
        gpu.world->narrow = true;
        for (const auto some : {std::span<const up::Program>(up::finishes), std::span<const up::Program>(up::masks), std::span<const up::Program>(up::gas),
                                std::span<const up::Program>(up::clouds)})
            shared.around.add(gpu, some);
        shared.fsr.create(gpu, UpscaleFormatTier::narrow);
        for (auto& [file, now] : gpu.world->later)
            now = rhi::Compiled::ready;
        shared.ready = shared.sharpens = ready;
        view.emplace(gpu, shared, Side<Overlaps>{&gpu}, true);
        view->use(scene);
    }
    void ask(up::Extent render, bool compares = true, std::uint64_t room = plenty) { view->prepare(render, full, compares), view->progress(room); }
    static upscaling::fsr31::Constants camera() { return {.deviceToViewDepth{0, 1, 1, 1}, .tanHalfFov = 1, .deltaTime = 1.f / 60}; }
    [[nodiscard]] std::uint64_t record() {
        auto& around = view->around;
        auto& to = list.emplace(gpu);
        around.begin(to, clean);
        around.reflections(to, frame);
        if (around.compares())
            around.snapshot(to, frame), around.composite(to, frame), around.remember(to, frame);
        return view->encode(to, frame, camera(), screen, false, {});
    }
    void draw(bool sent = true) {
        const auto ticket = record();
        list->done();
        sent ? view->submitted(ticket) : view->discarded(ticket);
        sent ? gpu.next() : gpu.abandon();
    }
    void idle() { gpu.next(); }
    [[nodiscard]] bool ran(std::string_view program) const { return std::ranges::contains(list->work, program, &Recorded::Recorder::Work::kernel); }
    void is(State state, up::Extent render, std::uint64_t bytes, const char* message) {
        const auto now = view->status();
        require(now.state == state && now.render == render && now.output == (render == up::Extent{} ? up::Extent{} : full) && now.bytes == bytes && now.bytes == view->bytes(), message);
    }
    void refused(Reason reason, std::string_view detail, const char* message) {
        const auto now = view->status();
        require(now.state == State::failed && now.reason == reason && now.detail.contains(detail) && now.render == up::Extent{}, message);
        require(!view->around.picture(Picture::result), "A refusal left a picture");
    }
};

// From nothing to a sharp picture, and back.
void life() {
    Case<> all(false);
    auto& view = *all.view;
    require(view.status().state == State::preparing && view.status().reason == Reason::notPrepared && !view.status().spatialReady, "Programs that are on their way");
    all.ask(small);
    all.is(State::preparing, {}, 0, "A size takes memory before its programs are there");
    require(!all.gpu.requests, "A request before the programs are there");

    all.shared.ready = true;
    require(view.status().spatialReady, "The spatial filter waits for the programs of FSR");
    auto& first = all.list.emplace(all.gpu);
    view.around.spatial(first, all.frame, small, full, all.screen, false, {});
    first.done(), all.gpu.next();
    require(first.work.size() == 1 && first.work[0].reads == std::vector{id(Resource::frame), id(Resource::colour), id(Resource::motion), id(Resource::colour)},
            "The spatial filter reads the picture of the scene");

    all.shared.sharpens = true;
    view.progress(plenty);
    all.is(State::ready, small, taken(small), "A size is there at once");
    require(all.gpu.requests == 2 && view.around.at.changes == 1, "The images and the histories are one request each");
    all.draw(), all.draw();
    require(all.ran("upscale-reflection-mask") && all.ran("upscale-snapshot") && all.ran("upscale-compose") && all.ran("upscale-finish-ps"), "The steps of a frame");
    const auto requests = all.gpu.requests;
    all.ask(small), all.idle();
    require(all.gpu.requests == requests, "The same size asks again");

    const auto ticket = all.record();
    require(ticket && view.pending() == ticket, "A frame has a ticket");
    refuses<std::invalid_argument>([&] { view.submitted(ticket + 1); }, "A stale ticket was accepted");
    all.list->done(), view.submitted(ticket), all.gpu.next();
    refuses<std::invalid_argument>([&] { view.submitted(ticket); }, "A ticket counts twice");
    refuses<std::invalid_argument>([&] { view.discarded(ticket); }, "A ticket counts twice");
    all.draw(false), all.draw();

    auto& failing = all.list.emplace(all.gpu);
    refuses<std::invalid_argument>([&] { (void)view.encode(failing, all.frame, all.camera(), all.screen, true, {}); }, "A linear picture without its exposure");
    require(!view.pending(), "A frame that failed keeps its ticket");
    all.gpu.abandon(), all.draw();

    view.release();
    all.is(State::empty, {}, taken(small), "The frames on their way still read the images");
    require(view.status().spatialReady && !view.around.picture(Picture::result), "The spatial filter ends with the upscaler");
    for (unsigned i = 0; i < Recorded::flights; ++i)
        all.idle();
    all.is(State::empty, {}, 0, "The memory of an upscaler that is off");
    refuses<std::logic_error>([&] { (void)view.encode(all.list.emplace(all.gpu), all.frame, all.camera()); }, "An upscaler that is off draws");
    refuses<std::logic_error>([&] { view.around.composite(*all.list, all.frame); }, "A step without its pictures");
}

// A view that compares nothing has one picture less.
void plain() {
    Case<> all;
    all.ask(small, false);
    all.is(State::ready, small, taken(small, false), "A view without a kept picture");
    require(!all.view->around.compares(), "A view without a kept picture");
    all.draw();
    require(!all.ran("upscale-reflection-mask"), "It compares nothing");
    all.ask(small, true);
    require(all.view->around.compares() || all.view->status().state == State::preparing, "Another kind of view");
}

// Another size takes the place of the last one, or draws only once that is gone.
template<bool Overlaps>
void sizes() {
    Case<Overlaps> all;
    auto& view = *all.view;
    all.gpu.world->slow = Overlaps;
    all.ask(small);
    if (Overlaps)
        all.is(State::preparing, {}, taken(small), "The answer comes later"), all.idle(), view.progress(plenty);
    all.is(State::ready, small, taken(small), "The first size");
    all.draw(), all.draw();

    all.ask(middle);
    if (!Overlaps) {
        all.is(State::ready, middle, taken(small) + taken(middle), "Both sizes fit");
    } else {
        all.is(State::preparing, small, taken(small) + taken(middle), "The last size draws on");
        all.draw();
        const auto ticket = all.record();
        view.progress(plenty);
        all.is(State::preparing, small, taken(small) + taken(middle), "The size changes under a frame that waits for its ticket");
        all.list->done(), view.submitted(ticket), all.gpu.next();
        view.progress(plenty);
        all.is(State::ready, middle, taken(small) + taken(middle), "The next size takes its place");
    }
    all.draw();
    for (unsigned i = 0; i < Recorded::flights; ++i)
        all.idle();
    all.is(State::ready, middle, taken(middle), "The last size is gone");

    // There is room for one of them only.
    const auto room = std::max(taken(small), taken(middle)) + 1;
    all.draw();
    all.ask(small, true, room);
    all.is(State::preparing, {}, taken(middle), "The next size waits for the frames that read the last one");
    const auto requests = all.gpu.requests;
    for (unsigned i = 0; i < Recorded::flights; ++i)
        view.progress(room), require(all.gpu.requests == requests, "It takes more than its room"), all.idle();
    view.progress(room);
    if (Overlaps)
        all.idle(), view.progress(room);
    all.is(State::ready, small, taken(small), "The next size comes when they are over");
    all.draw();

    // A wish that ends before its answer leaves the picture alone.
    if (Overlaps) {
        all.ask(middle), all.ask(small);
        all.is(State::ready, small, taken(small), "A wish that ended");
        all.draw();
    }
}

void refusals() {
    Case<> all;
    auto& view = *all.view;
    const auto still = [&](const char* message) { require(view.status().spatialReady && view.status().bytes == 0, message); };
    all.ask(small, true, taken(small) - 1);
    all.refused(Reason::memoryBudget, "Upscale view", "A size that is larger than its room"), still("A refusal takes memory");
    view.progress(plenty);
    all.refused(Reason::memoryBudget, "Upscale view", "A refusal stays until the next wish");
    require(!all.gpu.requests, "A refused size asks for memory");

    std::uint64_t pictures = 0;
    for (const auto& image : up::wanted(middle, full, true))
        pictures += Recorded::bytesOf(image);
    all.gpu.world->room = pictures - 1;
    all.ask(middle);
    const auto last = up::wanted(middle, full, true).back().label;
    all.refused(Reason::memoryRefused, std::string("no memory left for: ") + last, "No memory for the last image"), still("A refusal takes memory");
    all.gpu.world->room = pictures;
    all.ask(small);
    all.refused(Reason::memoryRefused, "no memory left for: FSR ", "No memory for one of the histories");
    all.gpu.world->room = UINT64_MAX;
    view.release();
    require(view.status().state == State::empty, "The end of a wish ends its refusal");
    all.ask(small);
    require(view.status().state == State::ready, "The next wish after a refusal");
    all.draw(), view.release();

    // Something else went wrong on the way.
    const auto after = [&](void (*throws)()) { view.around.at.surprise = throws, view.release(), all.ask(small); };
    after([] { throw std::length_error("too long"); });
    all.refused(Reason::memoryBudget, "too long", "An image that is too large");
    after([] { throw std::bad_alloc(); });
    all.refused(Reason::memoryRefused, "no memory for its tables", "The processor has no memory");
    after([] { throw NoMemory("no framebuffer"); });
    all.refused(Reason::memoryRefused, "no framebuffer", "The graphics card has no memory for what goes with the images");
    after([] { throw std::runtime_error("odd"); });
    all.refused(Reason::evaluationFailed, "odd", "The adapter failed");
    refuses<DeviceLost>([&] { after([] { throw DeviceLost(LostDevice{}); }); }, "A lost device is not a refusal");
    view.around.at.surprise = nullptr;

    // Of the first tables of a view, which even the spatial filter needs. The next size does not hide why there is nothing.
    Case<> bare;
    bare.gpu.full = true;
    auto& other = bare.view.emplace(bare.gpu, bare.shared, Side<false>{&bare.gpu}, true);
    other.use(bare.scene), bare.ask(small);
    bare.refused(Reason::memoryBudget, "No room for tables", "The refusal of a scene is gone with the next size");
    require(!other.status().spatialReady && !bare.gpu.requests, "A view without its tables asks for memory");
    bare.gpu.full = false;
    other.use(bare.scene), bare.ask(small);
    bare.is(State::ready, small, taken(small), "The same scene again, with room for its tables"), bare.draw();

    // Of the programs. Without those of FSR the spatial filter still draws.
    view.release();
    all.shared.refused = {Reason::evaluationFailed, "FSR program refused"};
    all.ask(small);
    all.refused(Reason::evaluationFailed, "FSR program refused", "The programs of FSR");
    require(view.status().spatialReady, "The spatial filter needs no FSR");
    all.shared.lost = {Reason::programMissing, "Upscale program missing"};
    all.refused(Reason::programMissing, "Upscale program missing", "The first programs");
    require(!view.status().spatialReady, "Nothing is left to draw with");
}

// Another scene starts again, and the frames before it keep the last one.
void scenes() {
    Case<> all;
    auto& view = *all.view;
    all.ask(small), all.draw();
    view.use(all.scene);
    all.is(State::ready, small, taken(small), "The same scene starts again");
    auto next = all.scene;
    next.colour.id = -300;
    view.use(next);
    require(view.status().state == State::empty && view.status().spatialReady && view.around.lights() == next, "Another scene");
    all.ask(small), all.draw();
    const auto& snapshot = *std::ranges::find(all.list->work, std::string_view("upscale-snapshot"), &Recorded::Recorder::Work::kernel);
    require(std::ranges::contains(snapshot.reads, -300), "A step reads the last scene");
    view.use({});
    require(!view.status().spatialReady && !view.around.lit(), "A view without a scene");
    all.ask(small);
    require(!view.around.picture(Picture::result), "A view without a scene takes memory");

    view.use(all.scene), all.ask(small), all.draw();
    view.reset(), all.draw();
}

// An upscaler with images of its own uses the same steps. One that takes a hint marks no clouds.
void others() {
    Case<> all;
    up::Around<Recorded, Side<false>> around(all.gpu, all.shared.around, Side<false>{&all.gpu}, true);
    up::Pictures<Recorded> pictures;
    pictures.render = small, pictures.output = full;
    auto made = all.gpu.request(up::wanted(small, full, false), {});
    pictures[Picture::composed] = std::move(made.images[0]), pictures[Picture::result] = std::move(made.images[1]), pictures[Picture::mask] = std::move(made.images[2]);
    around.use(all.scene, &pictures, true);
    auto& list = all.list.emplace(all.gpu);
    detail::HighFrame high{};
    up::View<Recorded>::CloudInputs clouds{.sky = {.id = id(Resource::sky)}, .high = &high, .used = {35, 20}, .active = true};
    for (auto& image : clouds.images)
        image = {.id = id(Resource::high)};
    around.begin(list, all.clean);
    require(around.take(clouds) && !around.clouds(list, all.frame, false), "A hint takes no clouds");
    around.compose(list, all.frame);
    around.finish(list, all.frame, all.screen, false, {});
    list.done(), around.submitted(), all.gpu.next();
    around.use(all.scene, &pictures);
    require(!around.take(clouds), "A view without a kept picture took high clouds");
    around.release();
}
} // namespace

int main() try {
    life();
    plain();
    sizes<false>();
    sizes<true>();
    refusals();
    scenes();
    others();
    std::cout << "Upscaling of a view: ok\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
