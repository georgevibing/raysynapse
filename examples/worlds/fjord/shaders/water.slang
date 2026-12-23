// SPDX-License-Identifier: MIT
// The water of the fjord, a part of sea.slang. Maps: normal = slopes of fine waves and their square, orm = lace, bubbles and patches of foam.

void waterVertex(MaterialVertexInput i, inout MaterialVertex v) {
    float2 p = i.position.xz;
    float near = smoothstep(160, 60, length(p));
    float3 w = swell(p, i.time) * near + wash(p, i.time);
    v.position.y += w.y;
    v.normal = normalize(float3(-w.x, 1, -w.z));
}

// How much foam covers the water. fresh is 1 where it is still white and thick.
float foamCover(float2 p, float t, float rough, out float fresh) {
    float s = after(t, T_EXIT - .15), f = after(t, T_FALL), old = 1 - smoothstep(9, 14, s);
    float r = 1.5 + 1.9 * (1 - exp(-s * 1.1)) + .12 * s;
    float exit = smoothstep(r, r * .35, length(toLine(p, EXIT, EXIT + WAY * moved(s))) + rough * 1.5) * exp(-s / 4.5) * old;
    r = 1.3 + 3.9 * (1 - exp(-f * 1.4)) + .20 * f;
    float fall = smoothstep(r, r * .45, length(toLine(p, FALL_A, FALL_B)) + rough * 2.6) * exp(-f / 5.5) * (1 - smoothstep(9, 14, f));
    // The back and the blow, then the tail.
    float2 a = float2(2, -26.6), b = float2(12.2, -42.4), e = b - a;
    float swim = after(t, 12.6), u = saturate(dot(p - a, e) / dot(e, e)), age = swim - u * 4.4;
    float back = age > 0 && swim < 9 ? smoothstep(.9 + .35 * age, .2, length(p - a - e * u) + rough) * exp(-age / 1.3) * .75 : 0;
    float tail = after(t, 16.3);
    float ring = smoothstep(1.5 + .2 * tail, .5, length(p - TAIL) + rough * .8) * smoothstep(0, .5, tail) * (1 - smoothstep(3.2, 6, tail)) * .7;
    // Thick and white round the body as long as it slides through.
    float collar = smoothstep(3.1, 1.9, length((p - EXIT - WAY * moved(s)) * float2(.80, 1)) + rough * 1.6) * smoothstep(0, .25, s) * (1 - smoothstep(2.9, 4.2, s));
    exit = max(exit, collar);
    fresh = saturate(collar * .85 + exp(-s * 1.6) * exit * 1.6 + exp(-f * .8) * fall * 1.5);
    return saturate(max(max(exit, fall), max(back, ring)) * 1.25);
}

// What the maps say. This has to be read outside of any branch, for the ice as well.
struct Sheets {
    float3 a, b, c, lace, small, fine;
    float gust;
};
Sheets readSheets(float2 p, float t) {
    Sheets m;
    float turn = t / LOOP;
    // Three sheets of fine waves run through each other. Each moves by whole tiles in one loop.
    m.a = normalMap.SampleBias(wrap, p * float2(.7, 1) / 9 + float2(-1, -2) * turn, -1.2).xyz;
    m.b = normalMap.SampleBias(wrap, p.yx / 23 + float2(-1, 1) * turn + .4, -1.2).xyz;
    m.c = normalMap.SampleBias(wrap, p * float2(.55, 1) / 2.7 + float2(2, -5) * turn + .7, -1.2).xyz;
    // Gusts leave dark and bright fields on the water.
    m.gust = orm.Sample(wrap, p / 170 + float2(0, 1) * turn).b * .6 + orm.Sample(wrap, p / 61 + float2(1, 0) * turn).b * .4;
    // The foam is carried apart.
    float2 out1 = p - (FALL_A + FALL_B) * .5, drift = float2(orm.Sample(wrap, p / 11).b, orm.Sample(wrap, p.yx / 13 + .5).b) - .5;
    float2 q = p + drift * 1.6 - out1 * .10 * saturate(after(t, T_FALL) / 6);
    m.lace = orm.Sample(wrap, q / 8.3).rgb; m.small = orm.Sample(wrap, q.yx / 3.1 + .3).rgb; m.fine = orm.Sample(wrap, q / 1.1).rgb;
    return m;
}
// The finest ripples, for the sparks below the planet.
float2 readRipples(float3 p, float t) {
    return normalMap.Sample(wrap, p.xz * float2(.6, 1) / 1.9 + float2(3, -7) * t / LOOP).xy + normalMap.Sample(wrap, p.zx / 5.3 + float2(-2, 3) * t / LOOP + .3).yx - 1;
}

