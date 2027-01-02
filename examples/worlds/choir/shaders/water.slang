// SPDX-License-Identifier: MIT
// The pool. A flat sheet that mirrors by its angle and lets the drowned church show through. parameters: xyz = eye, w = 100 and the time in seconds.
static const float2 HEART = float2(0, 12);

float2 slopes(float2 p, float t) {
    float turn = t / 18;
    float2 a = normalMap.Sample(wrap, p / 4.1 + float2(1, -2) * turn).xy - .5;
    float2 b = normalMap.Sample(wrap, p.yx / 2.3 + float2(2, 1) * turn + .37).yx - .5;
    float2 c = normalMap.Sample(wrap, p / .93 + float2(-2, -3) * turn + .71).xy - .5;
    return (a * .34 + b * .46 + c * .40) * .20;
}
// Slope of a ring of waves at distance r from its centre.
float ring(float r, float front, float wide, float length) {
    float d = r - front;
    return sin(d * TAU / length) * exp(-d * d / (wide * wide));
}
// Daylight fades while the planet shines, as in timeline.hpp.
float day(float t) { return 1 - .85 * smoothstep(4.1, 6.8, t) * (1 - smoothstep(12.6, 16.4, t)); }
void waterSurface(MaterialInput i, float2 slope, inout MaterialSurface s) {
    float2 p = i.position.xz;
    float t = i.parameters.w - 100, angle = t * TAU / 18;
    float2 away = p - HEART;
    float r = length(away);
    float2 way = away / max(r, .01);
    float lift = smoothstep(2.6, 7.5, t) * (1 - smoothstep(12.6, 17.2, t));
    float moving = smoothstep(2.4, 3.6, t) * (1 - smoothstep(7.2, 9.0, t)) + smoothstep(12.2, 13.4, t) * (1 - smoothstep(16.6, 17.8, t));
    float shed = max(moving, lift * .55);
    // Small rings leave the planetarium all the time, larger ones while it moves.
    float calm = exp(-max(0, r - 4.4) * .20);
    slope += way * calm * (.026 + .13 * shed) * sin(r * 5.2 - 54 * angle);
    slope += way * calm * .05 * shed * sin(r * 2.9 - 36 * angle + 1);
    // The stroke at 9.7 seconds sends one tall ring through the church.
    float late = t - 9.72;
    float foam = 0;
    if (late > 0) {
        float front = 3.8 + late * 7.5;
        float force = exp(-late * .42) * (1 - smoothstep(5.5, 7.5, late));
        slope += way * .30 * force * ring(r, front, .9, 1.6);
        slope += way * .11 * force * ring(r, front - 2.1, 1.7, .8);
        foam += force * .5 * smoothstep(.55, 0, abs(r - front)) * smoothstep(.45, .8, noise(float3(p * 5, late)));
    }
    // Drops from the vault: one ring in each cell of 3 m, three times in a loop.
    float2 cell = floor(p / 3);
    float beat = frac(t / 6 + hash(float3(cell, 3)));
    float2 centre = (cell + .3 + .4 * float2(hash(float3(cell, 5)), hash(float3(cell, 7)))) * 3;
    float2 off = p - centre;
    float d = length(off), size = beat * 6 * .42;
    if (size < .85) slope += off / max(d, .02) * .13 * (1 - size / .85) * ring(d, size, .10, .11);
    // Splashes where the water falls from the rings.
    float curtain = smoothstep(.55, .05, abs(r - 4.4));
    foam += curtain * shed * smoothstep(.52, .8, noise(float3(p * 7, t * 3)) * .6 + noise(float3(p * 17, t * 5)) * .5) * .5;
    float3 view = normalize(i.parameters.xyz - i.position);
    // In the distance the steepest waves are hidden behind others.
    float far = length(i.parameters.xyz - i.position);
    slope *= lerp(1, .55, saturate(far / 40));
    float3 n = normalize(float3(-slope.x, 1, -slope.y));
    float facing = saturate(dot(n, view));
    float mirror = .045 + .955 * pow(1 - facing, 4.5);
    foam = saturate(foam);
    s.normal = n;
    s.color = foam * .75;
    s.metallic = 0;
    s.roughness = clamp(.045 + far * .0012, .045, .1) + foam * .5;
    s.occlusion = 1;
    // Where the beam meets the water its crests catch the light and the water below them glows.
    float pool = shaft(float3(p.x, 0, p.y), angle, .12);
    s.emissive = float3(1.0, 1.55, 1.60) * pool * day(t) * day(t) * (.5 + 6 * saturate(length(slope) * 7 - .3));
    // The mist does not show in the renderer's reflections, so the waves mirror the beam and the lamp here.
    float3 back = reflect(-view, n);
    back.y = abs(back.y) + .001;
    float seen = beam(i.position, back);
    s.emissive += float3(.62, 1.02, 1.12) * mirror * day(t) * smoothstep(2.5, .7, seen) * lerp(.45, 1.7, saturate(far / 26 - .3));
    // While the planet shines the pool turns into dark glass: less floor, more mirror, and a broken path of gold.
    float charge = smoothstep(5.8, 9.6, t) * (1 - smoothstep(10.4, 14.4, t)), thin = max(mirror, .035);
    float solid = lerp(thin, 1, charge * lerp(.55, .92, smoothstep(4.8, 7.0, r)));
    s.emissive *= thin / solid; // The renderer multiplies by the coverage.
    // Steep ripples, long across the view, break it into strips.
    float2 ripple = float2(noise(float3(p.x * 2.3, p.y * 5.1 + t * .5, t * .9)), noise(float3(p.x * 1.7 + 7, p.y * 7.6 - t * .7, t * .8)) * .55 + noise(float3(p.x * 3.9, p.y * 19 + 3, t * 1.3)) * .45) - .5;
    s.emissive += float3(.0004, .017, .019) * (.45 + 3.2 * saturate(ripple.y + .16)) * charge * (1 - thin);
    float3 steep = normalize(float3(-slope.x - .34 * ripple.x, 1, -slope.y - 1.05 * ripple.y)), ray = reflect(-view, steep);
    ray.y = abs(ray.y) + .001;
    float2 level = normalize(ray.xz), axis = -away;
    float along = dot(axis, level), beside = axis.x * level.y - axis.y * level.x;
    float height = ray.y / length(ray.xz) * along - 5.8 + 2.77 * (1 - lift);
    float gold = 36 * exp(-beside * beside * 1.0 - height * height * 1.2) + 1.4 * exp(-beside * beside * .15) * smoothstep(-5.5, -3.5, height) * smoothstep(3.4, 1.5, height);
    s.emissive += float3(1.0, .44, .055) * gold * charge * step(0, along) * (.045 + .955 * pow(1 - saturate(dot(steep, view)), 4.5)) / solid;
    s.alpha = saturate(solid + foam * .8);
}
