#include "living.hpp"

#include <cmath>
#include <stdexcept>

namespace package {
using namespace raysynapse;
namespace {
template <class T> Address address(const T& value) { return reinterpret_cast<Address>(&value); }
template <class T> T& have(T* it) {
    if (!it)
        throw std::invalid_argument("This model has no joints");
    return *it;
}
} // namespace

stage::Object Living::object(double id) const { return {std::uint32_t(std::fmod(id, 4294967296.)), std::uint32_t(id / 4294967296.), owner}; }
animation::Face& Living::face(double id) const { return have(stage.face(object(id))); }
animation::Swing& Living::swinging(double id) const { return have(stage.swing(object(id))); }

emscripten::val Living::faceNames(double id) const {
    auto out = emscripten::val::array();
    for (const auto& name : face(id).names())
        out.call<void>("push", name);
    return out;
}
Address Living::faceMouth() const { return address(shapes); }
Address Living::faceBlinking(double id) const { return address(face(id).blinking()); }
Address Living::faceGaze(double id) const { return address(face(id).gaze()); }

Address Living::draftFace(double id) {
    draft = animation::findFace(have(stage.rig(stage.modelOf(object(id)))));
    keys = nullptr;
    return address(draft);
}
void Living::faceExpression(const std::string& name, float blink, float gaze, float speech) {
    auto own = std::ranges::find(draft.expressions, name, &animation::Expression::name);
    if (own == draft.expressions.end())
        own = draft.expressions.insert(own, {.name = name, .shapes = {}});
    own->blink = blink, own->gaze = gaze, own->speech = speech;
    keys = &own->shapes;
    keys->clear();
}
void Living::faceKeys(unsigned list) {
    keys = list == 0  ? &draft.blinkLeft
           : list == 1 ? &draft.blinkRight
           : list < 6  ? &draft.lookLeft[list - 2]
           : list < 10 ? &draft.lookRight[list - 6]
                       : &draft.mouth.at(list - 10);
    keys->clear();
}
void Living::faceKey(const std::string& shape, float weight) { keys->push_back({shape, weight}); }
void Living::faceJoint(double id, unsigned which, const std::string& name) {
    int* const joints[]{&draft.head, &draft.neck, &draft.leftEye, &draft.rightEye, &draft.jaw};
    *joints[which] = name.empty() ? -1 : have(stage.rig(stage.modelOf(object(id)))).bone(name);
}
void Living::useFace(double id) { have(stage.face(object(id), std::move(draft))), draft = {}, keys = nullptr; }

Address Living::swingAt(unsigned count) {
    parts.assign(count, {});
    return reinterpret_cast<Address>(parts.data());
}
unsigned Living::swing(double id, bool given) { return unsigned(have(given ? stage.swing(object(id), parts) : stage.swing(object(id))).chains()); }
Address Living::swingWind(double id) const { return address(swinging(id).wind()); }
void Living::setSwingWind(double id, float x, float y, float z) { swinging(id).wind({x, y, z}); }
float Living::swingAir(double id) const { return swinging(id).air(); }
void Living::setSwingAir(double id, float perSecond) { swinging(id).air(perSecond); }
void Living::swingRest(double id) { swinging(id).rest(); }
} // namespace package
