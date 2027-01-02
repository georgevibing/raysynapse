// SPDX-License-Identifier: MIT
#include "../../passes/skinning.hpp"
#include "recorded.hpp"
#include <iostream>
#include <map>
#include <random>
#include <set>

namespace {
using namespace raysynapse;
using namespace raysynapse::gpu;
using test::Recorded;
using Skin = render::Skinning;
using Skins = passes::deform::Skins<Recorded>;
using passes::deform::SkinCall;
using passes::deform::SkinOptions;
using Bytes = std::vector<std::byte>;
constexpr std::uint64_t VERTEX = sizeof(render::Vertex);

void require(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}
template<class Error>
void reject(std::string_view reason, auto test) {
    try {
        test();
    } catch (const Error& issue) {
        require(std::string_view(issue.what()).contains(reason), issue.what());
        return;
    }
    throw std::runtime_error("Expected a refusal: " + std::string(reason));
}

render::Vertex at(float x) {
    render::Vertex made{};
    made.position.x = x;
    return made;
}
// A tail that starts at the fifth vertex of its scene.
struct Tail {
    static constexpr unsigned FIRST = 4;
    render::Scene scene;
    explicit Tail(std::size_t vertices) {
        scene.draws.resize(1);
        scene.deform = {0, FIRST, 0};
        scene.vertices.resize(FIRST);
        for (std::size_t i = 0; i < vertices; ++i)
            scene.vertices.push_back(at(float(i)));
    }
    [[nodiscard]] std::span<render::Vertex> vertices() { return std::span(scene.vertices).subspan(FIRST); }
};
std::vector<render::SkinWeights> stiff(std::size_t count, unsigned joints = 1) {
    std::vector<render::SkinWeights> rows(count);
    for (std::size_t i = 0; i < count; ++i)
        rows[i].joints[0] = unsigned(i) % joints, rows[i].weights[0] = 1;
    return rows;
}

// Frames of one or two views, with the bytes that the graphics card would have in its buffers.
struct Player {
    Recorded gpu;
    Skins skins;
    const Skin& setup;
    SkinOptions options;
    Recorded::Lent tail{.source = {.id = -1}, .written = true};
    test::Contents memory;
    std::vector<Recorded::Recorder::Work> work;
    std::vector<SkinCall> calls;
    unsigned made = 0; // How often the watch ran.
    std::uint64_t room = 1u << 30;

