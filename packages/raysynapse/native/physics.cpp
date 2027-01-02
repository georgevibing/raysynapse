// The physics module as the npm package calls it. ../src/physics.ts owns the public API and checks its inputs.
//
// TypeScript writes the options of a call into the structs that given() holds. See physics.gen.hpp. Bodies and joints
// cross as one double and places as ten floats. What happened and what a question found comes back as a row of doubles.

#include <raysynapse/render/debug-draw.hpp>

#include "physics.gen.hpp"
#include "desk.hpp"
#include "rows.hpp"
#include "sheet.hpp"
#include "skeleton.hpp"

#include <algorithm>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace {
using namespace emscripten;
using namespace raysynapse::physics;
using package::given, package::keep, package::Address, package::Text, package::view, package::bytes, package::array, package::Placed;

package::Row row;

Pose pose(Address place) {
    const Placed at(place);
    return {at.at, at.turn};
}
Address shown(const Pose& at) { return row.start().add(at.at).add(at.turn).at(); }
Address shown(glm::vec3 at) { return row.start().add(at).at(); }
Made made(int material) { return material < 0 ? Made{} : Made(Id(std::uint16_t(material))); }
std::vector<Id> ids(Address from, unsigned count) {
    std::vector<Id> out;
    for (const auto one : view<std::uint32_t>(from, count))
        out.push_back(Id(std::uint16_t(one)));
    return out;
}

// A shape that the script holds. Many bodies can share it.
class Form {
    Shape shape;

  public:
    explicit Form(Shape shape = {}) : shape(std::move(shape)) {}
    const Shape& inside() const { return shape; }
    bool solid() const { return shape.solid(); }
    float volume() const { return shape.volume(); }
    unsigned triangles() const { return shape.triangles(); }
    Address room() const { return row.start().add(shape.minimum()).add(shape.maximum()).at(); }
    Form scaled(float x, float y, float z) const { return Form(shape.scaled({x, y, z})); }
    Form moved(Address place) const { return Form(shape.moved(pose(place))); }
    Form balanced(float x, float y, float z) const { return Form(shape.balanced({x, y, z})); }
};
Form simple(unsigned kind, float a, float b, float c, int material) {
    switch (kind) {
    case 0: return Form(box({a, b, c}, made(material)));
    case 1: return Form(ball(a, made(material)));
    case 2: return Form(capsule(a, b, made(material)));
    default: return Form(cylinder(a, b, made(material)));
    }
}
Form hullOf(Address points, unsigned count, int material) {
    const auto all = view<glm::vec3>(points, count);
    if (all.empty())
        throw std::invalid_argument("Physics: A hull needs points");
    glm::vec3 low(all[0]), high(low);
    for (const auto& point : all)
        low = glm::min(low, point), high = glm::max(high, point);
    const auto size = high - low;
    if (std::min({size.x, size.y, size.z}) < .02f) // As flat as a sheet of paper. See raysynapse/physics/scene.hpp.
        return Form(box(glm::max(size, glm::vec3(.01f)), made(material)).moved({.at = .5f * (low + high)}));
    return Form(hull(all, made(material)));
}
Form meshOf(Address points, unsigned count, Address indices, unsigned corners, Address materials, unsigned faces) {
    const auto each = ids(materials, faces);
    const auto all = view<glm::vec3>(points, count);
    if (indices)
        return Form(mesh(all, view<std::uint32_t>(indices, corners), each));
    // Three points a triangle. Merge equal corners, so that the mesh has shared edges and no ghost collisions between
    // triangles.
    struct Hash {
        std::size_t operator()(const glm::vec3& p) const { return std::hash<float>()(p.x) * 31 * 31 + std::hash<float>()(p.y) * 31 + std::hash<float>()(p.z); }
    };
    std::unordered_map<glm::vec3, std::uint32_t, Hash> seen;
    std::vector<glm::vec3> places;
    std::vector<std::uint32_t> order;
    order.reserve(all.size());
    for (const auto& point : all) {
        const auto [found, fresh] = seen.try_emplace(point, std::uint32_t(places.size()));
        if (fresh)
            places.push_back(point);
        order.push_back(found->second);
    }
    return Form(mesh(places, order, each));
}
Form heightsOf(Address samples, unsigned columns, unsigned rows, float spacing, Address materials, unsigned squares) {
    return Form(heights(view<float>(samples, std::size_t(columns) * rows), columns, rows, spacing, ids(materials, squares)));
}
Form compoundOf(const val& forms, Address places) {
    std::vector<Part> parts;
    const auto count = forms["length"].as<unsigned>();
    for (unsigned i = 0; i < count; ++i)
        parts.push_back({forms[i].as<Form*>(allow_raw_pointers())->inside(), pose(places + i * 40)});
    return Form(compound(parts));
}

