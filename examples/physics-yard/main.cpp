// SPDX-License-Identifier: MIT
// Physics Yard: everything in RaySynapse::physics in one place. A crash test dummy walks up stairs, rides a lift, swims,
// drives a car through a wall, falls over and gets up again, and time runs back while Q is held. yard.hpp has the
// models and measures, dummy.mjs makes the dummy, and the window, keyboard and web page are the starter's (host/).
#include "host/game.hpp"
#include "host/state.hpp"
#include "host/world.hpp"
#include "raster.hpp"
#include "yard.hpp"

#include <raysynapse/animation/graph.hpp>
#include <raysynapse/device/debug.hpp>
#include <raysynapse/physics/breakable.hpp>
#include <raysynapse/physics/character.hpp>
#include <raysynapse/physics/ragdoll.hpp>
#include <raysynapse/physics/stage.hpp>
#include <raysynapse/physics/vehicle.hpp>
#include <raysynapse/physics/water.hpp>
#include <raysynapse/render/camera-director.hpp>
#include <raysynapse/stage/inspect.hpp>
#include <raysynapse/text/hud.hpp>

#include <raysynapse/device/console-commands.hpp>
#include <raysynapse/input/console-keys.hpp>
#include <raysynapse/input/time-keys.hpp>
#include <raysynapse/render/profile-panel.hpp>
#include <deque>
#include <optional>

using namespace raysynapse;
using namespace yard;

namespace {
constexpr float walkSpeed = 1.6f, runSpeed = 4.6f, swimSpeed = 1.7f, dummyMass = 78;
inline vec3 sunward() { return glm::normalize(vec3(.62f, .62f, .5f)); }
constexpr float bold = 3; // Speed in metres a second at which a hit knocks a dummy over.
enum class Act { ground, air, swim, tread, sit };

// The clips of dummy.mjs and when each one plays.
animation::graph::Description moves() {
    namespace g = animation::graph;
    g::Description d;
    d.parameters = {{"speed"}, {"pose"}, {"back", g::Kind::trigger}, {"front", g::Kind::trigger}};
    const auto is = [](Act pose) { return std::vector<g::Condition>{{"pose", g::Is::greater, float(pose) - .5f}, {"pose", g::Is::less, float(pose) + .5f}}; };
    d.layers = {{"body",
                 {{"move", "", {{"Idle", {0, 0}}, {"Walk", {1.5f, 0}}, {"Run", {4.4f, 0}}}, "speed"},
                  {"air", "Air"}, {"swim", "Swim"}, {"tread", "Float"}, {"sit", "Sit"},
                  {"back", "GetUpBack", {}, "", "", false}, {"front", "GetUpFront", {}, "", "", false}},
                 {{"", "back", {{"back"}}, 0, -1, g::Ease::smooth, 9}, {"", "front", {{"front"}}, 0, -1, g::Ease::smooth, 9},
                  {"back", "move", {}, .25f, .9f}, {"front", "move", {}, .25f, .9f}}}};
    const std::pair<const char*, Act> all[]{{"move", Act::ground}, {"air", Act::air}, {"swim", Act::swim}, {"tread", Act::tread}, {"sit", Act::sit}};
    for (const auto& [from, a] : all)
        for (const auto& [to, b] : all)
            if (a != b)
                d.layers[0].transitions.push_back({from, to, is(b), a == Act::sit || b == Act::sit ? .12f : .18f});
    d.limbs = {{"left", "Thigh.L", "Shin.L", "Foot.L"}, {"right", "Thigh.R", "Shin.R", "Foot.R"}};
    return d;
}

struct Dummy {
    stage::Object object;
    physics::Ragdoll doll;
    animation::Animator animator;
    float down = 0; // Seconds on the ground.
    std::array<float, 2> steps{}; // How much higher the ground is below each foot, in metres.
    std::array<int, 2> feet{}, knees{};
    float hold = 0, sink = 0;     // Weight of the foot placement, and how far the hips drop for the lower foot.

