#include "animation.hpp"
#include <algorithm>
#include <bit>
#include <cmath>
#include <iterator>
#include <limits>
#include <stdexcept>
#if defined(_M_X64) || defined(__SSE2__)
#include <emmintrin.h>
#endif

namespace raysynapse::animation {
namespace {
template <glm::length_t N> bool finite(const glm::vec<N, float>& v) {
    for (glm::length_t i = 0; i < N; ++i)
        if (!std::isfinite(v[i]))
            return false;
    return true;
}
bool finite(const glm::mat4& m) {
    return finite(m[0]) && finite(m[1]) && finite(m[2]) && finite(m[3]);
}
bool validRotation(glm::quat q) {
    float norm = glm::dot(q, q);
    return std::isfinite(norm) && norm > 1e-12f;
}
glm::quat asQuat(glm::vec4 v) {
    return {v.w, v.x, v.y, v.z};
}
bool validIndex(int i, size_t count) {
    return i >= 0 && static_cast<size_t>(i) < count;
}
bool blendable(float weight) {
    return weight >= 0 && weight <= 1;
}
template <typename Item> int named(const std::vector<Item>& items, std::string_view name) {
    for (size_t i = 0; i < items.size(); ++i)
        if (items[i].name == name)
            return static_cast<int>(i);
    return -1;
}

} // namespace

glm::vec4 sampleTrack(const Track& track, float t) {
    const auto& times = track.times;
    const auto& values = track.values;
    bool cubic = track.interpolation == Interpolation::cubic;
    auto key = [&](size_t i) { return values[cubic ? 3 * i + 1 : i]; };
    if (t <= times.front())
        return key(0);
    if (t >= times.back())
        return key(times.size() - 1);
    auto next = std::upper_bound(times.begin(), times.end(), t);
    size_t i = static_cast<size_t>(next - times.begin() - 1);
    glm::vec4 a = key(i);
    if (track.interpolation == Interpolation::step)
        return a;
    glm::vec4 b = key(i + 1);
    float span = times[i + 1] - times[i], f = (t - times[i]) / span;
    if (cubic) {
        // glTF Hermite tangents are derivatives per second, including quaternion tracks.
        float g = 1 - f;
        auto delta = values[3 * i + 2] * g - values[3 * i + 3] * f;
        return glm::mix(a, b, f * f * (3 - 2 * f)) + delta * (span * f * g);
    }
    if (track.channel == Channel::rotation) {
        auto q = glm::slerp(glm::normalize(asQuat(a)), glm::normalize(asQuat(b)), f);
        return {q.x, q.y, q.z, q.w};
    }
    return glm::mix(a, b, f);
}

namespace {
glm::vec3 perpendicular(glm::vec3 unit) {
    glm::vec3 axis = std::abs(unit.x) < 0.75f ? glm::vec3(1, 0, 0) : glm::vec3(0, 1, 0);
    return glm::normalize(glm::cross(unit, axis));
}
glm::vec3 unitOr(glm::vec3 v, glm::vec3 fallback) {
    float square = glm::dot(v, v);
    return square > 1e-18f ? v * glm::inversesqrt(square) : fallback;
}
float packColor(glm::vec3 color) {
    auto rgb = glm::uvec3(glm::clamp(color, 0.0f, 1.0f) * 255.0f + 0.5f);
    return static_cast<float>(rgb.r | (rgb.g << 8) | (rgb.b << 16));
}
// Fold an influence once for position, normal, tangent and actor bounds. One
// vector holds an entire affine column on both Windows x64 and Wasm SIMD.
#if defined(_M_X64) || defined(__SSE2__)
struct Basis {
    __m128 x, y, z, t;

    static Basis load(const glm::mat4& m) {
        return {std::bit_cast<__m128>(m[0]), std::bit_cast<__m128>(m[1]), std::bit_cast<__m128>(m[2]),
                std::bit_cast<__m128>(m[3])};
    }

    void add(const glm::mat4& m, float w) {
        auto b = load(m);
        auto f = _mm_set1_ps(w);
        x = _mm_add_ps(x, _mm_mul_ps(b.x, f));
        y = _mm_add_ps(y, _mm_mul_ps(b.y, f));
        z = _mm_add_ps(z, _mm_mul_ps(b.z, f));
        t = _mm_add_ps(t, _mm_mul_ps(b.t, f));
    }