class Saved {
    Save save;

  public:
    explicit Saved(Save save) : save(std::move(save)) {}
    const Save& inside() const { return save; }
    val bytes() const { return array(save.bytes()); }
};
Saved savedOf(Address at, unsigned size) { return Saved(Save(bytes(at, size))); }

// What the script asked for by the names of materials and layers. `ids` has the number of each, and `ignores` a bit for
// each layer that this one passes through.
Settings settings(Address materialIds, Address layerIds, Address ignores) {
    auto out = given<Settings>();
    out.materials = given<std::vector<Material>>();
    out.layers = given<std::vector<Layer>>();
    const auto materials = view<std::uint32_t>(materialIds, out.materials.size()), layers = view<std::uint32_t>(layerIds, out.layers.size()),
               through = view<std::uint32_t>(ignores, out.layers.size());
    for (std::size_t i = 0; i < materials.size(); ++i)
        out.materials[i].id = Id(std::uint16_t(materials[i]));
    for (std::size_t i = 0; i < layers.size(); ++i) {
        out.layers[i].id = Id(std::uint16_t(layers[i]));
        for (std::uint16_t bit = 0; bit < 32; ++bit)
            if (through[i] >> bit & 1)
                out.layers[i].ignores.push_back(Id(bit));
    }
    out.threads = 0;
    return out;
}
std::function<Shape(std::uint64_t)> shapes(const val& ask) {
    if (ask.isNull())
        return {};
    return [ask](std::uint64_t tag) {
        const auto form = ask(double(tag));
        return form.isNull() ? Shape{} : form.as<Form*>(allow_raw_pointers())->inside();
    };
}

class Space {
    World world;
    std::vector<New> waiting;

    static void list(const Hit& hit) { row.add(package::pack(hit.body), hit.tag, hit.distance).add(hit.at).add(hit.normal).add(hit.material.value, hit.part); }
    static Address found(const std::optional<Hit>& hit) {
        if (!hit)
            return 0;
        row.start(), list(*hit);
        return row.at();
    }
    static Address keys(std::span<const Body> all) {
        row.start().add(all.size());
        for (const auto body : all)
            row.add(package::pack(body));
        return row.at();
    }

  public:
    Space(Address materials, Address layers, Address ignores) : world(settings(materials, layers, ignores)) {}
    World& inside() { return world; }
    Body body(double key) const { return world.mine(package::unpack<Body>(key)); }
    Joint joint(double key) const { return world.mine(package::unpack<Joint>(key)); }
    Filter filter(double ignored) const {
        auto out = given<Filter>();
        out.ignore = body(ignored);
        return out;
    }
    static BodySettings settingsAt(Address place) {
        auto out = given<BodySettings>();
        const auto at = pose(place);
        out.at = at.at, out.turn = at.turn;
        return out;
    }

