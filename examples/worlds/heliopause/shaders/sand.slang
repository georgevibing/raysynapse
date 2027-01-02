// SPDX-License-Identifier: MIT
// Sand and rock of the desert.
//
// parameters: x, y, z = camera, w = seconds in the loop.
// Maps: albedo = cliff and in alpha threads of blown sand, normal = slope of the wind ripples (red, green)
//       and height of the cliff (blue), orm = height of the ripples (red), grain (green), patches (blue).
// Vertex colour: red = bare rock, green = slip face, blue = windy side of a crest, alpha = open sky.
#include "light.slang"
#include "beat.slang"

// Height of the cliff picture from the two sides that face the rock most.
float cliffHeight(float2 a, float2 b, float2 side, float2 ax, float2 ay, float2 bx, float2 by) {
    return normalMap.SampleGrad(wrap, a, ax, ay).b * side.x + normalMap.SampleGrad(wrap, b, bx, by).b * side.y;
}
// Leans the normal n by the change of a height from this pixel to its right and lower neighbour.
float3 bump(float3 n, float3 px, float3 py, float right, float down) {
    float3 r1 = cross(py, n), r2 = cross(n, px);
    float det = dot(px, r1);
    float3 g = sign(det) * (right * r1 + down * r2);
    return normalize(abs(det) * n - g);
}

// The tracks of the rover: an arc behind it and then a line that leaves the first picture. The rover
// stands where author/props.py puts it.
static const float2 ROVER = float2(11.70, 54.40), BACK = float2(-.530, .848), SIDE = float2(.848, .530);
static const float2 CENTER = float2(13.15, 56.60), EXIT = float2(12.27, 58.83), LEAVE = float2(.931, .364);
static const float TURN = 2.4, ARC = 1.757;
// Metres to the right of the middle of the tracks and metres along them. Negative: there are none.
float2 trackPlace(float2 q) {
    float2 w = q - CENTER, v = q - EXIT;
    float a = atan2(dot(w, BACK), -dot(w, SIDE)), ahead = dot(v, LEAVE);
    if (a > -.42 && a < ARC) return float2(length(w) - TURN, (a + .42) * TURN);
    return float2(dot(v, float2(-LEAVE.y, LEAVE.x)) - .010 * ahead * ahead, ahead > 0 ? ahead + (ARC + .42) * TURN : -1);
}
// Height of the pressed sand in metres, in y how much of a track is here and in z how much of the ripples it took.
float3 trackHeight(float2 q) {
    float2 at = trackPlace(q);
    float side = abs(at.x) - .78, wide = abs(side);
    // The edges have crumbled.
    wide += (noise(q * 7) - .5) * .09 + (noise(q * 21) - .5) * .05;
    float bed = 1 - smoothstep(.13, .21, wide), berm = exp(-square((wide - .24) / .06)) * (.35 + 1.3 * noise(q * 13));
    float lug = smoothstep(.30, .55, abs(frac(at.y * 6 + wide * 2.4) - .5) * 2);
    // Sand has begun to fill it again.
    float fresh = (at.y > 0 ? 1 : 0) * (.75 + .25 * noise(q * .8)) * smoothstep(40, 12, at.y);
    return float3((-.075 * bed + .055 * bed * lug + .045 * berm) * fresh, bed * fresh * (1 - .55 * lug), at.y > 0 ? 1 - smoothstep(.22, .50, wide) : 0);
}

// Low light makes stripes of the smallest slope. A bump changes how much of it the ground gets by two
// thirds at the most, at night by a little more, and by almost nothing on a face that is turned away.
float3 shaded(float3 bumped, float3 n, float3 low, float dark) {
    float away = dot(n, low), change = dot(bumped, low) - away, most = lerp(.66, 1.15, dark) * max(away, 0) + lerp(.025, .075, dark);
    return normalize(bumped + low * (most * change / (most + abs(change)) - change));
}