    __m128 apply(glm::vec3 v) const {
        return _mm_add_ps(_mm_add_ps(_mm_mul_ps(x, _mm_set1_ps(v.x)), _mm_mul_ps(y, _mm_set1_ps(v.y))),
                          _mm_mul_ps(z, _mm_set1_ps(v.z)));
    }
};

inline __m128 yzx(__m128 v) {
    return _mm_shuffle_ps(v, v, _MM_SHUFFLE(3, 0, 2, 1));
}
inline __m128 cross(__m128 a, __m128 b) {
    return yzx(_mm_sub_ps(_mm_mul_ps(a, yzx(b)), _mm_mul_ps(b, yzx(a))));
}
inline __m128 dot(__m128 a, __m128 b) {
    auto product = _mm_mul_ps(a, b);
    auto sum = _mm_add_ps(_mm_add_ps(product, yzx(product)), yzx(yzx(product)));
    return _mm_shuffle_ps(sum, sum, 0);
}
inline glm::vec3 xyz(__m128 v) {
    return glm::vec3(std::bit_cast<glm::vec4>(v));
}
inline __m128 normalize(__m128 v, glm::vec3 fallback) {
    auto square = dot(v, v);
    if (_mm_cvtss_f32(square) <= 1e-18f)
        return std::bit_cast<__m128>(glm::vec4(fallback, 0));
#if defined(_M_X64)
    // Refine the hardware estimate to full float precision.
    auto inv = _mm_rsqrt_ps(square);
    auto correction = _mm_sub_ps(_mm_set1_ps(3.0f), _mm_mul_ps(_mm_mul_ps(square, inv), inv));
    return _mm_mul_ps(v, _mm_mul_ps(_mm_mul_ps(inv, _mm_set1_ps(0.5f)), correction));
#else
    return _mm_div_ps(v, _mm_sqrt_ps(square));
#endif
}
#endif
} // namespace

int Rig::clip(std::string_view name) const {
    return named(clips, name);
}
int Rig::bone(std::string_view name) const {
    return named(bones, name);
}

size_t shareClips(Rig& rig, const Rig& library, float travelScale) {
    if (!std::isfinite(travelScale) || !(travelScale > 0))
        throw std::invalid_argument("shareClips: travelScale must be positive and finite");
    std::vector<int> bones(library.bones.size()), morphs(library.morphs.size());
    for (size_t i = 0; i < bones.size(); ++i)
        bones[i] = rig.bone(library.bones[i].name);
    for (size_t i = 0; i < morphs.size(); ++i) {
        const auto at = std::find_if(rig.morphs.begin(), rig.morphs.end(),
                                     [&](const Morph& m) { return m.name == library.morphs[i].name; });
        morphs[i] = at == rig.morphs.end() ? -1 : static_cast<int>(at - rig.morphs.begin());
    }
    constexpr float oneDegree = .99996192f; // cos(1 degree / 2), the dot of two such rotations.
    size_t left = 0;
    std::vector<Clip> added;
    added.reserve(library.clips.size());
    for (const auto& source : library.clips) {
        const auto taken = [&](const Clip& c) { return c.name == source.name; };
        if (std::any_of(rig.clips.begin(), rig.clips.end(), taken) || std::any_of(added.begin(), added.end(), taken))
            throw std::invalid_argument("shareClips: the rig already has a clip \"" + source.name + "\"");
        Clip clip{source.name, source.duration, {}};
        clip.tracks.reserve(source.tracks.size());
        for (const auto& track : source.tracks) {
            const bool shape = track.channel == Channel::weight;
            const auto& map = shape ? morphs : bones;
            if (track.target >= map.size())
                throw std::invalid_argument("shareClips: clip \"" + source.name + "\" has an invalid track");
            const int to = map[track.target];
            if (to < 0) {
                ++left;
                continue;
            }
            auto copy = track;
            copy.target = static_cast<uint32_t>(to);
            if (!shape) {
                const auto& a = library.bones[track.target].rest;
                const auto& b = rig.bones[static_cast<size_t>(to)].rest;
                if (track.channel == Channel::rotation && std::abs(glm::dot(glm::normalize(a.rotation), glm::normalize(b.rotation))) < oneDegree)
                    throw std::invalid_argument("shareClips: bone \"" + rig.bones[static_cast<size_t>(to)].name +
                                                "\" rests at another angle than in the library");
                if (track.channel == Channel::translation) {
                    // Cubic keys store in, value, out. Tangents are differences and only scale.
                    const bool cubic = track.interpolation == Interpolation::cubic;
                    for (size_t k = 0; k < copy.values.size(); ++k) {
                        const bool tangent = cubic && k % 3 != 1;
                        const glm::vec3 from = tangent ? glm::vec3(0) : a.translation;
                        const glm::vec3 rest = tangent ? glm::vec3(0) : b.translation;
                        copy.values[k] = glm::vec4(rest + (glm::vec3(track.values[k]) - from) * travelScale, track.values[k].w);
                    }
                }
            }
            clip.tracks.push_back(std::move(copy));
        }
        if (clip.tracks.empty() && !source.tracks.empty())
            throw std::invalid_argument("shareClips: no bone of the rig appears in clip \"" + source.name + "\"");
        added.push_back(std::move(clip));
    }
    rig.clips.insert(rig.clips.end(), std::make_move_iterator(added.begin()), std::make_move_iterator(added.end()));
    return left;
}

bool sampleCues(std::span<const Cue> cues, double from, double to, double loopDuration,
                std::vector<Cue>& out) {
    out.clear();
    if (!std::isfinite(from) || !std::isfinite(to) || !std::isfinite(loopDuration) || to < from ||
        loopDuration < 0)
        return false;
    double previous = 0;
    for (auto cue : cues) {
        if (!std::isfinite(cue.time) || cue.time < previous || cue.name.empty() ||
            (loopDuration > 0 && cue.time >= loopDuration))
            return false;
        previous = cue.time;
    }
    if (cues.empty() || to < 0 || from == to)
        return true;
    double first = loopDuration > 0 ? std::floor(std::max(0.0, from) / loopDuration) : 0;
    double last = loopDuration > 0 ? std::floor(to / loopDuration) : 0;
    // Avoid unbounded work on seeks and times where consecutive loops are indistinguishable.
    constexpr size_t limit = 4096;
    if (last >= 0x1p52 || last - first > limit + 1)
        return false;
    for (double cycle = first; cycle <= last; ++cycle) {
        for (auto cue : cues) {
            double when = cycle * loopDuration + cue.time;
            if (when > from && when <= to) {
                if (out.size() == limit) {
                    out.clear();
                    return false;
                }
                out.push_back({when, cue.name});
            }
        }
    }
    return true;
}

bool Rig::validate(std::string& error) const {
    error.clear();
    auto fail = [&](const char* reason) {
        error = reason;
        return false;
    };
    if (bones.empty() || vertices.empty() || vertices.size() != influences.size())
        return fail("Missing joints, geometry or vertex influences");
    for (size_t i = 0; i < bones.size(); ++i) {
        const auto& boneRest = bones[i].rest;
        if (bones[i].parent != -1 && !validIndex(bones[i].parent, i))
            return fail("Joint parent must precede its children");
        if (!finite(boneRest.translation) || !validRotation(boneRest.rotation) || !finite(boneRest.scale))
            return fail("Invalid joint transform");
    }
    for (const auto& binding : bindings)
        if (binding.bone >= bones.size() || !finite(binding.inverseBind))
            return fail("Invalid inverse bind matrix or joint index");
    for (size_t i = 0; i < vertices.size(); ++i) {
        const auto& v = vertices[i];
        if (!finite(v.position) || !finite(v.normal) || !finite(v.uv) || !finite(v.tangent) ||
            !finite(v.color))
            return fail("Non-finite rest vertex");
        const auto& inf = influences[i];
        float sum = 0;
        for (size_t j = 0; j < inf.weights.size(); ++j) {
            if (inf.weights[j] == 0)
                continue;
            if (inf.bindings[j] >= bindings.size() || !(inf.weights[j] > 0))
                return fail("Invalid joint influence");
            sum += inf.weights[j];
        }
        if (std::abs(sum - 1) > 0.001f)
            return fail("Vertex weights must be normalized");
    }
    for (const auto& target : morphs) {
        if (!std::isfinite(target.rest))
            return fail("Invalid morph weight");
        for (const auto& delta : target.deltas)
            if (delta.vertex >= vertices.size() || !finite(delta.position) || !finite(delta.normal) ||
                !finite(delta.tangent))
                return fail("Invalid morph delta");
    }
    std::vector<uint8_t> used;
    for (const auto& animation : clips) {
        if (!std::isfinite(animation.duration) || animation.duration < 0)
            return fail("Invalid clip duration");
        used.assign(bones.size() + morphs.size(), 0);
        for (const auto& track : animation.tracks) {
            if (track.channel < Channel::translation || track.channel > Channel::weight ||
                track.interpolation < Interpolation::step || track.interpolation > Interpolation::cubic)
                return fail("Unsupported channel or interpolation mode");
            bool morphTrack = track.channel == Channel::weight;
            if (track.target >= (morphTrack ? morphs.size() : bones.size()))
                return fail("Invalid animation channel target");
            auto& mask = used[track.target + (morphTrack ? bones.size() : 0)];
            unsigned bit = 1u << static_cast<unsigned>(track.channel);
            if (mask & bit)
                return fail("Duplicate animation channel");
            mask |= static_cast<uint8_t>(bit);
            bool cubic = track.interpolation == Interpolation::cubic;
            if (track.times.empty() || track.values.size() != track.times.size() * (cubic ? 3 : 1))
                return fail("Invalid keyframe count");
            float last = -1;
            for (float time : track.times) {
                if (!std::isfinite(time) || time < 0 || time <= last || time > animation.duration)
                    return fail("Animation times must increase within clip duration");
                last = time;
            }
            for (size_t i = 0; i < track.values.size(); ++i) {
                if (!finite(track.values[i]))
                    return fail("Invalid keyframe value");
                if (track.channel == Channel::rotation && (!cubic || i % 3 == 1) &&
                    !validRotation(asQuat(track.values[i])))
                    return fail("Invalid rotation key");
            }
        }
    }
    for (const auto& one : face.expressions) {
        if (one.name.empty() || !(one.blink >= 0 && one.blink <= 1) || !(one.gaze >= 0 && one.gaze <= 1) || !(one.speech >= 0 && one.speech <= 1))
            return fail("Invalid expression");
        for (const auto& part : one.shapes)
            if (!std::isfinite(part.weight) || std::ranges::none_of(morphs, [&](const Morph& m) { return m.name == part.shape; }))
                return fail("An expression names a shape key that does not exist");
    }
    for (const auto& [name, bone] : face.joints)
        if (bone >= bones.size())
            return fail("A named joint does not exist");
    for (const auto& range : face.gaze)
        if (!(range.most > 0) || !(range.turn >= 0) || !std::isfinite(range.most) || !std::isfinite(range.turn))
            return fail("Invalid gaze range");
    for (const auto& body : swing.bodies)
        if (body.bone >= bones.size() || !finite(body.a) || !finite(body.b) || !(body.radius >= 0) || !std::isfinite(body.radius))
            return fail("Invalid body of a swinging part");
    for (const auto& chain : swing.chains) {
        if (chain.joints.empty() || !finite(chain.tip) || std::ranges::any_of(chain.bodies, [&](uint32_t id) { return id >= swing.bodies.size(); }))
            return fail("Invalid swinging part");
        for (const auto& joint : chain.joints)
            if (joint.bone >= bones.size() || !finite(joint.down) || !(joint.stiffness >= 0) || !(joint.drag >= 0 && joint.drag <= 1) ||
                !(joint.radius >= 0) || !(joint.limit >= 0) || !std::isfinite(joint.stiffness) || !std::isfinite(joint.gravity) ||
                !std::isfinite(joint.radius))
                return fail("Invalid joint of a swinging part");
    }
    return true;
}

bool Player::bind(const Rig& asset) {
    return prepare(asset, true);
}

bool Player::bindPose(const Rig& asset) {
    return prepare(asset, false);
}

// Only values derived from the rig. No pointers back into the rig or any player.
struct Player::Tables {
    struct Weight {
        uint32_t binding;
        float factor;
        bool operator==(const Weight&) const = default;
    };
    struct Run {
        size_t end;
        uint8_t count;
    };
    std::vector<float> packed;
    std::vector<Weight> active;
    std::vector<Run> runs;