    Player(const Skin& of, const render::Scene& scene, const SkinOptions& how = {}, bool browser = false) : setup(of), options(how), memory(browser) {
        tail.source.bytes = room;
        skins.create(gpu, of, scene, 2, how);
        for (const auto& [buffer, piece] : gpu.loads)
            memory.put(buffer, piece);
    }
    // Records a pose. Then send() or drop() it.
    bool pose(bool motion = true, unsigned view = 0, const render::SkinNeed& need = {}, bool reset = false, bool target = false) {
        work.clear(), calls.clear();
        const auto job = skins.profile(motion, UINT32_MAX);
        if (!job.count || !skins.prepare(gpu, view, {job, need, reset, target, room}, tail, [&](auto&& grow) { ++made, grow(); }))
            return false;
        Recorded::Recorder recorder(gpu);
        recorder.apart = true; // Each run has its own vertices.
        skins.record(gpu, recorder, tail);
        recorder.done(), memory.follow(recorder);
        for (auto& one : recorder.work) {
            if (one.kernel.starts_with("skin"))
                calls.push_back(one.block<SkinCall>());
            work.push_back(std::move(one));
        }
        return true;
    }
    void send() {
        skins.committed();
        gpu.next(), memory.next();
    }
    void drop() {
        gpu.abandon(), memory.abandon();
    }
    [[nodiscard]] std::vector<const Recorded::Recorder::Work*> of(std::string_view kernel) const {
        std::vector<const Recorded::Recorder::Work*> found;
        for (const auto& one : work)
            if (one.kernel == kernel)
                found.push_back(&one);
        return found;
    }
    // The rows that went to one of the two streams in this frame.
    [[nodiscard]] std::vector<render::SkinRun> sent(unsigned stream, bool moved = false) const {
        std::vector<render::SkinRun> rows;
        const auto loads = of("load");
        const auto stride = stream ? setup.weightStride() : VERTEX;
        if (stream < loads.size())
            for (const auto& piece : loads[stream]->pieces)
                if (bool(piece.from) == moved)
                    rows.push_back({unsigned(piece.at / stride), unsigned(piece.size / stride)});
        return rows;
    }
    // The dispatches of this frame read the rows of the setup.
    void check() const {
        const auto skin = std::ranges::find_if(work, [](const auto& one) { return one.kernel.starts_with("skin"); });
        require(skin != work.end(), "A pose without a dispatch");
        const auto count = setup.vertices(), stride = setup.weightStride();
        const auto restRows = options.expanded ? count : setup.restRows(), weightRows = options.expanded ? count : setup.weightRows();
        Bytes rest(restRows * VERTEX), weights(weightRows * stride);
        if (options.expanded) {
            std::ranges::copy(std::as_bytes(setup.rest()), rest.begin());
            render::detail::writeSkinWeights(weights.data(), setup, 0, count);
        } else {
            render::detail::writeStoredSkinRest(rest.data(), setup, 0, restRows);
            render::detail::writeStoredSkinWeights(weights.data(), setup, 0, weightRows);
        }
        const auto same = [&](int buffer, const Bytes& wanted) {
            const auto& held = memory.of(buffer);
            return held.size() >= wanted.size() && std::equal(wanted.begin(), wanted.end(), held.begin());
        };
        require(same(skin->reads[1], rest), "The rest vertices on the graphics card are not those of the setup");
        require(same(skin->reads[2], weights), "The weights on the graphics card are not those of the setup");
    }
};

// Two actors of four vertices, the second with the rows of the first one.
void calls() {
    Tail tail(8);
    std::ranges::copy(tail.vertices().first(4), tail.vertices().begin() + 4);
    const auto weights = stiff(4);
    const std::array<render::SkinActor, 2> actors{{{tail.vertices().first(4), weights, 1, 4}, {tail.vertices().last(4), weights, 1, 8}}};
    const Skin setup(tail.scene, actors, Skin::Rest::fixedScene, Skin::Output::separate, Skin::Weights::shared);
    const render::SkinNeed middle{false, {{2, 4}}};
    {
        Player player(setup, tail.scene, {.retained = true});
        require(player.gpu.kernels == 1 && player.pose(true, 0, middle), "A retained result needs one program");
        const auto& two = player.calls;
        require(two.size() == 2 && two[0].profile.first == 2 && two[0].profile.count == 2 && two[0].rest == 2 && two[0].weights == 2 && !two[0].shift &&
                    two[1].profile.first == 4 && two[1].profile.count == 2 && !two[1].rest && !two[1].weights && two[1].shift == 1,
                "A clipped actor reads the rows or the joints of another one");
        require(two[0].profile.motion == 1 && two[1].profile.joints == 2 && player.of("skin-posed").size() == 2 &&
                    player.of("skin-posed")[0]->groups == rhi::Groups{1}, "The first pose reads the result");
        require(player.sent(0) == std::vector{render::SkinRun{0, 4}} && player.sent(1) == std::vector{render::SkinRun{0, 4}}, "Shared rows go there twice");
        require(player.of("copy").size() == 1 && player.of("copy")[0]->writes[0] == -1 &&
                    player.of("copy")[0]->regions == std::vector<rhi::CopyRegion>{{2 * VERTEX, 2 * VERTEX, 4 * VERTEX}},
                "Only the vertices that the frame reads move, and a dispatch for each actor does not split their copy");
        player.check();
        player.send();
        // A cut of a target beside the window keeps the motion of the window.
        require(player.pose(true, 1, middle, true, true) && player.calls[0].profile.motion == 3 && player.of("load").empty(), "A target cut dropped the motion of the window");
        player.send();
        require(player.pose(true, 0, middle) && player.calls[0].profile.motion == 3, "A pose does not read the last one");
        player.drop();
        require(player.pose(true, 0, middle) && player.calls[0].profile.motion == 1, "A pose reads one that was given up");
        player.send();
        require(player.pose(true, 0, middle, true, false) && player.calls[0].profile.motion == 1, "A window cut kept its motion");
        player.send();
    }
    {
        Player player(setup, tail.scene, {.alone = true, .expanded = true});
        require(player.gpu.kernels == 1 && player.pose(true, 0, middle), "One program for all poses");
        require(player.calls.size() == 1 && player.calls[0].profile.first == 2 && player.calls[0].profile.count == 4 && player.calls[0].rest == 2 &&
                    player.calls[0].weights == 2 && !player.calls[0].shift && player.of("skin").size() == 1, "Expanded rows split at an actor");
        require(player.sent(0) == std::vector{render::SkinRun{0, 8}} && player.sent(1) == std::vector{render::SkinRun{0, 8}}, "Expanded rows are not whole");
        require(player.skins.reserved() == 8 * (2 * VERTEX + 64), "What the buffers take");
        player.check();
        player.send();
    }
    {
        const Skin direct(tail.scene, actors, Skin::Rest::scene, Skin::Output::scene, Skin::Weights::compact);
        Player player(direct, tail.scene, {.direct = true});
        require(player.skins.direct() && player.gpu.kernels == 2 && player.skins.reserved() == 8 * VERTEX + 4 * 32, "Direct poses need no result");
        for (unsigned frame = 0; frame < 5; ++frame) {
            require(player.pose() && player.of("copy").empty() && player.of("skin-four").size() == 2 && player.of("skin-four")[0]->writes[0] == -1,
                    "A direct pose goes into the vertices of the scene");
            player.check();
            player.send();
        }
        player.skins.edited(); // They may be in another buffer now.
        player.tail.source.id = -2;
        require(player.pose() && player.of("skin-four")[1]->writes[0] == -2, "A pose goes into vertices of before an edit");
        player.send();
    }
}

// What a frame uploads, and uploads again if it was not submitted.
void uploads(Skin::Weights format, bool browser) {
    Tail tail(3);
    const auto weights = stiff(3);
    const render::SkinActor actor{tail.vertices(), weights, 1, 4};
    Skin setup(tail.scene, std::span(&actor, 1), Skin::Rest::scene, Skin::Output::separate, format);
    Player player(setup, tail.scene, {}, browser);
    const std::vector whole{render::SkinRun{0, 3}}, none{render::SkinRun{}};
    const auto pose = [&] {
        require(player.pose(), "A pose with motion has to be recorded");
        player.check();
    };
    for (unsigned i = 0; i < 2; ++i) {
        pose();
        require(player.sent(0) == whole && player.sent(1) == whole, "Both streams go again when no data reached the device");
        i ? player.send() : player.drop();
    }
    require(setup.restart(0), "Reset the motion of an uploaded actor");
    for (unsigned i = 0; i < 2; ++i) {
        pose();
        require(player.of("load").empty(), "Another pose repeats the upload");
        player.drop();
        require(player.skins.posing() && player.skins.profile(true, UINT32_MAX).count && !player.skins.posing(), "The next view records the pose of a frame that was given up");
    }
    std::vector<render::Vertex> shape(tail.vertices().begin(), tail.vertices().end());
    const auto change = [&](render::SkinRun run) {
        shape[run.first].position.x += 1;
        require(setup.reshape(0, shape, std::span(&run, 1)), "Reshape a part");
    };
    change({0, 1});
    pose();
    require(player.sent(0) == std::vector{render::SkinRun{0, 1}} && player.sent(1).empty(), "A new shape sends more than its vertices");
    player.drop();
    change({2, 1});
    // A frame in between without a pose must not take over what was given up.
    require(setup.show(0, false) && !player.pose(), "A hidden actor has a pose");
    player.send();
    require(setup.show(0, true), "Show the actor again");
    pose();
    require(player.sent(0) == std::vector{render::SkinRun{0, 1}, render::SkinRun{2, 1}} && player.of("load").size() == 1, "An abandoned change is lost");
    player.drop();
    for (unsigned i = 0; i < 8; ++i) {
        change({0, 2});
        pose();
        require(player.sent(0) == whole, "Edits of the same vertices go there more than once");
        i < 7 ? player.drop() : player.send();
    }
    pose();
    require(player.of("load").empty(), "A submitted change goes again");
    player.send();
    for (unsigned i = 0; i < 300; ++i)
        change({1, 1});
    pose();
    require(player.sent(0) == whole && player.of("load").size() == 1, "After too many changes all rest vertices go again, and fixed weights stay");
    player.send();
}

// A setup that takes actors later. Whatever happens, a pose reads the rows that the setup has. In a browser those of a frame that
// was given up are there already.
void growing(bool browser) {
    Tail tail(0);
    Skin setup(tail.scene);
    std::mt19937 random(5);
    const auto any = [&](unsigned below) { return unsigned(random() % below); };
    tail.scene.deform.firstVertex = UINT32_MAX;
    Player player(setup, tail.scene, {}, browser);
    require(!player.pose() && player.gpu.alive() == 0, "An empty setup has buffers");
    struct Actor {
        std::size_t id;
        unsigned first, count;
    };
    std::vector<Actor> cast;
    unsigned moved = 0, given = 0, longer = 0;
    std::uint64_t reserved = 0;
    for (unsigned step = 0; step < 600; ++step) {
        if (const auto what = any(6); what == 0 && cast.size() < 40) { // One more at the end.
            const auto count = 16 + any(300), joints = 1 + any(4);
            if (tail.scene.vertices.size() == Tail::FIRST)
                tail.scene.deform.firstVertex = Tail::FIRST;
            const auto first = unsigned(tail.scene.vertices.size() + any(3) * 8); // Some vertices are outside every range.
            while (tail.scene.vertices.size() < first + count)
                tail.scene.vertices.push_back(at(float(random() % 1000)));
            setup.follow();
            player.skins.follows(tail.scene);
            const auto weights = stiff(count, joints);
            cast.push_back({setup.add({std::span(tail.scene.vertices).subspan(first, count), weights, joints, first}), first, count});
            player.skins.edited();
        } else if (what == 1 && cast.size() > 2) { // Another one in the place of one that leaves.
            auto& old = cast[any(unsigned(cast.size()))];
            require(setup.remove(old.id), "Remove an actor");
            const auto weights = stiff(old.count, 5);
            old.id = setup.add({std::span(tail.scene.vertices).subspan(old.first, old.count), weights, 5, old.first});
        } else if (what == 2 && !cast.empty()) {
            const auto& one = cast[any(unsigned(cast.size()))];
            std::vector<render::Vertex> shape(one.count, at(float(any(1000))));
            const render::SkinRun part{any(one.count / 2), 1 + any(one.count / 2)};
            require(setup.reshape(one.id, shape, std::span(&part, 1)), "Reshape an actor");
        }
        const auto alive = player.gpu.alive();
        player.made = 0;
        if (!player.pose(true, any(2)))
            continue;
        player.check();
        moved += !player.sent(0, true).empty();
        if (player.skins.reserved() > reserved) {
            require(player.made == 1, "Longer buffers without a watch");
            ++longer, reserved = player.skins.reserved();
        }
        require(alive <= 30, "Buffers that a longer one replaced stay");
        const auto give = any(3) == 0;
        given += give;
        give ? player.drop() : player.send();
    }
    require(moved > 2 && longer > 2 && given > 50, "The random setup never grew");
}

// Another actor needs a longer buffer for the joints. From then on fewer dispatches follow, which bind fewer tables.
void replaced() {
    Tail tail(200);
    Skin setup(tail.scene);
    const auto weights = stiff(100), many = stiff(100, 40);
    const auto one = setup.add({tail.vertices().first(100), weights, 1, Tail::FIRST});
    Player player(setup, tail.scene);
    const auto frames = [&](const render::SkinNeed& need, std::size_t calls) {
        for (unsigned i = 0; i <= Recorded::flights; ++i) {
            require(setup.writePalette(one, [&](std::span<glm::mat4> pose) { return pose[0][3].x += 1, true; }), "Move an actor");
            require(player.pose(true, 0, need) && player.calls.size() == calls, "Another number of dispatches");
            player.send();
        }
    };
    frames({false, {{0, 10}, {30, 10}, {60, 10}}}, 3);
    (void)setup.add({tail.vertices().subspan(100), many, 40, Tail::FIRST + 100});
    player.made = 0;
    frames({false, {{0, 10}}}, 1);
    require(player.made == 1 && !player.gpu.kept(), "A table keeps joints that a longer buffer replaced");
}

// A crowd with a dispatch for each actor, of which more come into view.
void crowd() {
    constexpr unsigned most = 200;
    Tail tail(4 * most);
    for (unsigned i = 4; i < 4 * most; ++i)
        tail.vertices()[i] = tail.vertices()[i % 4];
    const auto weights = stiff(4);
    std::vector<render::SkinActor> actors;
    for (unsigned i = 0; i < most; ++i)
        actors.push_back({tail.vertices().subspan(4 * i, 4), weights, 1, 4 + 4 * i});
    const Skin setup(tail.scene, actors, Skin::Rest::fixedScene, Skin::Output::separate, Skin::Weights::shared);
    const auto shown = [](unsigned count) { return render::SkinNeed{false, {{0, 4 * count}}}; };
    for (int which = 1; which < 6; ++which) {
        Player player(setup, tail.scene);
        for (const unsigned count : {129u, most, 40u}) { // The buffers of 129 have room for all.
            require(player.pose(true, 0, shown(count)) && player.calls.size() == count, "An actor has no dispatch");
            player.send();
        }
        Player other(setup, tail.scene);
        other.gpu.refuseOther = which; // Tables for 64 dispatches at once, then their constants.
        reject<std::runtime_error>("Allocation failed", [&] { (void)other.pose(true, 0, shown(most)); });
        other.drop();
        require(other.pose(true, 0, shown(most)) && other.calls.size() == most, "A crowd stays away after one refusal");
        other.send();
    }
}

// Memory that is not there, for a cast that needs more.
void refusals() {
    Tail tail(8);
    Skin setup(tail.scene);
    setup.follow();
    const auto weights = stiff(1500);
    (void)setup.add({tail.vertices(), std::span(weights).first(8), 1, 4});
    Player player(setup, tail.scene, {.binding = 1600 * VERTEX});
    require(player.pose() && player.made == 1, "The first pose makes its buffers");
    player.send();
    require(player.pose() && player.made == 1 && player.skins.reserved() == 1024 * (2 * VERTEX + 64), "A steady pose makes something");
    player.send();
    while (tail.scene.vertices.size() < 1504)
        tail.scene.vertices.push_back(at(3));
    setup.follow();
    player.skins.follows(tail.scene);
    (void)setup.add({tail.vertices().subspan(8), std::span(weights).first(1492), 1, 12});
    player.skins.edited();
    require(player.skins.reserved() == 1600 * (2 * VERTEX + 64), "The room ends where the device does");
    const auto alive = player.gpu.alive();
    for (const int which : {1, 2, 3}) {
        player.gpu.refuse = which;
        reject<std::runtime_error>("Allocation failed", [&] { (void)player.pose(); });
        require(player.gpu.alive() == alive && !player.skins.posing(), "A refused buffer leaves another one behind");
        player.drop();
    }
    require(player.pose() && player.sent(0, true) == std::vector{render::SkinRun{0, 8}}, "The rows on the graphics card do not move along");
    player.check();
    player.drop();
    require(player.pose() && player.sent(0, true).empty() && player.sent(0) == std::vector{render::SkinRun{0, 1500}} && player.calls[0].profile.motion == 1,
            "After an abandoned move the new buffers miss some rows");
    player.check();
    player.send();
    // More than the device can bind fails before the scene changes.
    while (tail.scene.vertices.size() < 1700)
        tail.scene.vertices.push_back(at(4));
    setup.follow();
    reject<std::length_error>("outgrown what this device binds: 1696 vertices", [&] { player.skins.follows(tail.scene); });

    player.room = 8 * VERTEX;
    reject<std::invalid_argument>("Invalid skinning frame", [&] { (void)player.pose(); });
    Recorded::Recorder recorder(player.gpu);
    reject<std::logic_error>("Stale or unordered", [&] { player.skins.record(player.gpu, recorder, player.tail); });
}

// A cast that is too large for the memory of one frame loads before the first one.
void large(Skin::Output output, Skin::Weights format) {
    const std::size_t count = 2 * Skins::MANY + 7;
    Tail tail(count);
    auto weights = stiff(count, 5);
    if (format == Skin::Weights::compact)
        weights[count - 1] = {{4, 3, 0, 0, 1, 0, 2, 4}, {.2f, .2f, 0, 0, .1f, 0, .3f, .2f}}; // Five of eight.
    const render::SkinActor actor{tail.vertices(), weights, 5, 4};
    const Skin setup(tail.scene, std::span(&actor, 1), Skin::Rest::scene, output, format);
    const SkinOptions how{.direct = output == Skin::Output::scene};
    ++tail.scene.deform.revision;
    {
        Recorded gpu;
        Skins skins;
        reject<std::invalid_argument>("changed revision", [&] { skins.create(gpu, setup, tail.scene, 1, how); });
        require(!skins.active() && !gpu.alive(), "Stale vertices reached the graphics card");
    }
    --tail.scene.deform.revision;
    const int buffers = how.direct ? 2 : 3;
    for (const int which : {1, buffers, buffers + 1, buffers + 2}) { // The turns of both loads follow on the buffers.
        Recorded gpu;
        Skins skins;
        gpu.refuse = which;
        reject<std::runtime_error>(which <= buffers ? "Allocation failed" : "no memory to load", [&] { skins.create(gpu, setup, tail.scene, 1, how); });
        require(!skins.active() && !skins.reserved() && !gpu.alive(), "A refused load leaves buffers behind");
    }
    Player player(setup, tail.scene, how);
    const auto rows = count * VERTEX + rhi::loadedAtOnce - 1, others = count * setup.weightStride() + rhi::loadedAtOnce - 1;
    require(player.gpu.loads.size() == 2 && unsigned(player.gpu.turnsWaited) == rows / rhi::loadedAtOnce + others / rhi::loadedAtOnce, "A large cast loads in more turns than it needs");
    require(player.gpu.alive() == buffers && player.pose() && player.of("load").empty(), "A loaded cast loads again");
    player.check();
    player.drop();
    require(player.pose() && player.of("load").empty(), "An abandoned pose loads a cast again");
    player.send();
}

// Each view has joints and constants of its own, and nothing is made or bound again in a steady picture.
void views() {
    Tail tail(200);
    const auto weights = stiff(200);
    const render::SkinActor actor{tail.vertices(), weights, 1, 4};
    Skin setup(tail.scene, std::span(&actor, 1));
    Player player(setup, tail.scene);
    std::set<int> joints;
    const auto move = [&](float x) { require(setup.writePalette(0, [&](std::span<glm::mat4> pose) { return pose[0][3].x = x, true; }), "Move an actor"); };
    const render::SkinNeed parts{false, {{0, 10}, {60, 40}, {150, 50}}};
    int fills = 0;
    for (unsigned frame = 0; frame < 24; ++frame) {
        move(float(frame));
        require(player.pose(true, frame % 2, parts) && player.calls.size() == 3 && player.of("skin").size() == 3, "Three stretches take three dispatches");
        const auto joint = player.of("skin")[0]->reads[3];
        joints.insert(joint);
        const auto held = std::find_if(player.gpu.world->items.begin(), player.gpu.world->items.end(), [&](const auto& item) { return item.first == joint; });
        std::vector<float> now(Skin::JOINT_FLOATS);
        std::memcpy(now.data(), held->second.constants.data(), now.size() * 4);
        require(now[3] == float(frame), "A pose reads joints of another frame");
        player.send();
        if (frame == 12)
            fills = player.gpu.fills;
    }
    require(joints.size() == 2 && player.made == 2 && player.gpu.fills == fills, "A steady picture makes or binds something");
    // The detail of a body changes the number of its stretches from frame to frame. Up to 64 of them need no other buffer.
    const auto alive = player.gpu.alive();
    for (const unsigned count : {1u, 2u, 5u, 64u, 3u}) {
        render::SkinNeed need{false, {}};
        for (unsigned i = 0; i < count; ++i)
            need.runs.push_back({3 * i, 1});
        require(player.pose(true, 0, need) && player.calls.size() == count, "A stretch takes another number of dispatches");
        require(player.made == 2 && player.gpu.alive() == alive, "Another number of stretches makes a buffer");
        player.send();
    }
    require(player.pose(false), "A still pose");
    player.send();
    require(!player.pose(false) && !player.skins.posing(), "A still pose is drawn again");
    player.skins.edited();
    require(player.pose(false), "An edit of the scene needs the pose again");
    player.send();
    const auto shape = std::vector<render::Vertex>(200, at(9));
    require(player.pose(true, 0, parts), "Motion again");
    player.send();
    require(setup.reshape(0, shape) && player.pose(true, 0, parts) && player.calls[0].profile.motion == 3 && player.of("skin-posed").size() == 3 &&
                player.of("skin").size() == 2, "A new shape takes its motion from the last result, and only where there is one");
    player.send();
}

void off() {
    Recorded gpu;
    Skins skins;
    skins.edited();
    skins.follows({});
    require(!skins.active() && !skins.direct() && !skins.reserved() && !skins.profile(true, 0).count && !gpu.kernels && !gpu.alive(), "Skinning costs something while it is off");
}
} // namespace

int main() try {
    calls();
    for (const bool browser : {false, true}) {
        uploads(Skin::Weights::full, browser);
        uploads(Skin::Weights::compact, browser);
        growing(browser);
    }
    replaced();
    crowd();
    refusals();
    for (const auto output : {Skin::Output::separate, Skin::Output::scene})
        for (const auto format : {Skin::Weights::full, Skin::Weights::compact})
            large(output, format);
    views();
    off();
    std::cout << "Skinning uploads, growth, shared rows, views and refusals passed\n";
    return 0;
} catch (const std::exception& issue) {
    std::cerr << issue.what() << '\n';
    return 1;
}