// What stands in the wind: place and size in metres. The larger ones of STANDS in author/land.py and the rover.
static const float3 STANDS[8] = {
    float3(6.6, 61.2, 2.7), float3(-3.6, 57.6, 3.2), float3(-14, 44, 3.2), float3(30, 47, 2.2), float3(1.6, 29.4, 2.4), float3(38, 34, 3.0), float3(-4.6, 47.5, 3.6),
    float3(11.7, 54.4, 1.7)};
// The ripples turn round them, as a stream turns round a post.
float2 around(float2 q) {
    float2 bent = 0;
    for (int k = 0; k < 8; ++k) {
        float2 d = q - STANDS[k].xy;
        float share = STANDS[k].z * STANDS[k].z / max(dot(d, d), .7 * STANDS[k].z * STANDS[k].z);
        bent += float2(-d.x, d.y) * share * share;
    }
    return bent;
}

// The gate draws the sand in along spirals. x = along one of them, y = across, both in the logarithm of
// metres, so that a pattern keeps its shape and grows with the distance.
static const float WIND_IN = 1.05;
float2 spiral(float2 g) {
    float far = log(max(length(g), .5)), turn = atan2(g.x, g.y);
    return float2(far - WIND_IN * turn, turn + WIND_IN * far);
}

// One layer of single grains: x = darker or brighter than the rest, y = 1 for the few that flash.
float2 grainLayer(float2 q, float2 size) {
    float2 cell = floor(q / size), at = q / size - cell - .5;
    float a = hash(cell + .5), b = hash(cell.yx + 17.3);
    float body = smoothstep(.70, .30, length(at - (frac(float2(a, b) * 13) - .5) * .4));
    return float2((a + b - 1) * body, step(.9996, a) * body);
}
// Grains are a little larger than a pixel at every distance, in width and in depth. So they stay sharp
// points in the picture and lie still on the ground. ex and ez are the size of a pixel in metres.
float2 grainsAt(float2 q, float ex, float ez) {
    float2 level = log2(max(float2(ex, ez) * 1.35, .003));
    float2 size = exp2(float2(floor(level.x), round(level.y)));
    float next = frac(level.x);
    return (grainLayer(q, size) * (1 - next) + grainLayer(q, size * float2(2, 1)) * next) / sqrt(1 - 2 * next * (1 - next));
}

