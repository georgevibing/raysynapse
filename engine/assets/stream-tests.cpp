// Byte loading and background streaming for scene packs. Pass one valid scene pack.
// Without a worker thread the worker cases are skipped after checking the fallback report.
#include "stream.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace {
using namespace engine::assets;
using engine::render::Scene;

void check(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}

std::vector<std::byte> readFile(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary | std::ios::ate);
    check(input.good(), "Cannot open the scene pack fixture");
    const auto size = static_cast<size_t>(input.tellg());
    std::vector<std::byte> bytes(size);
    input.seekg(0);
    input.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(size));
    check(input.good(), "Cannot read the scene pack fixture");
    return bytes;
}

void writeFile(const std::filesystem::path& path, std::span<const std::byte> bytes) {
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    output.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    check(output.good(), "Cannot write a test pack");
}

// The message of the runtime error thrown by load, or empty if it succeeded.
template <class Load> std::string failure(Load&& load) {
    try {
        (void)load();
    } catch (const std::runtime_error& error) {
        return error.what();
    }
    return {};
}

template <class Call> bool invalidArgument(Call&& call) {
    try {
        call();
    } catch (const std::invalid_argument&) {
        return true;
    }
    return false;
}

template <class T> bool sameBytes(const std::vector<T>& a, const std::vector<T>& b) {
    return a.size() == b.size() && (a.empty() || std::memcmp(a.data(), b.data(), a.size() * sizeof(T)) == 0);
}

bool same(const Scene& a, const Scene& b) {
    if (a.nodes.size() != b.nodes.size() || a.draws.size() != b.draws.size() ||
        a.materials.size() != b.materials.size() || a.textures.size() != b.textures.size())
        return false;
    for (size_t i = 0; i < a.nodes.size(); ++i) {
        const auto &x = a.nodes[i], &y = b.nodes[i];
        if (x.name != y.name || x.parent != y.parent || x.local != y.local || x.world != y.world ||
            x.visible != y.visible)
            return false;
    }
    for (size_t i = 0; i < a.draws.size(); ++i) {
        const auto &x = a.draws[i], &y = b.draws[i];
        if (x.node != y.node || x.material != y.material || x.firstIndex != y.firstIndex ||
            x.indexCount != y.indexCount || x.minimum != y.minimum || x.maximum != y.maximum)
            return false;
    }
    for (size_t i = 0; i < a.materials.size(); ++i) {
        const auto &x = a.materials[i], &y = b.materials[i];
        if (x.name != y.name || x.base != y.base || x.emissive != y.emissive || x.roughness != y.roughness ||
            x.metallic != y.metallic || x.normalScale != y.normalScale || x.cutoff != y.cutoff ||
            x.albedo != y.albedo || x.normal != y.normal || x.orm != y.orm || x.blend != y.blend ||
            x.doubleSided != y.doubleSided)
            return false;
    }
    for (size_t i = 0; i < a.textures.size(); ++i) {
        const auto &x = a.textures[i], &y = b.textures[i];
        if (x.name != y.name || x.width != y.width || x.height != y.height || x.levels != y.levels ||
            x.format != y.format || x.bytes != y.bytes)
            return false;
    }
    return sameBytes(a.vertices, b.vertices) && a.indices == b.indices;
}

struct Tagged {
    int tag = 0;
    Scene scene;
};

// Poll as a frame loop would until the latest submission finishes.
template <class T> LoadStatus settle(Stream<T>& stream, int* polls = nullptr) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(60);
    for (;;) {
        const auto status = stream.poll();
        if (polls)
            ++*polls;
        if (status != LoadStatus::loading)
            return status;
        check(std::chrono::steady_clock::now() < deadline, "Stream did not settle");
        if (stream.threaded())
            std::this_thread::yield();
    }
}

void waitFor(const std::atomic<bool>& flag) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(60);
    while (!flag.load()) {
        check(std::chrono::steady_clock::now() < deadline, "Worker never started the decode");
        std::this_thread::yield();
    }
}

