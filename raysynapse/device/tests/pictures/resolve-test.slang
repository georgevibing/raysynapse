// SPDX-License-Identifier: MIT
[[vk::binding(5,0)]] Texture2DArray<float4> layers : register(t3);
[[vk::binding(6,0)]] Texture2D<float4> stripe : register(t4);
[[vk::binding(7,0)]] Texture2D<float4> halfColour : register(t5);
[[vk::binding(20,0)]] SamplerState pointClamp : register(s1);
[[vk::binding(21,0)]] SamplerState repeatLinear : register(s2);
[[vk::binding(22,0)]] SamplerState clampLinear : register(s3);
[[vk::binding(23,0)]] SamplerState wrapAnisotropic : register(s4);

bool resolvePixel(float2 pixel, inout float3 radiance) {
    if (pixel.y >= 64.) return false;
    if (pixel.x < 64.) radiance = layers.SampleLevel(pointClamp, float3(-.25,.5,1.), 1.).rgb;
    else if (pixel.x < 128.) radiance = stripe.SampleLevel(repeatLinear, float2(1.,.5), 0.).rgb;
    else if (pixel.x < 192.) radiance = halfColour.SampleLevel(clampLinear, float2(.5,.5), 0.).rgb;
    else if (pixel.x < 256.) radiance = stripe.SampleLevel(wrapAnisotropic, float2(1.25,.5), 0.).rgb;
    else radiance = float3(resolveParameter(0).x, resolveParameter(4).y, resolveParameter(8).z);
    return true;
}