    Dummy(physics::World& world, stage::Stage& stage, stage::Model model, const std::vector<physics::RagdollPart>& parts, const animation::Graph& graph, const physics::Pose& at, const physics::RagdollSettings& settings)
        : object(stage.spawn(model, at.matrix())), doll(world, *stage.rig(model), parts, at.matrix(), settings), animator(graph) {
        const auto& rig = *stage.rig(model);
        feet = {rig.bone("Foot.L"), rig.bone("Foot.R")}, knees = {rig.bone("Shin.L"), rig.bone("Shin.R")};
    }
    [[nodiscard]] bool rising() const { return animator.state(0) >= 5; } // Plays one of the last two clips.
    [[nodiscard]] bool falling() const { return doll.state() == physics::Ragdoll::State::limp; }
    void update(stage::Stage& stage, const physics::Pose& at, float speed, Act pose, float seconds) {
        animator.set("speed", speed), animator.set("pose", int(pose));
        (void)animator.update(seconds);
        (void)animator.apply(doll.animation());
        doll.place(hold > 0 ? stand(at) : at);
        doll.update(seconds);
        down = falling() ? down + seconds : 0;
        (void)doll.show(stage, object);
    }
    // Looks for the ground below each foot, so that both stand on their own step.
    void plant(const physics::World& world, const physics::Pose& at, bool wanted, float seconds) {
        const float quick = std::min(1.f, 14 * seconds);
        hold = std::clamp(hold + (wanted ? 8 : -8) * seconds, 0.f, 1.f);
        for (int i = 0; i < 2; ++i) {
            const vec3 foot = at * vec3(doll.animation().joints()[feet[i]][3]);
            const auto hit = wanted ? world.ray({foot.x, at.at.y + .5f, foot.z}, {0, -1.f, 0}, {.layers = {On::ground, On::house, On::thing}}) : std::nullopt;
            steps[i] += ((hit ? hit->at.y - at.at.y : 0) - steps[i]) * quick;
        }
        sink += (std::min({steps[0], steps[1], 0.f}) - sink) * quick;
    }
    physics::Pose stand(physics::Pose at) {
        const auto joints = doll.animation().joints();
        for (int i = 0; i < 2; ++i) {
            const vec3 knee(joints[knees[i]][3]);
            animator.reach(i, vec3(joints[feet[i]][3]) + vec3(0, (steps[i] - sink) * hold, 0), knee + vec3(0, 0, .5f), hold);
        }
        animator.solve();
        (void)animator.apply(doll.animation());
        at.at.y += sink * hold;
        return at;
    }
    physics::Pose rise() {
        animator.trigger(doll.faceUp() > 0 ? "back" : "front");
        (void)animator.update(1e-3), (void)animator.apply(doll.animation());
        return doll.rise(.45f);
    }
};
float headingOf(const physics::Pose& pose) {
    const vec3 way = pose.turn * vec3(0, 0, 1);
    return std::atan2(way.x, way.z);
}
physics::Pose standing(vec3 at, float heading) { return {at, glm::angleAxis(heading, vec3(0, 1, 0))}; }
} // namespace

class PhysicsYard final : public host::Game {
    // The picture.
    stage::Stage stage;
    const materials::Panorama above = afternoon(sunward());
    const materials::Environment sky = materials::bakeEnvironment(above.width, above.height, above.pixels, 64, 128);
    const materials::SkyPicture backdrop = materials::makeSkyPicture(above);
    std::unique_ptr<gpu::Pipeline> pipeline;
    gpu::Config config;
    host::OutputSwitch output;
    text::Fonts fonts;
    text::Fonts::Id font;
    gpu::Hud hud;
    camera::Director cameras;
    camera::Subject subject;
    camera::Orbit follow{.distance = 4.2f, .shoulder = {.62f, .22f, 0}, .settle = .22f, .pitch = -.07f, .lens = {.frame = .6f}};
    camera::Fly fly{.lens = {.frame = .6f}};
    bool flying = false, shapes = false;
    gpu::PictureLayer picture = gpu::PictureLayer::finished;
    render::DebugDraw draws; // Collision shapes and names. Key 4.
    render::Profiler profiler; // Key 5.
    render::ProfilePanel panel;
    render::Log log;
    render::Console console; // F1.
    render::ConsolePanel lines{console};
    render::TimeControl clock; // P stops it and N moves it by one frame.
    render::DebugHistory before; // Shapes and values of the last frames. Comma and period.
    bool looking = false;      // Describes the object at the centre of the picture. Key I.
    float pull = 9.81f, exposure = 1;

    // The simulation. The world is declared first, because all others use it.
    physics::World world{rules()};
    physics::Props props{world, stage};
    physics::Breakables things{world, 400};
    physics::Shards pictures{things, stage};
    physics::Water pond{world, {.minimum = {pondLow.x, pondLow.y - .6f, pondLow.z}, .maximum = pondHigh}};
    physics::Character hero{world, {.at = {0, .02f, 7}, .layer = On::hero}};
    std::optional<physics::Vehicle> car;
    std::array<stage::Object, 4> wheels{};
    physics::Body lift;
    std::optional<animation::Graph> graph;
    std::vector<Dummy> dummies; // The first one is the player.
    std::vector<physics::Pose> posts; // Places of the other dummies.
    std::vector<physics::Body> balls; // A pile, from the top. The oldest one is reused for the next throw.
    unsigned nextBall = 0;

    enum class Mode : std::uint8_t { walk, drive, down } mode = Mode::walk;
    float heading = glm::pi<float>(), time = 0, flash = 0;
    vec3 flashAt{0};
    vec3 carSpeed{0};
    // Rewind.
    struct Moment {
        physics::Save world;
        std::vector<std::byte> things;
        std::vector<std::vector<std::byte>> dolls;
        std::vector<physics::Pose> posts;
        Mode mode;
        float heading, time;
        bool inCar;
        unsigned nextBall;
    };
    std::deque<Moment> past;
    bool rewinding = false, inCar = false;
    unsigned frames = 0;