void bytesMatchFile(const std::filesystem::path& path, const std::vector<std::byte>& bytes) {
    const ReadOptions options{.reserve = {8, 24}};
    const auto fromFile = loadScene(path, options);
    const auto fromBytes = loadScene(std::span(bytes), options);
    check(same(fromFile, fromBytes), "Byte load differs from file load");
    check(fromBytes.vertices.capacity() >= fromBytes.vertices.size() + 8 &&
              fromBytes.indices.capacity() >= fromBytes.indices.size() + 24,
          "Byte load ignored the requested reserve");

    // A pack inside a larger host buffer parses in place.
    std::vector<std::byte> framed(bytes.size() + 32, std::byte{0x5a});
    std::memcpy(framed.data() + 16, bytes.data(), bytes.size());
    check(same(fromFile, loadScene(std::span<const std::byte>(framed).subspan(16, bytes.size()))),
          "Embedded byte range differs from file load");

    // Options reject identically on both paths when both supply the same sourceName.
    const auto vertices = static_cast<uint32_t>(fromFile.vertices.size());
    const auto textures = static_cast<uint32_t>(fromFile.textures.size());
    const std::string pathName = path.string();
    for (const auto& bad :
         {ReadOptions{.magic = "UNKNOWN1"}, ReadOptions{.minimumTextures = textures + 1},
          ReadOptions{.expectedVertices = vertices + 1}, ReadOptions{.coordinateLimit = 1e-6f}}) {
        auto memBad = bad;
        memBad.sourceName = pathName;
        const auto file = failure([&] { return loadScene(path, bad); });
        const auto memory = failure([&] { return loadScene(std::span(bytes), memBad); });
        check(!file.empty() && file == memory && file.find(pathName) != std::string::npos,
              "Byte and file loads disagree on rejected options");
    }
}

void truncatedAndTrailing(const std::filesystem::path& path, const std::vector<std::byte>& bytes) {
    const std::span<const std::byte> all(bytes);
    check(failure([&] { return loadScene(all.first(0)); }) == "Truncated asset pack", "Accepted empty bytes");
    const auto step = std::max<size_t>(1, bytes.size() / 509);
    for (size_t n = 0; n < bytes.size(); n += step)
        check(!failure([&] { return loadScene(all.first(n)); }).empty(), "Accepted a truncated byte pack");
    const auto shortened = all.first(bytes.size() - 1);
    const auto truncated = failure([&] { return loadScene(shortened); });
    check(!truncated.empty(), "Accepted a pack missing its final byte");

    auto longer = bytes;
    longer.push_back(std::byte{0});
    check(failure([&] { return loadScene(longer); }) == "Trailing data in asset pack",
          "Accepted a trailing byte");
    longer.resize(bytes.size() + 4096);
    check(failure([&] { return loadScene(longer); }) == "Trailing data in asset pack",
          "Accepted trailing data");

    // The file overload reports the same errors prefixed with the file path.
    const auto scratch = std::filesystem::path(path).concat(".bytes-check");
    const std::string scratchName = scratch.string();
    writeFile(scratch, shortened);
    check(failure([&] { return loadScene(scratch); }) == scratchName + ": " + truncated,
          "File and byte truncation errors differ");
    writeFile(scratch, longer);
    check(failure([&] { return loadScene(scratch); }) == scratchName + ": Trailing data in asset pack",
          "File and byte trailing errors differ");
    std::filesystem::remove(scratch);

    // A load under a raised cancel flag stops at its first read. Later loads are unaffected.
    std::atomic<bool> stop{true};
    {
        const CancelScope scope(stop);
        check(failure([&] { return loadScene(all); }) == "Asset load cancelled", "Cancel scope ignored");
    }
    check(failure([&] { return loadScene(all); }).empty(), "Cancel scope leaked past its lifetime");
}

// Cancellation follows the scope active at each read, not the one where the reader was opened.
// Pass a path or a byte span.
template <class Input> void scopedReader(const Input& input, const Scene& expected) {
    auto stop = std::make_unique<std::atomic<bool>>(false);
    std::optional<Reader> raised, released;
    {
        const CancelScope scope(*stop);
        raised.emplace(input);
        released.emplace(input);
    }
    stop->store(true);
    check(same(readScene(*raised), expected), "An escaped reader still observed its old scope");
    stop.reset();
    check(same(readScene(*released), expected), "An escaped reader depends on a destroyed flag");

    // A reader opened earlier obeys a later scope. A read stopped before its first slice consumes
    // nothing, so the same reader can finish once the scope ends.
    Reader early(input);
    const std::atomic<bool> outer{true}, inner{false};
    {
        const CancelScope scope(outer);
        check(failure([&] { return readScene(early); }) == "Asset load cancelled",
              "A reader opened before the scope ignored it");
        {
            const CancelScope nested(inner);
            Reader reader(input);
            check(same(readScene(reader), expected), "The innermost scope did not apply");
        }
        check(failure([&] { return readScene(early); }) == "Asset load cancelled",
              "Leaving a nested scope did not restore the outer scope");
    }
    check(same(readScene(early), expected), "A cancelled read consumed pack data");
}

