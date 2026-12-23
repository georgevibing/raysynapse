// SPDX-License-Identifier: MIT
// Sand in the air. A cloud is one card that faces the camera and lives a whole number of times in a loop.
// A stream is a strip along the ground. Nothing has to be stored from frame to frame.
//
// parameters: x, y, z = camera, w = seconds in the loop.
// Vertex of a card: position = place on the ground, normal = (width, height, metres it drifts),
//         uv = corner from 0 to 1, colour = kind / 8, seed, strength, lives in a loop / 8. A cloud of the
//         wave has its distance from the gate / 100 m there, so that it rises as a whole.
// Kinds: 0 veil near the ground, 1 cloud of the dust wave, 2 falling sand, 3 plume off a crest,
//        4 strip, 5 sun rays in the opening of the ring, 6 sparks and 7 arcs, see fire.slang.
// Vertex of a strip: position = its middle, normal = half its width as a vector, uv = (share of the length,
//         0 to 1 across), colour = 4 / 8, seed, strength, kind + length / 100 m.
// Kinds of a strip: 1 sheet that the wind drives, 2 stream into the ring, 3 the end of one, a spiral to the
//        hole: normal = (place on it, turns, half its width), 4 streak that runs out with the wave,
//        5 the part of a stream that stands above the ground: normal = across it, uv.y = 0 to 1 upwards,
//        tangent.y = metres above its lower edge. tangent.x and z = how much of the sun and of the light
//        of the ring reaches the ground there.
// Map: orm = threads of blown sand (red), torn clouds (green), single grains in flight (blue).
#include "light.slang"
#include "beat.slang"
#include "flight.slang"
#include "fire.slang"

struct Cloud { int kind; float seed, strength, life, age; };

Cloud cloudOf(float4 color, float t) {
    Cloud c;
    c.kind = int(color.r * 8 + .5);
    c.seed = color.g;
    c.strength = color.b;
    c.life = max(1, floor(color.a * 8 + .5));
    c.age = frac(t * c.life / LOOP + c.seed);
    if (c.kind == 1) {
        // Seconds since the front of the wave came past, as a share of its life.
        float2 wave = waveAt(t, color.a * 100);
        c.age = saturate(wave.x / 2.6);
        c.strength *= wave.x > 0 ? wave.y : 0;
    }
    return c;
}
// How strong a strip is at a share of its length, 0 when there is nothing to draw.
float stripShare(int kind, float seed, float along, float t) {
    if (kind == 1) {
        // A gust runs along it two to four times in a loop.
        float age = frac(t * (2 + floor(seed * 2.99)) / LOOP + seed * 7);
        return exp(-square((along - lerp(-.45, 1.45, age)) / .30)) * smoothstep(0, .12, along) * smoothstep(1, .75, along) * square(1 - darkAt(t)) * (1 - pullAt(t)) * (1 + .7 * gustAt(t));
    }
    if (kind == 4) {
        // It has its full strength 5 to 7 m behind the front. Every strip comes a little later than the front.
        float2 wave = waveAt(t - .16 * frac(seed * 5.3), 6 + 52 * along);
        return wave.x > 0 ? wave.y * smoothstep(0, .27, wave.x) * exp(-1.3 * wave.x) * smoothstep(0, .10, along) * smoothstep(1, .8, along) * 1.9 : 0;
    }
    // Low threads creep towards the ring while it charges. The way opens and they become streams.
    float power = .30 * smoothstep(2.4, 7, t) + .40 * smoothstep(8.1, 9.0, t);
    float reach = kind == 3 ? smoothstep(along, along + .25, (t - 8.1) * .75) : smoothstep(1 - along - .3, 1 - along, (t - 2.4) * .22);
    float end = 1 - smoothstep(13.05, 13.55, t - .25 * seed);
    return power * reach * end * (kind == 3 ? .45 * smoothstep(1, .7, along) : smoothstep(0, .25, along));
}

