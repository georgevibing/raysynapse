#include "playback.hpp"
#include "scene.hpp"
#include <emscripten/emscripten.h>

namespace {
coal::Shot shot;
coal::Mesh mesh;
coal::sound::Playback sounds;
std::array<std::uint32_t, 11> passes;
} // namespace

extern "C" {
EMSCRIPTEN_KEEPALIVE void soundMode(int mode) {
    sounds.set(coal::sound::Playback::Mode(mode));
}
EMSCRIPTEN_KEEPALIVE void soundFile(unsigned index, const std::byte* file, unsigned size) {
    if (index < sounds.files.size())
        sounds.supply(sounds.files[index], {file, file + size});
}
EMSCRIPTEN_KEEPALIVE int soundUpdate(float seconds, int muted) {
    return int(sounds.update(shot.frame, seconds, muted != 0));
}
EMSCRIPTEN_KEEPALIVE void soundRestart() {
    sounds.restart();
}
EMSCRIPTEN_KEEPALIVE void soundClose() {
    sounds.close();
}
EMSCRIPTEN_KEEPALIVE const char* soundState() {
    static std::string text;
    text = sounds.json();
    return text.c_str();
}
EMSCRIPTEN_KEEPALIVE unsigned lightGroups() {
    return coal::lighting.groups;
}
EMSCRIPTEN_KEEPALIVE const void* prepare() {
    mesh = coal::brazier();
    unsigned idx = 0;
    raysynapse::device::flow::step(8, [&](auto dispatch) {
        passes[idx++] = unsigned(dispatch.pass) * 4 + dispatch.field * 2 + dispatch.pressure;
    });
    return passes.data();
}
EMSCRIPTEN_KEEPALIVE const void* vertices() {
    return mesh.vertices.data();
}
EMSCRIPTEN_KEEPALIVE const void* indices() {
    return mesh.indices.data();
}
EMSCRIPTEN_KEEPALIVE unsigned vertexBytes() {
    return unsigned(mesh.vertices.size() * sizeof(coal::Vertex));
}
EMSCRIPTEN_KEEPALIVE unsigned indexBytes() {
    return unsigned(mesh.indices.size() * 4);
}
EMSCRIPTEN_KEEPALIVE void releaseMesh() {
    mesh = {};
}
EMSCRIPTEN_KEEPALIVE void capacity(unsigned n) {
    if (n <= coal::particles::MAX_COUNT)
        shot.capacity = shot.active = n;
}
EMSCRIPTEN_KEEPALIVE void restart() {
    shot.restart();
}
EMSCRIPTEN_KEEPALIVE void optics(int scatter, int refraction, int hearth, int water) {
    shot.water = water != 0;
    shot.hearth = hearth != 0;
    shot.scatter = scatter != 0;
    shot.refraction = refraction != 0;
}
EMSCRIPTEN_KEEPALIVE const void* take(unsigned width, unsigned height, unsigned tick, int film) {
    if (film)
        shot.film(tick > shot.leadIn ? tick - shot.leadIn : 0);
    else
        shot.take(tick);
    shot.update(width, height, true);
    return &shot.frame;
}
EMSCRIPTEN_KEEPALIVE const void* tick(unsigned width, unsigned height, int advance, float orbit,
                                      float elevation, float radius, float x, float y, float z, float wind,
                                      int fuel, unsigned mode, float exposure, int highOrder) {
    shot.orbit = orbit;
    shot.elevation = elevation;
    shot.radius = radius;
    shot.target = {x, y, z};
    shot.wind = wind;
    shot.fuel = fuel != 0;
    shot.mode = mode;
    shot.exposure = exposure;
    shot.highOrder = highOrder != 0;
    shot.update(width, height, advance != 0);
    return &shot.frame;
}
}
