#include "camera-director.hpp"
#include "camera-shots.hpp"

#include <functional>
#include <iostream>

namespace cam = raysynapse::camera;
namespace render = raysynapse::render;
using glm::vec3;

namespace {
void check(bool ok, const std::string& what) {
    if (!ok)
        throw std::runtime_error(what);
}
void close(float is, float want, float within, const std::string& what) {
    if (!(std::abs(is - want) <= within))
        throw std::runtime_error(what + ": " + std::to_string(is) + " instead of " + std::to_string(want));
}
void close(vec3 is, vec3 want, float within, const std::string& what) { close(glm::distance(is, want), 0, within, what); }
template <class Error = std::invalid_argument>
void rejects(const std::function<void()>& run, const char* word) {
    try {
        run();
    } catch (const Error& error) {
        check(std::string(error.what()).find(word) != std::string::npos, std::string("The error names the mistake: ") + error.what());
        return;
    }
    throw std::runtime_error(std::string("Accepted a mistake: ") + word);
}

void checkLens() {
    // 50 mm at f/2 on a 24 mm high sensor, sharp at 3 m, by hand: 1080 * 2500 / (2 * 2 * 24 * 2950).
    cam::State s = cam::look({0, 0, 3}, {0, 0, 0}, {.focal = 50, .stop = 2});
    const auto small = s.blur(1080, 1.78f, 1 / 60.f), large = s.blur(2160, 1.78f, 1 / 60.f);
    close(small.focusDistance, 3, 1e-5f, "It is sharp at the subject");
    close(small.defocus, 9.534f, .01f, "The radius of a 50 mm lens at f/2");
    close(large.defocus, 2 * small.defocus, 1e-3f, "The same part of the picture at twice the height");
    check(!small.limited && small.shutter == 0, "Without a shutter nothing streaks");
    close(small.maxBlurPixels, 97.2f, 1e-3f, "At most 9% of the height");
    s.lens.stop = 4;
    close(s.blur(1080, 1.78f, 0).defocus, small.defocus / 2, 1e-3f, "f/4 blurs half as much as f/2");
    s.lens = {.focal = 85, .stop = 1.2f};
    check(!s.blur(2160, 1.78f, 0).limited, "f/1.2 at three metres fits");
    s.focus = {0, 0, 2};
    const auto wide = s.blur(2160, 1.78f, 0);
    check(wide.limited && wide.maxBlurPixels == 128 && wide.defocus > 128, "A blur past the limit says so and keeps the radius of the lens");
    s.focus.reset();
    s.lens.stop = 0;
    check(s.blur(1080, 1.78f, 0).defocus == 0, "Without a stop all is sharp");
    s.lens = {.focal = 50, .frame = 16 / 9.f, .stop = 2};
    close(s.blur(1080, 8 / 9.f, 0).defocus, small.defocus / 2, 1e-3f, "A view that opens up for a narrow window blurs less");
    s.focus = vec3(0, 0, 2.99f);
    close(s.blur(1080, 1.78f, 0).focusDistance, .1f, 1e-5f, "A lens cannot focus closer than twice its focal length");
    s.focus = vec3(0, 0, 9);
    check(s.focusing() == 0 && s.blur(1080, 1.78f, 0).defocus == 0, "A point behind the camera is no focus");
    // A half-open shutter shows 1/48 s, however long a frame takes.
    s.lens.shutter = 180;
    for (const float rate : {24.f, 30.f, 60.f, 144.f, 240.f, 1000.f})
        close(s.blur(1080, 1.78f, 1 / rate).shutter / rate, 1 / 48.f, 1e-6f, "The streak lasts as long at every frame rate");
    check(std::isfinite(s.blur(1080, 1.78f, 1e-30f).shutter) && s.blur(1080, 1.78f, 0).shutter == 0, "A frame without length");
    // f/8 and 1/48 s at ISO 100 are EV 11.58.
    close(float(cam::Lens{.stop = 8, .shutter = 180}.photo().ev100()), 11.585f, .001f, "The exposure of a photo");
    rejects([] { (void)cam::Lens{}.photo().exposure(); }, "aperture");
}

void checkSample() {
    const cam::Key one[] = {{.at = 0, .eye = {1, 2, 3}, .target = {0, 0, 0}, .focal = 50}};
    close(cam::sample(one, 7).eye, {1, 2, 3}, 0, "One key stands still");
    const cam::Key keys[] = {
        {.at = 0, .eye = {6, 1.2f, 8}, .target = {0, 1, 0}, .focal = 35, .stop = 4},
        {.at = 1.5f, .eye = {5, 1.3f, 5}, .target = {0, 1.2f, 0}, .roll = .05f, .focal = 40, .stop = 2.8f},
        {.at = 4, .eye = {2, 1.5f, 3}, .target = {0, 1.5f, 0}, .focal = 50, .stop = 2, .focus = vec3(0, 1.5f, .2f), .rest = true},
        {.at = 5, .eye = {2, 1.5f, 3}, .target = {0, 1.5f, 0}, .focal = 50, .stop = 2},
    };
    for (const auto& k : keys) {
        const auto s = cam::sample(keys, k.at);
        close(s.eye, k.eye, 1e-5f, "It passes through every key");
        close(s.forward(), glm::normalize(k.target - k.eye), 1e-5f, "It looks at the target of the key");
        close(s.lens.focal, k.focal, 1e-3f, "It has the lens of the key");
        close(s.lens.stop, k.stop, 1e-3f, "It has the stop of the key");
        close(*s.focus, k.focus.value_or(k.target), 1e-5f, "It is sharp where the key is");
        close(s.roll, k.roll, 1e-6f, "It leans like the key");
    }
    close(cam::sample(keys, 99).eye, keys[3].eye, 1e-5f, "It stands after the last key");
    close(cam::sample(keys, -1).eye, keys[0].eye, 1e-5f, "It stands before the first key");
    close(cam::sample(keys, 4.5f).eye, keys[3].eye, 1e-5f, "Two equal keys stand still");
    // The velocity is continuous at a key and zero at a key with `rest`.
    const auto speed = [&](float t) { return (cam::sample(keys, t + 5e-3f).eye - cam::sample(keys, t).eye) / 5e-3f; };
    close(speed(1.5f), speed(1.495f), .06f, "The speed goes on through a key");
    check(glm::length(speed(3.99f)) < .05f, "It comes to rest where the key asks");
    check(glm::length(speed(0)) > .5f, "The first key is in motion");
    // Unevenly spaced keys do not cause overshoot.
    const cam::Key uneven[] = {{.at = 0, .eye = {0, 0, 0}, .target = {0, 0, -9}}, {.at = 1, .eye = {10, 0, 0}, .target = {0, 0, -9}},
                               {.at = 2, .eye = {10.1f, 0, 0}, .target = {0, 0, -9}}, {.at = 3, .eye = {20, 0, 0}, .target = {0, 0, -9}}};
    float before = -1;
    for (int i = 0; i <= 300; ++i) {
        const float x = cam::sample(uneven, i / 100.f).eye.x;
        check(x >= before - 1e-4f, "It never swings back at " + std::to_string(i / 100.f) + " s");
        before = x;
    }
    // Two keys with opposite view directions: the interpolated target passes through the eye.
    const cam::Key about[] = {{.at = 0, .eye = {1, 2, 3}, .target = {1, 2, 0}, .rest = true}, {.at = 1, .eye = {1, 2, 3}, .target = {1, 2, 6}, .rest = true}};
    for (int i = 0; i <= 1000; ++i) {
        const auto forward = cam::sample(about, i / 1000.f).forward();
        close(std::abs(forward.z), 1, 1e-4f, "It looks one way or the other");
    }
    const cam::Key blind[] = {{.at = 0}, {.at = 1, .eye = {4, 0, 0}, .target = {4, 0, 0}}};
    rejects([&] { (void)cam::sample(blind, 0); }, "Key 1 of a shot needs a target");
    rejects([] { (void)cam::sample({}, 0); }, "needs at least one key");
    const cam::Key wrong[] = {{.at = 0}, {.at = 2}, {.at = 2}};
    rejects([&] { (void)cam::sample(wrong, 0); }, "Key 2");
    // The same shot relative to an object that has moved and turned.
    const auto door = glm::rotate(glm::translate(glm::mat4(1), vec3(10, 0, 4)), .7f, vec3(0, 1, 0));
    const auto s = cam::sample(keys, 1.5f), t = cam::within(door, s);
    close(t.eye, vec3(door * glm::vec4(s.eye, 1)), 1e-4f, "The shot moves with its place");
    close(t.forward(), glm::mat3(door) * s.forward(), 1e-4f, "It turns with its place");
    close(t.roll, s.roll, 1e-3f, "It leans as before");
    close(t.focusing(), s.focusing(), 1e-3f, "It stays sharp");
}

void checkRail() {
    const vec3 points[] = {{0, 2, 0}, {10, 2, 0}, {10, 2, 10}, {11, 2, 12}};
    const cam::Rail rail(points);
    close(rail.at(0), points[0], 0, "The rail starts at its first point");
    close(rail.at(1e9f), points[3], 1e-5f, "It ends at its last");
    check(rail.length() > 21.5f && rail.length() < 25, "It is a little longer than straight lines: " + std::to_string(rail.length()));
    for (const vec3 p : points)
        close(rail.at(rail.nearest(p)), p, 1e-3f, "It passes through its points");
    // A steady speed along it, in small steps.
    for (float m = 0; m + .1f < rail.length(); m += .1f)
        close(glm::distance(rail.at(m), rail.at(m + .1f)), .1f, 2e-3f, "A metre is a metre everywhere");
    close(rail.nearest({4, 0, -3}), rail.nearest({4, 2, 0}), .5f, "The nearest place is across from the walker");
    rejects([] { const vec3 same[] = {{0, 0, 0}, {0, 0, 0}}; (void)cam::Rail(same); }, "Point 1");
    rejects([] { const vec3 one[] = {{0, 0, 0}}; (void)cam::Rail(one); }, "two points");
}

const cam::Key wide[] = {{.at = 0, .eye = {6, 1, 8}, .target = {0, 1, 0}}, {.at = 2, .eye = {4, 1, 6}, .target = {0, 1, 0}}};
const cam::Key face[] = {{.at = 0, .eye = {1, 1.6f, 1}, .target = {0, 1.6f, 0}, .focal = 85, .stop = 2}};

void checkFilm() {
    const cam::Shot shots[] = {{.keys = wide}, {.keys = face, .seconds = 1.5f, .handheld = .5f}};
    cam::Film film(shots);
    check(!film.playing() && film.length() == 3.5f, "A film has a length and waits");
    // Every frame rate shows the same picture at the same time, with one cut.
    for (const float rate : {24.f, 60.f, 144.f}) {
        cam::Director d;
        film.play();
        int cuts = 0, spoken = 0;
        float t = 0;
        for (;; t += 1 / rate) {
            film.update(t == 0 ? 0 : 1 / rate);
            spoken += film.passed(0) + film.passed(2.25f);
            if (!film.playing())
                break;
            close(film.time(), t, 1e-3f, "The clock of the film");
            const auto s = film.state();
            close(s.eye, film.shot() == 0 ? cam::sample(wide, t).eye : face[0].eye, 2e-3f, "Playing equals sampling");
            check(film.shot() == (film.time() >= 2 ? 1u : 0u), "The second shot starts on time");
            d.offer(0, s, {.name = "film"});
            d.step(1 / rate);
            cuts += d.changed() == cam::Change::jump;
            check(d.changed() != cam::Change::guess, "No cut is a guess");
        }
        close(t, 3.5f, 2 / rate, "The film ends after its shots");
        check(cuts == 1 && spoken == 2, "One cut and each moment once, not " + std::to_string(cuts) + " and " + std::to_string(spoken));
        film.update(1 / rate);
        check(!film.passed(3.5f) && !film.passed(0), "A moment passes only once");
    }
    // Going to a moment equals playing up to it.
    film.play(2.5f);
    film.update(1 / 60.f);
    check(film.time() == 2.5f && film.shot() == 1 && film.state().eye == face[0].eye && film.state().handheld == .5f, "It shows the moment asked for");
    const auto old = film.state().jumps;
    film.play(2.5f);
    check(film.state().jumps != old, "Going to a moment cuts");
    film.stop();
    check(!film.playing(), "A film can be skipped");
    rejects([] { const cam::Shot none[] = {{.keys = face}}; (void)cam::Film(none); }, "no length");
    rejects<std::logic_error>([] { cam::Film().play(); }, "at least one shot");
}

void checkShake() {
    const auto still = cam::look({0, 1, 5}, {0, 1, 0});
    const auto run = [&](float rate, float strength, cam::Comfort comfort, float handheld, float end) {
        cam::Director d;
        d.comfort = comfort;
        auto s = still;
        s.handheld = handheld;
        float most = 0;
        for (float t = 0; t < end - 1e-4f; t += 1 / rate) {
            if (t == 0)
                d.shake(strength);
            d.offer(0, s);
            d.step(1 / rate);
            check(d.shown().yaw == s.yaw && d.shown().pitch == s.pitch, "What the game aims with stands still");
            check(d.frame(1, 1).camera.eye == s.eye, "The eye stays in its place");
            check(d.changed() == cam::Change::none || t == 0, "Shaking is no cut");
            most = std::max(most, std::acos(std::min(1.f, glm::dot(d.frame(1, 1).camera.forward, s.forward()))));
        }
        return std::pair(most, d.frame(1, 1).camera);
    };
    const auto [hard, a] = run(60, 1, {}, 0, .4f);
    const auto [soft, b] = run(60, .3f, {}, 0, .4f);
    check(hard > .02f && hard < .12f && soft < .2f * hard, "Strength decides: " + std::to_string(hard) + " and " + std::to_string(soft));
    close(run(144, 1, {}, 0, .4f).second.forward, a.forward, .006f, "The same shake at every frame rate");
    check(run(60, 1, {}, 0, .4f).second.forward == a.forward, "The same shake every time");
    check(run(60, 1, {.shake = 0}, 1, .4f).first < 1e-3f, "A player can turn it off");
    check(run(60, 1, {}, 0, 1.2f).second.forward == still.view(1).forward, "It ends");
    const float hand = run(60, 0, {}, 1, 8).first;
    check(hand > .003f && hand < .04f, "A hand sways a little: " + std::to_string(hand));

    cam::Director d;
    d.comfort = {.motionBlur = 0, .focusBlur = .5f};
    auto s = still;
    s.lens = {.focal = 50, .stop = 2, .shutter = 180};
    d.offer(0, s);
    d.step(1 / 60.f);
    const auto blur = d.frame(1920, 1080).blur;
    close(blur.defocus, .5f * s.blur(1080, 16 / 9.f, 1 / 60.f).defocus, 1e-4f, "A player can halve the focus blur");
    check(blur.shutter == 0, "A player can turn motion blur off");
}

// Focus and stop travel with a blend.
void checkFocus() {
    cam::Director d;
    const auto play = cam::look({0, 1, 5}, {0, 1, 0});
    auto film = cam::look({0, 1, 5}, {0, 1, 0}, {.focal = 50, .stop = 2, .shutter = 180});
    film.focus = vec3(0, 1, 3);
    d.offer(0, play);
    d.step(1 / 60.f);
    float before = 0;
    for (int i = 0; i < 70; ++i) {
        d.offer(0, play);
        d.offer(1, film, {.priority = 1, .enter = 1});
        d.step(1 / 60.f);
        const auto blur = d.frame(1920, 1080).blur;
        check(blur.defocus >= before - 1e-3f, "The blur grows with the blend");
        if (blur.defocus > 0)
            close(blur.focusDistance, 2, 1e-3f, "It is sharp where the new camera is");
        before = blur.defocus;
    }
    close(before, film.blur(1080, 16 / 9.f, 1 / 60.f).defocus, 1e-4f, "It ends at the lens of the new camera");
}
} // namespace

int main() {
    try {
        checkLens();
        checkSample();
        checkRail();
        checkFilm();
        checkShake();
        checkFocus();
        std::cout << "Camera shot tests passed\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
