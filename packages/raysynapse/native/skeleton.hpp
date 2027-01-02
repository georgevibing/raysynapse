#pragma once
// Serialises the joints, limbs and clips of a model without its mesh. Each module has its own memory, so the renderer
// writes the bytes and the physics and animation modules read them.

#include <raysynapse/animation/animation.hpp>
#include <raysynapse/animation/limbs.hpp>
#include <raysynapse/physics/notes.hpp>

#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace package {
struct Skeleton {
    raysynapse::animation::Rig rig;
    std::vector<raysynapse::animation::Limb> limbs;
};
namespace detail {
using Notes = raysynapse::physics::detail::Notes;
inline void words(Notes& n, std::string& text) {
    text.resize(n.count(text.size(), 1));
    for (auto& letter : text)
        n(letter);
}
inline void fields(Notes& n, Skeleton& all) {
    auto& rig = all.rig;
    rig.bones.resize(n.count(rig.bones.size(), 48));
    for (auto& bone : rig.bones)
        words(n, bone.name), n(bone.parent), n(bone.rest.translation), n(bone.rest.rotation), n(bone.rest.scale);
    rig.morphs.resize(n.count(rig.morphs.size(), 8));
    for (auto& morph : rig.morphs)
        words(n, morph.name), n(morph.rest);
    rig.clips.resize(n.count(rig.clips.size(), 12));
    for (auto& clip : rig.clips) {
        words(n, clip.name), n(clip.duration);
        clip.tracks.resize(n.count(clip.tracks.size(), 20));
        for (auto& track : clip.tracks)
            n(track.channel), n(track.target), n(track.interpolation), n.list(track.times), n.list(track.values);
    }
    all.limbs.resize(n.count(all.limbs.size(), 32));
    for (auto& limb : all.limbs)
        n(limb.bone), n(limb.a), n(limb.b), n(limb.radius);
}
} // namespace detail

inline std::vector<std::byte> writeSkeleton(const raysynapse::animation::Rig& rig, std::span<const raysynapse::animation::Limb> limbs) {
    Skeleton all;
    all.rig.bones = rig.bones, all.rig.clips = rig.clips, all.limbs.assign(limbs.begin(), limbs.end());
    for (const auto& morph : rig.morphs)
        all.rig.morphs.push_back({.name = morph.name, .rest = morph.rest, .deltas = {}});
    detail::Notes out;
    detail::fields(out, all);
    return out.sealed();
}
inline std::optional<Skeleton> readSkeleton(std::span<const std::byte> bytes) {
    detail::Notes in(bytes);
    Skeleton all;
    detail::fields(in, all);
    if (!in.good() || !in.done())
        return {};
    // A valid rig has a mesh. One vertex bound to the first joint takes its place.
    all.rig.bindings.push_back({});
    all.rig.vertices.push_back({});
    all.rig.influences.push_back({.bindings = {}, .weights = {1}});
    return all;
}
} // namespace package
