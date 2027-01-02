#pragma once
// Faces and swinging parts of the npm package, called from src/living.ts. living.cpp is optimised for size, like
// cameras.cpp. `object` must be a copy with joints, which the page checks first.
#include "cameras.hpp"

#include <raysynapse/stage/stage.hpp>

#include <array>
#include <optional>
#include <string>
#include <vector>

namespace package {
class Living : public Cameras {
  public:
    Living(raysynapse::stage::Stage& scene, raysynapse::gpu::Effects& look) : Cameras(scene, look), stage(scene) {}

    emscripten::val faceNames(double object) const;
    void faceSet(double object, const std::string& name, float amount, float seconds) { face(object).set(name, amount, seconds); }
    void faceClear(double object, float seconds) { face(object).clear(seconds); }
    float faceAmount(double object, const std::string& name) const { return face(object).amount(name); }
    bool faceHas(double object, const std::string& name) const { return face(object).has(name); }
    void faceLook(double object, float x, float y, float z) { face(object).look({x, y, z}); }
    void faceAhead(double object) { face(object).lookAhead(); }
    bool faceLooks(double object) const { return face(object).looking(); }
    void faceBlink(double object) { face(object).blink(); }
    Address faceMouth() const; // The 15 mouth shape weights that faceSpeak() reads.
    void faceSpeak(double object) { face(object).mouth(shapes); }
    Address faceBlinking(double object) const;
    Address faceGaze(double object) const;
    float faceSpeech(double object) const { return face(object).speech(); }
    void setFaceSpeech(double object, float amount) { face(object).speech(amount); }

    // A custom face setup: draftFace() derives it from the names in the model, the next calls change it and useFace()
    // applies it.
    Address draftFace(double object); // struct FaceSetup.
    void faceExpression(const std::string& name, float blink, float gaze, float speech); // Target of the next keys.
    void faceKeys(unsigned list); // The same for lids, gaze or mouth, in the order of src/living.ts.
    void faceKey(const std::string& shape, float weight);
    void faceJoint(double object, unsigned which, const std::string& name); // Head, neck, eyes and jaw. "" is none.
    void useFace(double object);

    Address swingAt(unsigned count); // struct SwingPart.
    unsigned swing(double object, bool parts); // Uses swingAt() or the parts in the file. Returns the number of chains.
    Address swingWind(double object) const;
    void setSwingWind(double object, float x, float y, float z);
    float swingAir(double object) const;
    void setSwingAir(double object, float perSecond);
    void swingRest(double object);

  protected:
    std::uint64_t owner = 0; // Owner id in every handle of this stage.

  private:
    raysynapse::animation::Face& face(double object) const;
    raysynapse::animation::Swing& swinging(double object) const;
    raysynapse::stage::Object object(double id) const;

    raysynapse::stage::Stage& stage;
    std::array<float, 15> shapes{};
    raysynapse::animation::FaceSetup draft;
    std::vector<raysynapse::animation::ExpressionPart>* keys = nullptr;
    std::vector<raysynapse::animation::SwingPart> parts;
};
} // namespace package
