// SPDX-License-Identifier: MIT
// The requests for a recording, with tools that only write down what they are asked. No graphics card and no RenderDoc.
#include "../capture-recorder.hpp"
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <exception>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace gpu = raysynapse::gpu;
namespace {
std::vector<std::string> asked;
bool installed = false, loaded = false, refuses = false;
void ask(std::string what) {
    if (refuses)
        throw std::runtime_error("The tool refused");
    asked.push_back(std::move(what));
}
constexpr gpu::detail::CaptureRecorder recorder{
    .tool = gpu::CaptureTool::pix,
    .extension = L".wpix",
    .frames = [](const std::filesystem::path& file, unsigned count) { ask("frames " + std::to_string(count) + " " + file.filename().string()); },
    .begin = [](const std::filesystem::path& file) { ask("begin " + file.filename().string()); },
    .end = [] { ask("end"); },
};
void require(bool condition, const char* message) {
    if (!condition)
        throw std::runtime_error(message);
}
template <class Error> void refuse(auto&& call, const char* message) {
    try {
        (void)call();
    } catch (const Error&) {
        return;
    }
    throw std::runtime_error(message);
}
// As its header lists them: https://github.com/baldurk/renderdoc/blob/v1.x/renderdoc/api/app/renderdoc_app.h
struct Doc {
    static inline bool here = false, runs = false, begins = true, ends = true;
    static inline std::uint32_t files = 3;
    static inline std::string name = "C:/films/part_frame7.rdc";
    static void other() { throw std::logic_error("Called another function of RenderDoc"); }
    static void setFile(const char* path) { ask("name " + std::filesystem::path(path).filename().string()); }
    static std::uint32_t count() { return files; }
    static std::uint32_t get(std::uint32_t index, char* path, std::uint32_t* length, std::uint64_t*) {
        if (index != files - 1)
            throw std::logic_error("Asked for the name of an older file");
        *length = std::uint32_t(name.size() + 1);
        if (path)
            std::memcpy(path, name.c_str(), name.size() + 1);
        return 1;
    }
    static void begin(void*, void*) { ask("begin"), runs = begins; }
    static std::uint32_t running() { return runs; }
    static std::uint32_t end(void*, void*) {
        ask("end"), runs = false, files += ends;
        return ends;
    }
    static void next(std::uint32_t frames) { ask("frames " + std::to_string(frames)); }
    static int open(int version, void** functions) {
        const auto at = [](auto* function) { return reinterpret_cast<void*>(function); };
        static std::array<void*, 23> all;
        all.fill(at(&other));
        all[11] = at(&setFile), all[13] = at(&count), all[14] = at(&get), all[19] = at(&begin), all[20] = at(&running), all[21] = at(&end), all[22] = at(&next);
        *functions = all.data();
        return version == 10102;
    }
};
bool heard(const std::vector<std::string>& expected) { return std::exchange(asked, {}) == expected; }
} // namespace

namespace raysynapse::gpu::detail {
RenderDocEntry renderDocEntry() noexcept { return Doc::here ? &Doc::open : nullptr; }
const CaptureRecorder* captureRecorder() noexcept { return loaded ? &recorder : nullptr; }
void loadCaptureRecorder() {
    ask("load");
    loaded = installed;
}
std::string captureAdvice() { return "Install a tool"; }
} // namespace raysynapse::gpu::detail

int main() try {
    // Without a tool every answer says what is missing, and a wrong number of frames is a mistake all the same.
    require(gpu::prepareCapture() == gpu::CaptureTool::none && heard({"load"}), "Preparing looks for the tool once");
    for (const auto& answer : {gpu::captureFrames("one"), gpu::beginCapture("one"), gpu::endCapture()})
        require(!answer && answer.file.empty() && answer.text == "Install a tool", "Without a tool the answer is its advice");
    for (const unsigned count : {0u, 101u})
        refuse<std::invalid_argument>([&] { return gpu::captureFrames("one", count); }, "Accepted a wrong number of frames");

    installed = true;
    require(gpu::prepareCapture() == gpu::CaptureTool::pix && gpu::prepareCapture() == gpu::CaptureTool::pix && heard({"load"}),
            "A tool that is there is not loaded again");
    const auto folder = std::filesystem::temp_directory_path();
    auto answer = gpu::captureFrames(folder / "fight.png");
    require(answer && answer.tool == gpu::CaptureTool::pix && answer.file == folder / "fight.wpix" &&
                answer.text.starts_with("PIX records the next frame to ") && heard({"frames 1 fight.wpix"}),
            "One frame, with the extension of the tool");
    answer = gpu::captureFrames(folder / "fight", 100);
    require(answer.text.starts_with("PIX records the next 100 frames to ") && heard({"frames 100 fight.wpix"}), "Several frames");
    refuse<std::invalid_argument>([] { return gpu::captureFrames({}); }, "Accepted no name");

    // The two calls around a part of the work belong together, whatever goes wrong between them.
    refuse<std::logic_error>([] { return gpu::endCapture(); }, "Accepted an end without a beginning");
    refuse<std::invalid_argument>([] { return gpu::beginCapture({}); }, "Accepted no name");
    refuses = true;
    refuse<std::runtime_error>([&] { return gpu::beginCapture(folder / "part"); }, "Hid the refusal of the tool");
    refuses = false;
    require(heard({}), "Nothing was asked of the tool yet");
    answer = gpu::beginCapture(folder / "part");
    require(answer.text == "PIX records" && answer.file == folder / "part.wpix" && heard({"begin part.wpix"}), "The beginning, after a refusal");
    refuse<std::logic_error>([&] { return gpu::beginCapture(folder / "other"); }, "Accepted a second beginning");
    answer = gpu::endCapture();
    require(answer.text.starts_with("PIX recorded to ") && answer.file == folder / "part.wpix" && heard({"end"}), "The end names the file");
    refuse<std::logic_error>([] { return gpu::endCapture(); }, "Accepted a second end");

    // RenderDoc comes first where both are there. It gets a name without an extension and says itself what it wrote.
    Doc::here = true;
    require(gpu::captureTool() == gpu::CaptureTool::renderDoc && gpu::prepareCapture() == gpu::CaptureTool::renderDoc && heard({}), "RenderDoc comes first");
    answer = gpu::captureFrames(folder / "fight.png", 2);
    require(answer.file == folder / "fight.rdc" && answer.text.starts_with("RenderDoc records the next 2 frames to ") &&
                answer.text.ends_with("fight_frame*.rdc") && heard({"name fight", "frames 2"}),
            "Frames through RenderDoc");
    answer = gpu::beginCapture(folder / "part");
    require(answer.text == "RenderDoc records" && answer.file == folder / "part.rdc" && heard({"name part", "begin"}), "The beginning in RenderDoc");
    refuse<std::logic_error>([&] { return gpu::captureFrames(folder / "fight"); }, "Accepted frames within a recording");
    answer = gpu::endCapture();
    require(answer.text == "RenderDoc recorded to " + Doc::name && answer.file == Doc::name && heard({"end"}), "The name that RenderDoc gave");
    Doc::begins = false;
    refuse<std::runtime_error>([&] { return gpu::beginCapture(folder / "part"); }, "Hid that RenderDoc did not begin");
    Doc::begins = true, Doc::ends = false, asked.clear();
    (void)gpu::beginCapture(folder / "part");
    refuse<std::runtime_error>([] { return gpu::endCapture(); }, "Hid that RenderDoc wrote nothing");
    std::puts("Requests for recordings passed");
    return 0;
} catch (const std::exception& issue) {
    std::fprintf(stderr, "%s\n", issue.what());
    return 1;
}
