// SPDX-License-Identifier: MIT
// The order of the steps of a view: the rules themselves, and the order in which each adapter records. The adapters are
// read from their sources, so a step in a wrong place fails here without a graphics card. Builds with tests check the
// same rules while they draw.
#include "../../passes/frame-order.hpp"
#include <algorithm>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <vector>

namespace {
namespace fo = engine::gpu::passes::frame;
using fo::Step;

void require(bool ok, const std::string& message) {
    if (!ok)
        throw std::runtime_error(message);
}
std::string name(Step step) {
    return std::string(fo::names[std::size_t(step)]);
}

// Why the steps cannot come in this order. Empty when they can.
template <fo::Api api> std::string refusal(const std::vector<Step>& steps) {
    fo::Order<api, true> order;
    try {
        for (const auto step : steps)
            order(step);
    } catch (const std::logic_error& error) {
        return error.what();
    }
    return {};
}

template <fo::Api api> void rules() {
    for (const auto& rule : fo::rules) {
        require(rule.before != rule.after && rule.on && !rule.reason.empty(), "A rule without an effect or a reason");
        const bool bound = rule.on & api;
        const auto why = refusal<api>({rule.after, rule.before});
        // Another rule can bind the same two steps on this API, for a reason of its own.
        const bool other = std::ranges::any_of(fo::rules, [&](const fo::Rule& r) { return r.on & api && r.before == rule.before && r.after == rule.after; });
        require(why.empty() != other && (!bound || why.contains(rule.reason)), name(rule.before) + " after " + name(rule.after) + ": " + why);
        require(!bound || refusal<api>({rule.before, rule.after}).empty(), "Two rules ask for the opposite: " + name(rule.before) + ", " + name(rule.after));
    }
    require(!refusal<api>({fo::opaque, fo::fog}).empty(), "A step after the solid surfaces");
    fo::Order<api, false> silent;
    silent(fo::opaque), silent(fo::sky); // A build without the check never throws.
}

// One report, and the call that has to follow it before the next report.
struct Report {
    Step step;
    std::string_view call;
};
struct Part {
    Step step;
    std::string text;
};
// The recording of a view, cut at its reports.
std::vector<Part> parts(const std::string& source, const std::string& file) {
    constexpr std::string_view mark = "steps(fo::";
    auto at = source.find("fo::Order<fo::");
    require(at != std::string::npos && source.find("fo::Order<fo::", at + 1) == std::string::npos, file + " needs one order of steps");
    std::vector<Part> all;
    for (at = source.find(mark, at); at != std::string::npos;) {
        const auto word = at + mark.size(), end = source.find(')', word);
        const auto found = std::ranges::find(fo::names, std::string_view(source).substr(word, end - word));
        require(found != fo::names.end(), file + " reports an unknown step");
        const auto next = source.find(mark, end);
        const auto step = Step(found - fo::names.begin());
        all.push_back({step, source.substr(at, step == fo::opaque ? 12'000 : next - at)});
        if (step == fo::opaque) {
            require(next == std::string::npos, file + " reports a step after the solid surfaces");
            return all;
        }
        at = next;
    }
    throw std::runtime_error(file + " never reports its solid surfaces");
}

template <fo::Api api> std::string refusal(const std::vector<Part>& recording) {
    std::vector<Step> steps;
    for (const auto& part : recording)
        steps.push_back(part.step);
    return refusal<api>(steps);
}

template <fo::Api api> void adapter(const std::string& file, const std::vector<Report>& expected) {
    std::ifstream in(std::string(ENGINE_DEVICE_SOURCES) + '/' + file, std::ios::binary);
    const std::string source(std::istreambuf_iterator<char>(in), {});
    const auto recording = parts(source, file);
    // Each report stands before the call that it speaks for. Where the two stand is up to the rules.
    const auto matches = [&](const std::vector<Part>& list) {
        auto open = expected;
        for (const auto& part : list) {
            const auto found = std::ranges::find(open, part.step, &Report::step);
            if (found == open.end())
                return file + " reports " + name(part.step) + " once more than expected";
            if (!part.text.contains(found->call))
                return file + " no longer calls " + std::string(found->call) + " right after it reports " + name(part.step);
            open.erase(found);
        }
        return open.empty() ? std::string() : file + " no longer reports " + name(open.front().step);
    };
    require(refusal<api>(recording).empty(), file + ": " + refusal<api>(recording));
    require(matches(recording).empty(), matches(recording));

    // The controls. Whatever a rule forbids has to fail when the source does it.
    unsigned moved = 0;
    for (const auto& rule : fo::rules) {
        const auto of = [&](Step step) { return std::ranges::find(recording, step, &Part::step); };
        if (!(rule.on & api) || of(rule.before) == recording.end() || of(rule.after) == recording.end())
            continue;
        auto wrong = recording;
        const auto from = wrong.begin() + (of(rule.before) - recording.begin()), to = wrong.begin() + (of(rule.after) - recording.begin());
        require(from < to, file + ": " + name(rule.before) + " is not before " + name(rule.after));
        std::rotate(from, from + 1, to + 1);
        require(!refusal<api>(wrong).empty(), file + ": nobody notices " + name(rule.before) + " after " + name(rule.after));
        ++moved;
    }
    // A call that moves away from its report.
    auto apart = recording;
    std::swap(apart[0].text, apart[1].text);
    require(!matches(apart).empty(), file + ": nobody notices a call without its report");
    std::printf("%s: %zu steps in order, %u wrong places refused\n", file.c_str(), recording.size(), moved);
}
} // namespace

int main() try {
    rules<fo::d3d12>();
    rules<fo::webgpu>();
    rules<fo::vulkan>();
    adapter<fo::d3d12>("d3d12/transport.cpp",
                       {{fo::sky, "openSky.encode("}, {fo::lights, "lightUpload.record("}, {fo::smoke, "volumes.step("},
                        {fo::pose, "poseOwner->encode("}, {fo::trees, "rays->update("}, {fo::bounce, "diffuse.encode("},
                        {fo::pages, "\"Shadow page\""}, {fo::sun, "states.light"}, {fo::air, "falling.share("},
                        {fo::fog, "fogVolume("}, {fo::smokeLight, "volumes.shine("}, {fo::clusters, "picks.pick("},
                        {fo::visibility, "depthFirst(opaqueDraws, true)"}, {fo::surfaces, "capture(packet.mirrorDraws, true)"},
                        {fo::reflections, "reflect.computeTrace("}, {fo::depth, "depthFirst(opaqueDraws, whole)"},
                        {fo::contacts, "contacts.record("}, {fo::trees, "rayShadows.scene.update("},
                        {fo::rays, "rayShadows.record("}, {fo::points, "lightPoints.record("},
                        {fo::ambient, "cameraWork.sample(cameraInputs(), mx::Reader::ambient"}, {fo::opaque, "materialPass.opaque("}});
    adapter<fo::webgpu>("webgpu/transport.cpp",
                        {{fo::sky, "openSky->encode("}, {fo::lights, "encoder.CopyBufferToBuffer(openSky->shares()"},
                         {fo::smoke, "volumes.step("}, {fo::bounce, "solveDiffuse("}, {fo::pose, "poseOwner->encode("},
                         {fo::pages, "updatePages("}, {fo::sun, "pass(\"Reflective shadow map\""}, {fo::air, "falling->share("},
                         {fo::fog, "fog.record("}, {fo::smokeLight, "volumes.shine("}, {fo::clusters, "picks.pick("},
                         {fo::visibility, "depthPass(true, true)"}, {fo::surfaces, "pass(\"Reflection surfaces\""},
                         {fo::reflections, "reflect.reflect("}, {fo::depth, "depthPass(true, atPoints.occlusion"},
                         {fo::contacts, "contacts.record("}, {fo::points, "lightPoints.record("},
                         {fo::ambient, "cameraWork.sample(cameraInputs(), mx::Reader::ambient"}, {fo::opaque, "pass(split ? \"Opaque\""}});
    adapter<fo::vulkan>("vulkan/transport-passes.cpp",
                        {{fo::sky, "opened->encode(cmd)"}, {fo::lights, "p.diffuse->uploadLights(cmd)"}, {fo::smoke, "p.volumes->step("},
                         {fo::bounce, "p.diffuse->encode(cmd"}, {fo::edits, "geometry.copyEdits("}, {fo::pose, "geometry.use(cmd)"},
                         {fo::trees, "p.trace->encode(cmd)"}, {fo::trees, "p.rays->build(cmd)"}, {fo::pages, "p.pages->encode("},
                         {fo::sun, "beginPass(cmd, p.sunPass"}, {fo::air, "p.weather->encode("}, {fo::fog, "p.fog.record("},
                         {fo::smokeLight, "p.volumes->shine("}, {fo::clusters, "picks->camera(cmd)"}, {fo::surfaces, "capture(packet.mirrorDraws)"},
                         {fo::reflections, "camera.reflection->encode("}, {fo::visibility, "drawDepth(false)"},
                         {fo::depth, "drawDepth(false)"}, {fo::points, "p.points.record("}, {fo::ambient, "cameraWork.sample(cameraInputs(), mx::Reader::ambient"},
                         {fo::rays, "p.rays->encode(cmd)"}, {fo::contacts, "p.contacts.record("}, {fo::opaque, "materialPass.opaque("}});
} catch (const std::exception& error) {
    std::fprintf(stderr, "%s\n", error.what());
    return 1;
}
