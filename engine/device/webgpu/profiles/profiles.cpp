// SPDX-License-Identifier: MIT
// Runs one image profile of tests/pictures in a page. A native program saves a picture that waits for the
// graphics card. Here the page saves its canvas, then waits for the card and for the browser's callbacks.
#include "../../pipeline.hpp"
#include <cerrno>
#include <cstring>
#include <ctime>
#include <emscripten.h>
#include <sched.h>
#include <stdexcept>

// The build writes this table from its list of image profiles. An empty row ends it.
struct Profile {
    const char* name;
    int (*entry)(int, char**);
};
extern const Profile engineWebProfiles[];

namespace {
// False when the canvas shows no picture, as after a change of its size.
EM_ASYNC_JS(int, saveCanvas, (const char* path, float paperWhite), {
    const name = UTF8ToString(path);
    const bytes = await Module['canvas'].save(name, paperWhite);
    if (!bytes) return 0;
    FS.writeFile(name, bytes);
    return 1;
});
EM_ASYNC_JS(void, settle, (), { await Module['canvas'].settle(); });
EM_ASYNC_JS(void, rest, (double milliseconds), { await Module['canvas'].rest(milliseconds); });

void save(const std::filesystem::path& path, float paperWhite) {
    if (!saveCanvas(path.c_str(), paperWhite))
        throw std::logic_error("The canvas shows no picture to save");
    settle();
}
} // namespace

namespace engine::gpu {
void Pipeline::capture(const std::filesystem::path& path) const {
    save(path, output().paperWhite);
}
void Device::capture(const std::filesystem::path& path) const {
    save(path, 0);
}
} // namespace engine::gpu

// std::this_thread::sleep_for would keep the page busy. Programs that compile meanwhile arrive between tasks.
extern "C" int nanosleep(const timespec* time, timespec* left) {
    rest(double(time->tv_sec) * 1000 + double(time->tv_nsec) / 1e6);
    if (left)
        *left = {};
    return 0;
}
// Behind std::this_thread::yield. A loop that waits for a reading needs the callbacks as well.
extern "C" int sched_yield() {
    rest(0);
    return 0;
}

extern "C" EMSCRIPTEN_KEEPALIVE int engine_web_profile(const char* profile, const char* option) {
    char program[] = "profile", shaders[] = "/shaders", output[] = "/output";
    std::string last = option;
    char* arguments[] = {program, shaders, output, last.data(), nullptr};
    int (*entry)(int, char**) = nullptr;
    for (auto* row = engineWebProfiles; row->name; ++row)
        if (!std::strcmp(profile, row->name))
            entry = row->entry;
    if (!entry) {
        std::fprintf(stderr, "No profile named %s in this page\n", profile);
        return 2;
    }
    const int result = entry(last.empty() ? 3 : 4, arguments);
    std::fflush(nullptr);
    return result;
}
