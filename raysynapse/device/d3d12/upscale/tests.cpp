#include "contract.hpp"
#include <iostream>
#include <limits>
#include <stdexcept>

namespace {
using namespace raysynapse::gpu::d3d12::upscale;
void require(bool valid, const char* message) {
    if (!valid)
        throw std::runtime_error(message);
}

void startup() {
    Config config;
    Session off(config);
    require(!off.active() && !off.configure(1920, 1080) && off.status() == Status::disabled &&
                off.renderSize() == std::array<UINT, 2>{},
            "Disabled mode must stay inactive");
    config.mode = Mode::superResolution;
    require(!detail::validIdentity(config), "No project identity");
    config.projectId = "fe3f17cb-00c7-4b08-8abd-542a28b544aa";
    require(!detail::validIdentity(config), "No engine version");
    config.engineVersion = "1.0.0";
    require(detail::validIdentity(config), "Valid GUID rejected");
    config.applicationId = 0;
    require(!detail::validIdentity(config), "Malformed assigned ID must never fall back to project GUID");
    config.applicationId.reset();
    config.projectId[12] = 'q';
    require(!detail::validIdentity(config), "Malformed GUID");
    Session invalid(config);
    require(invalid.status() == (Session::compiled() ? Status::invalidIdentity : Status::notBuilt),
            "Wrong identity fallback");
    config.applicationId = 42;
    require(detail::validIdentity(config), "Assigned ID must take precedence");
    config.runtime = "relative";
    for (auto mode : {Mode::superResolution, Mode::rayReconstruction}) {
        config.mode = mode;
        Session missing(config);
        require(missing.status() == (Session::compiled() ? Status::invalidRuntime : Status::notBuilt),
                "A relative directory must never load a runtime");
        require(!missing.configure(1920, 1080) && !missing.active() && !missing.rayReconstruction(),
                "Missing runtime activated a feature");
        missing.resetHistory();
        missing.disable();
        require(missing.status() == Status::disabled, "Explicit disable");
    }
}
void bindings() {
    using namespace raysynapse::gpu::d3d12;
    require(detail::validExtent(1, 1) && !detail::validExtent(0, 1) && !detail::validExtent(16385, 1),
            "Invalid extent check");
    D3D12_RESOURCE_DESC image{};
    image.Width = 2560;
    image.Height = 1440;
    image.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    image.Format = HDR_FORMAT;
    image.MipLevels = image.DepthOrArraySize = 1;
    image.SampleDesc.Count = 1;
    require(detail::validImage(image, 2560, 1440, HDR_FORMAT), "Valid input");
    require(!detail::validImage(image, 2560, 1440, VELOCITY_FORMAT), "Incompatible input format");
    require(!detail::validImage(image, 1920, 1080, HDR_FORMAT), "Wrong input size");
    require(!detail::validImage(image, 2560, 1440, HDR_FORMAT, true), "Output requires unordered access");
    image.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
    require(detail::validImage(image, 2560, 1440, HDR_FORMAT, true), "Valid output");
    image.SampleDesc.Count = 2;
    require(!detail::validImage(image, 2560, 1440, HDR_FORMAT), "Multisampled input");
}

void motion() {
    raysynapse::render::Perspective lens{{2, 1, 7}, {0, 0, -1}, 1.2f, 16.f / 9, .15f, 500.f};
    const auto projection = lens.projection();
    const auto current = projection * lens.view();
    raysynapse::render::FrameView frame;
    frame.eyeTime = {lens.eye, 12};
    frame.screen = {960, 540, 1.f / 960, 1.f / 540};
    frame.jitter = {.3f / 960, -.25f / 540, .5f / 960, -.4f / 540};
    const glm::vec2 now(frame.jitter);
    frame.viewProjection = detail::stable(current, -now);
    lens.eye.x -= .22f;
    const auto prior = projection * lens.view();
    frame.previousVP = detail::stable(prior, -now + glm::vec2(frame.jitter.z, frame.jitter.w));
    auto camera = Camera::from(frame, lens.nearClip, lens.farClip);
    detail::Matrices values{};
    require(detail::cameraMatrices(values, camera, 960, 540), "Valid camera");
    const glm::vec4 point(.1f, 1.2f, .4f, 1.f);
    require(glm::distance(values.relative * (current * point), prior * point) < .001f &&
                glm::distance(values.inverseRelative * (prior * point), current * point) < .001f,
            "Stable clip transforms failed reprojection");
    require(glm::distance(values.sampleOffset, glm::vec2(-.3f, .25f)) < .00001f, "Pixel jitter sign");
    require(glm::distance(values.forward, lens.forward) < .00001f &&
                std::abs(values.projection[1][1] - projection[1][1]) < .0001f,
            "Camera axes");
    // Reversed depth (1 near, 0 far) with a rounded balanced render extent whose pixel ratio differs from lens.aspect.
    auto reverseMatrix = [&](glm::mat4 m) {
        const auto nearZ = double(lens.nearClip), farZ = double(lens.farClip);
        const auto scale = nearZ / (farZ - nearZ);
        for (int i = 0; i < 4; ++i)
            m[i].z = float(((i == 3 ? farZ : 0.) - m[i].w) * scale);
        return m;
    };
    const auto reversedCurrent = reverseMatrix(current);
    const auto reversedPrior = reverseMatrix(prior);
    auto reversedFrame = frame;
    reversedFrame.screen = {1114.f, 626.f, 1.f / 1114.f, 1.f / 626.f};
    reversedFrame.viewProjection = detail::stable(reversedCurrent, -now);
    reversedFrame.previousVP = detail::stable(reversedPrior, -now + glm::vec2(frame.jitter.z, frame.jitter.w));
    const auto reversedCamera = Camera::from(reversedFrame, lens.nearClip, lens.farClip);
    detail::Matrices reversedValues{};
    require(detail::cameraMatrices(reversedValues, reversedCamera, 1114, 626), "Valid reversed-depth camera");
    const auto reversedClip = reversedCurrent * point;
    const auto reversedPrevClip = reversedPrior * point;
    require(glm::distance(reversedValues.relative * reversedClip, reversedPrevClip) < .001f &&
                glm::distance(reversedValues.inverseRelative * reversedPrevClip, reversedClip) < .001f,
            "Reversed-depth clip transforms failed reprojection");
    const auto viewPoint = reversedValues.inverseProjection * reversedClip;
    require(glm::distance(reversedValues.projection * viewPoint, reversedClip) < .001f,
            "Reversed-depth projection inverse mismatch");
    require(std::abs(reversedValues.projection[1][1] / reversedValues.projection[0][0] - lens.aspect) < .0001f,
            "Camera aspect recovery mismatch");
    require(!detail::cameraMatrices(values, camera, 860, 540), "Stale render dimensions");
    camera.nearClip = camera.farClip;
    require(!detail::cameraMatrices(values, camera, 960, 540), "Invalid clipping planes");
    camera.nearClip = .01f;
    camera.previousVP = glm::mat4(0.f);
    require(!detail::cameraMatrices(values, camera, 960, 540), "Singular history");
    camera.previousVP = prior;
    camera.eye.y = std::numeric_limits<float>::quiet_NaN();
    require(!detail::cameraMatrices(values, camera, 960, 540), "Nonfinite eye");
}
} // namespace

int main() try {
    startup();
    bindings();
    motion();
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
