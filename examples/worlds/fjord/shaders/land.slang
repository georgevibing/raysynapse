// SPDX-License-Identifier: MIT
// Rock, snow and the ice field. The heights come from real elevation data.
// Maps: albedo = scanned rock and its height in alpha, normal = rock normal in xy and snow normal in zw,
// orm = normal x and z and open sky of the ground. color.r = ice field, color.g = bare rock.
#include "air.slang"

float3 triplanarRock(float3 p, float3 w, float size, out float height, out float3 bump) {
    float4 x = albedo.Sample(wrap, p.zy / size), y = albedo.Sample(wrap, p.xz / size), z = albedo.Sample(wrap, p.xy / size);
    float2 nx = normalMap.Sample(wrap, p.zy / size).xy * 2 - 1, ny = normalMap.Sample(wrap, p.xz / size).xy * 2 - 1, nz = normalMap.Sample(wrap, p.xy / size).xy * 2 - 1;
    bump = float3(0, nx.y, nx.x) * w.x + float3(ny.x, 0, ny.y) * w.y + float3(nz.x, nz.y, 0) * w.z;
    float4 c = x * w.x + y * w.y + z * w.z;
    height = c.a;
    return c.rgb;
}

void materialSurface(MaterialInput i, inout MaterialSurface s) {
    float3 p = i.position, eye = i.parameters.xyz;
    float far = length(p - eye);
    float3 ground = orm.Sample(wrap, i.uv).xyz;
    float3 n = float3(ground.x * 2 - 1, 0, ground.y * 2 - 1);
    n.y = sqrt(max(1 - dot(n, n), .0004));
    float3 w = pow(abs(n), 4);
    w /= w.x + w.y + w.z;
    float h1, h2; float3 b1, b2;
    float3 rock = triplanarRock(p, w, 3.1, h1, b1), broad = triplanarRock(p + 7.3, w, 27, h2, b2);
    float h3; float3 b3;
    float3 huge = triplanarRock(p * float3(1, 1.6, 1) + 41, w, 96, h3, b3);
    float close = saturate(1 - far / 90), distant = smoothstep(60, 260, far);
    float3 bump = b1 * .9 * close + b2 * lerp(.9, 1.3, distant) + b3 * 1.1 * distant;
    float grain = lerp(h2 * .6 + h3 * .4, h1 * .6 + h2 * .4, close);
    // Granite splits into layers that dip a little, and across them. Water has darkened the joints.
    float dip = p.y + .10 * p.x - .06 * p.z + 3 * (h3 - .5);
    float layer = value(float2(dip * .55, dot(p.xz, float2(.03, .02)))), joint = value(float2(dip * 2.3, 7 + dot(p.xz, float2(.05, -.04))));
    float crack = smoothstep(.30, .12, layer) * .55 + smoothstep(.26, .10, joint) * .35;
    // Snow stays where the ground is flat enough, first in the hollows of the rock. High up and far out more of it lies.
    float patches = value(p.xz * .11) * .6 + value(p.xz * .43) * .4;
    float flat = n.y + .16 * (patches - .5) - .24 * (grain - .5) - .10 * abs(b2.x + b2.z) + .07 * distant + .10 * smoothstep(380, 620, far) - .20 * i.color.g;
    float snow = smoothstep(.62, .70, flat);
    snow = max(snow, .34 * smoothstep(.60, .85, value(float2(dip * .8, dot(p.xz, float2(.11, .09)))) * .6 + (1 - grain) * .5) * smoothstep(.30, .55, n.y)); // Dust in the ledges.
    // Close to the camera the faces of the slabs are finer than the map of the ground. Steep ones hold only rime.
    float3 face = cross(ddy(p), ddx(p));
    float rise = abs(face.y) / max(length(face), 1e-9);
    // On faces steeper than the map resolves, the map stretches downward. There the ledges of the rock hold the snow
    // instead.
    float ledge = value(float2(dip * .8, dot(p.xz, float2(.21, .17)))) * .6 + value(float2(dip * 2.4, dot(p.xz, float2(.50, -.43)))) * .4;
    snow *= lerp(1, smoothstep(.40, .60, ledge + .25 * (grain - .5)), saturate((n.y - rise) * 2.2 - .32));
    snow = lerp(snow, snow * smoothstep(.42, .66, min(rise, n.y) + .22 * (patches - .5) + .16 * (.5 - grain)), saturate(1.6 - far / 60));
    snow *= smoothstep(.42, .62, p.y + .4 * (patches - .5) + .5 * (grain - .5)); // The sea washes it off.
    snow = max(snow, i.color.r);
    float3 stone = lerp(lerp(rock, broad, .5), huge, .45 * distant) * lerp(float3(.62, .66, .74), float3(.80, .74, .68), .35 * value(p.xz * .05 + 3));
    stone *= float3(.62, .84, 1.20) * (1 - .55 * crack) * lerp(.62, 1.15, layer);
    float wet = 1 - smoothstep(.15, .9, p.y + .4 * patches);
    stone *= lerp(1, .42, wet);
    float2 sn = (normalMap.Sample(wrap, p.xz / 4.3).zw * 2 - 1) * close + (normalMap.Sample(wrap, p.xz / 31).zw * 2 - 1) * .7;
    float3 white = float3(.70, .81, .94) * (.92 + .12 * patches);
    s.color = lerp(stone, white, snow);
    s.normal = normalize(lerp(n + bump, n + float3(sn.x, 0, sn.y) * .55, snow));
    s.roughness = lerp(lerp(.82, .24, wet), .74, snow);
    s.metallic = 0;
    s.occlusion = ground.z * lerp(.45 + .55 * grain, 1, snow);
    s.emissive = 0;
}
float3 materialColor(MaterialInput i, MaterialSurface s, float3 view, float3 lit) {
    return throughAir(lit, i.position, i.parameters.xyz, i.parameters.w);
}
