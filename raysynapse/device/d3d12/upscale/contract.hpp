#pragma once
#include "upscale.hpp"
#include "dlss-policy.hpp"
#include <cmath>

namespace raysynapse::gpu::d3d12::upscale::detail {
inline bool validIdentity(const Config& config) {
    if (config.applicationId)
        return *config.applicationId != 0;
    if (config.engineVersion.empty() || config.engineVersion.find('\0') != std::string::npos ||
        config.projectId.size() != 36)
        return false;
    bool nonzero = false;
    for (size_t i = 0; i < config.projectId.size(); ++i) {
        const auto c = config.projectId[i];
        if (i == 8 || i == 13 || i == 18 || i == 23) {
            if (c != '-')
                return false;
        } else {
            if (!(('0' <= c && c <= '9') || ('a' <= c && c <= 'f') || ('A' <= c && c <= 'F')))
                return false;
            nonzero |= c != '0';
        }
    }
    return nonzero;
}

inline bool validExtent(UINT width, UINT height) {
    constexpr auto maxDimension = D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION;
    return width && height && width <= maxDimension && height <= maxDimension;
}

inline bool validImage(const D3D12_RESOURCE_DESC& desc, UINT width, UINT height, DXGI_FORMAT format,
                       bool output = false) {
    return desc.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE2D && desc.Width == width &&
           desc.Height == height && desc.DepthOrArraySize == 1 && desc.MipLevels == 1 &&
           desc.SampleDesc.Count == 1 && desc.Format == format &&
           (output ? (desc.Flags & D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS) != 0
                   : (desc.Flags & D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE) == 0);
}

// Subrectangle bounds use subtraction so hostile origins cannot wrap.
inline bool validRectangle(const D3D12_RESOURCE_DESC& desc, UINT x, UINT y, UINT width, UINT height,
                           DXGI_FORMAT format) {
    return vendor::dlssPolicy::fitsRectangle(desc.Width, desc.Height, x, y, width, height) && desc.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE2D &&
           desc.DepthOrArraySize == 1 && desc.MipLevels == 1 && desc.SampleDesc.Count == 1 &&
           desc.Format == format && !(desc.Flags & D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE);
}

inline bool validExposure(float preExposure, float exposureScale) {
    return vendor::dlssPolicy::validExposure(preExposure, exposureScale);
}

inline glm::mat4 stable(glm::mat4 matrix, glm::vec2 uvOffset) {
    glm::mat4 undo(1.f);
    undo[3][0] = -2.f * uvOffset.x;
    undo[3][1] = 2.f * uvOffset.y;
    return undo * matrix;
}

inline bool finite(const glm::mat4& m) {
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j)
            if (!std::isfinite(m[i][j]))
                return false;
    return true;
}

struct Matrices {
    glm::mat4 view, inverseView, projection, inverseProjection, relative, inverseRelative;
    glm::vec3 right, up, forward;
    glm::vec2 sampleOffset;
};

inline bool cameraMatrices(Matrices& out, const Camera& c, UINT width, UINT height) {
    if (!validExtent(width, height) || c.screen != glm::vec2(width, height) ||
        !(c.nearClip > 0 && c.farClip > c.nearClip && std::isfinite(c.farClip)))
        return false;
    const glm::vec2 jitter(c.jitter);
    const auto current = stable(c.viewProjection, jitter);
    const auto previous = stable(c.previousVP, jitter - glm::vec2(c.jitter.z, c.jitter.w));
    const auto basis = glm::transpose(current);
    out.right = glm::normalize(glm::vec3(basis[0]));
    out.up = glm::normalize(glm::vec3(basis[1]));
    out.forward = glm::normalize(glm::vec3(basis[3]));
    out.view = glm::lookAtRH(c.eye, c.eye + out.forward, out.up);
    out.inverseView = glm::inverse(out.view);
    out.projection = current * out.inverseView;
    out.inverseProjection = glm::inverse(out.projection);
    out.relative = previous * glm::inverse(current);
    out.inverseRelative = glm::inverse(out.relative);
    // The projected image moves in +jitter UV. Its pixel sample moved in -jitter.
    out.sampleOffset = -jitter * c.screen;
    return finite(out.view) && finite(out.inverseView) && finite(out.projection) &&
           finite(out.inverseProjection) && finite(out.relative) && finite(out.inverseRelative) &&
           out.projection[0][0] > 0.f && out.projection[1][1] > 0.f && std::isfinite(out.sampleOffset.x) &&
           std::isfinite(out.sampleOffset.y);
}
} // namespace raysynapse::gpu::d3d12::upscale::detail