    [[nodiscard]] vec3 way(vec2 stick) const { // Up on the stick is away from the camera.
        const float s = std::sin(follow.yaw), c = std::cos(follow.yaw);
        return {stick.x * c + stick.y * s, 0, stick.x * s - stick.y * c};
    }
    // Plates that lie or stand, as one breakable thing. The whole mesh is shown until it breaks.
    void breakable(const Models& models, const physics::Pose& at, vec2 size, float deep, unsigned columns, unsigned rows, Look face, Look inside, const physics::BreakSettings& how, physics::BodySettings body, std::string name, float wild = .8f) {
        std::vector<stage::Object> pieces;
        for (const auto& cell : cut(size, columns, rows, 4711 + columns, wild))
            pieces.push_back(stage.spawn(stage.load(models.piece(cell, deep, face, inside), "Piece of " + name), (at * physics::Pose{vec3(cell.middle, 0)}).matrix()));
        const vec2 e = size / 2.f;
        const auto whole = stage.spawn(stage.load(models.piece({{{-e.x, -e.y}, {e.x, -e.y}, {e.x, e.y}, {-e.x, e.y}}}, deep, face, inside), name), at.matrix());
        const physics::Cracks cracks(physics::piecesOf(stage, pieces, at));
        body.at = at.at, body.turn = at.turn;
        pictures.add(things.add(cracks, how, body), pieces, whole);
    }
    void build(const std::filesystem::path& content) {
        const Models models;
        (void)stage.spawn(stage.load(models.ground(), "Yard"));
        (void)stage.spawn(stage.load(models.water(), "Water"), glm::translate(mat4(1), vec3((pondLow.x + pondHigh.x) / 2, pondHigh.y, (pondLow.z + pondHigh.z) / 2)));
        std::vector<physics::New> solid;
        for (const auto& s : slabs())
            solid.push_back({physics::box(s.size), {.at = s.at, .turn = turnOf(s), .motion = physics::Motion::still, .layer = On::ground, .material = s.look == Look::steel ? Of::iron : Of::concrete}});
        (void)world.add(solid);

        // Crates in a pile, some in the water, and barrels.
        const auto crate = stage.load(models.crate(), "Crate"), barrel = stage.load(models.barrel(), "Barrel");
        const auto put = [&](stage::Model model, const physics::Shape& shape, vec3 at, float turn, float mass, float scale = 1) {
            const auto object = stage.spawn(model, glm::rotate(glm::translate(mat4(1), at), turn, vec3(0, 1, 0)) * glm::scale(mat4(1), vec3(scale)));
            return props.add(object, shape, {.layer = On::thing, .material = Of::wood, .mass = mass});
        };
        const auto box = physics::box(vec3(1)), drum = physics::cylinder(.9f, .3f);
        for (int row = 0; row < 4; ++row)
            for (int i = 0; i < 4 - row; ++i)
                put(crate, box, {-6.2f + .84f * (float(i) + .5f * float(row)), .4f + .801f * float(row), -11}, .03f * float(i - row), 22, .8f);
        for (int i = 0; i < 6; ++i)
            put(barrel, drum, {6.6f + .7f * float(i % 3), .451f, -18.5f - .7f * float(i / 3)}, float(i), 24);
        for (int i = 0; i < 5; ++i)
            put(crate, box, {17.f + 1.3f * float(i % 3), .5f + .3f * float(i), -8.f + 2.1f * float(i)}, .7f * float(i), i % 2 ? 260.f : 90.f, i % 2 ? .9f : .7f);
        for (int i = 0; i < 3; ++i)
            put(barrel, drum, {18.f + float(i), .6f, -2.f - 2 * float(i)}, 0, 40);

        // Things that break.
        const auto still = physics::Motion::still;
        breakable(models, {wallAt + vec3(0, wallSize.y / 2, 0)}, wallSize, .24f, 11, 6, Look::concrete, Look::inside, {.strength = 110, .carries = 900, .rubble = On::rubble}, {.motion = still, .layer = On::house, .material = Of::concrete, .mass = 1800}, "Wall");
        breakable(models, {paneAt + vec3(0, paneSize.y / 2 + .01f, 0)}, paneSize, .03f, 9, 8, Look::glass, Look::glass, {.strength = 12, .shatters = true, .rubble = On::rubble}, {.motion = still, .layer = On::thing, .material = Of::glass}, "Pane", 1);
        roof(models);

        // A lift, and a bar that turns.
        const auto plate = stage.spawn(stage.load(models.lift(), "Lift"), glm::translate(mat4(1), liftAt));
        lift = props.add(plate, physics::box({1.9f, .12f, 1.9f}), {.motion = physics::Motion::driven, .layer = On::ground, .material = Of::iron});
        const float bar = 4.6f;
        const auto arm = props.add(stage.spawn(stage.load(models.sweeper(bar), "Sweeper"), glm::translate(mat4(1), sweepAt)), physics::box({bar, .2f, .2f}), {.layer = On::thing, .material = Of::iron, .mass = 60, .canSleep = false});
        (void)world.motor(world.join(arm, {}, physics::Hinge{.at = sweepAt}), 1.7f, 900);

        // The car.
        const physics::Pose parked = standing({4.4f, wheelRadius + .02f, 5}, glm::pi<float>());
        const auto body = props.add(stage.spawn(stage.load(models.car(), "Car"), parked.matrix()), carShape(), {.layer = On::car, .material = Of::iron, .mass = 900});
        car.emplace(world, body, carSettings());
        const auto wheel = stage.load(models.wheel(wheelRadius, wheelWidth), "Wheel");
        for (auto& one : wheels)
            one = stage.spawn(wheel, parked.matrix());
        const auto iron = stage.load(models.ball(ball), "Ball");
        for (int layer = 2; layer >= 0; --layer)
            for (int i = 0; i < (3 - layer) * (3 - layer); ++i) {
                const float n = float(3 - layer);
                const vec3 at = pileAt + vec3((float(i % (3 - layer)) - (n - 1) / 2) * 2 * ball, ball + float(layer) * ball * glm::root_two<float>(), (float(i / (3 - layer)) - (n - 1) / 2) * 2 * ball);
                balls.push_back(props.add(stage.spawn(iron, glm::translate(mat4(1), at)), physics::ball(ball), {.layer = On::thing, .material = Of::iron, .mass = 14, .spinDrag = .5f, .asleep = true}));
            }

        // The player and five others.
        const auto model = stage.load(host::readFile(content / "dummy.rig"), "Dummy");
        const auto parts = physics::partsOf(*stage.rig(model), stage.limbs(model));
        graph.emplace(*stage.rig(model), moves());
        dummies.reserve(6);
        dummies.emplace_back(world, stage, model, parts, *graph, standing(hero.exact(), heading), physics::RagdollSettings{.mass = dummyMass, .layer = On::driver, .owner = hero.body()});
        for (const vec2 at : {vec2(4.6f, -8), vec2(3.9f, -9.2f), vec2(5.4f, -9), vec2(-2.3f, -11.6f), vec2(1.9f, -11.9f)}) {
            posts.push_back(standing({at.x, 0, at.y}, .3f * at.x));
            dummies.emplace_back(world, stage, model, parts, *graph, posts.back(), physics::RagdollSettings{.mass = dummyMass, .layer = On::dummy});
        }
    }
    // A slab on four pillars. It breaks when too few of them remain.
    void roof(const Models& models) {
        std::vector<stage::Object> pieces;
        const auto side = stage.load(models.block({.46f, pillar / 3, .46f}), "Pillar");
        const quat flat = glm::angleAxis(-glm::half_pi<float>(), vec3(1, 0, 0));
        for (const float x : {-1.f, 1.f})
            for (const float z : {-1.f, 1.f})
                for (int i = 0; i < 3; ++i)
                    pieces.push_back(stage.spawn(side, glm::translate(mat4(1), roofAt + vec3(x * (roofSize.x / 2 - .5f), pillar / 3 * (float(i) + .5f), z * (roofSize.y / 2 - .5f)))));
        for (const auto& cell : cut(roofSize, 7, 5, 99, .6f))
            pieces.push_back(stage.spawn(stage.load(models.piece(cell, .28f, Look::concrete, Look::inside), "Piece of roof"), physics::Pose{roofAt + vec3(cell.middle.x, pillar + .14f, -cell.middle.y), flat}.matrix()));
        const physics::Cracks cracks(physics::piecesOf(stage, pieces, {roofAt}));
        pictures.add(things.add(cracks, {.strength = 220, .carries = 36000, .rubble = On::rubble}, {.at = roofAt, .motion = physics::Motion::still, .layer = On::house, .material = Of::concrete}), pieces);
    }

