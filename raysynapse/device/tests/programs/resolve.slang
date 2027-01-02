// SPDX-License-Identifier: MIT
bool resolvePixel(float2 pixel, inout float3 radiance) {
    if (pixel.x < 144.) return false;
    radiance = radiance.bgr * resolveParameter(0).x;
    return true;
}