// The decoder owns its magic text. Callers may mutate or free theirs and move the decoder.
void decoderOwnsMagic(const std::vector<std::byte>& bytes, const Scene& expected) {
    constexpr std::string_view signature = "CUSTOM01";
    auto custom = bytes;
    check(custom.size() >= signature.size(), "Scene pack fixture has no header");
    std::memcpy(custom.data(), signature.data(), signature.size());
    const auto source = Source::memory(custom);

    using Decoder = decltype(sceneDecoder());
    auto magic = std::make_unique<std::string>(signature);
    auto original = std::make_unique<Decoder>(sceneDecoder({.magic = *magic}));
    const Decoder copied = *original;
    const Decoder moved = std::move(*original);
    original.reset();
    *magic = "MUTATED1"; // Same length, so a retained view would see the new text.
    check(same(copied(source), expected), "A copied decoder lost its magic");
    magic.reset();
    const Decoder again = moved;
    check(same(moved(source), expected) && same(again(source), expected), "A moved decoder lost its magic");
    check(failure([&] { return sceneDecoder()(source); }) == "Unsupported scene pack",
          "Decoder ignored a magic mismatch");

    // The host reuses its string as soon as the load is queued.
    for (const auto schedule : {Schedule::cooperative, Schedule::automatic}) {
        Stream<Scene> loads(StreamOptions{.schedule = schedule});
        std::string reused(signature);
        (void)loads.submit(source, sceneDecoder({.magic = reused}));
        reused = "MUTATED1";
        check(settle(loads) == LoadStatus::ready, "Changing the magic after submit broke the load");
        const auto scene = loads.take();
        check(scene && same(*scene, expected), "Queued decoder result differs");
    }
}