    // ---- What happens ----
    void layer(Dummy& who, On which) {
        for (std::size_t i = 0; i < who.doll.parts().size(); ++i)
            (void)world.layer(who.doll.body(i), which);
    }
    void drop(Dummy& who, std::optional<vec3> speed = {}) {
        if (who.falling())
            return;
        const bool player = &who == &dummies.front();
        if (player) { // No character stands there any more.
            mode = Mode::down;
            layer(who, On::driver);
            hero.move({}), hero.fly(true), (void)world.layer(hero.body(), On::nobody);
        }
        const vec3 now = speed.value_or(player ? hero.velocity() : vec3(0));
        who.doll.limp(.25f, 1.2f);
        for (std::size_t i = 0; i < who.doll.parts().size(); ++i)
            (void)world.velocity(who.doll.body(i), now);
        // A small push in a varying direction, so that the body collapses instead of tipping over stiffly.
        who.doll.push(glm::angleAxis(who.down + float(frames % 7), vec3(0, 1, 0)) * vec3(12, 0, 0));
    }
    void getUp(Dummy& who, physics::Pose& post) {
        post = who.rise();
        if (&who != &dummies.front())
            return;
        mode = Mode::walk, inCar = false;
        layer(who, On::driver);
        hero.fly(false), (void)world.layer(hero.body(), On::hero);
        hero.place(post.at + vec3(0, .02f, 0)), heading = headingOf(post);
    }
    // Falls shortly before something heavy hits it, so that both collide as rigid bodies.
    void brace(Dummy& who, vec3 feet) {
        if (who.doll.state() != physics::Ragdoll::State::playing)
            return;
        for (const auto body : world.overlap(physics::capsule(1.7f, .5f), {feet + vec3(0, .9f, 0)}, {.layers = {On::thing, On::car, On::rubble}})) {
            const vec3 speed = world.velocityAt(body, feet + vec3(0, .9f, 0));
            const vec3 apart = feet - world.centre(body);
            if (world.motion(body) == physics::Motion::moving && world.mass(body) > 5 && glm::length(speed) > bold && glm::dot(speed, vec3(apart.x, 0, apart.z)) > 0)
                return drop(who);
        }
    }
    void explode(vec3 at) {
        before.note("A bomb goes off");
        for (std::size_t i = 0; i < dummies.size(); ++i)
            if (glm::distance(at, i ? posts[i - 1].at : hero.exact()) < 6 && !(i == 0 && mode == Mode::drive))
                drop(dummies[i]);
        (void)things.blast(at, 6, 620);
        flash = 1, flashAt = at + vec3(0, .6f, 0);
    }
    [[nodiscard]] std::optional<vec3> aim() const { // The point at the centre of the picture.
        const auto view = cameras.shown();
        const auto hit = world.ray(view.eye + view.forward() * (follow.distance + .4f), view.forward() * 60.f, {.layers = {On::ground, On::house, On::dummy, On::thing, On::car, On::rubble}});
        return hit ? std::optional(hit->at) : std::nullopt;
    }
    [[nodiscard]] std::optional<render::Ray> middle() const { // Starts just past the driver or the walker, as seen from the camera.
        const auto view = cameras.shown();
        return render::Ray{view.eye + view.forward() * (flying ? 0.f : follow.distance + .4f), view.forward(), 80};
    }
    void throwBall() {
        before.note("A ball is thrown");
        const vec3 forward = cameras.shown().forward(), from = subject.position + vec3(0, mode == Mode::drive ? 1.1f : .45f, 0) + glm::normalize(vec3(forward.x, 0, forward.z)) * .9f;
        const vec3 to = aim().value_or(from + forward * 40.f);
        const vec3 at = glm::normalize(to - from + vec3(0, 9.81f / (28 * 28) * glm::dot(to - from, to - from) / 2, 0));
        const auto next = balls[nextBall++ % balls.size()];
        (void)world.place(next, {from}), (void)world.velocity(next, at * 28.f), (void)world.spin(next, vec3(0));
    }
    [[nodiscard]] physics::Pose seatPose() const { return world.where(car->body()) * physics::Pose{seat}; }

