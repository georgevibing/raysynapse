// SPDX-License-Identifier: MIT
// A curtain of northern lights, a part of veil.slang. uv.x runs along it in units of the map, uv.y from the hem to the top.
// Maps: orm = rays in red, folds in green, patches in blue. parameters.w = time, color.r = strength.

void auroraVertex(MaterialVertexInput i, inout MaterialVertex v) {
    // The curtain sways slowly. Two waves run along it.
    float a = i.uv.x * TAU, w = TAU * i.time / LOOP;
    float sway = 9 * sin(a * 2.6 + w) + 5 * sin(a * 6.4 - 2 * w + 1.3);
    float3 out1 = normalize(float3(i.position.x, 0, i.position.z));
    float3 along = float3(-out1.z, 0, out1.x);
    v.position += along * sway * (.35 + .65 * i.uv.y) + float3(0, 6 * sin(a * 3.7 - w + .6), 0);
}

// ux and uy are the steps of uv to the next pixels.
void auroraSurface(MaterialInput i, float2 ux, float2 uy, inout MaterialSurface s) {
    float t = i.parameters.w / LOOP, h = i.uv.y, u = i.uv.x;
    ux.y = uy.y = 0; // The rays are read along the curtain only.
    float fine = orm.SampleGrad(wrap, float2(u * .9, t), ux * .9, uy * .9).r;
    float fold = orm.SampleGrad(wrap, float2(u * .8 + .13, t + .31), ux * .8, uy * .8).g;
    float part = orm.SampleGrad(wrap, float2(u * .7 - .21, t + .67), ux * .7, uy * .7).b;
    // Each ray has its own height. The hem is soft, and fainter where the curtain folds away.
    float tall = (.45 + .55 * fine) * (.45 + .75 * fold);
    float hem = smoothstep(.0, .085, h - .02 * (1 - fold));
    float low = hem * exp(-h / (.055 + .080 * tall)), high = hem * exp(-h / (.14 + .30 * tall));
    float bright = i.color.r * (.12 + 1.15 * square1(part)) * smoothstep(1, .55, h);
    float3 light = float3(.050, .95, .34) * low * (.30 + 1.05 * square1(fine) + .25 * fine * fold) + float3(.012, .27, .19) * high * (.55 + .45 * fine) * smoothstep(.55, .12, h)
                 + float3(.105, .026, .300) * hem * exp(-h / (.30 + .35 * tall)) * smoothstep(.08, .34, h) * (.55 + .60 * fine);
    s.color = 0;
    s.alpha = .02;
    s.emissive = light * bright * 2.1 / .02;
}