    double add(const Form& form, Address place) { return package::pack(world.add(form.inside(), settingsAt(place))); }
    void queue(bool first, const Form& form, Address place) { // For addQueued().
        if (first)
            waiting.clear();
        waiting.push_back({form.inside(), settingsAt(place)});
    }
    Address addQueued() {
        const auto bodies = std::exchange(waiting, {});
        return keys(world.add(bodies));
    }
    bool remove(double key) { return world.remove(body(key)); }
    unsigned removeAll(Address from, unsigned count) {
        std::vector<Body> all;
        for (const auto key : view<double>(from, count))
            all.push_back(body(key));
        return world.remove(all);
    }
    bool alive(double key) const { return world.alive(body(key)); }
    Address where(double key, bool exact) const { return shown(exact ? world.exact(body(key)) : world.where(body(key))); }
    Address state(double key) const { // In the order of `facts` in the script.
        const auto one = body(key);
        return row.start().add(world.motion(one), world.mass(one), world.tag(one), world.awake(one)).add(world.velocity(one)).add(world.spin(one)).add(world.centre(one)).at();
    }
    Address velocityAt(double key, float x, float y, float z) const { return shown(world.velocityAt(body(key), {x, y, z})); }
    Form shape(double key) const { return Form(world.shape(body(key))); }

    bool place(double key, Address place) { return world.place(body(key), pose(place)); }
    bool drive(double key, Address place) { return world.drive(body(key), pose(place)); }
    // The next three act on the centre of its mass, or `there`.
    bool push(double key, float x, float y, float z, bool there, float a, float b, float c) { return there ? world.push(body(key), {x, y, z}, {a, b, c}) : world.push(body(key), {x, y, z}); }
    bool force(double key, float x, float y, float z, bool there, float a, float b, float c) { return there ? world.force(body(key), {x, y, z}, {a, b, c}) : world.force(body(key), {x, y, z}); }
    bool torque(double key, float x, float y, float z) { return world.torque(body(key), {x, y, z}); }
    bool velocity(double key, float x, float y, float z) { return world.velocity(body(key), {x, y, z}); }
    bool spin(double key, float x, float y, float z) { return world.spin(body(key), {x, y, z}); }
    bool belt(double key, float x, float y, float z) { return world.belt(body(key), {x, y, z}); }
    bool weight(double key, float factor) { return world.gravity(body(key), factor); }
    bool layer(double key, unsigned id) { return world.layer(body(key), Id(std::uint16_t(id))); }
    bool material(double key, unsigned id) { return world.material(body(key), Id(std::uint16_t(id))); }
    bool motion(double key, unsigned motion) { return world.motion(body(key), Motion(motion)); }
    bool reshape(double key, const Form& form) { return world.shape(body(key), form.inside()); }
    bool wake(double key) { return world.wake(body(key)); }
    bool sleep(double key) { return world.sleep(body(key)); }
    bool ignore(double a, double b, bool on) { return world.ignore(body(a), body(b), on); }
    void wakeAll(float x, float y, float z, float a, float b, float c) { world.wake({x, y, z}, {a, b, c}); }
    unsigned blast(float x, float y, float z, float radius, float impulse, double ignored) { return world.blast({x, y, z}, radius, impulse, filter(ignored)); }
    void setGravity(float x, float y, float z) { world.gravity({x, y, z}); }
    Address gravity() const { return shown(world.gravity()); }
    void shift(float x, float y, float z) { world.shift({x, y, z}); }
    Address origin() const { return shown(world.origin()); }

    unsigned update(float seconds, const val& each) {
        if (each.isNull())
            return world.update(seconds);
        return world.update(seconds, [&](float tick) { each(tick); });
    }
    void step() { world.step(); }
    float tick() const { return world.tick(); }
    double steps() const { return double(world.steps()); }

    Saved save() const { return Saved(world.save()); }
    bool load(const Saved& saved, const val& shape) { return world.load(saved.inside(), shapes(shape)); }
    Address bodies() const { return keys(world.bodies()); }

