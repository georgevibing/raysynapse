// SPDX-License-Identifier: MIT
// Water in the air, a part of veil.slang. Each square is one clump of drops or one puff of mist that flies on its own after its birth, see
// ../spray.hpp. position = birthplace, normal = way, colour = birth / 18, speed / 25, life / 8, size / 4,
// uv = corner + 4 * (cell of the picture, kind + 4 * light from 0 to 7). Kinds: 0 rags and drops, the rags in the first eight cells, 1 mist, 2 threads that run off the body, 3 a point of a whole
// sheet of water, where the corner runs along the sheet and from its rim to its foot.

// One vertex carries the picture and the kind of its clump, the place in the square and how much light the clump gets.
void parts(float2 uv, out float2 which, out float2 corner, out float tone) {
    which = floor(uv / 4);
    corner = uv - 4 * which;
    tone = floor(which.y / 4) / 7;
    which.y -= 4 * floor(which.y / 4);
}
void flight(float4 c, float kind, float t, out float s, out float life, out float drag) {
    s = after(t, c.x * LOOP);
    life = c.z * 8;
    drag = kind > .5 && kind < 1.5 ? 1.9 : .22;
}

void sprayVertex(MaterialVertexInput i, inout MaterialVertex v) {
    float2 which, corner;
    float tone, s, life, drag;
    parts(i.uv, which, corner, tone);
    corner -= .5;
    flight(i.color, which.y, i.time, s, life, drag);
    bool mist = which.y > .5 && which.y < 1.5;
    float slow = exp(-drag * s), pull = mist ? .55 : 9.81;
    float3 start = i.normal * i.color.y * 25;
    float3 speed = start * slow + float3(mist ? .5 : 0, -pull * (1 - slow) / drag, 0);
    float3 p = i.position + start * (1 - slow) / drag;
    p.y -= pull * (s / drag - (1 - slow) / (drag * drag));
    if (mist) p.x += .5 * s;
    if (which.y > 2.5) { // Points that have not left yet wait at the foot.
        bool waits = s > LOOP * .5;
        v.position = waits ? i.position : p;
        v.normal = normalize(i.parameters.xyz - v.position);
        v.tangent = float3(1, 0, 0);
        return;
    }
    float size = i.color.w * 4 * (mist ? .5 + 1.7 * (1 - exp(-1.3 * s)) : .55 + .75 * saturate(s * 1.4));
    // It is gone before its birth, after its life and below the water.
    size *= s < life ? saturate((p.y + .35) * 2.5) : 0;
    float3 toward = normalize(i.parameters.xyz - p), side = normalize(cross(float3(0, 1, 0), toward)), up = cross(toward, side);
    if (which.y < .5 && which.x < 7.5) { // A rag turns over slowly and points anywhere.
        float own = hash1(floor(i.color.xy * 977) + which.x), turn = TAU * own + (own - .5) * 2.2 * s;
        float3 a = side * cos(turn) + up * sin(turn);
        up = up * cos(turn) - side * sin(turn);
        side = a;
    } else if (!mist) { // Drops draw a streak along their way across the picture.
        float2 way = float2(dot(speed, side), dot(speed, up));
        float fast = length(way);
        way = fast > .05 ? way / fast : float2(0, 1);
        float3 a = side * way.y - up * way.x, b = side * way.x + up * way.y;
        float turn = which.y > 1.5 ? 1 : saturate(fast * .12);
        up = normalize(lerp(up, b, turn));
        side = normalize(cross(up, toward));
        corner.y *= which.y > 1.5 ? 1.5 + .22 * fast : 1 + .045 * fast;
        corner.x *= which.y > 1.5 ? .42 : 1;
    }
    v.position = p + (side * corner.x + up * corner.y) * size;
    v.normal = normalize(toward + .9 * (side * corner.x + up * clamp(corner.y, -.5, .5)) * 2 + float3(0, .35, 0));
    v.tangent = side;
}

// What the maps say, and the steps to the next pixels. This has to be read outside of any branch, for the aurora as well.
struct Clump {
    float3 px, py;
    float2 ux, uy;
    float zoom, drops, right, higher, cloud;
};
Clump readClump(MaterialInput i) {
    Clump m;
    float2 which, corner;
    float tone;
    parts(i.uv, which, corner, tone);
    corner = saturate(corner);
    float2 cell = float2(which.x - 4 * floor(which.x / 4), floor(which.x / 4));
    // A small cloud shows a part of its picture, so drops have the same size everywhere.
    m.zoom = which.y < .5 && which.x > 7.5 ? lerp(.24, 1, saturate((i.color.w * 4 - .1) / .6)) : 1;
    float2 part = (1 - m.zoom) * (.25 + .5 * float2(hash1(floor(i.color.xy * 977)), hash1(floor(i.color.yx * 877) + 5)));
    float2 uv = (cell + clamp(part + corner * m.zoom, .02, .98)) / 4;
    m.drops = albedo.Sample(wrap, uv).r; m.right = albedo.Sample(wrap, uv + float2(.006, 0)).r; m.higher = albedo.Sample(wrap, uv + float2(0, .006)).r;
    m.cloud = orm.Sample(wrap, corner * .23 + which.x * .137).b;
    m.px = ddx(i.position); m.py = ddy(i.position);
    m.ux = ddx(i.uv); m.uy = ddy(i.uv);
    return m;
}