void materialSurface(MaterialInput i, inout MaterialSurface s) {
    float3 p = i.position, n = i.normal;
    float4 mask = i.color;
    float2 q = p.xz;
    float t = i.parameters.w, dark = darkAt(t), pull = pullAt(t);
    float2 qx = ddx(q), qy = ddy(q);
    float far = length(abs(qx) + abs(qy));
    float3 low = lightWay(), ring = normalize(float3(0, 5, 4) - p);
    float toSun = dot(n, low), toRing = dot(n, ring);
    float3 track = 0;
    float2 lean = 0;
    float2 beside = q.x > 6 && q.x < 48 && q.y > 54 && q.y < 74 ? trackPlace(q) : -1;
    if (beside.y > 0 && abs(abs(beside.x) - .78) < .62) {
        track = trackHeight(q);
        lean = float2(trackHeight(q + float2(.02, 0)).x - track.x, trackHeight(q + float2(0, .02)).x - track.x) / .02 * smoothstep(.12, .03, far);
    }
    // Ripples stand across the wind. Slowly changing patches bend them so that no repeat shows.
    float patches = orm.Sample(wrap, q * .0113).b, wide = orm.Sample(wrap, q * .0031 + .37).b;
    // The bend comes from a small mip, so that crests swing and never curl.
    float2 bend = float2(orm.SampleLevel(wrap, q * .007 + .11, 6).b, orm.SampleLevel(wrap, q * .009 + .53, 6).b) * float2(3, 11) + .45 * around(q);
    float2 uv = (q + bend) / 12.8, uv2 = (float2(q.x * .95 + q.y * .31, q.y * .95 - q.x * .31) + bend) / 21;
    float2 ux = ddx(uv), uy = ddy(uv), vx = ddx(uv2), vy = ddy(uv2);
    // Waves of a metre lie under the ripples. The same map, five times as large.
    float2 uv3 = (float2(q.x * .92 - q.y * .39, q.y * .92 + q.x * .39) + bend * 2.2) / 61;
    float2 r3 = normalMap.Sample(wrap, uv3).xy * 2 - 1;
    // Two patterns of ripples share the ground. Most places show one of them and read only that one.
    float which = smoothstep(.36, .60, patches + .25 * (wide - .5)), crest = 0;
    float2 ripple = 0;
    if (which < 1) {
        ripple = (normalMap.SampleGrad(wrap, uv, ux, uy).xy * 2 - 1) * (1 - which);
        crest = orm.SampleGrad(wrap, uv, ux, uy).r * (1 - which);
    }
    if (which > 0) {
        ripple += (normalMap.SampleGrad(wrap, uv2 + .4, vx, vy).xy * 2 - 1) * which;
        crest += orm.SampleGrad(wrap, uv2 + .4, vx, vy).r * which;
    }
    // Ripples need firm sand. They fade where it is loose, on slip faces and where no light grazes them.
    float loose = smoothstep(.40, .75, wide * .55 + orm.Sample(wrap, q * .023 + .7).b * .5);
    float grazed = lerp(1, smoothstep(-.02, .22, toRing), dark);
    float strength = lerp(1.0, .36, loose) * (1 - .45 * mask.g) * (1 - .35 * mask.b) * smoothstep(1.5, .22, far) * lerp(.25, 1, grazed);
    float2 slope = ripple * 1.45 * strength;
    slope += r3 * .16 * (1 - .6 * mask.g) * lerp(.4, 1, grazed) * smoothstep(3.5, .8, far);

    // While the gate draws power its pull combs the sand into furrows that run towards it.
    float2 g = q - float2(0, 3), way = spiral(g);
    float reach = length(g), front = 7 + 8.5 * max(t - 4.2, 0);
    float comb = smoothstep(4.4, 9.4, t) * (1 - smoothstep(13.2, 14.9, t)) * smoothstep(33, 17, reach) * smoothstep(front + 7, front - 5, reach) * (p.z > 1 ? 1 : 0);
    float2 fx = ddx(way), fy = ddy(way);
    if (comb > .003) {
        float2 out_ = g / max(reach, .1), turn = float2(out_.y, -out_.x);
        float2 along = normalize(out_ - WIND_IN * turn), across = normalize(turn + WIND_IN * out_);
        float creep = .035 * (t - 4) + .05 * max(t - 8, 0);
        float2 a = way / 2.1 + float2(creep, 0), b = way / 6.8 + float2(creep * .4, .31);
        float2 fine = normalMap.SampleGrad(wrap, a, fx / 2.1, fy / 2.1).xy * 2 - 1, broad = normalMap.SampleGrad(wrap, b, fx / 6.8, fy / 6.8).xy * 2 - 1;
        float2 combed = (fine.x * along + fine.y * across) * .38 * smoothstep(.9, .15, far) + (broad.x * along + broad.y * across) * .42;
        slope = lerp(slope, slope * .55 + combed * lerp(.35, 1, grazed) * (1 - .6 * mask.g), comb);
    }

    // Single grains, and pebbles and crumbs from the map where the camera comes close.
    float2 grain = grainsAt(q, length(float2(qx.x, qy.x)), length(float2(qx.y, qy.y)));
    float coarse = lerp(.35, 1, smoothstep(75, 18, length(i.parameters.xyz - p)));
    float grit = .5;
    if (far < .10) grit = lerp(.5, orm.SampleGrad(wrap, q / 5.1, qx / 5.1, qy / 5.1).g, smoothstep(.10, .02, far));
    float3 sandNormal = normalize(float3(n.x + slope.x, n.y, n.z + slope.y));
    sandNormal = shaded(shaded(sandNormal, n, low, 0), n, normalize(lerp(low, ring, dark)), dark);

    // Threads of sand that run over the ground: with the wind by day, into the gate while it pulls.
    float2 wind = float2(.177, .984);
    float2 blown = float2(dot(q, wind) / 24 - t * 4 / LOOP, dot(q, float2(wind.y, -wind.x)) / 9.5);
    float rush = .05 * max(t - 3, 0) + .20 * max(t - 6, 0) + .10 * max(t - 8, 0);
    float2 drawn = float2(way.x / 1.3 + rush, way.y / .30);
    float day = 0, night = 0;
    if (pull < 1) {
        float2 turned = float2(wind.y, -wind.x);
        day = albedo.SampleGrad(wrap, blown, float2(dot(qx, wind) / 24, dot(qx, turned) / 9.5), float2(dot(qy, wind) / 24, dot(qy, turned) / 9.5)).a;
        day *= smoothstep(.35, .8, orm.SampleGrad(wrap, q * .013 - wind * t * 3 / LOOP, qx * .013, qy * .013).b);
    }
    if (pull > 0 && reach < 34) night = albedo.SampleGrad(wrap, drawn, fx / float2(1.3, .30), fy / float2(1.3, .30)).a;
    float blow = day * .55 * (1 - pull) * (1 - mask.r) + night * pull * (.15 + .20 * openAt(t)) * smoothstep(34, 12, reach);
    blow = saturate(blow);
    float3 toLight = normalize(lerp(low, ring, dark));
    sandNormal = normalize(lerp(sandNormal, normalize(n + .35 * toLight), blow * .7));

    sandNormal = normalize(lerp(sandNormal, n, track.z) - float3(lean.x, 0, lean.y));

    float3 deep = float3(.200, .028, .0066), light = float3(.45, .088, .0155);
    float3 sand = lerp(deep, light, saturate(.36 + .40 * (wide - .5) + .28 * (patches - .5) + .30 * (crest - .5) * strength));
    sand = lerp(sand, light * 1.05, .45 * mask.b); // The finest sand gathers at the brink.
    // Slides leave tongues on the slip faces.
    if (mask.g > .01) {
        float slide = albedo.SampleGrad(wrap, float2(q.y / 11 + .3 * wide, q.x / 6.5), qx.yx / float2(11, 6.5), qy.yx / float2(11, 6.5)).a;
        sand = lerp(sand, lerp(deep, light * .8, slide), .45 * mask.g);
    }
    sand *= (1 + clamp(grain.x, -.8, .4) * .95 * coarse) * (.62 + .76 * grit);
    // Coarse dark grains gather in the troughs, the crests are clean. The side that faces the bright sky above the
    // sun or the ring is lighter, also where neither of them shines.
    float relief = saturate(strength * 1.3) * (1 - track.z);
    sand *= lerp(1, lerp(.93, 1.02, smoothstep(.12, .80, crest)) + .06 * smoothstep(.80, .95, crest), relief);
    sand *= lerp(1, clamp(1 - lerp(.46, 1.3, dark) * slope.y, .65, 1.5), 1 - track.z);
    sand *= (1 - .55 * track.y) * (1 + 7 * max(track.x, 0));
    sand = lerp(sand, light * 1.35, .6 * blow);

    // Little light gets under the rover, least where the wheels stand.
    float2 under = float2(dot(q - ROVER, BACK), dot(q - ROVER, SIDE));
    float body = smoothstep(1.35, .55, length(max(abs(under) - float2(1.25, .45), 0)) + .55);
    float2 foot = float2(abs(under.x + .05 - 1.17 * clamp(round((under.x + .05) / 1.17), -1, 1)), abs(abs(under.y) - .78));
    float close = 1 - .55 * body - .40 * exp(-dot(foot * foot, 1 / float2(.09, .045)));
    sand *= lerp(1, close, .6);

    // Rock: the cliff picture from the two sides that face it most.
    float bare = mask.r;
    float3 color = sand;
    float3 normal = sandNormal;
    // Single grains flash when they face the light. materialColor reads them from the roughness.
    float rough = .96 - .4 * saturate(grain.y) * (1 - .7 * blow) * coarse;
    float2 a = float2(p.z, -p.y) / 27 + .13, b = float2(p.x, -p.y) / 27;
    float3 px = ddx(p), py = ddy(p);
    float2 ax = ddx(a), ay = ddy(a), bx = ddx(b), by = ddy(b);
    if (bare > .02) {
        float2 side = abs(n.xz) / max(abs(n.x) + abs(n.z), 1e-3);
        float3 cliff = albedo.SampleGrad(wrap, a, ax, ay).rgb * side.x + albedo.SampleGrad(wrap, b, bx, by).rgb * side.y;
        float height = cliffHeight(a, b, side, ax, ay, bx, by);
        float right = cliffHeight(a + ax, b + bx, side, ax, ay, bx, by) - height, down = cliffHeight(a + ay, b + by, side, ax, ay, bx, by) - height;
        float tone = dot(cliff, float3(.3, .5, .2));
        cliff = lerp(cliff, tone * float3(1.5, .82, .52), .55) * float3(.92, .52, .36) * (.25 + 1.25 * height);
        float cover = smoothstep(.25, .75, bare + (height - .5) * .5 - .4 * smoothstep(.62, .9, n.y));
        color = lerp(sand, cliff, cover);
        normal = normalize(lerp(sandNormal, shaded(bump(n, px, py, right * 4, down * 4), n, low, 0), cover));
        rough = lerp(rough, .88, cover);
    }
    s.color = color;
    s.alpha = 1;
    s.normal = normal;
    s.roughness = rough;
    s.metallic = 0;
    s.occlusion = lerp(1, mask.a, .9) * close;
    s.emissive = 0;
}
float3 materialColor(MaterialInput i, MaterialSurface s, float3 view, float3 lit) {
    // Sand that blows over a brink lights up against the sun.
    float t = i.parameters.w, dark = darkAt(t), day = 1 - dark;
    float against = pow(saturate(dot(-view, lightWay())), 5);
    float edge = pow(1 - saturate(dot(i.normal, view)), 3) * i.color.b;
    // Only grains that a lamp or the sun reaches flash, and none in the shade.
    float reached = smoothstep(.25, .70, dot(lit, float3(.3, .6, .1)) / max(dot(s.color, float3(.3, .6, .1)), .01));
    lit *= 1 + saturate((.96 - s.roughness) / .4) * 3 * lerp(against, 1, .5 * dark) * reached * (1 - i.color.r);
    lit = nightEye(lit, float3(.60, 1.0, 1.72), .95 * dark);
    // At night the ring is the only strong light. What turns away from it lies in the dark, and so does the
    // land far from it. The gas around the hole draws a thin warm edge on the ripples before the opening.
    float3 ring = float3(0, 5, 0) - i.position;
    float away = length(ring), faces = dot(i.normal, ring / away);
    float reach = .27 + .55 / (1 + pow(away / 19, 3));
    lit *= lerp(1, saturate(.74 + 1.7 * faces) * reach, dark);
    float warm = saturate(dot(s.normal, ring / away) - max(faces, 0) - .10) * openAt(t) * smoothstep(20, 6, away) * .3 * (1 - i.color.r);
    lit += float3(1.5, .50, .12) * warm;
    return aerial(lit + float3(1.0, .40, .10) * against * edge * day * 1.6, i.position, i.parameters.xyz, view, dark);
}