    Address moved() const {
        row.start().add(world.moved().size());
        for (const auto& one : world.moved())
            row.add(package::pack(one.body)).add(one.pose.at).add(one.pose.turn).add(one.placed);
        return row.at();
    }
    Address contacts() const {
        row.start().add(world.contacts().size());
        for (const auto& one : world.contacts())
            row.add(one.type, package::pack(one.a), package::pack(one.b), one.tagA, one.tagB, one.materialA.value, one.materialB.value).add(one.at).add(one.normal).add(one.speed, one.slide, one.impulse);
        return row.at();
    }
    Address visits() const {
        row.start().add(world.visits().size());
        for (const auto& one : world.visits())
            row.add(package::pack(one.trigger), package::pack(one.body), one.entered);
        return row.at();
    }
    Address broken() const {
        row.start().add(world.broken().size());
        for (const auto one : world.broken())
            row.add(package::pack(one));
        return row.at();
    }
    Address near(double key, bool inside) const { return keys(inside ? world.inside(body(key)) : world.touching(body(key))); }

    // The next four ask for given<Filter>().
    Address ray(float x, float y, float z, float a, float b, float c, double ignored) const { return found(world.ray({x, y, z}, {a, b, c}, filter(ignored))); }
    Address through(float x, float y, float z, float a, float b, float c, double ignored) const {
        const auto all = world.through({x, y, z}, {a, b, c}, filter(ignored));
        row.start().add(all.size());
        for (const auto& hit : all)
            list(hit);
        return row.at();
    }
    Address sweep(const Form& form, Address from, float a, float b, float c, double ignored) const { return found(world.sweep(form.inside(), pose(from), {a, b, c}, filter(ignored))); }
    Address overlap(const Form& form, Address place, double ignored) const { return keys(world.overlap(form.inside(), pose(place), filter(ignored))); }

    double join(unsigned kind, double a, double b) { // In the order of `joints` in the script.
        const auto one = body(a), other = body(b);
        const auto& how = given<JointSettings>();
        switch (kind) {
        case 0: return package::pack(world.join(one, other, Weld{}, how));
        case 1: return package::pack(world.join(one, other, given<Pin>(), how));
        case 2: return package::pack(world.join(one, other, given<Hinge>(), how));
        case 3: return package::pack(world.join(one, other, given<Slider>(), how));
        case 4: return package::pack(world.join(one, other, given<Rope>(), how));
        default: return package::pack(world.join(one, other, given<Limb>(), how));
        }
    }
    bool part(double key) { return world.remove(joint(key)); }
    bool joined(double key) const { return world.alive(joint(key)); }
    double jointTag(double key) const { return double(world.tag(joint(key))); }
    float value(double key) const { return world.value(joint(key)); }
    bool motor(double key, float speed, float most) { return world.motor(joint(key), speed, most); }
    // The next two ask for given<Spring>().
    bool aim(double key, float value, float most) { return world.aim(joint(key), value, most, given<Spring>()); }
    bool hold(double key, float x, float y, float z, float w, float most) { return world.aim(joint(key), glm::quat(w, x, y, z), most, given<Spring>()); }

    void watch(bool contacts, bool questions) { world.watch(contacts, questions); }
    Address draw(double chosen) const { return package::sheet.draw([&](auto& draws) { world.draw(draws, picture(chosen)); }); }
    Picture picture(double chosen = 0) const {
        auto out = given<Picture>();
        out.chosen = body(chosen);
        return out;
    }
    Address stats() const { return keep(world.stats()); }
    unsigned problems() const { return unsigned(world.problems().size()); }
    std::string problem(unsigned index) const { return index < world.problems().size() ? world.problems()[index] : std::string(); }
};

class Walker {
    Character character;

