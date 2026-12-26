#pragma once
// The joints and clips of a model without its mesh, as bytes. The renderer writes them and the physics module reads them
// for a ragdoll, because each has its own memory.

#include <engine/animation/animation.hpp>
#include <engine/animation/limbs.hpp>
#include <engine/physics/notes.hpp>

#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace package {
struct Skeleton {
    engine::animation::Rig rig;
    std::vector<engine::animation::Limb> limbs;
};
namespace detail {
using Notes = engine::physics::detail::Notes;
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

inline std::vector<std::byte> writeSkeleton(const engine::animation::Rig& rig, std::span<const engine::animation::Limb> limbs) {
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
    // A rig always has a mesh. One corner on the first joint stands for it.
    all.rig.bindings.push_back({});
    all.rig.vertices.push_back({});
    all.rig.influences.push_back({.bindings = {}, .weights = {1}});
    return all;
}
} // namespace package