    void remember() {
        Moment now{.world = world.save(), .things = things.save(), .dolls = {}, .posts = posts, .mode = mode, .heading = heading, .time = time, .inCar = inCar, .nextBall = nextBall};
        for (const auto& one : dummies)
            now.dolls.push_back(one.doll.save());
        past.push_back(std::move(now));
        if (past.size() > 240) // Eight seconds.
            past.pop_front();
    }
    void goBack() {
        if (past.empty())
            return;
        const auto& then = past.back();
        if (things.load(then.world, then.things)) {
            for (std::size_t i = 0; i < dummies.size(); ++i)
                (void)dummies[i].doll.load(then.dolls[i]);
            posts = then.posts, mode = then.mode, heading = then.heading, time = then.time, inCar = then.inCar, nextBall = then.nextBall;
        }
        if (past.size() > 1)
            past.pop_back();
    }

    // Collision shapes, with a name over each thing that has one.
    void showShapes(const render::Perspective& camera) {
        // The object at the centre of the picture is described in words.
        const auto aim = world.ray(camera.eye, camera.forward * 40.f, {.ignore = hero.body()});
        const physics::Picture view{.eye = camera.eye, .distance = 40, .chosen = aim && world.motion(aim->body) != physics::Motion::still ? aim->body : physics::Body{}};
        world.draw(draws, view);
        things.draw(draws, view);
        pond.draw(draws, view);
        if (mode == Mode::walk)
            hero.draw(draws, view);
        car->draw(draws, view);
    }

    void write(const camera::Frame& shot, unsigned width, unsigned height) {
        hud.clear();
        (void)fonts.beginFrame();
        if (lines.open)
            return;
        const float unit = std::min(float(height) / 720, float(width) / 760);
        const auto line = [&](std::string_view words, vec2 at, float size, vec4 colour = vec4(1)) {
            const text::Style style{.size = size * unit, .width = float(width) - at.x * unit};
            if (style.size < 4 || style.width <= 0)
                return;
            text::draw(hud, fonts, font, words, (at + vec2(0, 2)) * unit, style, {0, 0, 0, .55f});
            text::draw(hud, fonts, font, words, at * unit, style, colour);
        };
        const float low = float(height) / unit;
        line("Physics Yard", {32, 22}, 36);
        line(hint(), {34, 74}, 18);
        if (!before.looking()) { // Its bar and graphs are there.
            line(mode == Mode::drive ? "W S drive   A D steer   Space handbrake   E get out   1 throw   2 bomb   Q back in time"
                                     : "W A S D walk   Shift run   Space jump   E car   1 throw   2 bomb   3 let go   Q back in time", {34, low - 62}, 18);
            line("To look inside:   4 shapes   5 times   6 layers   P pause   , and . look back   I what is it   F1 console", {34, low - 34}, 15, {1, 1, 1, .8f});
        }
        const auto s = world.stats();
        const auto shown = pipeline->debugDrawStats();
        if (shapes)
            line(std::to_string(s.awake) + " of " + std::to_string(s.bodies) + " bodies awake, " + std::to_string(s.milliseconds).substr(0, 4) + " ms a step, " + std::to_string(shown.lines + shown.triangles) + " shapes" + (shown.dropped ? ", no room for " + std::to_string(shown.dropped) : ""), {34, 104}, 18, {.7f, 1, .75f, 1});
        if (picture != gpu::PictureLayer::finished)
            line(std::string("Layer: ") + gpu::pictureLayerName(picture) + (pipeline->layerShown() == picture ? "" : ", one moment"), {34, 130}, 18, {1, .82f, .3f, 1});
        if (rewinding)
            line("Back in time", {34, 104}, 26, {1, .8f, .35f, 1});
        if (!problem.empty())
            line(problem, {34, low - 92}, 18, {1, .82f, .3f, 1});
        if (!flying && !host::quiet) // Where a throw goes.
            for (const auto& [size, colour] : {std::pair(9 * unit, vec4(0, 0, 0, .45f)), std::pair(5 * unit, vec4(1))})
                hud.rect({(float(width) - size) / 2, (float(height) - size) / 2, size, size}, colour);
    }
    [[nodiscard]] const char* hint() const {
        if (mode == Mode::drive)
            return "Drive through the wall, the glass or a pillar of the roof. A hard stop throws you out.";
        if (mode == Mode::down)
            return "Press 3 to get up sooner.";
        const vec3 at = hero.where();
        if (pond.depth(at + vec3(0, .3f, 0)) > 0)
            return "Swim out and climb on a crate, or push it.";
        if (glm::distance(at, world.where(car->body()).at) < 3.4f)
            return "Press E to get in.";
        if (glm::distance(at, sweepAt) < 5)
            return "The bar knocks you over. Jump, or let it.";
        if (at.x < -8 && at.z < -2)
            return "Up the stairs, down the ramp, or up on the lift.";
        return "Look with the mouse. Throw at the wall ahead, and hold Q to undo it.";
    }
    void restart() {
        pipeline.reset();
        auto q = raster::quality(sky, stage.scene());
        q.skinning = stage.skinning();
        if (backdrop.levels)
            q.sky = &backdrop;
        q.diffuseGrid = raster::bounces();
        q.screenReflections = raster::level().reflections;
        q.debugDraw = true;
        pipeline = std::make_unique<gpu::Pipeline>(stage.scene(), config, q);
        raster::shadows(*pipeline);
    }