  public:
    Walker(Space& space, float x, float y, float z) : character(space.inside(), at(x, y, z)) {}
    static CharacterSettings at(float x, float y, float z) {
        auto out = given<CharacterSettings>();
        out.at = {x, y, z};
        return out;
    }
    void move(float x, float y, float z) { character.move({x, y, z}); }
    void jump(float height) { character.jump(height); }
    void cut() { character.cut(); }
    void crouch(bool on) { character.crouch(on); }
    void fly(bool on) { character.fly(on); }
    void push(float x, float y, float z) { character.push({x, y, z}); }
    void place(float x, float y, float z) { character.place({x, y, z}); }
    void change() { character.settings(given<CharacterSettings>()); }
    Address state() const { // In the order of `walk` in the script.
        const auto& ground = character.ground();
        return row.start().add(character.where()).add(character.exact()).add(character.velocity()).add(character.walking())
            .add(character.grounded(), character.airborne(), character.jumped(), character.landed(), character.turned(), character.crouched(), character.height(), package::pack(character.body()))
            .add(package::pack(ground.body)).add(ground.at).add(ground.normal).add(ground.material.value, ground.steep).at();
    }
    Address draw() const { return package::sheet.draw([&](auto& draws) { character.draw(draws, given<Picture>()); }); }
};

class Car {
    Vehicle vehicle;

  public:
    Car(Space& space, double body) : vehicle(space.inside(), space.body(body), given<VehicleSettings>()) {}
    void drive(float throttle, float steer, float brake, float handbrake) { vehicle.drive(throttle, steer, brake, handbrake); }
    void shift(int gear) { vehicle.gear(gear); }
    void automatic() { vehicle.gear(std::nullopt); }
    void right() { vehicle.right(); }
    void change() { vehicle.settings(given<VehicleSettings>()); }
    Address state() const { return row.start().add(vehicle.speed(), vehicle.turns(), vehicle.gear(), vehicle.throttle(), vehicle.grounded(), vehicle.toppled()).at(); }
    Address wheels() const {
        row.start().add(vehicle.wheels());
        for (unsigned i = 0; i < vehicle.wheels(); ++i) {
            const auto one = vehicle.wheel(i);
            row.add(one.pose.at).add(one.pose.turn).add(one.touches).add(one.at).add(one.normal).add(package::pack(one.ground), one.material.value, one.slip, one.slide, one.load, one.spin);
        }
        return row.at();
    }
    Address draw() const { return package::sheet.draw([&](auto& draws) { vehicle.draw(draws, given<Picture>()); }); }
};

// The pieces of a thing, shared by all that are made of them.
class Crack {
    Cracks cracks;

  public:
    Crack(const val& forms, Address places, Address held, float gap, Address bonds, unsigned count) {
        std::vector<Piece> pieces;
        const auto size = forms["length"].as<unsigned>();
        for (unsigned i = 0; i < size; ++i)
            pieces.push_back({forms[i].as<Form*>(allow_raw_pointers())->inside(), pose(places + i * 40), view<std::uint32_t>(held, size)[i] != 0});
        if (!bonds) {
            cracks = Cracks(pieces, gap);
            return;
        }
        std::vector<Bond> own;
        for (unsigned i = 0; i < count; ++i) {
            const auto n = view<double>(bonds, std::size_t(count) * 6).subspan(i * std::size_t(6), 6);
            own.push_back({std::uint32_t(n[0]), std::uint32_t(n[1]), {n[2], n[3], n[4]}, float(n[5])});
        }
        cracks = Cracks(pieces, own);
    }
    const Cracks& inside() const { return cracks; }
    unsigned pieces() const { return unsigned(cracks.pieces().size()); }
    Address bonds() const {
        row.start().add(cracks.bonds().size());
        for (const auto& bond : cracks.bonds())
            row.add(bond.a, bond.b).add(bond.at).add(bond.strength);
        return row.at();
    }
    Form whole() const { return Form(cracks.whole()); }
};

class Fragile {
    Space& space;
    Breakables things;
    static Thing thing(double key) { return package::unpack<Thing>(key); }

