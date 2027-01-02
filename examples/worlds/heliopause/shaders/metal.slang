// SPDX-License-Identifier: MIT
// Every metal of the gate and the rover, and the lamps and the rail between them.
//
// parameters: x = seconds in the loop, y = darkness of the eclipse, z = power of the rail,
//             w = 1 for parts that turn, which carry no sand, 2 for lamps, 3 for the rail.
// Maps: albedo = colour of plain steel, normal = dents and welds, orm = open cavities (red),
//       roughness (green), rust (blue).
// Vertex colour: red = open sky, green = worn edge, blue = tone of the piece, alpha = finish.
// Of a lamp: blue = its tone, which sets its rhythm, alpha above .1 = light of a hub.
#include "light.slang"
#include "beat.slang"

struct Finish { float3 base; float metal, rough, rust; };

Finish finishOf(int kind) {
    Finish f;
    f.base = float3(.235, .200, .175); f.metal = .85; f.rough = .52; f.rust = .75;                          // Steel
    if (kind == 1) { f.base = float3(.50, .285, .115); f.metal = .95; f.rough = .40; f.rust = .45; }        // Bronze
    else if (kind == 2) { f.base = float3(.115, .100, .092); f.metal = .75; f.rough = .60; f.rust = .85; }  // Iron
    else if (kind == 3) { f.base = float3(.74, .70, .66); f.metal = 1; f.rough = .16; f.rust = .06; }       // Chrome
    else if (kind == 4) { f.base = float3(.60, .33, .045); f.metal = 0; f.rough = .55; f.rust = .70; }      // Yellow paint
    else if (kind == 5) { f.base = float3(.030, .026, .024); f.metal = 0; f.rough = .62; f.rust = 0; }      // Cable
    else if (kind == 6) { f.base = float3(.64, .53, .37); f.metal = 0; f.rough = .58; f.rust = .36; }       // Hull paint
    else if (kind == 7) { f.base = float3(.036, .030, .027); f.metal = 0; f.rough = .88; f.rust = 0; }      // Tyre
    return f;
}

// Work lamps, the lights in the hubs and the rail. turn = place around the ring from -.5 to .5.
float3 lampLight(float4 look, float4 beat, float turn) {
    float t = beat.x, tone = look.b, cold = coldAt(t);
    if (beat.w > 2.5) {
        // Power runs round the rail before it glows white.
        float power = beat.z;
        float run = .5 + .5 * cos(2 * PI * (turn * 3 - t * 12 / LOOP));
        float3 color = lerp(float3(3.1, 1.25, .22), lerp(float3(17, 11, 6.4), float3(6.0, 12, 22), cold), power);
        return color * lerp(.82 + .18 * run, .95 + .10 * run, power);
    }
    if (look.a > .1) {
        // A flash jumps from clamp to clamp, up both sides, while the way opens.
        float up = 1 - abs(frac(turn + .25) * 2 - 1), late = (t - 7.95 - .5 * up) / .13;
        return lerp(float3(2.9, 1.15, .17), float3(2.6, 4.0, 5.6), cold) * (lerp(.55, 1.5, beat.z) + 9 * exp(-late * late));
    }
    // A few lamps blink, a few flicker. Whole numbers of beats keep the loop closed.
    float on = 1;
    float pick = frac(tone * 37.7);
    if (pick < .12) on = step(.5, frac(t * 18 / LOOP + tone * 9));
    else if (pick > .84) on = .004; // A broken lamp.
    else if (pick < .20) on = .35 + .65 * step(.25, hash(float2(floor(t * 14), floor(tone * 97))));
    return lerp(float3(3.1, 1.12, .14), float3(2.2, 3.4, 4.8), cold) * on * lerp(1, 1.5, beat.y);
}

void materialSurface(MaterialInput i, inout MaterialSurface s) {
    float4 look = i.color;
    Finish f = finishOf(int(look.a * 8));
    float3 picture = albedo.Sample(wrap, i.uv).rgb, data = orm.Sample(wrap, i.uv).rgb;
    float shade = dot(picture, float3(.3, .5, .2)) / .067; // The picture is dark. Its mean becomes 1.
    float wide = orm.Sample(wrap, i.uv * .17 + look.b).b;
    float2 q = i.position.xy - float2(0, 9);
    if (i.parameters.w > 1.5) {
        s.color = .02;
        s.alpha = 1;
        s.metallic = 0;
        s.roughness = .4;
        s.emissive = lampLight(look, i.parameters, atan2(q.y, q.x) / (2 * PI));
        return;
    }
    float up = saturate(i.normal.y);

    // Rust runs from cavities and covers what looks up. Edges are rubbed bare.
    float rust = saturate((data.b * .8 + wide * .7 - .62 + .22 * (1 - look.r) + .12 * up) * 2.1) * f.rust;
    float bare = look.g * smoothstep(.18, .55, picture.g * 2.2 + look.b * .3) * (1 - .5 * rust);
    float3 color = f.base * lerp(.62, 1.18, look.b) * lerp(1, shade, f.metal > .5 ? .75 : .4);
    float3 rusty = lerp(float3(.085, .032, .014), float3(.235, .088, .030), data.b) * (.7 + .5 * shade);
    color = lerp(color, rusty, rust * .85);
    float metal = f.metal * (1 - .85 * rust), rough = saturate(lerp(f.rough + (data.g - .55) * .55, .86, rust));
    float3 worn = f.base * 1.5 + .10;
    color = lerp(color, worn, bare * .75);
    metal = lerp(metal, max(metal, .8), bare);
    rough = lerp(rough, .34, bare * .7);

    // Sand lies on every ledge and reddens the lower parts.
    float still = 1 - i.parameters.w;
    float low = saturate(1 - (i.position.y + 1) / 9);
    float dust = saturate(smoothstep(.55, .95, up + (data.r - .5) * .25) * .95 + low * .32 * (.4 + wide)) * lerp(.18, 1, still);
    dust *= .55 + .45 * look.r;
    color = lerp(color, float3(.40, .135, .050), dust * .82);
    metal *= 1 - dust;
    rough = lerp(rough, .95, dust);

    s.color = color;
    s.alpha = 1;
    s.metallic = metal;
    s.roughness = max(rough, .12);
    s.occlusion = look.r * lerp(.6, 1, data.r);

    // Steel close to the rail glows while it draws power.
    float r = length(q);
    float heat = i.parameters.z * smoothstep(12.1, 10.3, r) * smoothstep(3.0, .4, abs(i.position.z - .4));
    s.emissive = lerp(float3(1.0, .28, .06), float3(.10, .30, .80), coldAt(i.parameters.x)) * heat * heat * (.10 + .55 * look.g + .25 * data.r) * .9;
}
float3 materialColor(MaterialInput i, MaterialSurface s, float3 view, float3 lit) {
    if (i.parameters.w > 1.5) return lit;
    // Corners that see little sky get little light from the sun as well.
    return nightEye(lit, float3(.52, 1.05, 2.0), .86 * i.parameters.y) * lerp(.55, 1, i.color.r);
}
