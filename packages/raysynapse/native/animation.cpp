// The animation module as the npm package calls it: raysynapse/animation/graph.hpp. ../src/animation.ts owns the public API.
// The renderer gives a skeleton as bytes, and the pose goes back to it as numbers.
#include "animation.gen.hpp"
#include "desk.hpp"
#include "skeleton.hpp"

#include <raysynapse/animation/graph.hpp>

#include <algorithm>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using namespace raysynapse::animation;
using namespace emscripten;
using package::Address;
using package::Text;

// What borrows a rig or a graph in C++ keeps it here, because a page never says when it is done.
class Bones {
    static std::shared_ptr<const package::Skeleton> read(Address at, unsigned size) {
        auto out = package::readSkeleton({reinterpret_cast<const std::byte*>(at), size});
        if (!out)
            throw std::invalid_argument("The skeleton is damaged. Take it from Model.skeleton()");
        return std::make_shared<package::Skeleton>(std::move(*out));
    }

  public:
    std::shared_ptr<const package::Skeleton> all;
    Bones(Address at, unsigned size) : all(read(at, size)) {}
};

class Moves {
  public:
    std::shared_ptr<const package::Skeleton> rig;
    std::shared_ptr<const Graph> graph;
    explicit Moves(const Bones& bones) : rig(bones.all), graph(std::make_shared<Graph>(rig->rig, package::given<graph::Description>())) {}
    int parameter(Text name) const { return graph->parameter(name); }
    int layer(Text name) const { return graph->layer(name); }
    int limb(Text name) const { return graph->limb(name); }
    int look(Text name) const { return graph->look(name); }
    Address weights(int layer, Text state, float x, float y, unsigned count) const {
        static std::vector<float> out;
        out.assign(count, 0);
        graph->weights(layer, graph->state(layer, state), {x, y}, out);
        return reinterpret_cast<Address>(out.data());
    }
};

class Actor {
    std::shared_ptr<const package::Skeleton> rig;
    std::shared_ptr<const Graph> graph;
    Animator animator;
    std::vector<double> row;

  public:
    explicit Actor(const Moves& moves) : rig(moves.rig), graph(moves.graph), animator(*graph) {}
    void bind(const Moves& moves, float seconds) {
        animator.bind(*moves.graph, seconds);
        rig = moves.rig, graph = moves.graph;
    }
    void set(int parameter, float value) { animator.set(parameter, value); }
    void trigger(int parameter) { animator.trigger(parameter); }
    void reset(int parameter) { animator.reset(parameter); }
    float get(int parameter) const { return animator.get(parameter); }
    void reverse(bool on) { animator.reverseEvents(on); }
    void reach(int limb, float x, float y, float z, float px, float py, float pz, float weight) { animator.reach(limb, {x, y, z}, {px, py, pz}, weight); }
    void look(int look, float x, float y, float z, float weight) { animator.look(look, {x, y, z}, weight); }
    bool update(double seconds) { return animator.update(seconds); }
    void solve() { animator.solve(); }
    // Events of the last update, the travel of the root, and three numbers a layer.
    Address state() {
        const auto motion = animator.rootMotion();
        row.assign({double(animator.events().size()), motion.translation.x, motion.translation.y, motion.translation.z, motion.yaw});
        for (int i = 0; i < int(graph->layers()); ++i)
            row.insert(row.end(), {double(animator.state(i)), animator.phase(i), double(animator.transitioning(i))});
        return reinterpret_cast<Address>(row.data());
    }
    std::string stateName(int layer) const { return std::string(graph->stateName(layer, animator.state(layer))); }
    val events() const {
        auto out = val::array();
        for (const auto& e : animator.events()) {
            auto one = val::object();
            one.set("name", std::string(e.name)), one.set("layer", e.layer), one.set("state", std::string(graph->stateName(e.layer, e.state)));
            one.set("clip", rig->rig.clips[std::size_t(e.clip)].name), one.set("weight", e.weight), one.set("time", e.time), one.set("at", e.at);
            out.call<void>("push", one);
        }
        return out;
    }
    double dropped() const { return double(animator.droppedEvents()); }
    // Ten floats a joint, as SceneObject.pose takes them.
    Address joints() const {
        static_assert(sizeof(Transform) == 40 && offsetof(Transform, rotation) == 12 && offsetof(glm::quat, w) == 12 && offsetof(Transform, scale) == 28);
        return reinterpret_cast<Address>(animator.locals().data());
    }
    unsigned jointCount() const { return unsigned(animator.locals().size()); }
    Address weights() const { return reinterpret_cast<Address>(animator.weights().data()); }
    unsigned weightCount() const { return unsigned(animator.weights().size()); }
};
} // namespace

EMSCRIPTEN_BINDINGS(animation) {
    package::bindDesk();
    class_<Bones>("Bones").constructor<Address, unsigned>();
#define METHOD(name) .function(#name, &Moves::name)
    class_<Moves>("Moves").constructor<const Bones&>()
        METHOD(parameter) METHOD(layer) METHOD(limb) METHOD(look) METHOD(weights);
#undef METHOD
#define METHOD(name) .function(#name, &Actor::name)
    class_<Actor>("Actor").constructor<const Moves&>()
        METHOD(bind) METHOD(set) METHOD(trigger) METHOD(reset) METHOD(get) METHOD(reverse) METHOD(reach) METHOD(look) METHOD(update) METHOD(solve)
        METHOD(state) METHOD(stateName) METHOD(events) METHOD(dropped) METHOD(joints) METHOD(jointCount) METHOD(weights) METHOD(weightCount);
}
