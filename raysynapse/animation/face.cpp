#include "face.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <utility>

namespace raysynapse::animation {
namespace {
enum Way { inward, outward, upward, downward }; // Of FaceSetup::range and the lists beside it.

bool finite(const glm::vec3& v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}
glm::quat turnOf(const glm::mat4& m) {
    const glm::vec3 x = glm::normalize(glm::vec3(m[0]));
    const glm::vec3 y = glm::normalize(glm::vec3(m[1]) - x * glm::dot(x, glm::vec3(m[1])));
    const glm::quat q = glm::normalize(glm::quat_cast(glm::mat3(x, y, glm::cross(x, y))));
    return std::isfinite(q.w + q.x + q.y + q.z) ? q : glm::quat(1, 0, 0, 0);
}
float ease(float t) {
    t = glm::clamp(t, 0.f, 1.f);
    return t * t * (3 - 2 * t);
}
std::vector<glm::mat4> restWorld(const Rig& rig) {
    std::vector<glm::mat4> world(rig.bones.size());
    for (std::size_t i = 0; i < world.size(); ++i) {
        const auto& t = rig.bones[i].rest;
        const int parent = rig.bones[i].parent;
        glm::mat4 local = glm::mat4_cast(glm::normalize(t.rotation));
        for (int c = 0; c < 3; ++c)
            local[c] *= t.scale[c];
        local[3] = glm::vec4(t.translation, 1);
        world[i] = parent < 0 ? local : world[std::size_t(parent)] * local;
    }
    return world;
}
[[noreturn]] void refuse(const std::string& why) {
    throw std::invalid_argument("Face: " + why);
}

// A normalized name: small letters and digits only, and its side. "eyeBlink_L", "EyeBlinkLeft" and "left eye blink"
// are the same.
struct Plain {
    std::string text;
    int side = 0; // 1 is left, 2 is right.
};
Plain plain(std::string_view name) {
    if (const auto at = name.find_last_of(":|"); at != std::string_view::npos)
        name.remove_prefix(at + 1);
    Plain out;
    std::string words; // One space where the spelling has a mark.
    for (const char c : name) {
        const bool letter = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'), big = c >= 'A' && c <= 'Z';
        if (letter || big)
            words += big ? char(c - 'A' + 'a') : c;
        else if (!words.empty() && words.back() != ' ')
            words += ' ';
    }
    while (!words.empty() && words.back() == ' ')
        words.pop_back();
    const auto cut = [&](std::string_view end, int side) {
        if (out.side || words.size() <= end.size() || !words.ends_with(end))
            return;
        words.resize(words.size() - end.size());
        out.side = side;
    };
    const auto cutFront = [&](std::string_view start, int side) {
        if (out.side || words.size() <= start.size() || !words.starts_with(start))
            return;
        words.erase(0, start.size());
        out.side = side;
    };
    cut(" l", 1), cut(" r", 2), cut("left", 1), cut("right", 2);
    cutFront("l ", 1), cutFront("r ", 2), cutFront("left", 1), cutFront("right", 2);
    // Names such as J_Bip_L_FaceEye carry it in the middle.
    if (const auto at = words.find(" l "); !out.side && at != std::string::npos)
        words.erase(at, 2), out.side = 1;
    if (const auto at = words.find(" r "); !out.side && at != std::string::npos)
        words.erase(at, 2), out.side = 2;
    for (const char c : words)
        if (c != ' ')
            out.text += c;
    return out;
}
bool anyOf(std::string_view text, std::initializer_list<std::string_view> names) {
    return std::ranges::find(names, text) != names.end();
}
// The 15 mouth shapes as combinations of ARKit shape keys.
struct Move {
    std::string_view key;
    std::array<float, 15> of; // sil PP FF TH DD kk CH SS nn RR aa E ih oh ou
};
constexpr std::array<Move, 13> ARKIT{{
    {"jawopen", {0, 0, .05f, .14f, .13f, .17f, .1f, .04f, .12f, .13f, .5f, .3f, .2f, .36f, .16f}},
    {"mouthclose", {0, .04f, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}},
    {"mouthfunnel", {0, 0, 0, 0, 0, 0, .5f, 0, 0, .4f, 0, 0, 0, .5f, .35f}},
    {"mouthpucker", {0, 0, 0, 0, 0, 0, .2f, 0, 0, .25f, 0, 0, 0, .25f, .75f}},
    {"mouthpress", {0, .35f, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}},
    {"mouthrolllower", {0, .3f, .55f, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}},
    {"mouthrollupper", {0, .25f, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}},
    {"mouthupperup", {0, 0, .3f, .1f, .1f, .08f, .12f, .18f, .08f, .04f, .1f, .13f, .13f, 0, 0}},
    {"mouthlowerdown", {0, 0, 0, .14f, .14f, .1f, .12f, .24f, .12f, .06f, .12f, .14f, .14f, .04f, 0}},
    {"mouthstretch", {0, 0, 0, .05f, .07f, .05f, 0, .22f, .06f, 0, .05f, .16f, .22f, 0, 0}},
    {"mouthsmile", {0, 0, 0, 0, .04f, 0, 0, .1f, .04f, 0, 0, .12f, .15f, 0, 0}},
    {"mouthshrugupper", {0, .1f, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}},
    {"tongueout", {0, 0, 0, .25f, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}},
}};
// The same for the five vowels of a VRM avatar.
constexpr std::array<Move, 5> VOWELS{{
    {"aa", {0, 0, 0, .15f, .1f, .2f, 0, 0, .08f, 0, .9f, .15f, 0, 0, 0}},
    {"ih", {0, 0, .15f, .1f, .2f, 0, 0, .35f, .14f, 0, 0, 0, .85f, 0, 0}},
    {"ou", {0, 0, 0, 0, 0, 0, .4f, 0, 0, .35f, 0, 0, 0, 0, .85f}},
    {"ee", {0, 0, 0, 0, 0, .05f, 0, .05f, 0, 0, 0, .75f, 0, 0, 0}},
    {"oh", {0, 0, 0, 0, 0, 0, 0, 0, 0, .05f, 0, 0, 0, .85f, 0}},
}};
// The names of the 15 shapes. Not a local of findFace: MSVC gives a lambda a second copy of a constexpr local, and
// iterators of two copies cannot be subtracted.
constexpr std::array<std::string_view, 15> SHAPES{"sil", "pp", "ff", "th", "dd", "kk", "ch", "ss", "nn", "rr", "aa", "e", "ih", "oh", "ou"};
// Opening of the jaw joint where no shape key opens the mouth. 1 is the widest.
constexpr std::array<float, 15> JAW{0, 0, .1f, .28f, .26f, .34f, .2f, .08f, .24f, .26f, 1, .6f, .4f, .72f, .32f};
} // namespace

FaceSetup findFace(const Rig& rig) {
    FaceSetup out;
    out.expressions = rig.face.expressions;
    if (rig.face.ranged)
        out.range = rig.face.gaze;

    const auto joint = [&](std::string_view role) {
        for (const auto& [name, bone] : rig.face.joints)
            if (name == role && bone < rig.bones.size())
                return int(bone);
        return -1;
    };
    out.head = joint("head"), out.neck = joint("neck"), out.jaw = joint("jaw");
    out.leftEye = joint("leftEye"), out.rightEye = joint("rightEye");
    int headLike = -1;
    for (std::size_t i = 0; i < rig.bones.size(); ++i) {
        const auto name = plain(rig.bones[i].name);
        const int id = int(i);
        if (out.head < 0 && !name.side && name.text == "head")
            out.head = id;
        if (headLike < 0 && !name.side && name.text.ends_with("head"))
            headLike = id;
        if (out.jaw < 0 && !name.side && (name.text.ends_with("jaw") || name.text.ends_with("jawroot")))
            out.jaw = id;
        if (name.side && (anyOf(name.text, {"eye", "eyeball", "eyes"}) || name.text.ends_with("faceeye") || name.text.ends_with("baseeye")))
            if (int& eye = name.side == 1 ? out.leftEye : out.rightEye; eye < 0)
                eye = id;
    }
    if (out.head < 0)
        out.head = headLike;
    if (out.neck < 0 && out.head >= 0)
        if (const int above = rig.bones[std::size_t(out.head)].parent; above >= 0 && plain(rig.bones[std::size_t(above)].name).text.find("neck") != std::string::npos)
            out.neck = above;

    // The line between the eyes tells which way the face looks. Most models look along +Z, older avatars along -Z.
    if (out.leftEye >= 0 && out.rightEye >= 0) {
        const auto world = restWorld(rig);
        const glm::vec3 across = glm::vec3(world[std::size_t(out.leftEye)][3]) - glm::vec3(world[std::size_t(out.rightEye)][3]);
        const glm::vec3 way = glm::cross(across, out.up);
        if (std::abs(way.x) > 4 * std::abs(way.z))
            out.forward = {way.x > 0 ? 1.f : -1.f, 0, 0};
        else if (std::abs(way.z) > 4 * std::abs(way.x))
            out.forward = {0, 0, way.z > 0 ? 1.f : -1.f};
        else if (glm::dot(way, way) > 1e-12f)
            out.forward = glm::normalize(way);
    }

    const auto parts = [&](std::string_view name) -> std::vector<ExpressionPart> {
        for (const auto& one : rig.face.expressions)
            if (one.name == name)
                return one.shapes;
        return {};
    };
    // The shape keys once each, although several meshes may have one of the same name.
    std::vector<std::pair<Plain, std::string_view>> keys;
    for (const auto& morph : rig.morphs)
        if (std::ranges::none_of(keys, [&](const auto& k) { return k.second == morph.name; }))
            keys.emplace_back(plain(morph.name), morph.name);
    const auto add = [&](std::vector<ExpressionPart>& to, std::string_view text, int side, float weight = 1) {
        for (const auto& [name, raw] : keys)
            if (name.text == text && name.side == side) {
                to.push_back({std::string(raw), weight});
                return true;
            }
        return false;
    };

    out.blinkLeft = parts("blinkLeft"), out.blinkRight = parts("blinkRight");
    if (out.blinkLeft.empty() || out.blinkRight.empty()) {
        out.blinkRight.clear(); // One key for both eyes counts once.
        out.blinkLeft = parts("blink");
        for (const auto name : {"eyeblink", "blink", "eyeclose", "eyeclosed", "eyesclosed", "eyesclose"}) {
            if (!out.blinkLeft.empty())
                break;
            if (add(out.blinkLeft, name, 1))
                (void)add(out.blinkRight, name, 2);
            else
                (void)add(out.blinkLeft, name, 0);
        }
    }
    const auto lookUp = parts("lookUp"), lookDown = parts("lookDown"), toLeft = parts("lookLeft"), toRight = parts("lookRight");
    if (!lookUp.empty() || !lookDown.empty() || !toLeft.empty() || !toRight.empty()) {
        out.lookLeft = {toRight, toLeft, lookUp, lookDown}; // They move both eyes, so one of them is enough.
    } else {
        constexpr std::array<std::string_view, 4> ways{"eyelookin", "eyelookout", "eyelookup", "eyelookdown"};
        for (std::size_t i = 0; i < 4; ++i)
            (void)add(out.lookLeft[i], ways[i], 1), (void)add(out.lookRight[i], ways[i], 2);
    }

    // The mouth, in order of preference: its own shapes, ARKit's, the vowels of an avatar, the jaw joint.
    std::size_t found = 0;
    for (std::size_t i = 1; i < 15; ++i) {
        const std::string name(SHAPES[i]);
        bool has = add(out.mouth[i], "viseme" + name, 0) || add(out.mouth[i], "v" + name, 0) || add(out.mouth[i], "vrcv" + name, 0);
        if (!has && i >= 12) // Some tools write i, o and u.
            has = add(out.mouth[i], std::string("viseme") + "iou"[i - 12], 0);
        found += has;
    }
    if (found >= 8)
        return out;
    const auto few = std::exchange(out.mouth, {});
    const auto from = [&](std::span<const Move> moves, const auto& place) {
        bool any = false;
        for (const auto& move : moves)
            for (std::size_t i = 0; i < 15; ++i)
                if (move.of[i] > 0)
                    any |= place(out.mouth[i], move.key, move.of[i]);
        return any;
    };
    std::vector<ExpressionPart> jaw;
    if (add(jaw, "jawopen", 0)) {
        (void)from(ARKIT, [&](auto& to, std::string_view key, float weight) {
            const bool left = add(to, key, 1, weight), right = add(to, key, 2, weight);
            return left || right || add(to, key, 0, weight);
        });
        return out;
    }
    const bool vowels = from(VOWELS, [&](auto& to, std::string_view key, float weight) {
        auto vowel = parts(key);
        if (vowel.empty()) // Some models have shapes for speech, but only for the vowels.
            vowel = few[std::size_t(std::ranges::find(SHAPES, key == "ee" ? "e" : key) - SHAPES.begin())];
        for (const auto& part : vowel)
            to.push_back({part.shape, part.weight * weight});
        return !vowel.empty();
    });
    // And some have one that opens the mouth.
    if (!vowels && out.jaw < 0)
        for (std::size_t i = 1; i < 15; ++i)
            if (JAW[i] > 0)
                (void)(add(out.mouth[i], "mouthopen", 0, JAW[i]) || add(out.mouth[i], "openmouth", 0, JAW[i]));
    return out;
}

Face::Keys Face::keys(const Rig& rig, const std::vector<ExpressionPart>& parts) const {
    Keys out;
    for (const auto& part : parts) {
        bool found = false;
        for (std::size_t i = 0; i < rig.morphs.size(); ++i)
            if (rig.morphs[i].name == part.shape) {
                out.push_back({std::uint32_t(i), part.weight});
                found = true;
            }
        if (!found)
            refuse("there is no shape key \"" + part.shape + "\"");
        if (!std::isfinite(part.weight))
            refuse("\"" + part.shape + "\" has a weight that is not finite");
    }
    return out;
}

Face::Face(const Rig& rig, FaceSetup setup) : setup_(std::move(setup)), random_(setup_.seed * 0x9e3779b97f4a7c15ull + 1) {
    for (const int bone : {setup_.head, setup_.neck, setup_.leftEye, setup_.rightEye, setup_.jaw})
        if (bone < -1 || bone >= int(rig.bones.size()))
            refuse("a joint does not exist. Use Rig::bone, or -1 for none");
    if (!finite(setup_.forward) || !finite(setup_.up) || !(glm::length(glm::cross(setup_.up, setup_.forward)) > 1e-4f))
        refuse("forward and up need two different directions");
    if (!(setup_.pixels >= 0) || !std::isfinite(setup_.pixels))
        refuse("FaceSetup::pixels must be 0 or more and finite");
    const glm::vec3 forward = glm::normalize(setup_.forward), left = glm::normalize(glm::cross(setup_.up, forward));
    axes_ = {left, glm::cross(forward, left), forward};
    parents_.reserve(rig.bones.size());
    for (const auto& bone : rig.bones)
        parents_.push_back(bone.parent);
    const auto world = restWorld(rig);
    const glm::mat4 head = setup_.head < 0 ? glm::mat4(1) : world[std::size_t(setup_.head)];
    headRest_ = turnOf(head);
    if (int above = setup_.head; setup_.neck >= 0) { // The neck helps only if it carries the head.
        while (above > setup_.neck)
            above = parents_[std::size_t(above)];
        if (above != setup_.neck || setup_.neck == setup_.head)
            setup_.neck = -1;
    }

    for (const auto& one : setup_.expressions) {
        if (one.name.empty())
            refuse("an expression has no name");
        looks_.push_back({.name = one.name, .keys = keys(rig, one.shapes), .blink = one.blink, .gaze = one.gaze, .speech = one.speech});
    }
    for (const auto& morph : rig.morphs)
        if (!morph.name.empty() && std::ranges::none_of(looks_, [&](const Look& l) { return l.name == morph.name; }))
            looks_.push_back({.name = morph.name, .keys = keys(rig, {{morph.name, 1}})});
    for (std::size_t i = 0; i < 15; ++i)
        mouth_[i] = keys(rig, setup_.mouth[i]);
    if (std::ranges::any_of(mouth_, [](const Keys& k) { return !k.empty(); }))
        setup_.jaw = -1;

    // Shape keys may turn the eyeballs themselves, or only the lids around them. Joints then have to leave them alone.
    for (int side = 0; side < 2; ++side) {
        auto& eye = eyes_[std::size_t(side)];
        const auto& looks = side ? setup_.lookRight : setup_.lookLeft;
        eye.bone = side ? setup_.rightEye : setup_.leftEye;
        eye.lids = keys(rig, side ? setup_.blinkRight : setup_.blinkLeft);
        glm::vec3 low(1e30f), high(-1e30f);
        const auto around = [&](const Keys& moved) {
            for (const auto& key : moved)
                for (const auto& delta : rig.morphs[key.morph].deltas)
                    if (glm::dot(delta.position, delta.position) > 1e-10f)
                        low = glm::min(low, rig.vertices[delta.vertex].position), high = glm::max(high, rig.vertices[delta.vertex].position);
        };
        for (std::size_t way = 0; way < 4; ++way) {
            eye.look[way] = keys(rig, looks[way]);
            around(eye.look[way]);
            if (eye.bone >= 0)
                for (const auto& key : eye.look[way])
                    for (const auto& delta : rig.morphs[key.morph].deltas)
                        for (std::size_t k = 0; k < 8 && delta.vertex < rig.influences.size(); ++k)
                            eyeKeysTurn_ |= rig.influences[delta.vertex].weights[k] > .5f &&
                                            int(rig.bindings[rig.influences[delta.vertex].bindings[k]].bone) == eye.bone;
        }
        if (low.x > high.x)
            around(eye.lids);
        glm::vec3 centre = low.x <= high.x ? .5f * (low + high) : glm::vec3(head[3]) + axes_[2] * .08f + axes_[1] * .06f;
        if (eye.bone >= 0)
            centre = glm::vec3(world[std::size_t(eye.bone)][3]);
        eye.centre = glm::vec3(glm::inverse(head) * glm::vec4(centre, 1));
    }
    if (eyeKeysTurn_)
        eyes_[0].bone = eyes_[1].bone = -1;
    added_.resize(rig.morphs.size());
}

float Face::chance() {
    random_ += 0x9e3779b97f4a7c15ull;
    auto z = random_;
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
    return float((z ^ (z >> 31)) >> 40) / float(1 << 24);
}

int Face::find(std::string_view name) const {
    for (std::size_t i = 0; i < looks_.size(); ++i)
        if (looks_[i].name == name)
            return int(i);
    for (const auto* side : {"Left", "_L", ".L", " Left", "_Left"})
        for (std::size_t i = 0; i < looks_.size(); ++i)
            if (looks_[i].name.size() == name.size() + std::string_view(side).size() && looks_[i].name.starts_with(name) && looks_[i].name.ends_with(side))
                return int(i);
    return -1;
}

void Face::set(std::string_view name, float amount, float seconds) {
    const int at = find(name);
    if (at < 0) {
        std::string all;
        for (std::size_t i = 0; i < looks_.size() && i < 80; ++i)
            all += (i ? ", " : "") + looks_[i].name;
        refuse("there is no \"" + std::string(name) + "\". " + (all.empty() ? "This model has no expressions and no shape keys" : "There are " + all));
    }
    if (!std::isfinite(amount) || !(seconds >= 0) || !std::isfinite(seconds))
        refuse("\"" + std::string(name) + "\" needs a finite amount, and seconds from 0");
    const auto start = [&](Look& look) {
        if (look.to == amount && (look.passed < look.seconds || look.shown == amount))
            return; // Already on its way. set() can be called every frame.
        look.from = look.shown, look.to = amount, look.seconds = seconds, look.passed = 0;
        if (seconds == 0)
            look.shown = amount;
    };
    auto& first = looks_[std::size_t(at)];
    start(first);
    if (first.name.size() == name.size())
        return;
    std::string other(name); // The right side of the same.
    const auto side = std::string_view(first.name).substr(name.size());
    for (const char c : side)
        other += c == 'L' ? 'R' : c;
    if (side.ends_with("Left"))
        other = std::string(name) + std::string(side.substr(0, side.size() - 4)) + "Right";
    for (auto& look : looks_)
        if (look.name == other)
            start(look);
}

void Face::clear(float seconds) {
    for (auto& look : looks_)
        if (look.shown != 0 || look.to != 0)
            look.from = look.shown, look.to = 0, look.seconds = std::max(seconds, 0.f), look.passed = 0;
}

float Face::amount(std::string_view name) const {
    const int at = find(name);
    return at < 0 ? 0 : looks_[std::size_t(at)].shown;
}

std::vector<std::string> Face::names() const {
    std::vector<std::string> out;
    for (const auto& look : looks_)
        out.push_back(look.name);
    return out;
}

void Face::look(const glm::vec3& at) {
    if (!finite(at))
        refuse("look() needs a finite position");
    target_ = at;
}
void Face::lookAhead() {
    target_.reset();
}
void Face::blink() {
    if (blinkAt_ < 0)
        blinkAt_ = 0;
}
void Face::mouth(std::span<const float> shapes) {
    if (shapes.size() != wanted_.size())
        refuse("mouth() was given " + std::to_string(shapes.size()) + " numbers. It takes 15, one for each of MOUTH_SHAPES");
    for (std::size_t i = 0; i < wanted_.size(); ++i)
        wanted_[i] = std::isfinite(shapes[i]) ? glm::clamp(shapes[i], 0.f, 1.f) : 0;
    speaking_ = true;
}

// How far the lids are shut, 0 to 1.
float Face::lids(float seconds) {
    const auto& how = setup_.blink;
    if (how.every > 0 && (blinkIn_ -= seconds) <= 0) {
        // Exponential distribution, with a minimum of 0.35 times `every`.
        blinkIn_ = again_ ? 0 : how.every * (.35f - .65f * std::log(1 - .98f * chance()));
        if (blinkAt_ < 0)
            blinkAt_ = 0;
    }
    if (blinkAt_ < 0)
        return 0;
    blinkAt_ += seconds;
    const float close = std::max(how.close, .001f), open = std::max(how.open, .001f);
    if (blinkAt_ < close)
        return ease(blinkAt_ / close);
    if (blinkAt_ < close + how.shut)
        return 1;
    const float rest = (blinkAt_ - close - how.shut) / open;
    if (rest < 1)
        return (1 - rest) * (1 - rest) * (1 + 2 * rest) * (1 - .15f * rest);
    blinkAt_ = !again_ && chance() < how.twice ? 0.f : -1.f;
    again_ = blinkAt_ == 0;
    return 0;
}

void Face::turnHead(Player& player, const Frame& frame, float amount) {
    glm::vec2 goal(0);
    const auto joints = player.joints();
    const glm::mat4 head = setup_.head < 0 ? glm::mat4(1) : joints[std::size_t(setup_.head)];
    const glm::quat pose = turnOf(head) * glm::conjugate(headRest_);
    if (target_) {
        const glm::vec3 from = glm::vec3(head * glm::vec4(.5f * (eyes_[0].centre + eyes_[1].centre), 1));
        const glm::vec3 to = glm::vec3(glm::inverse(frame.at) * glm::vec4(*target_, 1));
        const glm::vec3 way = glm::transpose(axes_) * (glm::conjugate(pose) * (to - from));
        const glm::vec2 angle(std::atan2(way.x, way.z), std::atan2(way.y, std::hypot(way.x, way.z)));
        const auto beyond = [&](float a, float most) {
            return glm::clamp(std::copysign(std::max(std::abs(a) - setup_.gaze.alone, 0.f) * setup_.gaze.share, a), -most, most);
        };
        if (std::isfinite(angle.x + angle.y) && std::abs(angle.x) <= setup_.gaze.lost)
            goal = amount * glm::vec2(beyond(angle.x, setup_.gaze.side), beyond(angle.y, setup_.gaze.tilt));
    }
    if (frame.jumped || fresh_) {
        head_ = goal, headSpeed_ = glm::vec2(0);
    } else {
        // Critically damped spring, solved exactly for the time step. It does not overshoot.
        const float pace = 3.9f / std::max(setup_.gaze.seconds, .02f), left = std::exp(-pace * frame.seconds);
        const glm::vec2 away = head_ - goal, step = (headSpeed_ + pace * away) * frame.seconds;
        head_ = goal + (away + step) * left;
        headSpeed_ = (headSpeed_ - pace * step) * left;
    }
    if (setup_.head < 0 || glm::dot(head_, head_) < 1e-10f)
        return;
    const auto turned = [&](float share) {
        const glm::quat own = glm::angleAxis(head_.x * share, axes_[1]) * glm::angleAxis(-head_.y * share, axes_[0]);
        return pose * own * glm::conjugate(pose);
    };
    // The neck takes 40% of the turn, which spreads the twist over the throat.
    const glm::quat whole = turned(1), low = setup_.neck < 0 ? glm::quat(1, 0, 0, 0) : turned(.4f);
    const auto above = [&](int bone) {
        const int parent = parents_[std::size_t(bone)];
        return parent < 0 ? glm::quat(1, 0, 0, 0) : turnOf(joints[std::size_t(parent)]);
    };
    const glm::quat headParent = low * above(setup_.head), neckParent = setup_.neck < 0 ? glm::quat(1, 0, 0, 0) : above(setup_.neck);
    (void)player.amend([&](std::span<Transform> locals, std::span<float>) {
        const auto turn = [&](int bone, const glm::quat& parent, const glm::quat& by) {
            auto& r = locals[std::size_t(bone)].rotation;
            r = glm::normalize(glm::conjugate(parent) * by * parent * r);
        };
        if (setup_.neck >= 0)
            turn(setup_.neck, neckParent, low);
        turn(setup_.head, headParent, whole * glm::conjugate(low));
    });
}

void Face::turnEyes(Player& player, const Frame& frame, float amount) {
    const auto joints = player.joints();
    const glm::mat4 head = setup_.head < 0 ? glm::mat4(1) : joints[std::size_t(setup_.head)];
    const glm::quat pose = turnOf(head) * glm::conjugate(headRest_);
    const glm::mat4 back = glm::inverse(frame.at);
    const glm::vec3 to = target_ ? glm::vec3(back * glm::vec4(*target_, 1)) : glm::vec3(0);
    const glm::vec3 middle = glm::vec3(head * glm::vec4(.5f * (eyes_[0].centre + eyes_[1].centre), 1));
    const float scale = std::max(std::cbrt(std::abs(glm::determinant(glm::mat3(frame.at)))), 1e-9f);

    const auto angles = [&](const glm::vec3& from, const glm::vec3& at) {
        const glm::vec3 way = glm::transpose(axes_) * (glm::conjugate(pose) * (at - from));
        const glm::vec2 a(std::atan2(way.x, way.z), std::atan2(way.y, std::hypot(way.x, way.z)));
        return std::isfinite(a.x + a.y) ? a : glm::vec2(0);
    };
    const bool sees = target_ && std::abs(angles(middle, to).x + head_.x) <= setup_.gaze.lost;

    // The eyes fixate a point and then jump to the next. On a face these are the eyes and the mouth.
    bool jump = false;
    if ((fixed_ -= frame.seconds) <= 0) {
        const float way = chance(), more = chance(), side = chance() - .5f, up = chance() - .5f;
        if (sees) {
            const float near = std::max(glm::distance(middle, to) * scale, .2f);
            wander_ = way < .4f ? glm::vec2(.032f, 0) : way < .75f ? glm::vec2(-.032f, 0) : glm::vec2(0, -.055f);
            wander_ += glm::vec2(side, up) * std::max(.016f, .012f * near);
            fixed_ = .3f - .8f * std::log(1 - .95f * more);
        } else {
            wander_ = glm::vec2(side * .2f, up * .07f); // Radians, as there is nothing to look at.
            fixed_ = .7f - 1.3f * std::log(1 - .9f * more);
        }
        wander_ *= setup_.gaze.restless;
        jump = true;
    }
    const auto goal = [&](const glm::vec3& from) {
        return sees ? angles(from, to + pose * (axes_[0] * wander_.x + axes_[1] * wander_.y) / scale) : wander_;
    };
    const glm::vec2 aim = goal(middle);
    jump |= glm::distance(aim, aimed_) > glm::radians(3.5f);
    aimed_ = aim;

    std::array<glm::vec2, 2> want{};
    for (std::size_t i = 0; i < 2; ++i) {
        const auto& eye = eyes_[i];
        const glm::vec3 from = eye.bone >= 0 ? glm::vec3(joints[std::size_t(eye.bone)][3]) : glm::vec3(head * glm::vec4(eye.centre, 1));
        const glm::vec2 angle = goal(from);
        const bool outside = (angle.x > 0) == (i == 0); // The left eye looks away from the nose to the left.
        const auto& x = setup_.range[outside ? outward : inward];
        const auto& y = setup_.range[angle.y > 0 ? upward : downward];
        const auto reach = [](float a, const GazeRange& r) {
            return std::copysign(std::min(std::abs(a), r.most) / std::max(r.most, 1e-4f) * r.turn, a);
        };
        want[i] = amount * glm::vec2(reach(angle.x, x), reach(angle.y, y));
    }
    if (frame.jumped || fresh_) {
        for (std::size_t i = 0; i < 2; ++i)
            eyes_[i].shown = want[i], eyes_[i].off = glm::vec2(0);
        jump_ = 1;
    } else if (jump) {
        for (std::size_t i = 0; i < 2; ++i)
            eyes_[i].off = eyes_[i].shown - want[i];
        const float far = std::max(glm::length(eyes_[0].off), glm::length(eyes_[1].off));
        jump_ = 0, jumpSeconds_ = .021f + .0022f * glm::degrees(far); // Duration of a saccade: 21 ms, and 2.2 ms for each degree.
        if (far > glm::radians(12.f) && setup_.blink.every > 0 && chance() < .6f)
            blink();
    }
    jump_ = std::min(jump_ + frame.seconds / std::max(jumpSeconds_, .001f), 1.f);
    const float left = 1 - ease(jump_);
    (void)player.amend([&](std::span<Transform> locals, std::span<float>) {
        for (std::size_t i = 0; i < 2; ++i) {
            auto& eye = eyes_[i];
            eye.shown = want[i] + eye.off * left;
            if (eye.bone < 0)
                continue;
            const int parent = parents_[std::size_t(eye.bone)];
            const glm::quat above = parent < 0 ? glm::quat(1, 0, 0, 0) : turnOf(joints[std::size_t(parent)]);
            const glm::quat own = glm::angleAxis(eye.shown.x, axes_[1]) * glm::angleAxis(-eye.shown.y, axes_[0]);
            auto& r = locals[std::size_t(eye.bone)].rotation;
            r = glm::normalize(glm::conjugate(above) * pose * own * glm::conjugate(pose) * above * r);
        }
    });
}

void Face::apply(Player& player, const Frame& frame) {
    if (player.locals().size() != parents_.size() || player.weights().size() != added_.size() || !std::isfinite(frame.seconds) || frame.seconds < 0)
        return;
    std::ranges::fill(added_, 0.f);
    const auto add = [&](const Keys& keys, float amount) {
        for (const auto& key : keys)
            added_[key.morph] += key.weight * amount;
    };
    float blinks = 1, gazes = 1, speech = 1;
    for (auto& look : looks_) {
        if (look.shown == 0 && look.to == 0)
            continue;
        look.passed += frame.seconds;
        look.shown = look.passed >= look.seconds ? look.to : glm::mix(look.from, look.to, ease(look.passed / look.seconds));
        add(look.keys, look.shown);
        blinks -= look.shown * (1 - look.blink), gazes -= look.shown * (1 - look.gaze), speech -= look.shown * (1 - look.speech);
    }
    if (fresh_)
        blinkIn_ = setup_.blink.every * chance();
    turnHead(player, frame, glm::clamp(gazes, 0.f, 1.f));
    turnEyes(player, frame, glm::clamp(gazes, 0.f, 1.f));
    const float shut = lids(frame.seconds) * glm::clamp(blinks, 0.f, 1.f);

    if (!std::exchange(speaking_, false))
        wanted_ = {};
    const float opens = 1 - std::exp(-frame.seconds / .022f), closes = 1 - std::exp(-frame.seconds / .045f);
    float jaw = 0;
    for (std::size_t i = 1; i < spoken_.size(); ++i) {
        spoken_[i] += (wanted_[i] - spoken_[i]) * (wanted_[i] > spoken_[i] ? opens : closes);
        if (spoken_[i] < 1e-3f && wanted_[i] == 0)
            spoken_[i] = 0;
        jaw += spoken_[i] * JAW[i];
    }
    // With the eyes closer together in the picture than setup_.pixels, the shape keys of blinks, gaze and speech are left
    // out, so that the keys stay the same from frame to frame. The joints of the eyes, the head and the jaw still turn.
    const float apart = std::max(glm::distance(eyes_[0].centre, eyes_[1].centre), .03f);
    const float grown = std::cbrt(std::abs(glm::determinant(glm::mat3(frame.at))));
    if (!(apart * grown * frame.pixels < setup_.pixels)) {
        for (std::size_t i = 0; i < 2; ++i) {
            const auto& eye = eyes_[i];
            add(eye.lids, shut);
            // The lids follow the eyes, less the further they close.
            const float in = i == 0 ? -eye.shown.x : eye.shown.x, open = 1 - shut;
            const auto share = [&](float angle, Way way) { return glm::clamp(angle / std::max(setup_.range[way].turn, 1e-4f), 0.f, 1.f); };
            add(eye.look[inward], share(in, inward) * (eyeKeysTurn_ || eye.bone < 0 ? 1 : open));
            add(eye.look[outward], share(-in, outward) * (eyeKeysTurn_ || eye.bone < 0 ? 1 : open));
            add(eye.look[upward], share(eye.shown.y, upward) * open);
            add(eye.look[downward], share(-eye.shown.y, downward) * open);
        }
        const float loud = std::max(setup_.speech, 0.f) * glm::clamp(speech, 0.f, 1.f);
        for (std::size_t i = 1; i < spoken_.size(); ++i)
            if (spoken_[i] > 0)
                add(mouth_[i], spoken_[i] * loud);
        jaw *= loud;
    }
    const bool jaws = setup_.jaw >= 0 && jaw > 0;
    const glm::quat above = !jaws || parents_[std::size_t(setup_.jaw)] < 0 ? glm::quat(1, 0, 0, 0) : turnOf(player.joints()[std::size_t(parents_[std::size_t(setup_.jaw)])]);
    const glm::quat pose = turnOf(setup_.head < 0 ? glm::mat4(1) : player.joints()[std::size_t(setup_.head)]) * glm::conjugate(headRest_);
    const auto weigh = [&](std::span<float> weights) {
        for (std::size_t i = 0; i < weights.size(); ++i)
            if (added_[i] != 0) // The sum of all contributions to a key is limited to 1.
                weights[i] = added_[i] > 0 ? std::max(weights[i], std::min(weights[i] + added_[i], 1.f)) : weights[i] + added_[i];
    };
    (void)player.amend([&](std::span<Transform> locals, std::span<float> weights) {
        weigh(weights);
        if (jaws) {
            const glm::quat open = pose * glm::angleAxis(std::min(jaw, 1.f) * setup_.jawOpen, axes_[0]) * glm::conjugate(pose);
            auto& r = locals[std::size_t(setup_.jaw)].rotation;
            r = glm::normalize(glm::conjugate(above) * open * above * r);
        }
    });
    fresh_ = false;
}
} // namespace raysynapse::animation