void stripVertex(MaterialVertexInput i, inout MaterialVertex v) {
    float t = i.time, seed = i.color.g;
    int kind = int(i.color.a);
    float across = i.uv.y * 2 - 1;
    float3 eye = i.parameters.xyz;
    // The surface reads the strength up to 7.5 % of the length further on or back.
    float most = stripShare(kind, seed, i.uv.x, t);
    if (kind != 1) most = max(most, max(stripShare(kind, seed, saturate(i.uv.x - .08), t), stripShare(kind, seed, saturate(i.uv.x + .08), t)));
    bool seen = most > .002;
    if (kind == 3) {
        float m = i.normal.x, turns = i.normal.y;
        float2 hole = holeSeen(eye);
        float3 at = spiralWay(i.position.xy, hole, turns, 3.7 + 2.6 * seed, m), next = spiralWay(i.position.xy, hole, turns, 3.7 + 2.6 * seed, m + .01);
        float3 side = normalize(cross(next - at, eye - at));
        float beat = sin(m * 17 - t * 2.6 + seed * 40);
        v.position = at + side * ((seen ? across : 0) * i.normal.z * (1 - .6 * m) + .22 * beat * m * (1 - m) * 4);
    } else {
        // The bands on the ground have all their places already. The curtain sways the more the higher it is.
        float s = i.uv.x * frac(i.color.a) * 100;
        float swing = kind == 5 ? .8 * i.uv.y * sin(s * .33 - t * 2.3 + seed * 40) : kind == 2 || kind == 4 ? 0 : across;
        v.position = i.position + i.normal * swing;
    }
    // Where nothing of it is to be seen a strip has no width, so that it takes no pixels. It stays in its place:
    // the piece next to it still shows.
    if (!seen) {
        if (kind == 5) v.position = i.position - float3(0, i.tangent.y, 0);
        else if (kind == 2 || kind == 4) v.position = i.position - i.normal * across;
        else if (kind != 3) v.position = i.position;
    }
    // A strip has no use for its normal. x / y holds how much light reaches the ground under it.
    v.normal = kind == 5 ? i.normal : normalize(float3(lerp(i.tangent.x, i.tangent.z, darkAt(t)), 1, 0));
    v.tangent = float3(1, 0, 0);
}

void materialVertex(MaterialVertexInput i, inout MaterialVertex v) {
    float t = i.time;
    if (i.color.r > .7) return fireVertex(i, v);
    if (int(i.color.r * 8 + .5) == 4) return stripVertex(i, v);
    Cloud c = cloudOf(i.color, t);
    float2 size = i.normal.xy, corner = i.uv;
    float3 place = i.position;
    float3 wind = normalize(float3(.18, 0, 1));
    float pull = pullAt(t);
    if (c.kind == 0) {
        // While the rail draws power the sand runs towards the ring.
        float3 home = normalize(float3(-place.x, 0, -place.z));
        place += normalize(lerp(wind, home, pull * .85)) * (c.age - .5) * i.normal.z;
        place.y += .25 * size.y * c.age;
    } else if (c.kind == 1) {
        // It rises at once and rolls on with the front for a while.
        size *= float2(1 + .5 * c.age, .35 + .75 * smoothstep(0, .10, c.age) + .25 * c.age);
        place += normalize(float3(place.x, 0, place.z)) * i.normal.z * (1 - exp(-5 * c.age));
    } else if (c.kind == 3)
        // Off the crests it blows with the wind, or bends over towards the ring.
        place += lerp(wind, normalize(float3(-place.x, .25, -place.z)) * 1.6, pull) * i.normal.z * .5;
    // What cannot be seen now takes no pixels.
    if (c.kind == 1 && c.strength <= 0 || c.kind == 5 && sunShareAt(t) <= 0) size = 0;
    if (c.kind == 5) {
        v.position = place + float3((corner - .5) * size, 0);
        v.normal = float3(0, 0, 1);
        return;
    }
    float3 eye = i.parameters.xyz;
    float3 to = eye - place;
    float3 right = normalize(float3(to.z, 0, -to.x));
    // Falling sand hangs, the rest leans a little with the view.
    float3 up = float3(0, 1, 0);
    v.position = place + right * (corner.x - .5) * size.x + up * corner.y * size.y;
    if (c.kind == 2) v.position.y -= size.y;
    v.normal = normalize(float3(to.x, .2 * length(to.xz), to.z));
    // A cloud of the wave carries the light at its place, like a strip.
    if (c.kind == 1) v.normal = normalize(float3(lerp(i.tangent.x, i.tangent.z, darkAt(t)), 1, 0));
    v.tangent = right;
}

