// SPDX-License-Identifier: MIT
#include "passes/effect-plan.hpp"
#include "clusters.hpp"
#include "hidden.hpp"
#include "pipeline.hpp"

namespace engine::gpu::passes::effects {
namespace {
constexpr const char* few = "This device allows too few resources for a compute shader";
bool fitsClusters(const Limits& most) {
    return most.buffers >= 8 && most.tables >= 4 && most.constants >= sizeof(clusters::Constants) && most.groups >= 32768 &&
           most.invocations >= 128 && most.binding >= 12ull * clusters::Room::LEAST; // Twelve bytes for each triangle.
}
bool fitsHiding(const Limits& most) {
    return most.buffers >= 4 && most.groups >= hidden::COMMANDS && most.streams >= 4 && most.attributes >= 9;
}
} // namespace

Plan plan(const Quality& q, const Abilities& can) {
    Plan p;
    if (q.virtualGeometry)
        p.noClusters = can.clusters ? can.clusters : fitsClusters(can.limits) ? nullptr : few;
    p.noHiding = can.hiding ? can.hiding : fitsHiding(can.limits) ? nullptr : few;
    p.picks = q.virtualGeometry && !p.noClusters;
    p.hiding = q.occlusionCulling && !p.noHiding;
    p.farthest = p.picks || p.hiding;
    p.hosted = q.resolve || q.field.enabled();
    const bool lit = q.photometric && !can.traces;
    p.lightPoints = lit && (q.diffuseGrid || q.ambientOcclusion) && (can.pointsAlone || (q.shadowPages && !q.differentialMotion));
    p.bounce = lit && q.diffuseGrid;
    p.contacts = lit && q.contactShadows;
    p.air = lit && !q.atmosphere;
    p.sceneCopy = q.lobes || can.seeing;
    p.history = q.temporalScale != TemporalScale::off || (q.photometric && q.upscale.has_value());
    p.depthBefore = p.hiding || p.contacts || p.lightPoints || (q.rayShadows && can.rayShadows);
    p.depthFirst = p.depthBefore || p.picks;
    p.resumes = q.volumes || q.openSky || p.sceneCopy;
    p.depthAfter = q.ambientOcclusion || q.volumes || q.openSky || can.seeing || can.upscales;
    p.samples[0] = unsigned(q.sceneSamples);
    // An upscaler draws with one profile at a time, and makes what the other needs when it is chosen.
    if (q.alternateRaster && !q.upscale && q.alternateRaster->sceneSamples != q.sceneSamples)
        p.samples[1] = unsigned(q.alternateRaster->sceneSamples);
    return p;
}
} // namespace engine::gpu::passes::effects