    // Variables and commands of the console. F1 opens it, and in the browser also game.console('help').
    void commands() {
        render::addCommands(console, clock);
        render::addCommands(console, before, clock);
        stage::addCommands(console, stage, [&] { return middle(); });
        console.add("gravity", pull, "Metres a second, each second", {0, 40}, [&] { world.gravity({0, -pull, 0}); });
        console.add("exposure", exposure, "A factor on the light of the picture", {.05, 20});
        console.add("shapes", shapes, "What the physics sees, as key 4", [&] { world.watch(shapes, shapes); });
        gpu::addCommands(console, {.pipeline = [&]() -> gpu::Pipeline& { return *pipeline; }, .layer = &picture, .profiler = &profiler});
        console.command("throw", "Throws balls: throw 5", [&](render::Console::Words words) {
            const int count = words.empty() ? 1 : std::clamp(std::atoi(words[0].c_str()), 1, 40);
            for (int i = 0; i < count; ++i)
                throwBall();
            return "Threw " + std::to_string(count);
        });
        log.start(), console.start();
        render::writeLog(render::LogLevel::info, "yard", "Type help and press Enter. Tab completes a word.");
    }

  public:
    PhysicsYard(const gpu::Config& c, const std::filesystem::path& content) : config(c), font(fonts.add(host::readFile(content / "fonts/NotoSans.ttf"))) {
        config.trackMemory = true; // For `memory` in the console.
        build(content);
        restart();
        cameras.farClip = 140;
        cameras.walls = [&](const render::Ray& ray) {
            const auto hit = world.ray(ray.origin, ray.direction * ray.distance, {.layers = mode == Mode::walk ? physics::Layers{On::ground, On::house, On::car} : physics::Layers{On::ground, On::house}});
            return hit ? hit->distance : ray.distance;
        };
        follow.yaw = 0;
        subject.move(hero.where() + vec3(0, 1.1f, 0));
        commands();
    }
    gpu::Pipeline& renderer() override { return *pipeline; }
    void choose() override { restart(); }
    void state(host::StateWriter& out) const override {
        const auto s = world.stats();
        const vec3 at = subject.position;
        out.json("physics", "{\"bodies\":" + std::to_string(s.bodies) + ",\"awake\":" + std::to_string(s.awake) + ",\"joints\":" + std::to_string(s.joints) + ",\"loose\":" + std::to_string(things.loose()) + ",\"milliseconds\":" + std::to_string(s.milliseconds) +
                                ",\"mode\":" + std::to_string(int(mode)) + ",\"at\":[" + std::to_string(at.x) + "," + std::to_string(at.y) + "," + std::to_string(at.z) + "],\"speed\":" + std::to_string(car->speed()) + ",\"problems\":" + std::to_string(world.problems().size()) + "}");
    }
    void inspect(host::StateSnapshot& out) const override {
        out.hasCamera = observed.hasCamera, out.camera = observed.camera, out.lighting = observed.lighting;
        out.stats = observed.stats, out.localLights = observed.localLights, out.cascades = observed.cascades;
    }
    // Drive through the wall, then rewind. Deterministic, for a test.
    host::Input script(unsigned frame) override {
        const auto bit = [](host::Key key) { return 1u << unsigned(key); };
        host::Input input;
        const unsigned at = frame % 900;
        if (at < 60)
            input.held |= bit(host::Key::w);
        if (at == 90)
            input.edges |= bit(host::Key::digit1);
        if (at == 200)
            input.edges |= bit(host::Key::digit2);
        if (at > 420 && at < 560)
            input.held |= bit(host::Key::q);
        if (at == 640)
            input.edges |= bit(host::Key::digit3);
        return input;
    }

