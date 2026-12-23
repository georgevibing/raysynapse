// SPDX-License-Identifier: MIT
// The wake of the tug, a ribbon along the track of the hull. Two arms of foam open behind the
// bow and a churned lane fades between them.
//
// parameters: x = seconds. uv.x runs across from -1 to 1, uv.y is the age from 0 to 1.
// Vertex colour: red = strength from the speed at that moment. Map: orm = foam pattern in red.
#include "sea.slang"

void materialSurface(MaterialInput i, inout MaterialSurface s) {
    float2 p = i.position.xz;
    float t = i.parameters.x, u = abs(i.uv.x), age = saturate(i.uv.y);
    float lace = orm.Sample(wrap, p * .30 + float2(.010, -.006) * t).r;
    float fine = orm.Sample(wrap, p * .85 + float2(-.013, .011) * t).r;
    float pattern = smoothstep(.18, .82, lace * .5 + fine * .5);
    // Two thin crests, closed at first and torn into lace as they run out.
    float width = lerp(.085, .050, age), outer = (u - .80) / (u > .80 ? width * .6 : width * 1.6);
    float arm = exp(-outer * outer) * pow(1 - age, 1.3) * smoothstep(0, .06, age);
    // The propeller churns one boat length of water behind the stern.
    float lane = exp(-square1(u / lerp(.62, .20, saturate(age * 2.5)))) * square1(saturate(1 - age * 2.7)) * .62;
    // A smooth crest at the hull. Only as it runs out do holes open in it.
    float torn = lerp(1, .25 + .9 * pattern, smoothstep(.0, .45, age));
    float churned = saturate((pattern - 1 + lane * 1.5) / .8);
    float foam = saturate(max(arm * torn, churned * .8) * lerp(1, .55, age)) * i.color.r;
    // Between the arms the water stays a little paler for a moment. It shows through everywhere.
    float veil = (1 - smoothstep(.45, .85, u)) * square1(1 - age) * .10 * i.color.r;
    float cover2 = saturate(foam * .80 + veil * (1 - foam));
    s.color = lerp(float3(.12, .46, .43), float3(.90, .95, .94), foam * .80 / max(cover2, .001));
    s.alpha = cover2;
    s.normal = float3(0, 1, 0);
    s.roughness = 1;
    s.metallic = 0;
    s.occlusion = 1;
    s.emissive = 0;
}

float3 materialColor(MaterialInput i, MaterialSurface s, float3 view, float3 lit) {
    return lit;
}