  public:
    Fragile(Space& space, unsigned most) : space(space), things(space.inside(), most) {}
    double add(const Crack& cracks, Address place) { return package::pack(things.add(cracks.inside(), given<BreakSettings>(), Space::settingsAt(place))); }
    bool remove(double key) { return things.remove(thing(key)); }
    void update(float seconds) { things.update(seconds); }
    bool hit(double body, float x, float y, float z, float a, float b, float c) { return things.hit(space.body(body), {x, y, z}, {a, b, c}); }
    unsigned blast(float x, float y, float z, float radius, float impulse, double ignored) { return things.blast({x, y, z}, radius, impulse, space.filter(ignored)); }
    Address broke() const {
        row.start().add(things.broke().size());
        for (const auto& one : things.broke())
            row.add(package::pack(one.thing), one.tag, one.material.value).add(one.at).add(one.impulse, one.pieces, one.first);
        return row.at();
    }
    bool alive(double key) const { return things.alive(thing(key)); }
    bool whole(double key) const { return things.whole(thing(key)); }
    double body(double key, unsigned piece) const { return package::pack(things.body(thing(key), piece)); }
    Address where(double key, unsigned piece) const {
        const auto at = things.where(thing(key), piece);
        return row.start().add(at.at).add(at.turn).add(things.size(thing(key), piece)).at();
    }
    Address part(double body) const {
        const auto one = things.part(space.body(body));
        row.start().add(package::pack(one.thing), one.pieces.size());
        for (const auto piece : one.pieces)
            row.add(piece);
        return row.at();
    }
    unsigned loose() const { return things.loose(); }
    val save() const { return array(things.save()); }
    bool load(const Saved& saved, Address at, unsigned size, const val& shape) { return things.load(saved.inside(), bytes(at, size), shapes(shape)); }
    void know(const Crack& cracks) { things.know(cracks.inside()); }
    Address draw() const { return package::sheet.draw([&](auto& draws) { things.draw(draws, given<Picture>()); }); }
};

class Pool {
    Water water;
    static WaterSettings settings(const val& waves) {
        auto out = given<WaterSettings>();
        if (!waves.isNull())
            out.waves = [waves](glm::vec2 at, double seconds) { return waves(at.x, at.y, seconds).as<float>(); };
        return out;
    }

  public:
    Pool(Space& space, const val& waves) : water(space.inside(), settings(waves)) {}
    void level(float height) { water.level(height); }
    void flow(float x, float y, float z) { water.flow({x, y, z}); }
    float surface(float x, float y, float z) const { return water.surface({x, y, z}); }
    float depth(float x, float y, float z) const { return water.depth({x, y, z}); }
    double seconds() const { return water.seconds(); }
    Address splashes() const {
        row.start().add(water.splashes().size());
        for (const auto& one : water.splashes())
            row.add(package::pack(one.body), one.tag).add(one.at).add(one.speed, one.entered);
        return row.at();
    }
    Address inside() const {
        const auto all = water.inside();
        row.start().add(all.size());
        for (const auto body : all)
            row.add(package::pack(body));
        return row.at();
    }
    Address draw() const { return package::sheet.draw([&](auto& draws) { water.draw(draws, given<Picture>()); }); }
};

// The joints and clips of a model of the renderer, and the parts of its ragdoll.
class Bones {
    package::Skeleton all;
    static package::Skeleton read(Address at, unsigned size) {
        auto out = package::readSkeleton(bytes(at, size));
        if (!out)
            throw std::invalid_argument("Physics: The skeleton is damaged. Take it from Model.skeleton()");
        return std::move(*out);
    }