void cooperative(const std::filesystem::path& path, const std::vector<std::byte>& bytes,
                 const Scene& expected) {
    constexpr size_t chunk = 64;
    Stream<Scene> loads({.schedule = Schedule::cooperative, .chunkBytes = chunk});
    check(!loads.threaded() && loads.fallback().empty() && loads.poll() == LoadStatus::idle && !loads.take(),
          "Idle cooperative stream");
    const auto ticket = loads.submit(Source::file(path), sceneDecoder());
    int polls = 0;
    check(settle(loads, &polls) == LoadStatus::ready, "Cooperative file load failed");
    const auto chunks = std::max<size_t>((bytes.size() + chunk - 1) / chunk, 1);
    check(polls == static_cast<int>(chunks) + 1, "Cooperative poll did more than one bounded step");
    auto scene = loads.take();
    check(ticket == 1 && scene && same(*scene, expected), "Cooperative result differs from a direct load");
    check(loads.poll() == LoadStatus::idle && !loads.take(), "A result was delivered twice");

    // A newer submission supersedes partially staged work. The old decode never runs.
    int staleRuns = 0;
    Stream<Tagged> tagged({.schedule = Schedule::cooperative, .chunkBytes = chunk});
    (void)tagged.submit(Source::file(path), [&staleRuns](const Source& source) {
        ++staleRuns;
        return Tagged{1, loadScene(source.bytes())};
    });
    check(tagged.poll() == LoadStatus::loading, "Expected partial staging");
    const auto newer = tagged.submit(Source::memory(bytes), [](const Source& source) {
        return Tagged{2, loadScene(source.bytes())};
    });
    check(settle(tagged) == LoadStatus::ready, "Replacement load failed");
    auto replaced = tagged.take();
    check(newer == 2 && replaced && replaced->tag == 2 && staleRuns == 0 && same(replaced->scene, expected),
          "A superseded cooperative result was published");

    // A failed load keeps the running scene. The host publishes only ready results.
    Scene live = expected;
    const auto truncated = failure([&] { return loadScene(std::span(bytes).first(bytes.size() - 1)); });
    Stream<Scene> failing({.schedule = Schedule::cooperative});
    (void)failing.submit(Source::memory(std::vector<std::byte>(bytes.begin(), bytes.end() - 1)),
                         sceneDecoder());
    for (auto status = LoadStatus::loading; status == LoadStatus::loading;) {
        status = failing.poll();
        if (status == LoadStatus::ready)
            live = std::move(*failing.take());
    }
    check(failing.poll() == LoadStatus::failed && failing.error() == truncated && !failing.take() &&
              failing.poll() == LoadStatus::idle && failing.error() == truncated && same(live, expected),
          "A failed load replaced the running scene");
    (void)failing.submit(Source::file(std::filesystem::path(path).concat(".missing")), sceneDecoder());
    check(settle(failing) == LoadStatus::failed && failing.error().starts_with("Cannot read asset source"),
          "Missing file not reported");

    // Byte limits reject before reading or decoding.
    Stream<Scene> limited({.schedule = Schedule::cooperative, .maxBytes = 16});
    for (auto source : {Source::memory(bytes), Source::file(path)}) {
        (void)limited.submit(source, sceneDecoder());
        check(settle(limited) == LoadStatus::failed &&
                  limited.error() == "Asset source exceeds the stream byte limit",
              "Byte limit not enforced");
    }

    // Cancel drops staged work without decoding.
    int cancelledRuns = 0;
    Stream<Scene> cancelling({.schedule = Schedule::cooperative, .chunkBytes = chunk});
    (void)cancelling.submit(Source::file(path), [&cancelledRuns](const Source& source) {
        ++cancelledRuns;
        return loadScene(source.bytes());
    });
    check(cancelling.poll() == LoadStatus::loading, "Expected partial staging before cancel");
    cancelling.cancel();
    check(cancelling.poll() == LoadStatus::cancelled && cancelling.error() == "Asset load cancelled" &&
              !cancelling.take() && cancelling.poll() == LoadStatus::idle && cancelledRuns == 0,
          "Cancel did not discard the load");
    cancelling.cancel();
    check(cancelling.poll() == LoadStatus::idle, "Cancel while idle changed the status");

    // Several inputs reach one decode. Staged files keep their path for messages.
    Stream<std::pair<Scene, Scene>> both({.schedule = Schedule::cooperative, .chunkBytes = 4096});
    (void)both.submitAll({Source::file(path), Source::memory(bytes)}, [path](std::span<const Source> in) {
        check(in.size() == 2 && in[0].inMemory() && in[0].path() == path && in[1].path().empty(),
              "Unexpected staged inputs");
        return std::pair{loadScene(in[0].bytes()), loadScene(in[1].bytes())};
    });
    check(settle(both) == LoadStatus::ready, "Multiple input load failed");
    auto pair = both.take();
    check(pair && same(pair->first, expected) && same(pair->second, expected),
          "Multiple input result differs");

    // Invalid requests fail at the call and leave the stream unchanged.
    check(invalidArgument([] { (void)Stream<Scene>(StreamOptions{.chunkBytes = 0}); }) &&
              invalidArgument([] { (void)Stream<Scene>(StreamOptions{.maxBytes = 0}); }) &&
              invalidArgument([] { (void)Source::file({}); }) && invalidArgument([] {
                  (void)Source::memory(std::shared_ptr<const std::vector<std::byte>>{});
              }) &&
              invalidArgument([&] { (void)loads.submit(Source{}, sceneDecoder()); }) && invalidArgument([&] {
                  (void)loads.submitAll({}, [](std::span<const Source>) { return Scene{}; });
              }),
          "Invalid stream request accepted");
    check(loads.poll() == LoadStatus::idle && loads.ticket() == 1, "Rejected request changed the stream");
}

