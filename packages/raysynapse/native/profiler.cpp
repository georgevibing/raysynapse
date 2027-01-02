// The profiler of a page, behind src/profiler.ts. Built for size.
#include <raysynapse/render/profile.hpp>

#include <emscripten/bind.h>

#include <list>
#include <optional>
#include <string>
#include <vector>

namespace {
using raysynapse::render::Profiler;

std::optional<Profiler> profiler;
std::vector<raysynapse::render::ProfileName> names; // The page keeps the number of each.
std::list<raysynapse::render::Zone> zones; // Those that are open now, one inside the other.

void profileStart(double target, double hitch, bool hold, unsigned frames, unsigned spans) {
    const Profiler::Settings wanted{.spans = spans, .frames = frames, .target = target, .hitch = hitch, .holdOnHitch = hold};
    zones.clear();
    names.clear();
    profiler.reset();
    profiler.emplace(wanted);
    profiler->start();
}
void profileStop() {
    zones.clear();
    if (profiler)
        profiler->stop();
}
bool profileRuns() { return profiler && profiler->running(); }
void profileFrame() {
    zones.clear();
    profiler->frame();
}
void profileSkip() { profiler->skip(); }
unsigned profileName(const std::string& text) {
    names.push_back(profiler->name(text));
    return unsigned(names.size() - 1);
}
void profileOpen(unsigned name) { zones.emplace_back(names.at(name)); }
void profileClose() {
    if (!zones.empty())
        zones.pop_back();
}
void profileCount(unsigned name, double value) { profiler->count(names.at(name), value); }
std::string profileText(unsigned kind, unsigned newest) { return !profiler ? "" : kind == 0 ? profiler->json(newest) : kind == 1 ? profiler->trace() : profiler->csv(); }
} // namespace

EMSCRIPTEN_BINDINGS(profiler) {
    using emscripten::function;
#define FUNCTION(name) function(#name, &name);
    FUNCTION(profileStart) FUNCTION(profileStop) FUNCTION(profileRuns) FUNCTION(profileFrame) FUNCTION(profileSkip) FUNCTION(profileName)
    FUNCTION(profileOpen) FUNCTION(profileClose) FUNCTION(profileCount) FUNCTION(profileText)
}