    void update(const host::Input& asked, float seconds) override {
        const auto input = input::drive(lines, *host::devices) ? host::Input{} : asked; // No movement while the console has the keyboard.
        input::drive(clock, *host::devices);
        input::drive(before, clock, *host::devices);
        for (const auto& event : host::devices->events())
            looking ^= !lines.open && event.type == input::Event::Type::control && event.control == input::Control(input::Key::i) && event.value.x == 1;
        const float real = seconds; // For the camera, which also moves while the simulation is paused.
        seconds = clock.advance(real);
        if (input.pressed(host::Key::backtick))
            flying = !flying, fly.begin(cameras.shown());
        if (input.pressed(host::Key::digit4))
            shapes = !shapes, world.watch(shapes, shapes);
        if (input.pressed(host::Key::digit5))
            profiler.running() ? profiler.stop() : profiler.start();
        if (input.pressed(host::Key::digit6))
            picture = pipeline->layerAfter(picture);
        profiler.frame();
        const render::Zone zone("Update");
        rewinding = !flying && input.down(host::Key::q) && !past.empty();
        flash = std::max(0.f, flash - 5 * seconds);
        ++frames;
        if (rewinding)
            goBack();
        else
            play(flying ? host::Input{} : input, seconds);

        // Pictures and the camera.
        auto& me = dummies.front();
        if (!rewinding) {
            const vec3 speed = hero.walking();
            const float depth = pond.depth(hero.where());
            const Act pose = mode == Mode::drive ? Act::sit : depth > 1.2f ? (glm::length(vec2(speed.x, speed.z)) > .4f ? Act::swim : Act::tread) : hero.grounded() || hero.airborne() < .12f ? Act::ground : Act::air;
            const auto place = mode == Mode::drive ? seatPose() : standing(hero.where(), heading);
            me.plant(world, place, mode == Mode::walk && pose == Act::ground, seconds);
            me.update(stage, place, glm::length(vec2(speed.x, speed.z)), pose, seconds);
            for (std::size_t i = 1; i < dummies.size(); ++i)
                dummies[i].update(stage, posts[i - 1], 0, Act::ground, seconds);
            if (frames % 2 == 0)
                remember();
        } else {
            for (auto& one : dummies)
                (void)one.doll.show(stage, one.object);
            me.animator.set("pose", int(mode == Mode::drive ? Act::sit : Act::ground)); // Ready for when the simulation continues.
            (void)me.animator.update(seconds);
        }
        props.show(), pictures.show();
        for (unsigned i = 0; i < wheels.size(); ++i)
            (void)stage.move(wheels[i], car->wheel(i).pose.matrix());
        const bool driving = mode == Mode::drive;
        const vec3 hips = me.doll.pose(0).at;
        vec3 look = driving ? world.where(car->body()).at + vec3(0, .9f, 0) : mode == Mode::down ? hips + vec3(0, .35f, 0) : hero.where() + vec3(0, 1.25f, 0);
        if (mode == Mode::walk) // The height follows a dummy that gets up, and stays above the water while swimming.
            look.y = pond.depth(hero.where()) > 0 ? std::max(look.y, pondHigh.y + .45f) : std::min(look.y, hips.y + .45f);
        subject.move(look);
        follow.distance += ((driving ? 7.2f : mode == Mode::down || me.rising() ? 7.2f : 4.2f) - follow.distance) * std::min(1.f, 4 * seconds);
        follow.shoulder += (vec3(driving ? 0 : .62f, mode == Mode::down ? 1.3f : .22f, 0) - follow.shoulder) * std::min(1.f, 4 * seconds);
        follow.recentre = driving ? .9f : 0;
        auto view = follow.update(subject, flying ? vec2(0) : input.look, real);
        if (view.eye.x > pondLow.x && view.eye.x < pondHigh.x && view.eye.z > pondLow.z && view.eye.z < pondHigh.z)
            view.eye.y = std::max(view.eye.y, pondHigh.y + .5f); // Not under water.
        cameras.offer(0, view, {.name = "follow"});
        if (flying) {
            const auto stick = input.move();
            fly.speed = input.down(host::Key::shift) ? 15.f : 5.f;
            cameras.offer(1, fly.update({stick.x, float(input.down(host::Key::e)) - float(input.down(host::Key::q)), stick.y}, input.look, real), {.priority = 1, .leave = .4f, .name = "free flight"});
        }
        cameras.step(real);
        if (const auto report = stage.update(seconds); !report)
            problem = report.message();
        else if (!world.problems().empty())
            problem = world.problems().back();
    }