void spraySurface(MaterialInput i, Clump m, inout MaterialSurface s) {
    float2 which, corner;
    float tone, at, life, drag;
    parts(i.uv, which, corner, tone);
    corner = saturate(corner);
    if (which.y < .5 && which.x > 7.5) tone = lerp(.6, 1, tone); // Single drops are clear and never dark.
    float zoom = m.zoom, drops = m.drops, right = m.right, higher = m.higher, cloud = m.cloud;
    float3 px = m.px, py = m.py, face = cross(py, px);
    float2 ux = m.ux, uy = m.uy;
    face /= max(length(face), 1e-9);
    flight(i.color, which.y, i.parameters.w, at, life, drag);
    bool mist = which.y > .5 && which.y < 1.5;
    // The edges of the picture in space, to give thick water a round shape.
    float3 slope = (px * uy.y - py * ux.y) * (drops - right) + (py * ux.x - px * uy.x) * (drops - higher);
    slope *= (ux.x * uy.y - ux.y * uy.x < 0 ? -1 : 1) / max(length(px) * length(uy) + length(py) * length(ux), 1e-9);
    float2 o = corner * 2 - 1;
    float puff = saturate(1 - dot(o, o));
    float soft = puff * puff * smoothstep(.15, .85, cloud + .35 * puff);
    float fade = smoothstep(0, mist ? .18 : .05, at) * (1 - smoothstep(life * (mist ? .25 : .6), life, at));
    // Threads: a few strands beside each other that tear into beads.
    float strand = value(float2(corner.x * 6 + which.x * 13.7, corner.y * 2.2 + which.x * 3.1)) * .6 + value(float2(corner.x * 13 + which.x * 7.3, corner.y * 9)) * .4;
    strand = smoothstep(.50, .74, strand) * saturate(1.3 - 1.3 * o.x * o.x) * saturate(2.5 - 2.5 * abs(o.y));
    // A rag tears where it is thin, until only its strings are left.
    bool rag = which.y < .5 && which.x < 7.5;
    float tear = lerp(.24, 1.02, pow(saturate(max(at / life, .75 * at) * 1.02), 1.5));
    // Far away the fine drops of a picture grey out. More of them count then, or they would vanish.
    float mip = max(log2(max(length(ux), length(uy)) * 192 * zoom), 0);
    float held = rag ? smoothstep(tear - .1, tear + .1, drops) : saturate(drops * (1.2 + .5 * mip) * saturate(2.2 * puff + (zoom > .99 ? 1 : 0)));
    s.alpha = (mist ? soft * .16 : which.y > 1.5 ? strand : held) * fade;
    float3 n = normalize(i.normal), look = normalize(i.position - i.parameters.xyz);
    float core = mist ? .35 : rag ? smoothstep(.55, .98, drops) : .35 + .65 * hash1(which + floor(i.color.xy * 977));
    if (which.y < .5) n = normalize(n + slope * 3);
    if (which.y > 2.5) {
        // A film of water. It tears at the rim first, along the way of the water, and holes grow in it.
        at = at > LOOP * .5 ? 0 : at;
        float wide = i.color.w * 200, along = corner.x * wide;
        float ropes = value(float2(along * .55 + which.x * 9, corner.y * 1.3 - at * .4)) * .55 + value(float2(along * 1.7, corner.y * 2.6 + which.x)) * .45;
        float holes = value(float2(along * .42, corner.y * 6 + 3)) * .5 + value(float2(along * 1.15 + 5, corner.y * 13)) * .5;
        bool runs = life < .7; // Water that leaves the skin hangs in strands from the start.
        float torn = saturate(at * 1.66 / life + .45 * (1 - corner.y) * saturate(at * 3)), skin = lerp(ropes, holes, runs ? .34 : .45);
        float open1 = lerp(runs ? .53 : -.05, .82, torn);
        core = smoothstep(open1 + .04, open1 + .34, skin) * smoothstep(.25, .7, ropes);
        // Strands have no border: they thin out to both sides, and between them hardly any water hangs.
        float side = runs ? smoothstep(0, .12, corner.x) * smoothstep(1, .88, corner.x) : 1;
        s.alpha = side * smoothstep(open1, open1 + .07, skin) * (1 - smoothstep(life * .55, life, at)) * smoothstep(0, .012, at);
        n = normalize((runs ? -look : face * (dot(face, look) > 0 ? -1 : 1)) + float3(ropes - .5, runs ? .3 : 0, holes - .5) * 1.2);
    }
    if (!mist) s.alpha = s.alpha > .5 ? 1 : 0; // Cut out. The cutoff of the material is just above zero.
    // Thick water is white with air, a thin film shows little more than the light that comes through it.
    s.color = lerp(float3(.34, .46, .54), float3(.92, .96, .98), mist ? .45 : core) * (which.y < .5 ? lerp(.28, 1, tone) : which.y > 2.5 && life < .7 ? .6 : 1);
    s.metallic = 0;
    float3 within = mist ? 0 : float3(.030, .150, .275) * lerp(.25, 1, tone) * (.30 + .70 * core); // Light that has gone from bubble to bubble.
    s.roughness = mist ? .9 : .34;
    s.normal = n;
    s.occlusion = lerp(mist ? .35 : .70, 1, saturate(i.position.y * .28 + .25 * n.y));
    // Light goes through the drops: green from the aurora on the left, blue from the planet behind them.
    float green = square1(saturate(.5 - .42 * dot(n, float3(.80, -.45, .40)))), blue = square1(saturate(.5 + .5 * dot(n, PLANET)));
    float ahead = pow(saturate(dot(look, PLANET)), 5);
    s.emissive = (float3(.006, .200, .085) * green + float3(.030, .170, .370) * (blue * .7 + ahead * 1.1) + float3(.002, .012, .024)) * s.occlusion * (mist ? .6 : .25 + 1.3 * core * core);
    if (which.y < .5) s.emissive = s.emissive * lerp(.5, 1.2, tone) + float3(4.6, 5.6, 5.8) * square1(core) * square1(tone) * saturate(.42 + dot(n, PLANET)) * s.occlusion; // The planet behind it lights its edges.
    s.emissive += within * s.occlusion;
}