void waterSurface(MaterialInput i, Sheets m, inout MaterialSurface s) {
    float2 p = i.position.xz;
    float3 a = m.a, b = m.b, c = m.c, lace = m.lace, small = m.small, fine = m.fine;
    float2 slope = (a.xy - .5) * .30 + (b.yx - .5) * .22 + (c.xy - .5) * .34;
    // What the pixel cannot show any more becomes roughness.
    float rest = .090 * max(a.z / 8 - dot(a.xy - .5, a.xy - .5), 0) + .068 * max(b.z / 8 - dot(b.xy - .5, b.xy - .5), 0) + .116 * max(c.z / 8 - dot(c.xy - .5, c.xy - .5), 0);
    float strength = lerp(.55, 1.15, m.gust);
    slope *= strength;
    rest *= strength * strength;
    float3 n = normalize(i.normal);
    s.normal = normalize(n + float3(-slope.x, 0, -slope.y));
    s.roughness = clamp(sqrt(sqrt(.00001 + rest * .10)), .04, .24);
    s.color = float3(.0004, .0080, .0240);
    s.metallic = 0;
    s.occlusion = 1;
    s.emissive = float3(.0001, .0036, .0130);
    // Foam: thick at first, then lace that thins out. Air under it scatters light back, bluish green.
    float t = i.parameters.w, fresh;
    float cover = foamCover(p, t, lace.b - .5, fresh);
    float web = saturate(max(lace.r * .95, small.r * .72) * (.70 + .45 * fine.g) * (.45 + .95 * small.b));
    float foam = saturate(lerp(smoothstep(1.0 - cover, 1.42 - cover, web), 1, smoothstep(.45, .95, fresh)) * smoothstep(0, .15, cover));
    s.color = lerp(s.color, float3(.66, .74, .78) * (.75 + .25 * fine.g), foam);
    s.roughness = lerp(s.roughness, .62, foam);
    s.normal = normalize(lerp(s.normal, n + float3(lace.r - .5, 0, fine.r - .5) * .5, foam * .7));
    s.emissive += float3(.004, .026, .030) * cover * (1 - foam) * (.4 + fresh);
    // The pale flippers shine through the water just before it breaks.
    float rise = smoothstep(5.7, 6.5, t) * (1 - smoothstep(6.7, 7.1, t));
    s.emissive += float3(.002, .022, .022) * rise * exp(-dot(p - EXIT, p - EXIT) / 7);
    s.alpha = 1;
}
float3 waterColor(MaterialInput i, MaterialSurface s, float2 ripples, float3 lit) {
    // The path of light below the lit side of the planet: countless ripples that each turn a spark of it to the eye.
    float3 look = normalize(i.position - i.parameters.xyz), r = reflect(look, normalize(s.normal));
    float2 off = (bearing(r) - float2(.310, .300)) / float2(.034, .150);
    float wide = 1 + 30 * s.roughness * s.roughness, dull = 1 - smoothstep(.3, .6, s.roughness);
    // Only the side of a ripple that leans to the eye shines. Far away they are too small to see and shine as one.
    float lean = dot(ripples, normalize(look.xz)) / .105, alone = smoothstep(120, 40, length(i.position - i.parameters.xyz));
    dull *= lerp(.75, 2.8 * smoothstep(.40, 1.8, lean), alone);
    float grazing = .02 + .98 * pow(saturate(1 - dot(-look, normalize(s.normal))), 5);
    lit += float3(.62, .90, 1.0) * 34 * grazing * dull * exp(-off.x * off.x / wide - off.y * off.y) / sqrt(wide);
    return lit;
}