  public:
    Bones(Address at, unsigned size) : all(read(at, size)) {}
    const raysynapse::animation::Rig& rig() const { return all.rig; }
    unsigned bones() const { return unsigned(all.rig.bones.size()); }
    unsigned morphs() const { return unsigned(all.rig.morphs.size()); }
    unsigned parts() const { // Into the list that the next ragdoll takes.
        auto& list = given<std::vector<RagdollPart>>();
        list = partsOf(all.rig, all.limbs);
        return unsigned(list.size());
    }
};
Address partAt(unsigned index) { return package::address(given<std::vector<RagdollPart>>().at(index)); }

class Doll {
    Space& space;
    const Bones& bones;
    Ragdoll ragdoll;
    static RagdollSettings settings(const Space& space, double owner) {
        auto out = given<RagdollSettings>();
        out.owner = space.body(owner);
        return out;
    }
    static glm::mat4 matrix(Address place) {
        const Placed at(place);
        return Pose{at.at, at.turn}.matrix(at.scale);
    }

  public:
    Doll(Space& space, const Bones& bones, Address place, double owner)
        : space(space), bones(bones), ragdoll(space.inside(), bones.rig(), given<std::vector<RagdollPart>>(), matrix(place), settings(space, owner)) {}
    bool play(int clip, bool loop, float fade) { return ragdoll.animation().play(clip, loop, fade); }
    bool seek(double seconds) { return ragdoll.animation().seek(seconds); }
    bool pose(Address locals, unsigned size, Address weights, unsigned count) {
        using raysynapse::animation::Transform;
        static_assert(sizeof(Transform) == 40);
        if (size != bones.bones() * 10 || (count && count != bones.morphs()))
            return false;
        return ragdoll.animation().drive(view<Transform>(locals, bones.bones()), view<float>(weights, count));
    }
    void place(Address place) { ragdoll.place(matrix(place)); }
    void limp(float muscles, float seconds) { ragdoll.limp(muscles, seconds); }
    bool hit(double body, float x, float y, float z, float a, float b, float c, float seconds) { return ragdoll.hit(space.body(body), {x, y, z}, {a, b, c}, seconds); }
    void push(float x, float y, float z) { ragdoll.push({x, y, z}); }
    Address rise(float seconds) { return shown(ragdoll.rise(seconds)); }
    void update(float seconds) { ragdoll.update(seconds); }
    Address state() { // In the order of `lies` in the script.
        const auto at = doll_detail::poseOf(ragdoll.where());
        return row.start().add(ragdoll.state(), ragdoll.muscles(), ragdoll.rested(), ragdoll.faceUp()).add(at.at).add(at.turn)
            .add(doll_detail::scaleOf(ragdoll.where()), ragdoll.animation().clip(), ragdoll.animation().time(), ragdoll.animation().finished()).at();
    }
    Address locals() const { return package::address(ragdoll.locals().front()); }
    Address weights() const { return reinterpret_cast<Address>(ragdoll.weights().data()); }
    Address bodies() const {
        row.start().add(ragdoll.parts().size());
        for (std::size_t i = 0; i < ragdoll.parts().size(); ++i)
            row.add(package::pack(ragdoll.body(i)));
        return row.at();
    }
    int part(double body) const { return ragdoll.part(space.body(body)); }
    val save() const { return array(ragdoll.save()); }
    bool load(Address at, unsigned size) { return ragdoll.load(bytes(at, size)); }
};
} // namespace

