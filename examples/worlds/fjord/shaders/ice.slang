// SPDX-License-Identifier: MIT
// Glacier ice, a part of sea.slang. Light enters it, and what comes back has lost its red: the longer the way, the bluer.
// Maps: albedo = scanned ice, normal = relief of a broken cliff in xy and of snow in zw. Colour: see author/ice.py.

void iceVertex(MaterialVertexInput i, inout MaterialVertex v) {
    if (i.color.a < .5) return;
    // A floating piece rides on the water as one body, turns a little and drifts in a small circle.
    float2 c = i.uv, arm = i.position.xz - c;
    float size = saturate(length(arm) * .25);
    float a = i.time * TAU / LOOP + c.x * 1.7 + c.y;
    float3 w = swell(c, i.time) * smoothstep(160, 60, length(c)) + wash(c, i.time);
    w.xz = clamp(w.xz, -.35, .35);
    float turn = .05 * sin(a), s1 = sin(turn), c1 = cos(turn);
    arm = float2(c1 * arm.x + s1 * arm.y, c1 * arm.y - s1 * arm.x);
    v.position.xz = c + arm + .22 * float2(cos(a), sin(a));
    v.position.y += w.y + .8 * dot(w.xz, arm);
    v.normal = normalize(float3(c1 * i.normal.x + s1 * i.normal.z, i.normal.y, c1 * i.normal.z - s1 * i.normal.x) - .8 * float3(w.x, 0, w.z) * i.normal.y);
}

// px and py are the steps of the position to the next pixels.
void iceSurface(MaterialInput i, float3 px, float3 py, inout MaterialSurface s) {
    float3 p = i.position, g = normalize(i.normal), eye = i.parameters.xyz;
    // Broken ice has flat faces with sharp edges, so most of the normal is that of the triangle.
    float3 face = cross(py, px);
    face /= max(length(face), 1e-9);
    face *= dot(face, g) < 0 ? -1 : 1;
    bool afloat = i.color.a > .5;
    g = normalize(lerp(g, face, afloat ? .40 * (1 - .85 * smoothstep(.3, .6, i.color.b)) : .25)); // Snow rounds the edges off.
    if (i.color.a > .5) p.xz -= i.uv - i.uv.yx * .37;
    float far = length(i.position - eye);
    float3 w = pow(abs(g), 4);
    w /= w.x + w.y + w.z;
    float size = afloat ? 1.7 : 13;
    float3 look = albedo.SampleGrad(wrap, p.zy / size, px.zy / size, py.zy / size).rgb * w.x + albedo.SampleGrad(wrap, p.xz / size, px.xz / size, py.xz / size).rgb * w.y + albedo.SampleGrad(wrap, p.xy / size, px.xy / size, py.xy / size).rgb * w.z;
    float2 nx = normalMap.SampleGrad(wrap, p.zy / size, px.zy / size, py.zy / size).xy * 2 - 1, ny = normalMap.SampleGrad(wrap, p.xz / size, px.xz / size, py.xz / size).xy * 2 - 1, nz = normalMap.SampleGrad(wrap, p.xy / size, px.xy / size, py.xy / size).xy * 2 - 1;
    float3 bump = float3(0, nx.y, nx.x) * w.x + float3(ny.x, 0, ny.y) * w.y + float3(nz.x, nz.y, 0) * w.z;
    float2 sn = normalMap.SampleGrad(wrap, i.position.xz / 1.9, px.xz / 1.9, py.xz / 1.9).zw * 2 - 1;
    float veins = saturate(dot(look, float3(.4, .4, .2)) * 1.6);
    float open1 = i.color.r, dense = saturate(i.color.g + .30 * (.5 - veins)), snow = smoothstep(.34, .60, i.color.b + .30 * (veins - .5));
    // Way of the light through the ice, longest in cracks and in clear ice. Whole towers are bluer than others.
    float tower = afloat ? .5 : value(i.position.xy * float2(.035, .02) + 9);
    float way = lerp(.10, 1.9, saturate(dense + .5 * (tower - .5))) * lerp(1.7, .75, open1) * (afloat ? .62 : 1);
    float3 through = exp(-way * float3(1.50, .40, .22));
    // Young ice of the pancakes: grey where the water shows through, white where it has frost and crumbs.
    float young = afloat ? smoothstep(.95, .85, i.color.a) : 0;
    s.color = lerp(through * (.62 + .34 * veins), float3(.76, .84, .92), snow);
    s.color = lerp(s.color, float3(.075, .070, .062), afloat ? 0 : saturate(i.color.a * 2.5) * (.55 + .6 * veins) * .8);
    float rime = smoothstep(.30, .72, i.color.b + .55 * (veins - .5));
    s.color = lerp(s.color, lerp(float3(.13, .185, .21) * (.7 + .6 * veins), float3(.66, .74, .80), rime), young);
    snow = lerp(snow, rime, young);
    s.normal = normalize(g + lerp(bump * (afloat ? .55 : 1.1), float3(sn.x, 0, sn.y) * .5, snow));
    s.roughness = lerp(lerp(lerp(.62, .42, dense), .38, young), .74, snow);
    s.metallic = 0;
    s.occlusion = lerp(open1, 1, .3 * snow);
    // Light of the sky that wandered through the ice before it comes out here.
    // The front glows brightest in its cracks, in thin edges and near the water, and fades toward its top.
    float inner = afloat ? .22 + .40 * dense : (.10 + 5.5 * square1(smoothstep(.25, .95, dense)) + 2.6 * square1(smoothstep(.40, .85, tower)) * (.4 + dense)) * lerp(1.35, .22, smoothstep(3, 32, i.position.y));
    s.emissive = through * float3(.070, .520, .560) * inner * (.45 + .55 * veins) * (1 - .92 * snow) * (1 - .8 * young);
}