    void play(const host::Input& input, float seconds) {
        auto& me = dummies.front();
        const bool busy = mode == Mode::walk && me.rising();
        const vec2 stick = busy ? vec2(0) : input.move();
        time += seconds;
        if (input.pressed(host::Key::digit1))
            throwBall();
        if (input.pressed(host::Key::digit2))
            explode(aim().value_or(subject.position + cameras.shown().forward() * 8.f));
        const auto parked = world.where(car->body());
        if (input.pressed(host::Key::e) && mode == Mode::walk && glm::distance(hero.where(), parked.at) < 3.4f) {
            mode = Mode::drive;
            hero.move({}), hero.fly(true), (void)world.layer(hero.body(), On::nobody);
        } else if (input.pressed(host::Key::e) && mode == Mode::drive) {
            mode = Mode::walk;
            heading = headingOf(parked);
            hero.place(parked * vec3(1.6f, -wheelRadius + .1f, 0)), hero.fly(false), (void)world.layer(hero.body(), On::hero);
        }
        car->drive(mode == Mode::drive ? stick.y : 0, mode == Mode::drive ? stick.x : 0, 0, mode == Mode::drive ? float(input.down(host::Key::space)) : 1);
        if (mode == Mode::drive && car->toppled())
            car->right();
        if (mode == Mode::walk) {
            const float depth = pond.depth(hero.exact());
            const bool swims = depth > 1.2f;
            vec3 go = way(stick) * (swims ? swimSpeed : input.down(host::Key::shift) ? runSpeed : walkSpeed);
            hero.fly(swims);
            if (swims)
                go.y = std::clamp(depth - 1.4f, -1.f, 1.f) * 3;
            hero.move(go);
            if (input.pressed(host::Key::space) && !busy)
                hero.jump(1.05f);
            if (glm::length(stick) > .05f) {
                const float turn = std::remainder(std::atan2(go.x, go.z) - heading, glm::two_pi<float>());
                heading += turn * std::min(1.f, 11 * seconds);
            }
            heading += hero.turned();
            brace(me, hero.exact());
        } else
            hero.place((mode == Mode::drive ? parked.at : me.doll.pose(0).at) + vec3(0, -.8f, 0));
        for (std::size_t i = 1; i < dummies.size(); ++i)
            brace(dummies[i], posts[i - 1].at);
        if (input.pressed(host::Key::digit3)) {
            if (mode == Mode::walk)
                drop(me);
            else if (mode == Mode::down && me.down > .3f) {
                physics::Pose post;
                getUp(me, post);
            }
        }

        carSpeed = world.velocity(car->body());
        render::Zone moving("Physics");
        world.update(seconds, [&](float tick) {
            const float cycle = std::fmod(float(world.steps()) * tick, 9.f); // Up, wait, down, wait.
            const float part = cycle < 2.5f ? glm::smoothstep(0.f, 1.f, cycle / 2.5f) : cycle < 4.5f ? 1 : cycle < 7 ? 1 - glm::smoothstep(0.f, 1.f, (cycle - 4.5f) / 2.5f) : 0;
            (void)world.drive(lift, {liftAt + vec3(0, -.05f + (top - .01f) * part, 0)});
        });
        moving.end();
        things.update(seconds);
        // A deceleration beyond that of the brakes throws the driver out of the car.
        if (mode == Mode::drive && glm::distance(carSpeed, world.velocity(car->body())) > 6.5f)
            drop(me, carSpeed * .85f + vec3(0, 3.4f, 0)), inCar = true;
        if (mode == Mode::down && inCar && world.overlap(physics::ball(.9f), {me.doll.pose(0).at}, {.layers = {On::car}}).empty())
            layer(me, On::dummy), inCar = false;
        for (std::size_t i = 0; i < dummies.size(); ++i)
            if (auto& one = dummies[i]; one.falling() && one.doll.rested() && one.down > 1.2f) {
                physics::Pose post;
                getUp(one, i ? posts[i - 1] : post);
            }
    }

    void draw(unsigned width, unsigned height) override {
        const auto shot = cameras.frame(width, height);
        gpu::Lighting light;
        light.clear = vec4(.42f, .58f, .82f, 1);
        light.direction = sunward();
        light.radiance = vec3(3.3f, 2.85f, 2.3f);
        light.exposure *= 1.5f * exposure; // For Low. The other levels use automatic exposure.
        const vec3 ahead = shot.camera.forward;
        auto effects = raster::frame(subject.position + vec3(ahead.x, 0, ahead.z) * 5.f, false, output, *pipeline);
        effects.extent = 13; // Metres that the one sun map of Low covers to each side.
        const render::lights::Light lamp{.position = flashAt, .range = 16, .intensity = vec3(900, 520, 220) * flash * flash, .radius = .3f};
        pipeline->setLights(std::span(&lamp, flash > 0 ? 1u : 0u));
        draws.frame(0);
        if (shapes)
            showShapes(shot.camera);
        if (looking)
            if (const auto way = middle())
                if (const auto hit = stage.pick(*way))
                    stage::draw(draws, stage, *hit, {16, 112});
        before.value("speed", glm::length(mode == Mode::drive ? world.velocity(car->body()) : hero.walking()));
        before.value("awake", world.stats().awake);
        before.value("loose pieces", double(things.loose()));
        auto& shown = before.show(draws, clock.seconds(), {width, height});
        if (profiler.running())
            panel.corner = {float(width) - 510, 40}, panel.draw(shown, profiler);
        lines.draw(shown, {width, height});
        effects.debugDraw = &shown;
        effects.finish.layer = picture;
        write(shot, width, height);
        pipeline->resize(width, height);
        (void)stage.sync(*pipeline);
        pipeline->setHud(hud);
        const render::ViewInput view{.camera = shot.camera, .width = width, .height = height, .time = time, .sampling = render::Sampling::temporal, .shot = shot.number};
        observed.draw(*pipeline, view, light, effects, stage.policy(), raster::level().cascades);
    }
};

std::unique_ptr<host::Game> host::createGame(const gpu::Config& config, const std::filesystem::path& content) {
    return std::make_unique<PhysicsYard>(config, content);
}
