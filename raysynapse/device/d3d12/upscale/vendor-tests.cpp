#include "dlss-policy.hpp"
#include "dlss.hpp"
#include "amd.hpp"
#include "amd-policy.hpp"
#include "runtime.hpp"
#include <iostream>
#include <stdexcept>
#include <vector>

void amdTests();
namespace {
using namespace raysynapse::gpu::d3d12::upscale::vendor;
void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}
using Matrix = std::array<double, 16>;
using Point = std::array<double, 4>;
struct Projection { std::array<double, 2> uv; double depth; };
// Independent RH finite perspective, top-left image UV. Modify clip-space X/Y
// before the perspective divide, exactly as a jittered camera projects a world
// point. The expected vendor values below come from these projections, not from
// duplicating either adapter's sign conversion.
Matrix perspective(double nearPlane, double farPlane, bool reversed,
                   const std::array<double, 2>& imageJitter = {}) {
    Matrix matrix{};
    matrix[0] = 1.3; matrix[5] = 1.6;
    matrix[8] = -2.0 * imageJitter[0]; matrix[9] = 2.0 * imageJitter[1];
    matrix[10] = reversed ? nearPlane / (farPlane - nearPlane) : farPlane / (nearPlane - farPlane);
    matrix[11] = -1;
    matrix[14] = reversed ? nearPlane * farPlane / (farPlane - nearPlane) : nearPlane * farPlane / (nearPlane - farPlane);
    return matrix;
}
Projection project(const Matrix& matrix, const Point& point) {
    Point clip{};
    for (std::size_t row = 0; row < 4; ++row)
        for (std::size_t column = 0; column < 4; ++column)
            clip[row] += matrix[column * 4 + row] * point[column];
    return {{.5 + .5 * clip[0] / clip[3], .5 - .5 * clip[1] / clip[3]}, clip[2] / clip[3]};
}
bool close(double a, double b, double tolerance = 2e-6) { return std::abs(a - b) <= tolerance; }
void coordinates() {
    // Recorded balanced replay, render 112x84, second Halton Y sample. No
    // float UV value can recover this pixel value: its two nearest products
    // straddle it. Preserve it in double UV until the vendor's final rounding.
    constexpr float recordedPixel = .1666666865348816f;
    Frame recordedFrame;
    recordedFrame.render = {112, 84};
    recordedFrame.jitter = {0, double(recordedPixel) / double(recordedFrame.render.height)};
    recordedFrame.previousJitter = {0, -double(recordedPixel) / double(recordedFrame.render.height)};
    const auto recordedAmd = detail::amdCoordinates(recordedFrame.render, recordedFrame.jitter, Depth::standard);
    const auto recordedDlss = dlssPolicy::coordinates(recordedFrame.render, recordedFrame.jitter, Depth::standard);
    const auto previousAmd = detail::amdCoordinates(recordedFrame.render, recordedFrame.previousJitter, Depth::standard);
    require(recordedAmd.jitterOffset[1] == recordedPixel && recordedDlss.jitterOffset[1] == -recordedPixel &&
            previousAmd.jitterOffset[1] == -recordedPixel, "Recorded pixel jitter changed during normalization");
    require(dlssPolicy::streamlineJitter(recordedDlss.jitterOffset)[1] == recordedPixel,
            "Streamline lost the recorded subpixel offset");
    const float narrowUv = recordedPixel / float(recordedFrame.render.height);
    require(narrowUv * float(recordedFrame.render.height) != recordedPixel,
            "Float UV negative control did not expose the lossy recorded jitter");
    constexpr double nearPlane = .25, farPlane = 200;
    constexpr Point first{.3, -.7, -8, 1}, second{-1.2, .4, -17, 1};
    for (const Size render : {Size{640, 360}, Size{1279, 719}}) {
        const std::array<double, 2> dimensions{double(render.width), double(render.height)};
        for (const Depth convention : {Depth::standard, Depth::reversed}) {
            const bool reversed = convention == Depth::reversed;
            const auto stableMatrix = perspective(nearPlane, farPlane, reversed);
            for (const std::array<double, 2> jitter : {
                    std::array{.31 / double(render.width), -.27 / double(render.height)},
                    std::array{-.43 / double(render.width), .19 / double(render.height)},
                    std::array{0., 0.}}) {
                const auto amd = detail::amdCoordinates(render, jitter, convention);
                const auto dlss = dlssPolicy::coordinates(render, jitter, convention);
                const auto projected = dlssPolicy::streamlineJitter(dlss.jitterOffset);
                const auto shiftedMatrix = perspective(nearPlane, farPlane, reversed, jitter);
                for (const auto& point : {first, second}) {
                    const auto stable = project(stableMatrix, point);
                    const auto shifted = project(shiftedMatrix, point);
                    for (std::size_t axis = 0; axis < 2; ++axis) {
                        // AMD's upsample subtracts Jitter() from an input pixel;
                        // its accumulate adds Jitter()/RenderSize() to stable UV.
                        require(close(shifted.uv[axis] * dimensions[axis] - amd.jitterOffset[axis],
                                      stable.uv[axis] * dimensions[axis]), "AMD jitter did not recover the world point's stable pixel");
                        require(close(stable.uv[axis] + amd.jitterOffset[axis] / dimensions[axis], shifted.uv[axis]),
                                "AMD accumulation did not sample the projected world point");
                        // DLSS's offset describes the opposite sample position:
                        // add it to the content's pixel to recover stable space.
                        require(close(shifted.uv[axis] * dimensions[axis] + dlss.jitterOffset[axis],
                                      stable.uv[axis] * dimensions[axis]), "DLSS sample jitter did not recover the world point's stable pixel");
                        require(close((shifted.uv[axis] - stable.uv[axis]) * dimensions[axis], projected[axis]),
                                "Streamline jitter must follow the projected edge in render pixels");
                        if (jitter[axis] != 0) {
                            require(!close(shifted.uv[axis] * dimensions[axis] + amd.jitterOffset[axis], stable.uv[axis] * dimensions[axis]),
                                    "AMD opposite-sign negative control failed to detect the old defect");
                            require(!close(shifted.uv[axis] * dimensions[axis] - dlss.jitterOffset[axis], stable.uv[axis] * dimensions[axis]),
                                    "DLSS opposite-sign negative control failed");
                        }
                    }
                    require(close(shifted.depth, stable.depth), "Image jitter changed projected depth");
                }
            }

            // Move one world point so its stable image travels +7.25,-3.5
            // pixels. Previous/current camera jitter differs on both axes.
            constexpr std::array displacement{7.25, -3.5};
            Point moved = first;
            moved[0] += 2 * -first[2] * displacement[0] / (1.3 * dimensions[0]);
            moved[1] -= 2 * -first[2] * displacement[1] / (1.6 * dimensions[1]);
            const auto previous = project(stableMatrix, first), current = project(stableMatrix, moved);
            const std::array previousJitter{-.2 / double(render.width), .4 / double(render.height)};
            const std::array currentJitter{.31 / double(render.width), -.27 / double(render.height)};
            const auto previousShifted = project(perspective(nearPlane, farPlane, reversed, previousJitter), first);
            const auto currentShifted = project(perspective(nearPlane, farPlane, reversed, currentJitter), moved);
            const auto amd = detail::amdCoordinates(render, currentJitter, convention);
            const auto amdPrevious = detail::amdCoordinates(render, previousJitter, convention);
            const auto dlss = dlssPolicy::coordinates(render, currentJitter, convention);
            const auto dlssPrevious = dlssPolicy::coordinates(render, previousJitter, convention);
            for (std::size_t axis = 0; axis < 2; ++axis) {
                require(close((current.uv[axis] - previous.uv[axis]) * dimensions[axis], displacement[axis]),
                        "World motion fixture did not produce the named pixel displacement");
                const double motion = previous.uv[axis] - current.uv[axis]; // Canonical unjittered UV.
                // AMD's API scale converts to pixels; cpp:998-999 divides by
                // render size, then reproject.h:58 adds the resulting UV motion.
                const double amdPixels = motion * amd.motionScale[axis];
                const double amdStable = currentShifted.uv[axis] - amd.jitterOffset[axis] / dimensions[axis];
                require(close(amdPixels, -displacement[axis]), "AMD canonical motion sign/units changed");
                require(close(amdStable + amdPixels / dimensions[axis], previous.uv[axis]), "AMD motion did not reproject the moving world point");
                require(close(amdStable + amdPixels / dimensions[axis] + amdPrevious.jitterOffset[axis] / dimensions[axis], previousShifted.uv[axis]),
                        "AMD jitter plus motion did not reach the previous input pixel");
                // Streamline's mvecScale instead normalizes directly to UV.
                const double dlssMotion = motion * dlss.motionScale[axis];
                const double dlssStable = currentShifted.uv[axis] + dlss.jitterOffset[axis] / dimensions[axis];
                require(close(dlssMotion * dimensions[axis], -displacement[axis]), "DLSS canonical motion sign/units changed");
                require(close(dlssStable + dlssMotion, previous.uv[axis]), "DLSS motion did not reproject the moving world point");
                require(close(dlssStable + dlssMotion - dlssPrevious.jitterOffset[axis] / dimensions[axis], previousShifted.uv[axis]),
                        "DLSS jitter plus motion did not reach the previous input pixel");
                require(!close((current.uv[axis] - motion - previous.uv[axis]) * dimensions[axis], 0), "Reversed motion negative control failed");
                const double jitteredMotion = previousShifted.uv[axis] - currentShifted.uv[axis];
                require(!close((current.uv[axis] + jitteredMotion - previous.uv[axis]) * dimensions[axis], 0),
                        "Jitter-contaminated motion negative control failed");
            }

            const auto nearPoint = project(stableMatrix, {0, 0, -nearPlane, 1});
            const auto farPoint = project(stableMatrix, {0, 0, -farPlane, 1});
            require(close(nearPoint.depth, reversed ? 1 : 0) && close(farPoint.depth, reversed ? 0 : 1), "Depth fixture has wrong endpoints");
            require(amd.depthInverted == (nearPoint.depth > farPoint.depth) &&
                    dlss.depthInverted == (nearPoint.depth > farPoint.depth), "Vendor depth inversion flag disagrees with projected world points");
            for (const auto& point : {first, second}) {
                const double depth = project(stableMatrix, point).depth;
                // AMD's finite-depth constants use the near/far order selected
                // by its creation flag (cpp:717-755); common.h:309 reconstructs
                // view distance as depthB/(deviceDepth-depthA).
                const auto amdDistance = [&](bool inverted) {
                    const double minimum = inverted ? farPlane : nearPlane, maximum = inverted ? nearPlane : farPlane;
                    const double q = maximum / (minimum - maximum);
                    return q * minimum / (depth + q);
                };
                require(close(amdDistance(amd.depthInverted), -point[2]), "AMD reversed depth did not recover world distance");
                require(!close(amdDistance(!amd.depthInverted), -point[2]), "AMD opposite depth flag negative control failed");
                // Streamline documents this relative linear-depth heuristic
                // at sl_consts.h:248-249. Standard and reversed projections of
                // the same world point must produce the same heuristic value.
                const double dlssLinear = dlss.depthInverted ? 1 / depth : 1 / (1 - depth);
                const double standard = project(perspective(nearPlane, farPlane, false), point).depth;
                require(close(dlssLinear, 1 / (1 - standard)), "DLSS reversed depth does not match its documented depth definition");
                const double wrongLinear = dlss.depthInverted ? 1 / (1 - depth) : 1 / depth;
                require(!close(wrongLinear, dlssLinear), "DLSS opposite depth flag negative control failed");
            }
        }
    }
}
void unchangedDlss() {
    logic::ViewState view;
    const Settings settings{{1920, 1080}, Mode::quality};
    view.prepared(7, settings, {1280, 720});
    require(view.encoded(10) && view.submitted(), "No-op prepare fixture needs completed history");
    unsigned prepares = 0;
    const auto request = [&](const Settings& next) {
        if (dlssPolicy::unchanged(&view, next)) return;
        ++prepares; view.prepared(7, next, {1280, 720});
    };
    request(settings);
    require(prepares == 0 && view.lastFrame == 10 && view.historyFrames == 1 && !view.reset && view.hasFrame,
            "Unchanged DLSS settings invoked preparation or reset history");
    const logic::ViewState empty;
    require(!dlssPolicy::unchanged(nullptr, settings) && !dlssPolicy::unchanged(&empty, settings),
            "Unprepared DLSS view counted as unchanged");
    require(view.encoded(11) && !dlssPolicy::unchanged(&view, settings), "Pending DLSS encode counted as unchanged");
    require(view.discarded(), "No-op prepare fixture discard");
    const Settings changed{{1920, 1080}, Mode::balanced};
    require(!dlssPolicy::unchanged(&view, changed), "Changed DLSS mode counted as unchanged");
    request(changed);
    require(prepares == 1 && view.reset && view.historyFrames == 0, "Changed DLSS settings did not prepare new history");
}
struct Recording {
    dlssPolicy::Step fail = dlssPolicy::Step::none;
    std::vector<std::string> calls;
    std::vector<std::uint32_t> indices;
    bool releaseOkay = true, stopOkay = true;
    bool call(const char* name, dlssPolicy::Step step) {
        calls.emplace_back(name); return fail != step;
    }
    bool options() { return call("options", dlssPolicy::Step::options); }
    bool token(std::uint32_t index) {
        indices.push_back(index); return call("token", dlssPolicy::Step::token);
    }
    bool constants() { return call("constants", dlssPolicy::Step::constants); }
    bool tags() { return call("tags", dlssPolicy::Step::tags); }
    bool evaluate() { return call("evaluate", dlssPolicy::Step::evaluate); }
    bool releaseViews() { calls.emplace_back("releaseViews"); return releaseOkay; }
    bool stop() { calls.emplace_back("slShutdown"); return stopOkay; }
    void releaseDevice() { calls.emplace_back("releaseDevice"); }
};
void tokensAndCalls() {
    Recording fake;
    logic::Tokens tokens;
    for (unsigned view = 0; view != 4; ++view)
        require(bool(dlssPolicy::encode(fake, tokens, 30)), "four views must encode");
    require(fake.indices == std::vector<std::uint32_t>{0}, "four views need one frame token");
    require(bool(dlssPolicy::encode(fake, tokens, 31)), "next presented frame");
    require(fake.indices == std::vector<std::uint32_t>({0, 1}), "one additional frame token");
    const auto count = fake.calls.size();
    require(dlssPolicy::encode(fake, tokens, 29).failed == dlssPolicy::Step::frame &&
            fake.calls.size() == count, "stale serial must make no vendor call");
    using Step = dlssPolicy::Step;
    for (const auto failed : {Step::options, Step::token, Step::constants, Step::tags, Step::evaluate}) {
        Recording refusal; refusal.fail = failed;
        logic::Tokens own;
        const auto result = dlssPolicy::encode(refusal, own, 100);
        require(result.failed == failed, "native refusal must name its exact stage");
        const std::vector<std::string> order{"options", "token", "constants", "tags", "evaluate"};
        require(std::equal(refusal.calls.begin(), refusal.calls.end(), order.begin()), "vendor call order");
        const auto position = std::find(order.begin(), order.end(), refusal.calls.back());
        require(static_cast<std::size_t>(position - order.begin()) + 1 == refusal.calls.size(),
                "never call beyond refusal");
        require(result.touchedResources == (failed == Step::evaluate), "track attempted native evaluation");
        refusal.fail = Step::none;
        require(bool(dlssPolicy::encode(refusal, own, 100)), "recover after injected call failure");
        const std::size_t expected = failed == Step::token ? 2 : 1;
        require(refusal.indices.size() == expected, "token reuse after downstream refusal");
    }
    Recording shutdown;
    require(dlssPolicy::shutdown(shutdown), "normal shutdown");
    shutdown.calls.emplace_back("destroyProxy");
    shutdown.calls.emplace_back("unloadInterposer");
    require(shutdown.calls == std::vector<std::string>({"releaseViews", "slShutdown", "releaseDevice",
                "destroyProxy", "unloadInterposer"}), "shutdown before native device/proxy/module teardown");
    for (const bool releaseOkay : {false, true}) {
        Recording failed; failed.releaseOkay = releaseOkay; failed.stopOkay = false;
        require(!dlssPolicy::shutdown(failed), "failed shutdown remains visible");
        require(failed.calls == std::vector<std::string>({"releaseViews", "slShutdown"}),
                "failed stop must retain native objects and module");
    }
    Recording releaseFailed; releaseFailed.releaseOkay = false;
    require(!dlssPolicy::shutdown(releaseFailed) && releaseFailed.calls.back() == "releaseDevice",
            "successful stop permits device release but does not hide resource cleanup failure");
}
void views() {
    logic::Views<> registry;
    const Settings first{{1920, 1080}, Mode::quality};
    for (View id = 1; id <= 4; ++id) {
        auto* slot = registry.candidate(id);
        require(slot != nullptr, "four view slots");
        slot->prepared(id, first, {1280, 720});
    }
    require(!registry.candidate(5) && !registry.candidate(0), "fifth and zero view rejected");
    auto& view = *registry.find(1);
    require(view.encoded(10), "first frame");
    require(!view.encoded(11) && !view.accepts(10), "pending submission forbids reuse");
    require(view.submitted() && view.historyFrames == 1 && !view.reset, "submission commits history");
    require(!view.submitted() && !view.encoded(10), "duplicate commit and frame rejected");
    require(view.encoded(11) && view.discarded() && view.reset, "discard resets only affected history");
    require(view.encoded(12) && view.submitted() && view.historyFrames == 1, "reset after discard");
    require(view.encoded(14) && view.reset && view.submitted() && view.historyFrames == 1,
            "skipped frame resets history");
    require(registry.find(2)->historyFrames == 0, "view histories are independent");
    const auto old = view.settings;
    const Settings invalid{{0, 1080}, Mode::balanced};
    require(!logic::validSettings(invalid) && view.settings == old, "invalid prepare preserves old description");
    view.prepared(1, {{2561, 1441}, Mode::performance, Depth::reversed}, {1280, 720});
    require(view.reset && view.historyFrames == 0 && view.settings.depth == Depth::reversed,
            "committed size/mode/depth changes reset together");
    view = {};
    require(registry.candidate(5) == &view, "idle release permits fifth caller generation");
}
void memory() {
    struct Owner {
        std::uint64_t live = 0;
        bool refuse = false;
        static bool reserve(void* p, std::uint64_t bytes) {
            auto& owner = *static_cast<Owner*>(p);
            if (owner.refuse) return false;
            owner.live += bytes; return true;
        }
        static void release(void* p, std::uint64_t bytes) { static_cast<Owner*>(p)->live -= bytes; }
    } owner;
    logic::Budget budget({&owner, Owner::reserve, Owner::release, 100});
    require(budget.reserve(60) && owner.live == 60, "memory owner admission");
    require(!budget.reserve(41) && budget.bytes() == 60 && owner.live == 60, "limit refusal atomic");
    require(!budget.reserve(UINT64_MAX) && budget.bytes() == 60, "overflow refused");
    owner.refuse = true;
    require(!budget.reserve(1) && owner.live == 60 && budget.refused(), "external memory refusal");
    owner.refuse = false;
    require(budget.release(60) && owner.live == 0 && budget.bytes() == 0, "native failure rollback");
    require(!budget.release(1), "unbalanced release rejected");
    require(budget.reserve(100) && budget.peak() == 100 && budget.release(100), "exact limit");
    logic::Budget malformed({&owner, Owner::reserve, nullptr, 100});
    require(!malformed.valid() && !malformed.reserve(1), "incomplete callbacks never reserve");
}
void validation() {
    require(dlssPolicy::fitsRectangle(1920, 1080, 0, 0, 1280, 720) &&
            dlssPolicy::fitsRectangle(1920, 1080, 640, 360, 1280, 720), "padded depth rectangle and origin");
    require(!dlssPolicy::fitsRectangle(1920, 1080, 641, 360, 1280, 720) &&
            !dlssPolicy::fitsRectangle(1920, 1080, UINT32_MAX, 0, 1280, 720) &&
            !dlssPolicy::fitsRectangle(1920, 1080, 0, UINT32_MAX, 1280, 720) &&
            !dlssPolicy::fitsRectangle(1920, 1080, 0, 0, 0, 720), "invalid depth rectangles cannot wrap");
    require(dlssPolicy::validExposure(.5f, 1.f) && !dlssPolicy::validExposure(0.f, 1.f) &&
            !dlssPolicy::validExposure(1.f, std::numeric_limits<float>::quiet_NaN()), "DLSS explicit exposure validation");
    for (const float gain : {1e-4f, 1.f, 1e3f}) {
        const float scene = 2.5f * gain; // Exposed HDR input at daylight, plain and night gain.
        const float scale = dlssPolicy::exposureScale(gain);
        require(close((scene / gain) * (1.f * scale), scene, 1e-5), "DLSS exposureScale must preserve pre-exposed scene radiance");
    }
    require(logic::validSettings({{1919, 1079}, Mode::ultraPerformance}), "odd sizes allowed");
    require(!logic::validSettings({{16385, 1}, Mode::quality}) &&
            !logic::validSettings({{1920, 1080}, Mode::off}) &&
            !logic::validSettings({{1920, 1080}, static_cast<Mode>(999)}) &&
            !logic::validSettings({{1920, 1080}, Mode::quality, static_cast<Depth>(999)}), "invalid settings");
    // Opaque identities only: the pure validator never dereferences native objects.
    std::array<int, 6> handles{};
    Frame good;
    good.render = {1280, 720};
    good.images = {reinterpret_cast<ID3D12Resource*>(&handles[0]), reinterpret_cast<ID3D12Resource*>(&handles[1]),
        reinterpret_cast<ID3D12Resource*>(&handles[2]), reinterpret_cast<ID3D12Resource*>(&handles[3]),
        reinterpret_cast<ID3D12Resource*>(&handles[4])};
    good.images.biasHint = reinterpret_cast<ID3D12Resource*>(&handles[5]);
    require(logic::validFrame(good, good.render, {1920, 1080}), "normalized frame scalar contract");
    auto bad = good; bad.images.output = bad.images.depth;
    require(!logic::validFrame(bad, good.render, {1920, 1080}), "output must not alias input");
    bad = good; bad.images.biasHint = bad.images.output;
    require(!logic::validFrame(bad, good.render, {1920, 1080}), "output must not alias biasHint");
    bad = good; bad.preExposure = 0;
    require(!logic::validFrame(bad, good.render, {1920, 1080}), "zero exposure rejected");
    bad = good; bad.preExposure = std::numeric_limits<float>::quiet_NaN();
    require(!logic::validFrame(bad, good.render, {1920, 1080}), "nonfinite exposure rejected");
    bad = good; bad.milliseconds = -1;
    require(!logic::validFrame(bad, good.render, {1920, 1080}), "rewind requires caller reset/time normalization");
    bad = good; bad.jitter[0] = std::numeric_limits<float>::infinity();
    require(!logic::validFrame(bad, good.render, {1920, 1080}), "nonfinite jitter rejected");
    bad = good; bad.jitter[0] = std::numeric_limits<double>::max() / 2;
    require(!logic::validFrame(bad, good.render, {1920, 1080}), "finite UV that overflows native pixel jitter rejected");
    bad = good; bad.previousJitter[1] = std::numeric_limits<double>::max() / 2;
    require(!logic::validFrame(bad, good.render, {1920, 1080}), "finite previous UV that overflows native pixel jitter rejected");
    bad = good; bad.farClip = bad.nearClip;
    require(!logic::validFrame(bad, good.render, {1920, 1080}), "invalid depth planes rejected");
    bad = good; bad.render.width -= 1;
    require(!logic::validFrame(bad, good.render, {1920, 1080}), "stale size rejected");
    bad = good; bad.images.exposure = nullptr;
    require(!logic::validFrame(bad, good.render, {1920, 1080}), "explicit exposure required");
}
void manifest() {
    const std::array<std::string_view, 2> names{"amd_fidelityfx_loader_dx12.dll", "amd_fidelityfx_upscaler_dx12.dll"};
    Runtime runtime;
    runtime.directory = std::filesystem::current_path();
    for (const auto name : names)
        runtime.files.push_back({std::string(name), "Game verified signer", "4.1.2.0", std::string(64, 'a')});
    std::string diagnostic;
    require(detail::validateRuntimeManifest(runtime, names, diagnostic) == Reason::none, "complete lock syntax");
    const auto saved = runtime;
    runtime.files[0].name = "../" + runtime.files[0].name;
    require(detail::validateRuntimeManifest(runtime, names, diagnostic) != Reason::none, "path traversal rejected");
    runtime = saved; runtime.files[0].signer.clear();
    require(detail::validateRuntimeManifest(runtime, names, diagnostic) != Reason::none, "missing signer rejected");
    runtime = saved; runtime.files[0].sha256 = "a";
    require(detail::validateRuntimeManifest(runtime, names, diagnostic) != Reason::none, "missing hash rejected");
    runtime = saved; runtime.files[0].version = "4";
    require(detail::validateRuntimeManifest(runtime, names, diagnostic) != Reason::none, "unbounded version rejected");
    runtime = saved; runtime.files.push_back(runtime.files[0]);
    require(detail::validateRuntimeManifest(runtime, names, diagnostic) != Reason::none, "extra/duplicate module rejected");
    runtime = saved; runtime.directory = "relative";
    require(detail::validateRuntimeManifest(runtime, names, diagnostic) != Reason::none, "relative runtime rejected");
    const auto& file = saved.files[0];
    const auto identity = [&](bool embedded, bool chain, std::string_view signer,
                              std::string_view version, std::string_view hash) {
        return detail::verifyFileIdentity(file, embedded, chain, signer, version, hash, diagnostic);
    };
    require(identity(true, true, file.signer, file.version, file.sha256) == Reason::none,
            "recorded exact trusted identity accepted");
    require(identity(false, true, file.signer, file.version, file.sha256) == Reason::signatureRejected,
            "catalog-only signature rejected");
    require(identity(true, false, file.signer, file.version, file.sha256) == Reason::signatureRejected,
            "unavailable cached chain refuses without network");
    require(identity(true, true, "different signer", file.version, file.sha256) == Reason::signatureRejected,
            "trusted but wrong signer rejected");
    require(identity(true, true, file.signer, "4.1.1.0", file.sha256) == Reason::versionRejected,
            "signed wrong version rejected");
    require(identity(true, true, file.signer, file.version, std::string(64, 'b')) == Reason::signatureRejected &&
            diagnostic.find(file.name) != std::string::npos, "wrong hash rejected with affected filename");
}
void stubs() {
    if (!Amd::compiled()) {
        Amd amd(AmdConfig{});
        Adapter& adapter = amd;
        require(adapter.reason() == Reason::notBuilt && adapter.bytes() == 0 &&
                !adapter.prepare(1, {{1920, 1080}, Mode::quality}), "AMD stub has no feature allocation");
        adapter.submitted(1); adapter.discarded(1); adapter.reset(1); adapter.release(1); adapter.shutdown();
        const auto support = adapter.query({1920, 1080});
        require(!support.available && support.reason == Reason::notBuilt && adapter.reason() == Reason::notBuilt,
                "AMD stub always reports notBuilt");
        for (const auto& mode : support.modes) require(mode.reason == Reason::notBuilt, "AMD stub mode reason");
    }
    Dlss dlss({});
    Adapter& adapter = dlss;
    if (adapter.reason() != Reason::notBuilt) {
        require(adapter.reason() == Reason::filesMissing, "built DLSS refuses an empty game runtime");
        return;
    }
    const auto support = adapter.query({1920, 1080});
    require(!support.available && support.reason == Reason::notBuilt && adapter.bytes() == 0,
            "disabled DLSS is a portable no-allocation stub");
    require(!adapter.prepare(1, {{1920, 1080}, Mode::quality}), "stub never prepares a view");
    for (const auto& mode : support.modes) require(mode.reason == Reason::notBuilt, "every mode says notBuilt");
    adapter.submitted(1); adapter.discarded(1); adapter.reset(1); adapter.release(1); adapter.shutdown();
    require(adapter.reason() == Reason::notBuilt, "stub cleanup is inert");
}
}
int main() try {
    coordinates(); unchangedDlss(); tokensAndCalls(); views(); memory(); validation(); manifest(); stubs(); amdTests();
    std::cout << "Vendor contracts: projected coordinates, inputs, four views, tokens, memory, refusals, transactions, trust and shutdown passed\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n'; return 1;
}