EMSCRIPTEN_BINDINGS(raysynapse_physics) {
    package::bindDesk();
    function("simple", &simple);
    function("hull", &hullOf);
    function("mesh", &meshOf);
    function("heights", &heightsOf);
    function("compound", &compoundOf);
    function("saved", &savedOf);
    function("partAt", &partAt);
    function("sheetWords", +[](unsigned index) { return package::sheet.words(index); });
#define METHOD(name) .function(#name, &Form::name)
    class_<Form>("Form") METHOD(solid) METHOD(volume) METHOD(triangles) METHOD(room) METHOD(scaled) METHOD(moved) METHOD(balanced);
#undef METHOD
#define METHOD(name) .function(#name, &Space::name)
    class_<Space>("Space").constructor<Address, Address, Address>()
        METHOD(add) METHOD(queue) METHOD(addQueued) METHOD(remove) METHOD(removeAll) METHOD(alive) METHOD(where) METHOD(state) METHOD(velocityAt) METHOD(shape)
        METHOD(place) METHOD(drive) METHOD(push) METHOD(force) METHOD(torque) METHOD(velocity) METHOD(spin) METHOD(belt) METHOD(weight) METHOD(layer) METHOD(material) METHOD(motion)
        METHOD(reshape) METHOD(wake) METHOD(sleep) METHOD(ignore) METHOD(wakeAll) METHOD(blast) METHOD(setGravity) METHOD(gravity) METHOD(shift) METHOD(origin)
        METHOD(update) METHOD(step) METHOD(tick) METHOD(steps) METHOD(save) METHOD(load) METHOD(bodies) METHOD(moved) METHOD(contacts) METHOD(visits) METHOD(broken) METHOD(near)
        METHOD(ray) METHOD(through) METHOD(sweep) METHOD(overlap) METHOD(join) METHOD(part) METHOD(joined) METHOD(jointTag) METHOD(value) METHOD(motor) METHOD(aim) METHOD(hold)
        METHOD(watch) METHOD(draw) METHOD(stats) METHOD(problems) METHOD(problem);
#undef METHOD
#define METHOD(name) .function(#name, &Walker::name)
    class_<Walker>("Walker").constructor<Space&, float, float, float>()
        METHOD(move) METHOD(jump) METHOD(cut) METHOD(crouch) METHOD(fly) METHOD(push) METHOD(place) METHOD(change) METHOD(state) METHOD(draw);
#undef METHOD
#define METHOD(name) .function(#name, &Car::name)
    class_<Car>("Car").constructor<Space&, double>()
        METHOD(drive) METHOD(shift) METHOD(automatic) METHOD(right) METHOD(change) METHOD(state) METHOD(wheels) METHOD(draw);
#undef METHOD
#define METHOD(name) .function(#name, &Crack::name)
    class_<Crack>("Crack").constructor<const val&, Address, Address, float, Address, unsigned>()
        METHOD(pieces) METHOD(bonds) METHOD(whole);
#undef METHOD
#define METHOD(name) .function(#name, &Fragile::name)
    class_<Fragile>("Fragile").constructor<Space&, unsigned>()
        METHOD(add) METHOD(remove) METHOD(update) METHOD(hit) METHOD(blast) METHOD(broke) METHOD(alive) METHOD(whole) METHOD(body) METHOD(where) METHOD(part) METHOD(loose) METHOD(save) METHOD(load) METHOD(know) METHOD(draw);
#undef METHOD
#define METHOD(name) .function(#name, &Pool::name)
    class_<Pool>("Pool").constructor<Space&, const val&>()
        METHOD(level) METHOD(flow) METHOD(surface) METHOD(depth) METHOD(seconds) METHOD(splashes) METHOD(inside) METHOD(draw);
#undef METHOD
#define METHOD(name) .function(#name, &Bones::name)
    class_<Bones>("Bones").constructor<Address, unsigned>()
        METHOD(bones) METHOD(morphs) METHOD(parts);
#undef METHOD
#define METHOD(name) .function(#name, &Doll::name)
    class_<Doll>("Doll").constructor<Space&, const Bones&, Address, double>()
        METHOD(play) METHOD(seek) METHOD(pose) METHOD(place) METHOD(limp) METHOD(hit) METHOD(push) METHOD(rise) METHOD(update) METHOD(state) METHOD(locals) METHOD(weights) METHOD(bodies) METHOD(part) METHOD(save) METHOD(load);
#undef METHOD
    class_<Saved>("Saved").function("bytes", &Saved::bytes);
}