void materialSurface(MaterialInput i, inout MaterialSurface s) {
    float t = i.parameters.w;
    float3 place = i.position;
    Cloud c = cloudOf(i.color, t);
    float2 uv = i.uv;
    float x = uv.x * 2 - 1;
    float a = 0;
    float2 drift = float2(c.seed * 7.3, c.seed * 3.1);
    // Every kind reads the same two samples, so that every pixel takes the same path to them.
    float turn = t / LOOP;
    float2 one = uv * float2(.62, .30) + drift - float2(c.age * .25, 0), two = uv * float2(1.7, .9) + drift - float2(c.age * .5, -.1);
    int strip = c.kind == 4 ? int(i.color.a) : 0;
    if (c.kind == 1) one = uv * float2(.85, .42) + drift - float2(0, .22 * c.age), two = uv * float2(2.3, 1.1) + drift.yx - float2(.1, .5) * c.age;
    // Sand falls and flies along the rows of the map.
    if (c.kind == 2) one = float2(uv.y * .13 + turn * 3, uv.x * .30) + drift, two = float2(uv.y * .34 + turn * 8, uv.x * .9) + drift;
    if (c.kind == 3) one = float2(uv.x * .30 - turn * 3, uv.y * .22) + drift, two = float2(uv.x * .9 - turn * 7, uv.y * .5) + drift;
    if (strip > 0) {
        // Metres along the strip. Nearer the ring the sand is faster, so its threads are drawn out.
        float u = uv.x, metres = frac(i.color.a) * 100, s_ = strip == 2 || strip == 5 ? metres * (u - .32 * u * u) : strip == 3 ? 24 * (.7 * u + .2 * u * u) : metres * u;
        float run = strip == 1 ? 7 * turn : strip == 4 ? .75 * t : .42 * max(t - 2.4, 0) + .40 * max(t - 8.1, 0);
        one = float2(s_ / 13 - run, uv.y * .20) + drift;
        two = float2(s_ / 6.5 - run * (strip == 1 ? 2 : 2.3), uv.y * .42) + drift.yx;
        // The bands are wider. Their clouds are drawn out four times as long as wide.
        if (strip == 2 || strip == 5) {
            // They snake over the ground.
            float snake = strip == 2 ? .16 * sin(metres * u * .33 - t * 2.3 + c.seed * 40) + .07 * sin(metres * u * .81 - t * 3.1 + c.seed * 90) : 0;
            one.y = (uv.y + snake) * (strip == 2 ? .5 : .22) + drift.y, two = float2(s_ / 34 - run * .45, (uv.y + snake) * (strip == 2 ? .95 : .5)) + drift.yx;
        }
    }
    float3 first = orm.Sample(wrap, one).rgb;
    float3 second = orm.Sample(wrap, two).rgb;
    float shade = 1;
    float3 tint = 1;
    if (c.kind > 5) {
        a = fireAlpha(uv, i.color, t);
        c.strength = 1;
    } else if (c.kind == 5) {
        // Rays run from the point where the line to the sun meets the card.
        float3 eye = i.parameters.xyz, sun = float3(-sin(AXIS), tan(sunHeightAt(t)), -cos(AXIS));
        float2 from = (eye + sun * ((i.position.z - eye.z) / sun.z)).xy, d = i.position.xy - from;
        float turn = atan2(d.x, -d.y), out_ = length(d), sway = .25 * sin(2 * PI * t / LOOP);
        float beams = noise(float2(turn * 9 + 40 + sway, 3)) * .6 + noise(float2(turn * 23 + 90 - sway * 2, 7)) * .4;
        beams = smoothstep(.42, .86, beams);
        a = beams * smoothstep(.5, 2.2, out_) * exp(-out_ / 7.5) * lerp(.22, 1, smoothstep(-.5, .8, cos(turn))) * smoothstep(12.5, 9, length(i.position.xy - float2(0, 9))) * sunShareAt(t);
    } else if (c.kind == 1) {
        // The front of the wave: torn sand that is thick at the ground and frays out above.
        float body = first.g * .62 + second.g * .50, old = smoothstep(.05, .8, c.age), floor_ = lerp(.20, .40, old) + .40 * pow(uv.y, .8) + .20 * x * x;
        // By day it is thinner and softer: against a dark slope every edge of it would show.
        float day = 1 - darkAt(t), thick = smoothstep(floor_ - .16 * day, floor_ + .42 + .42 * day, body);
        a = 1.4 * (thick * .75 + thick * .9 * first.r + .55 * smoothstep(.25, .8, second.b) * smoothstep(floor_ - .22, floor_ + .1, body));
        a *= smoothstep(0, .16, uv.y) * smoothstep(1, .8, uv.y) * smoothstep(1, .55, abs(x)) * smoothstep(0, .06, c.age) * pow(1 - c.age, 1.8);
        a *= 1 - .4 * day;
        shade = lerp(1.25, .62, smoothstep(.1, .9, thick)) * (.75 + .5 * second.g);
        // Low sand over ground in shade is in shade as well. Its top reaches into the light.
        tint = lerp(.38, 1, saturate(i.normal.x / i.normal.y + .9 * uv.y));
    } else if (c.kind == 2) {
        // Streaks run down and thin out.
        a = (1 - pow(abs(x), 2.5)) * (.8 * first.r + .7 * second.r + .5 * second.b) * smoothstep(0, .16, uv.y) * smoothstep(1, .93, uv.y) * lerp(.45, 1, uv.y);
    } else if (strip > 0) {
        // Threads and grains in a strip, thin at both sides.
        float edge = 1 - x * x, share;
        // The pattern itself moves the front to and fro by up to 4 m, so that it arrives in tongues.
        share = stripShare(strip, c.seed, saturate(uv.x + (strip == 4 ? .15 * (.5 - second.g) : strip == 1 ? 0 : .12 * (.5 - second.g))), t);
        float torn = smoothstep(.25, .70, second.g);
        // The streaks of the wave are frayed at their sides as well.
        if (strip == 4) edge = smoothstep(.12, .95, edge * (.55 + .8 * second.g));
        a = (first.r * (.20 + 1.0 * torn) + .9 * second.r * first.r + 1.5 * second.b * (.12 + first.r) + .07 * first.g) * edge * share;
        // The streams over the ground are soft bands with threads and grains in them.
        if (strip == 2) a = (.55 * smoothstep(.38, .85, second.g) * (.45 + first.r) + .75 * first.r * torn + 1.0 * first.b * (.10 + torn)) * edge * edge * share * .62;
        if (strip == 5) {
            // Thickest just above the ground and gone at the top. Seen along its plane there is nothing of it.
            float3 eye = i.parameters.xyz;
            a = (.75 * smoothstep(.34 + .28 * uv.y, .95, second.g) * (.55 + first.r) + .35 * first.r * torn + .8 * first.b * torn) * smoothstep(0, .22, uv.y) * square(1 - uv.y) * share;
            a *= smoothstep(.05, .45, abs(dot(normalize(eye - i.position), normalize(i.normal))));
        }
        a *= strip == 1 ? .48 : strip == 4 ? 2.4 : 1.35;
        c.strength = lerp(c.strength, 1, .3);
        if (strip == 4) {
            // However thick it is, the ground stays visible through it, by day more than at night.
            float most = lerp(.18, .75, darkAt(t));
            a = most * (1 - exp(-a * c.strength / most)), c.strength = 1;
        }
        // The gas around the hole lights the densest threads before the opening from behind.
        tint = lerp(1, float3(2.3, 1.0, .42), smoothstep(.45, .8, first.r + .5 * second.b) * smoothstep(26, 5, i.position.z) * openAt(t));
        // Sand over ground in shade is in shade as well, so no pale patch lies on a dark slope.
        if (strip != 5) tint *= lerp(.3, 1, saturate(i.normal.x / i.normal.y));
    } else {
        // Smoke with threads in it. Densest a little above the ground, gone at the top and just above the sand.
        float body = saturate(first.g * .85 + second.g * .55 - .52) * 1.3 + (c.kind == 3 ? .55 * first.r + .5 * second.b : .15 * first.r);
        float edge = saturate(1 - x * x);
        edge *= edge;
        float high = smoothstep(0, .30, uv.y) * pow(saturate(1 - uv.y), 1.7) * 1.8;
        float life = c.kind == 3 ? 1 : sin(PI * c.age);
        float gust = c.kind == 3 ? .35 + .65 * smoothstep(-.2, .9, sin(2 * PI * (t * 2 / LOOP + c.seed * 3))) + .9 * pullAt(t) + .5 * gustAt(t) : 1 + .8 * pullAt(t);
        a = body * edge * high * life * gust;
    }
    s.alpha = saturate(a * c.strength);
    s.color = shade * tint;
    s.normal = i.normal;
    s.emissive = 0;
}

float3 materialColor(MaterialInput i, MaterialSurface s, float3 view, float3 lit) {
    float t = i.parameters.w, dark = darkAt(t);
    if (i.color.r > .7) return fireColor(i.uv, i.color);
    if (int(i.color.r * 8 + .5) == 5) return float3(5.2, 2.3, .55);
    float toward = saturate(dot(-view, lightWay()));
    // Backlit dust is bright around the sun and takes the colour of the land elsewhere.
    float3 day = float3(.42, .150, .046) * .55 + float3(2.6, 1.15, .34) * pow(toward, 10) + float3(.55, .21, .06) * pow(toward, 2);
    if (int(i.color.r * 8 + .5) == 2) day = float3(.20, .062, .017) + float3(.5, .2, .05) * pow(toward, 6);
    float3 night = float3(.0045, .0105, .0300);
    // Thin sheets low over the ground glow against the sun.
    if (int(i.color.r * 8 + .5) == 4) day = float3(.62, .245, .080) + float3(2.6, 1.15, .34) * pow(toward, 5);
    float3 glow = airGlow(i.position, i.parameters.xyz, t);
    return (lerp(day, night, dark) + glow) * s.color;
}