    // Adjacent vertices on rigid pieces often have the same influences. Preserve
    // their order, including for the sum used to normalize each group.
    static void visit(const Rig& asset, auto emit) {
        const auto& all = asset.influences;
        for (size_t i = 0; i < all.size();) {
            const auto& inf = all[i++];
            while (i < all.size() && all[i].bindings == inf.bindings && all[i].weights == inf.weights)
                ++i;
            std::array<Weight, 8> group;
            uint8_t count = 0;
            float sum = 0;
            for (size_t j = 0; j < inf.weights.size(); ++j)
                if (inf.weights[j] > 0) {
                    group[count++] = {inf.bindings[j], inf.weights[j]};
                    sum += inf.weights[j];
                }
            for (size_t j = 0; j < count; ++j)
                group[j].factor /= sum;
            emit(Run{i, count}, std::span<const Weight>(group.data(), count));
        }
    }

    static std::shared_ptr<const Tables> acquire(const Rig& asset) {
        // A bounded weak hint per binding thread. Vertex count only selects a
        // candidate. Check every derived value even on a rebind to the same address.
        static thread_local std::array<std::weak_ptr<const Tables>, 8> recent;
        static thread_local size_t next = 0;
        auto slot = next;
        std::shared_ptr<const Tables> prior;
        for (size_t i = 0; i < recent.size(); ++i)
            if (auto t = recent[i].lock(); t && t->packed.size() == asset.vertices.size()) {
                prior = std::move(t);
                slot = i;
                break;
            }
        size_t groups = 0, weights = 0;
        visit(asset, [&](Run run, std::span<const Weight> group) {
            if (prior && (groups >= prior->runs.size() || prior->runs[groups].end != run.end ||
                          prior->runs[groups].count != run.count ||
                          !std::equal(group.begin(), group.end(), prior->active.data() + weights)))
                prior.reset();
            ++groups;
            weights += run.count;
        });
        if (prior && std::equal(prior->packed.begin(), prior->packed.end(), asset.vertices.begin(),
                                [](float packedColor, const Vertex& v) { return packedColor == packColor(v.color); }))
            return prior;

        auto tables = std::make_shared<Tables>();
        tables->runs.reserve(groups);
        tables->active.reserve(weights);
        tables->packed.reserve(asset.vertices.size());
        for (const auto& v : asset.vertices)
            tables->packed.push_back(packColor(v.color));
        visit(asset, [&](Run run, std::span<const Weight> group) {
            tables->runs.push_back(run);
            tables->active.insert(tables->active.end(), group.begin(), group.end());
        });
        recent[slot] = tables;
        if (slot == next)
            next = (next + 1) % recent.size();
        return tables;
    }
};

bool Player::prepare(const Rig& asset, bool cpuSkin) {
    std::string error;
    if (!asset.validate(error))
        return false;
    // Keep the old binding if building the new tables fails. While fitting
    // per-player buffers no rig can safely use a partially resized pose.
    auto prepared = cpuSkin ? Tables::acquire(asset) : nullptr;
    rig = nullptr;
    tables.reset();
    current = outgoing = {};
    fade = elapsed = 0;
    frozen = held = false;
    lower = upperBound = glm::vec3(0);
    // Keep storage across similar rebinds. A pooled player following a much
    // smaller skeleton should no longer pin the previous skeleton's capacity.
    const auto fit = []<class T>(std::vector<T>& buffer, size_t count) {
        if (count < buffer.capacity() / 2 || !count)
            std::vector<T>().swap(buffer);
        buffer.resize(count);
    };
    for (auto* p : {&pose, &source}) {
        fit(p->local, asset.bones.size());
        fit(p->weights, asset.morphs.size());
    }
    fit(world, asset.bones.size());
    fit(layerMask, asset.bones.size());
    fit(palette, cpuSkin ? asset.bindings.size() : 0);
    tables = std::move(prepared);
    morphBegin = asset.vertices.size();
    morphEnd = 0;
    if (cpuSkin)
        for (const auto& shape : asset.morphs)
            for (const auto& delta : shape.deltas) {
                morphBegin = std::min(morphBegin, size_t(delta.vertex));
                morphEnd = std::max(morphEnd, size_t(delta.vertex) + 1);
            }
    rig = &asset;
    return seek(0);
}

bool Player::play(int id, bool loop, float fadeSeconds) {
    if (!bound() || !validIndex(id, rig->clips.size()) || !std::isfinite(fadeSeconds) || fadeSeconds < 0)
        return false;
    // Keep outgoing motion live. A second interruption snapshots the visible blend instead
    // of jumping to either endpoint or growing an unbounded chain of cursors.
    // A driven pose is what the viewer sees, so fade from it like any other visible blend.
    frozen = fade > 0 || current.id < 0 || held;
    held = false;
    if (frozen && fadeSeconds > 0)
        source = pose;
    outgoing = current;
    current = {id, loop, 0};
    elapsed = 0;
    fade = fadeSeconds;
    return advance(0);
}

bool Player::resumeFrom(const Player& prior) {
    if (this == &prior || !bound() || !prior.bound() || (prior.fade > 0 && prior.frozen))
        return false;

    // Rig::clip accepts the first match. A replacement needs an unambiguous identity on both rigs.
    const auto unique = [](const Rig& asset, std::string_view name) {
        int id = -1;
        for (size_t i = 0; i < asset.clips.size(); ++i) {
            if (asset.clips[i].name != name)
                continue;
            if (id >= 0 || i > static_cast<size_t>(std::numeric_limits<int>::max()))
                return -1;
            id = static_cast<int>(i);
        }
        return id;
    };
    const auto remap = [&](Cursor& cursor) {
        if (!validIndex(cursor.id, prior.rig->clips.size()))
            return false;
        const auto& from = prior.rig->clips[static_cast<size_t>(cursor.id)];
        const std::string_view name = from.name;
        if (name.find_first_not_of(" \f\n\r\t\v") == std::string_view::npos ||
            name.find('\0') != std::string_view::npos || unique(*prior.rig, name) != cursor.id)
            return false;
        cursor.id = unique(*rig, name);
        if (cursor.id < 0)
            return false;
        const double duration = rig->clips[static_cast<size_t>(cursor.id)].duration;
        // Avoid a divide/multiply round trip at an unchanged duration, especially for step keys.
        if (duration != from.duration)
            cursor.time = from.duration > 0 ? (cursor.time / from.duration) * duration
                                            : (cursor.loop ? 0.0 : duration);
        return true;
    };

    Cursor next = prior.current, previous;
    if (!remap(next))
        return false;
    if (prior.fade > 0) {
        previous = prior.outgoing;
        if (!remap(previous))
            return false;
    }

    // Both names resolved. Sampling zero seconds on a bound player cannot fail or allocate.
    current = next;
    outgoing = previous;
    fade = prior.fade;
    elapsed = prior.elapsed;
    frozen = held = false;
    lower = upperBound = glm::vec3(0);
    return advance(0);
}

void Player::tick(Cursor& cursor, double dt) const {
    if (cursor.id < 0)
        return;
    double duration = rig->clips[static_cast<size_t>(cursor.id)].duration;
    cursor.time += dt;
    if (cursor.time >= duration)
        cursor.time = cursor.loop && duration > 0 ? std::fmod(cursor.time, duration) : duration;
    // Repeated fixed ticks can land one ULP on either side of a loop boundary.
    if (cursor.loop && (duration - cursor.time <= duration * 1e-12 || cursor.time <= duration * 1e-12))
        cursor.time = 0;
    if (!cursor.loop && duration - cursor.time <= duration * 1e-12)
        cursor.time = duration;
}

bool Player::finished() const {
    return bound() && current.id >= 0 && !current.loop &&
           current.time >= rig->clips[static_cast<size_t>(current.id)].duration;
}

bool Player::seek(double seconds) {
    if (!bound() || !std::isfinite(seconds) || seconds < 0)
        return false;
    current.time = elapsed = fade = 0;
    held = false;
    return advance(seconds);
}

void Player::sample(const Cursor& cursor, Pose& dst) const {
    for (size_t i = 0; i < dst.local.size(); ++i) {
        dst.local[i] = rig->bones[i].rest;
        dst.local[i].rotation = glm::normalize(dst.local[i].rotation);
    }
    for (size_t i = 0; i < dst.weights.size(); ++i)
        dst.weights[i] = rig->morphs[i].rest;
    if (cursor.id < 0)
        return;
    for (const auto& track : rig->clips[static_cast<size_t>(cursor.id)].tracks) {
        auto value = sampleTrack(track, static_cast<float>(cursor.time));
        switch (track.channel) {
        case Channel::translation:
            dst.local[track.target].translation = glm::vec3(value);
            break;
        case Channel::rotation:
            if (validRotation(asQuat(value)))
                dst.local[track.target].rotation = glm::normalize(asQuat(value));
            break;
        case Channel::scale:
            dst.local[track.target].scale = glm::vec3(value);
            break;
        case Channel::weight:
            dst.weights[track.target] = value.x;
            break;
        }
    }
}

bool Player::advance(double dt) {
    if (!bound() || !std::isfinite(dt) || dt < 0)
        return false;
    if (held) {
        // Restore the driven pose so layers, rotations, aims, reaches and morphs expire here
        // as they do when a clip is resampled.
        pose.local = source.local;
        pose.weights = source.weights;
        updateWorld();
        return true;
    }
    tick(current, dt);
    sample(current, pose);
    if (fade > 0 && (elapsed += dt) < fade) {
        if (!frozen) {
            tick(outgoing, dt);
            sample(outgoing, source);
        }
        float f = glm::smoothstep(0.0f, 1.0f, static_cast<float>(elapsed / fade));
        for (size_t i = 0; i < pose.local.size(); ++i) {
            const auto& a = source.local[i];
            auto& b = pose.local[i];
            b.translation = glm::mix(a.translation, b.translation, f);
            b.rotation = glm::normalize(glm::slerp(a.rotation, b.rotation, f));
            b.scale = glm::mix(a.scale, b.scale, f);
        }
        for (size_t i = 0; i < pose.weights.size(); ++i)
            pose.weights[i] = glm::mix(source.weights[i], pose.weights[i], f);
    } else {
        fade = 0;
    }
    updateWorld();
    return true;
}

bool Player::drive(std::span<const Transform> locals, std::span<const float> weights) {
    if (!bound() || locals.size() != pose.local.size() || (!weights.empty() && weights.size() != pose.weights.size()))
        return false;
    for (const auto& t : locals)
        if (!finite(t.translation) || !validRotation(t.rotation) || !finite(t.scale))
            return false;
    for (float w : weights)
        if (!std::isfinite(w))
            return false;
    for (size_t i = 0; i < locals.size(); ++i) {
        pose.local[i] = locals[i];
        pose.local[i].rotation = glm::normalize(locals[i].rotation);
    }
    if (weights.empty())
        for (size_t i = 0; i < pose.weights.size(); ++i)
            pose.weights[i] = rig->morphs[i].rest;
    else
        std::copy(weights.begin(), weights.end(), pose.weights.begin());
    // Keep the driven pose in the fade source, which a held player does not use.
    source.local = pose.local;
    source.weights = pose.weights;
    fade = 0;
    held = true;
    updateWorld();
    return true;
}

void Player::updateWorld(size_t from) {
    for (size_t i = from; i < world.size(); ++i) {
        const auto& t = pose.local[i];
        glm::mat4 local = glm::mat4_cast(t.rotation);
        local[0] *= t.scale.x;
        local[1] *= t.scale.y;
        local[2] *= t.scale.z;
        local[3] = glm::vec4(t.translation, 1);
        int parent = rig->bones[i].parent;
        world[i] = parent < 0 ? local : world[static_cast<size_t>(parent)] * local;
    }
}

bool Player::layer(int id, double seconds, float weight, bool additive, int rootBone, bool loop) {
    if (!bound() || !validIndex(id, rig->clips.size()) || !std::isfinite(seconds) || seconds < 0 ||
        !blendable(weight) || (rootBone != -1 && !validIndex(rootBone, world.size())))
        return false;
    if (weight == 0)
        return true;
    Cursor cursor{id, loop, 0};
    tick(cursor, seconds);
    if (rootBone >= 0) {
        for (size_t i = 0; i < layerMask.size(); ++i) {
            int parent = rig->bones[i].parent;
            layerMask[i] = i == static_cast<size_t>(rootBone) ||
                           (parent >= 0 && layerMask[static_cast<size_t>(parent)] != 0);
        }
    }
    size_t dirty = world.size();
    for (const auto& track : rig->clips[static_cast<size_t>(id)].tracks) {
        size_t i = track.target;
        if (track.channel == Channel::weight) {
            float value = sampleTrack(track, static_cast<float>(cursor.time)).x;
            auto& w = pose.weights[i];
            w = additive ? w + weight * (value - rig->morphs[i].rest) : glm::mix(w, value, weight);
            continue;
        }
        if (rootBone >= 0 && !layerMask[i])
            continue;
        auto value = sampleTrack(track, static_cast<float>(cursor.time));
        auto& currentPose = pose.local[i];
        const auto& rest = rig->bones[i].rest;
        dirty = std::min(dirty, i);
        if (track.channel == Channel::rotation) {
            if (!validRotation(asQuat(value)))
                continue;
            auto target = glm::normalize(asQuat(value));
            auto& q = currentPose.rotation;
            if (additive)
                target = q * glm::conjugate(glm::normalize(rest.rotation)) * target;
            q = glm::normalize(glm::slerp(q, target, weight));
        } else {
            bool scale = track.channel == Channel::scale;
            auto& v = scale ? currentPose.scale : currentPose.translation;
            auto neutral = scale ? rest.scale : rest.translation;
            auto target = glm::vec3(value);
            v = additive ? v + weight * (target - neutral) : glm::mix(v, target, weight);
        }
    }
    updateWorld(dirty);
    return true;
}

bool Player::rotate(int bone, glm::quat localDelta, float weight) {
    if (!validIndex(bone, world.size()) || !validRotation(localDelta) || !blendable(weight))
        return false;
    auto& q = pose.local[static_cast<size_t>(bone)].rotation;
    q = glm::normalize(q * glm::slerp(glm::quat(1, 0, 0, 0), glm::normalize(localDelta), weight));
    updateWorld(static_cast<size_t>(bone));
    return true;
}

bool Player::retimeMorph(std::string_view name, double seconds) {
    if (!bound() || current.id < 0 || !std::isfinite(seconds) || seconds < 0 || name.empty())
        return false;
    Cursor cursor{current.id, current.loop, 0};
    tick(cursor, seconds);
    bool found = false;
    for (const auto& track : rig->clips[static_cast<size_t>(current.id)].tracks) {
        if (track.channel == Channel::weight && rig->morphs[track.target].name == name) {
            pose.weights[track.target] = sampleTrack(track, static_cast<float>(cursor.time)).x;
            found = true;
        }
    }
    return found;
}

bool Player::morph(std::string_view name, float value, float weight) {
    if (!bound() || name.empty() || !std::isfinite(value) || !blendable(weight))
        return false;
    bool found = false;
    for (size_t i = 0; i < rig->morphs.size(); ++i) {
        if (rig->morphs[i].name == name) {
            pose.weights[i] = glm::mix(pose.weights[i], value, weight);
            found = true;
        }
    }
    return found;
}

bool Player::align(int bone, glm::vec3 from, glm::vec3 to, float maxRadians, float weight) {
    // Solve the swing in parent space, preserving the twist already in the clip.
    auto index = static_cast<size_t>(bone);
    int parent = rig->bones[index].parent;
    if (parent >= 0) {
        auto basis = glm::mat3(world[static_cast<size_t>(parent)]);
        float determinant = glm::determinant(basis);
        if (!std::isfinite(determinant) || determinant == 0)
            return false;
        auto inverse = glm::inverse(basis);
        from = inverse * from;
        to = inverse * to;
    }
    float a = glm::length(from), b = glm::length(to);
    if (!std::isfinite(a + b) || a < 1e-8f || b < 1e-8f)
        return false;
    from /= a;
    to /= b;
    auto axis = glm::cross(from, to);
    float angle = std::atan2(glm::length(axis), glm::dot(from, to));
    auto rotation = glm::angleAxis(glm::min(angle, maxRadians) * weight, unitOr(axis, perpendicular(from)));
    auto& q = pose.local[index].rotation;
    q = glm::normalize(rotation * q);
    updateWorld(index);
    return true;
}

bool Player::aim(int bone, glm::vec3 localForward, glm::vec3 target, float maxRadians, float weight) {
    if (!validIndex(bone, world.size()) || !blendable(weight) || !std::isfinite(maxRadians) || maxRadians < 0)
        return false;
    const auto& joint = world[static_cast<size_t>(bone)];
    return align(bone, glm::mat3(joint) * localForward, target - glm::vec3(joint[3]), maxRadians, weight);
}

bool Player::reach(int upper, int middle, int end, glm::vec3 target, glm::vec3 pole, float weight) {
    auto precedes = [&](int ancestor, int descendant) {
        if (ancestor < 0 || !validIndex(descendant, world.size()) || ancestor >= descendant)
            return false;
        while (descendant > ancestor)
            descendant = rig->bones[static_cast<size_t>(descendant)].parent;
        return descendant == ancestor;
    };
    if (!precedes(upper, middle) || !precedes(middle, end) || !finite(target) || !finite(pole) ||
        !blendable(weight))
        return false;
    auto point = [&](int bone) { return glm::vec3(world[static_cast<size_t>(bone)][3]); };
    glm::vec3 a = point(upper), b = point(middle), c = point(end);
    float first = glm::length(b - a), second = glm::length(c - b);
    if (!(first > 1e-6f && second > 1e-6f))
        return false;

    // Solve the elbow/knee circle analytically. A parallel pole falls back to the
    // animated bend plane, then a stable perpendicular for a perfectly straight limb.
    auto direction = unitOr(target - a, unitOr(c - a, (b - a) / first));
    float reachDistance =
        glm::clamp(glm::length(target - a), glm::max(std::abs(first - second), 1e-6f), first + second);
    float along = (first * first - second * second + reachDistance * reachDistance) / (2 * reachDistance);
    float offset = std::sqrt(glm::max(0.0f, first * first - along * along));
    auto project = [&](glm::vec3 v) { return v - glm::dot(v, direction) * direction; };
    auto bend = unitOr(project(pole - a), unitOr(project(b - a), perpendicular(direction)));
    auto newMiddle = a + along * direction + offset * bend;
    auto newEnd = a + reachDistance * direction;
    auto& q1 = pose.local[static_cast<size_t>(upper)].rotation;
    auto& q2 = pose.local[static_cast<size_t>(middle)].rotation;
    auto oldUpper = q1, oldMiddle = q2;
    if (!align(upper, b - a, newMiddle - a, glm::pi<float>(), 1))
        return false;
    if (!align(middle, point(end) - point(middle), newEnd - newMiddle, glm::pi<float>(), 1)) {
        q1 = oldUpper;
        updateWorld(static_cast<size_t>(upper));
        return false;
    }
    if (weight != 1) {
        q1 = glm::normalize(glm::slerp(oldUpper, q1, weight));
        q2 = glm::normalize(glm::slerp(oldMiddle, q2, weight));
        updateWorld(static_cast<size_t>(upper));
    }
    return true;
}

bool Player::writePalette(std::span<glm::mat4> matrices) const {
    if (!bound() || matrices.size() != rig->bindings.size())
        return false;
    for (size_t i = 0; i < matrices.size(); ++i) {
        const auto& b = rig->bindings[i];
        matrices[i] = world[b.bone] * b.inverseBind;
        if (!finite(matrices[i]))
            return false;
    }
    return true;
}

bool Player::skin(std::span<Vertex> output, bool motion) {
    if (!bound() || !tables || output.size() != rig->vertices.size() || output.data() == rig->vertices.data() ||
        !writePalette(palette))
        return false;
    // Validate before writing. For an active shape the caller's distinct output
    // doubles as bind-space scratch. Save motion there before replacing positions.
    bool morphing = false;
    for (size_t i = 0; i < pose.weights.size(); ++i) {
        if (!std::isfinite(pose.weights[i]))
            return false;
        morphing |= pose.weights[i] != 0 && !rig->morphs[i].deltas.empty();
    }
    if (morphing) {
        for (size_t i = morphBegin; i < morphEnd; ++i) {
            const auto& rest = rig->vertices[i];
            const auto color = motion ? glm::vec4(output[i].position, tables->packed[i]) : rest.color;
            output[i] = rest;
            output[i].color = color;
        }
        for (size_t i = 0; i < pose.weights.size(); ++i) {
            const float w = pose.weights[i];
            if (w == 0)
                continue;
            for (const auto& delta : rig->morphs[i].deltas) {
                auto& v = output[delta.vertex];
                v.position += delta.position * w;
                v.normal += delta.normal * w;
                v.tangent += glm::vec4(delta.tangent * w, 0);
            }
        }
    }

    glm::vec3 minimumCandidate(std::numeric_limits<float>::max());
    glm::vec3 maximumCandidate = -minimumCandidate;
#if defined(_M_X64) || defined(__SSE2__)
    auto lo = _mm_set1_ps(minimumCandidate.x), hi = _mm_set1_ps(maximumCandidate.x);
#endif
    auto* influences = tables->active.data();
    size_t i = 0;
    for (const auto& run : tables->runs) {
#if defined(_M_X64) || defined(__SSE2__)
        Basis basis{};
        if (run.count == 1) {
            basis = Basis::load(palette[influences->binding]);
        } else {
            for (size_t j = 0; j < run.count; ++j)
                basis.add(palette[influences[j].binding], influences[j].factor);
        }
        Basis cofactor{cross(basis.y, basis.z), cross(basis.z, basis.x), cross(basis.x, basis.y), {}};
        auto sign = _mm_and_ps(_mm_cmplt_ps(dot(basis.x, cofactor.x), _mm_setzero_ps()), _mm_set1_ps(-0.0f));
#else
        auto transform = glm::mat4(0);
        for (size_t j = 0; j < run.count; ++j)
            transform += palette[influences[j].binding] * influences[j].factor;
        glm::mat3 basis(transform);
        glm::mat3 cofactor(glm::cross(basis[1], basis[2]), glm::cross(basis[2], basis[0]),
                           glm::cross(basis[0], basis[1]));
        float sign = glm::dot(basis[0], cofactor[0]) < 0 ? -1.0f : 1.0f;
#endif
        influences += run.count;
        for (; i < run.end; ++i) {
            auto& dst = output[i];
            const bool staged = morphing && i >= morphBegin && i < morphEnd;
            const auto& src = staged ? dst : rig->vertices[i];
            if (!staged) {
                dst.color = motion ? glm::vec4(dst.position, tables->packed[i]) : src.color;
                dst.uv = src.uv;
            }
#if defined(_M_X64) || defined(__SSE2__)
            auto p = _mm_add_ps(basis.apply(src.position), basis.t);
            dst.position = xyz(p);
            lo = _mm_min_ps(lo, p);
            hi = _mm_max_ps(hi, p);
            auto n = normalize(_mm_xor_ps(cofactor.apply(src.normal), sign), src.normal);
            auto t = basis.apply(glm::vec3(src.tangent));
            t = normalize(_mm_sub_ps(t, _mm_mul_ps(n, dot(n, t))), glm::vec3(src.tangent));
            dst.normal = xyz(n);
            dst.tangent = glm::vec4(xyz(t), _mm_cvtss_f32(_mm_xor_ps(_mm_set1_ps(src.tangent.w), sign)));
#else
            dst.position = glm::vec3(transform * glm::vec4(src.position, 1));
            minimumCandidate = glm::min(minimumCandidate, dst.position);
            maximumCandidate = glm::max(maximumCandidate, dst.position);
            dst.normal = unitOr(cofactor * src.normal * sign, src.normal);
            auto tangent = basis * glm::vec3(src.tangent);
            tangent -= glm::dot(dst.normal, tangent) * dst.normal;
            dst.tangent = glm::vec4(unitOr(tangent, glm::vec3(src.tangent)), src.tangent.w * sign);
#endif
        }
    }
#if defined(_M_X64) || defined(__SSE2__)
    minimumCandidate = xyz(lo);
    maximumCandidate = xyz(hi);
#endif
    if (!finite(minimumCandidate) || !finite(maximumCandidate))
        return false;
    lower = minimumCandidate;
    upperBound = maximumCandidate;
    return true;
}
} // namespace raysynapse::animation