void worker(const std::filesystem::path& path, const std::vector<std::byte>& bytes, const Scene& expected) {
    {
        Stream<Scene> probe({.schedule = Schedule::worker});
        if (!probe.threaded()) {
            check(!probe.fallback().empty(), "Missing worker fallback reason");
            std::cout << "Worker cases skipped. " << probe.fallback() << '\n';
            return;
        }
        check(probe.fallback().empty(), "Worker reported a fallback");
    }

    Stream<Scene> loads({.schedule = Schedule::worker});
    (void)loads.submit(Source::file(path), sceneDecoder());
    check(settle(loads) == LoadStatus::ready, "Worker file load failed");
    auto scene = loads.take();
    check(scene && same(*scene, expected), "Worker result differs from a direct load");

    // Submitting while a decode runs never waits for it. The queued middle job is replaced
    // before it starts and the running job is cancelled at its next read.
    std::atomic<bool> started{false}, release{false}, sawCancel{false};
    std::atomic<int> middleRuns{0};
    {
        Stream<Tagged> tagged({.schedule = Schedule::worker});
        (void)tagged.submit(Source::memory(bytes), [&started, &release, &sawCancel](const Source& source) {
            started = true;
            while (!release.load())
                std::this_thread::yield();
            try {
                return Tagged{1, loadScene(source.bytes())};
            } catch (const Cancelled&) {
                sawCancel = true;
                throw;
            }
        });
        waitFor(started);
        (void)tagged.submit(Source::memory(bytes), [&middleRuns](const Source& source) {
            ++middleRuns;
            return Tagged{2, loadScene(source.bytes())};
        });
        const auto last = tagged.submit(Source::file(path), [](const Source& source) {
            return Tagged{3, source.visit([](const auto& input) { return loadScene(input); })};
        });
        check(tagged.poll() == LoadStatus::loading,
              "Replacement finished before the running job was released");
        release = true;
        check(settle(tagged) == LoadStatus::ready, "Replacement worker load failed");
        auto result = tagged.take();
        check(last == 3 && result && result->tag == 3 && same(result->scene, expected),
              "A superseded worker result was published");
    }
    check(sawCancel && middleRuns == 0, "Superseded work was not cancelled or skipped");

    // Cancel a running decode, then confirm the worker accepts new work.
    std::atomic<bool> spinning{false}, never{false};
    Stream<Scene> cancelling({.schedule = Schedule::worker});
    (void)cancelling.submit(Source::memory(bytes), [&spinning, &never](const Source& source) {
        spinning = true;
        while (!never.load()) {
            CancelScope::check();
            std::this_thread::yield();
        }
        return loadScene(source.bytes());
    });
    waitFor(spinning);
    cancelling.cancel();
    check(cancelling.poll() == LoadStatus::cancelled && !cancelling.take(), "Worker cancel not reported");
    (void)cancelling.submit(Source::memory(bytes), sceneDecoder());
    check(settle(cancelling) == LoadStatus::ready, "Worker did not recover after cancel");
    auto recovered = cancelling.take();
    check(recovered && same(*recovered, expected), "Worker result after cancel differs");

    // Failure on the worker keeps the running scene.
    Scene live = expected;
    const auto truncated = failure([&] { return loadScene(std::span(bytes).first(bytes.size() - 1)); });
    Stream<Scene> failing({.schedule = Schedule::worker});
    (void)failing.submit(Source::memory(std::vector<std::byte>(bytes.begin(), bytes.end() - 1)),
                         sceneDecoder());
    check(settle(failing) == LoadStatus::failed && failing.error() == truncated && !failing.take() &&
              same(live, expected),
          "Worker failure not reported");

    // Destroying a stream stops a running decode at its next check instead of waiting for completion.
    std::atomic<bool> running{false}, exited{false};
    {
        Stream<Scene> discarded({.schedule = Schedule::worker});
        (void)discarded.submit(Source::memory(bytes), [&running, &exited, &never](const Source& source) {
            struct Mark {
                std::atomic<bool>& flag;
                ~Mark() { flag = true; }
            } mark{exited};
            running = true;
            while (!never.load()) {
                CancelScope::check();
                std::this_thread::yield();
            }
            return loadScene(source.bytes());
        });
        waitFor(running);
    }
    check(exited, "Stream destroyed while its decode was still running");
}
} // namespace

int main(int argc, char** argv) try {
    check(argc == 2, "Expected one scene pack path");
    const std::filesystem::path path = argv[1];
    const auto bytes = readFile(path);
    check(!bytes.empty(), "Empty scene pack fixture");
    const auto expected = loadScene(path);
    bytesMatchFile(path, bytes);
    truncatedAndTrailing(path, bytes);
    scopedReader(path, expected);
    scopedReader(std::span<const std::byte>(bytes), expected);
    decoderOwnsMagic(bytes, expected);
    cooperative(path, bytes, expected);
    worker(path, bytes, expected);
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
