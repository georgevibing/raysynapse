// SPDX-License-Identifier: MIT
// The sky of Heliopause: painted clouds in the colours of the moment, the sun, the disc that
// covers it, the corona and the first stars.
//
// parameters: x = seconds in the loop, y = darkness of the eclipse, z = distance of the disc from
//             the sun in radii of the sun, w = height of the sun in radians.
// Vertex colour: red = 1 for the dome, 0 for the way to the other side, a disc in the ring.
// Colour map: the clouds around the sun. Data map: the clouds on the other sides, stored as sRGB.
#include "light.slang"
#include "beat.slang"

// Two painted pictures of clouds, each 90 degrees wide and 45 high. The first has the sun at 59.5
// percent of its width. The second, mirrored from tile to tile, fills the rest of the sky.
float3 painted(float azimuth, float height) {
    float x = azimuth / (.5 * PI) + .595, y = height / (.25 * PI);
    x -= 4 * floor((x + 1) / 4); // -1 to 3, the first picture is 0 to 1.
    y = 1 - abs(y - 2 * floor(y * .5 + .5)); // The foot of a picture is the horizon.
    float share = smoothstep(-.02, .08, x) * smoothstep(1.02, .92, x);
    float side = 1 - abs(x - 1 - 2 * floor((x - 1) * .5 + .5));
    float3 front = albedo.SampleLevel(wrap, clamp(float2(x, y), .001, .999), 0).rgb;
    float3 rest = pow(orm.SampleLevel(wrap, clamp(float2(side, y), .001, .999), 0).rgb, 2.2);
    return lerp(rest * float3(.64, .35, .75), front, share);
}

float3 ramp(float x, float3 a, float3 b, float3 c, float3 d, float3 e, float3 f) {
    return x < .22 ? lerp(a, b, x / .22) : x < .42 ? lerp(b, c, (x - .22) / .20) : x < .62 ? lerp(c, d, (x - .42) / .20)
         : x < .82 ? lerp(d, e, (x - .62) / .20) : lerp(e, f, (x - .82) / .18);
}

float3 skyColor(float3 d, float4 p, float fine) {
    float t = p.x, dark = p.y;
    float height = asin(clamp(d.y, -1, 1));
    float azimuth = atan2(d.x, -d.z) + AXIS; // Right of the sun is positive.
    float2 sun = float2(azimuth * cos(height), height - p.w);
    float away = length(sun);
    // Clouds drift by two degrees in a loop. They go back while the light returns, when the
    // whole sky changes anyway.
    float h = max(height, .004), passed = (t - 13.6) / LOOP;
    float2 drift = float2(.034, .003);
    float2 move = drift * (passed + (t < 13.1 ? .5 : -.5));
    float3 picture = painted(azimuth + move.x, h + move.y);
    if (t > 13.1 && t < 14.3) {
        float2 old = drift * (passed + .5);
        picture = lerp(painted(azimuth + old.x, h + old.y), picture, smoothstep(13.1, 14.3, t));
    }
    // Lumps too fine for the pictures, on a flat layer of cloud high above. They drift with it.
    float2 layer = float2(sin(azimuth), cos(azimuth)) / tan(h + .055) * float2(5, 8) + float2(move.x * 35, 0);
    float lumps = noise(layer * 4.6 + 3) * .6 + noise(layer * 9.7) * .4 - .5;
    picture *= 1 + lumps * .22 * smoothstep(.03, .15, h) * smoothstep(0, .5, abs(t - 13.1));

    // Heavy brown clouds that burn at their edges, brightest around the sun.
    float glow = exp(-away / .30);
    float3 gold = picture * (.95 + 1.3 * glow);
    float level = saturate(1.12 * pow(dot(picture, float3(.3, .6, .1)), .42));
    // In the shadow of the disc the light comes from all round the horizon. A thin band of it stays
    // while the way is open.
    float open = openAt(t), rim = exp(-h / lerp(.15, .036, open));
    float3 night = ramp(level, float3(.0014, .0018, .0085), float3(.0036, .0045, .0210), float3(.0110, .0122, .0580),
                        float3(.036, .034, .158), float3(.082, .068, .290), float3(.130, .110, .400));
    float3 ember = ramp(level, float3(.0060, .0021, .0026), float3(.0175, .0050, .0046), float3(.075, .0165, .0078),
                        float3(.33, .070, .023), float3(.80, .180, .048), float3(1.15, .32, .085));
    night = lerp(night, ember, saturate(rim * .95 + .62 * smoothstep(.30, .75, away) * (1 - open))) * (1 - .80 * exp(-away * away / .055) * (1 - .8 * rim));
    float3 c = lerp(gold, night, dark);

    // Haze over the land hides the lowest clouds.
    float3 haze = lerp(float3(.62, .24, .055) * (.28 + 1.9 * glow), lerp(float3(.105, .030, .030), float3(.270, .075, .050), open), dark);
    c = lerp(c, haze, .62 * exp(-max(height, 0) / .026));
    c += float3(.42, .105, .030) * (dark * open * exp(-h / .022) * (.25 + level));
    float radius = .0118 + .0072 * (p.w - .050) / .038;
    float disc = away / radius, edge = max(fine / radius, .002);

    // First stars, only where the sky is open and dark.
    if (dark > .3) {
        float2 cell = float2(azimuth * cos(height), height) * 90;
        float2 id = floor(cell), f = frac(cell) - .5;
        float pick = hash(id);
        float2 at = float2(hash(id + 7), hash(id + 19)) * .7 - .35;
        float star = smoothstep(.10, .0, length(f - at)) * smoothstep(.90, 1, pick);
        c += star * float3(.8, .85, 1) * .55 * smoothstep(.55, 1, dark) * smoothstep(.10, .35, height) * (1 - smoothstep(.45, .7, level) * .5);
    }

    float2 moonAt = float2(.62, .78) * p.z * radius;
    float moon = length(sun - moonAt) / (radius * 1.045);
    // How much of the sun shows decides how strongly it glares.
    float bare = saturate(abs(p.z) / 1.9);
    float covered = smoothstep(.5, 0, abs(p.z) - .02);
    float shown = (1 - smoothstep(1 - edge, 1 + edge, disc));
    float hidden = 1 - smoothstep(1 - edge, 1 + edge, moon);
    float glare = pow(bare, .8);
    c += float3(1.0, .52, .16) * (1.1 * exp(-away / .055) + 5 * exp(-away / .016)) * glare;
    // The corona: long streamers that stand still while the disc covers the sun.
    float turn = atan2(sun.y, sun.x);
    float beyond = max(away / radius - 1, 0);
    float rays = .55 + .45 * sin(turn * 3 + .8) * sin(turn * 2 - .5);
    rays *= .60 + .40 * noise(float2(turn * 9 + 40, beyond * .35)) + .35 * (noise(float2(turn * 31 + 90, beyond * .2)) - .5);
    float corona = (1.5 * exp(-beyond * 2.4) + .62 * rays * exp(-beyond * .62)) * covered;
    c += float3(.95, .93, 1.0) * corona * 1.5;
    // A disc in front of a bright sky cannot be seen. Only the bite out of the sun shows, until
    // the sky goes dark.
    c = lerp(c, 0, hidden * smoothstep(.55, .95, dark));
    c = lerp(c, float3(30, 21, 10) * (.4 + .6 * bare), shown * (1 - hidden));
    // The last and the first bead of light at the rim. It shines beside the disc, never on it.
    float bead = exp(-length(sun - normalize(float2(-.62, -.78)) * radius * sign(p.z)) / (.45 * radius));
    c += float3(26, 20, 13) * bead * (1 - .985 * hidden * smoothstep(.55, .95, dark)) * smoothstep(.16, .05, abs(p.z)) * smoothstep(.02, .06, abs(p.z));
    return c;
}

// The other side: a black hole with a thin disc of gas that is seen from just above its edge. Lengths
// are in radii of its horizon. Light that passes at the distance b from the middle bends around it.
static const float3 HOLE = float3(-6.2, 10.0, -15.9);
static const float SIZE = 1.85, RIM = 10.5, LEAN = .072, SHADOW = 2.6;

// Gas at the distance r, seen at the angle turn of the disc. side = share of its way that leads away from
// the eye: what comes nearer is brighter. blur = change of r from pixel to pixel.
float4 gas(float r, float turn, float side, float t, float blur) {
    float a = turn + 5.7 * pow(max(r, 1.5), -1.5) * (t - 10.4), x = cos(a), y = sin(a);
    // Broad bands of uneven width, torn by clouds that travel with them.
    float torn = noise(float2(2.3 * x + .8 * r, 2.3 * y + 11)), place = r + 1.1 * (torn - .5);
    float bands = noise(float2(place * 1.9 + .9 * x, 1.3 * y + 7)), thin = noise(float2(place * 5.2 + 2.4 * x, 3.1 * y + 31));
    float fibre = noise(float2(place * 17 + 5 * x, 6.5 * y + 83));
    float glow = lerp(.5, bands, saturate(1.5 - 1.9 * blur)) * .56 + lerp(.5, thin, saturate(1.5 - 5.2 * blur)) * .30 + lerp(.5, fibre, saturate(1.5 - 17 * blur)) * .14;
    glow = smoothstep(.26, .74, glow);
    float knots = smoothstep(.55, .88, noise(float2(4.6 * x + 2.1 * r, 4.6 * y + 47)));
    float here = smoothstep(1.80, 2.25, r) * smoothstep(9.8, 2.8, r);
    float nearer = 1 / (1 + .66 * side / sqrt(max(r, 1.5)));
    float3 color = lerp(float3(1.0, .27, .045), float3(1.0, .68, .36), saturate(1.5 - .42 * r + .5 * knots));
    float power = 6.2 * pow(2.2 / max(r, 1.5), 2.0) * (.07 + 1.5 * glow * (.25 + 1.3 * torn) + 2.4 * knots * (.3 + glow)) * nearer * nearer * nearer;
    return float4(color * power, here * saturate(.10 + .95 * glow + .5 * knots));
}
// Burning clouds of the other side, and how much of them stands in the light of the hole.
float smoke(float2 p) {
    float wide = dot(orm.SampleLevel(wrap, p * .052 + .5, 0).rgb, float3(.3, .6, .1));
    float small = dot(orm.SampleLevel(wrap, abs(frac(p * .085 + .3) * 2 - 1), 0).rgb, float3(.3, .6, .1));
    return smoothstep(.20, .92, wide * .72 + small * .48);
}
// One star in some of the cells. No star is smaller than a pixel, a small one gets fainter instead.
float stars(float2 p, float cells, float size, float share, float pixel) {
    float2 id = floor(p * cells), at = p * cells - id - .5 - (float2(hash(id + 7), hash(id + 19)) * .74 - .37);
    float pick = saturate((hash(id + 3) - share) / (1 - share)), wide = max(size, 1.25 * pixel), faint = size / wide;
    return smoothstep(wide * cells, 0, length(at)) * pick * pick * pick * faint * faint;
}
float3 beyond(float3 p, float3 d, float t, float fine) {
    float3 across = normalize(cross(d, float3(0, 1, 0))), up = cross(across, d), o = p - HOLE;
    float2 q = float2(dot(o, across), dot(o, up)) / SIZE;
    float roll = .012 * (t - 10.4) - .02, pixel = fine / SIZE;
    q = float2(q.x * cos(roll) + q.y * sin(roll), q.y * cos(roll) - q.x * sin(roll));
    float b = max(length(q), 1e-3), over = max(b - SHADOW, 0);
    float2 u = q / b;
    // Where the bent ray meets the disc: the angle psi from the line to the eye follows from the two
    // planes, the distance r from Beloborodov's formula for light near a black hole.
    float far = rsqrt(u.y * u.y + LEAN * LEAN), c = -u.y * far, s = LEAN * far;
    float k = .5 * (1 - c) / (1 + c), m = b * b / (s * s), r = m / (sqrt(k * k + m) + k);
    float turn = atan2(c, s * u.x);
    float4 front = gas(r, turn, cos(turn), t, pixel * r / b);
    // Its far side stands over the hole, dim and thin away from the shadow.
    front *= lerp(1, exp(-over * float4(.70, .80, .90, .50)), smoothstep(.05, .45, u.y));
    front.rgb *= 1 + 1.1 * smoothstep(.1, -.5, u.y);
    // Light that went once more around shows the disc again, close to the shadow.
    float4 again = gas(1.95 + over * 2.4, turn + PI, u.x, t, pixel * 2.4);

    // The sky there, drawn out into arcs near the hole.
    float2 from = u * (b - 6.8 / b);
    float bend = 1.5 * exp(-over / 1.7) + .012 * (t - 10.4);
    from = float2(from.x * cos(bend) - from.y * sin(bend), from.x * sin(bend) + from.y * cos(bend));
    float dense = smoke(from), lit = saturate(.30 + 1.9 * (dense - smoke(from * .93 - .10 * u)));
    float cloud = dense * smoothstep(1.4, -2.8, q.x + 2.4 * (noise(from * .8 + 3) - .5) * 2);
    float3 color = lerp(float3(.0014, .0024, .0115), float3(.0100, .0050, .0260), dense);
    color = lerp(color, lerp(float3(.060, .0085, .0060), float3(1.35, .345, .055), lit), cloud) + float3(1.6, .75, .24) * pow(cloud * (.35 + .65 * lit), 4);
    float groups = smoothstep(.30, .85, noise(from * 1.1 + 5)), reach = pixel * (1 + 6.8 / (b * b));
    float tiny = stars(from, 7, .016, .30, reach) * (.12 + 1.7 * groups * groups), large = stars(from, 1.9, .034, .72, reach);
    color += (float3(.75, .84, 1.1) * tiny * 1.3 + lerp(float3(1.0, .66, .42), float3(.66, .82, 1.2), groups) * large * 7) * (1 - .85 * cloud);
    // Gas that fell out of the disc trails around it.
    float trail = noise(float2(b * 3.6 + 1.7 * u.x, 1.9 * u.y + .12 * t + 60));
    color += float3(.50, .140, .030) * smoothstep(.45, 1, trail) * exp(-over / 1.5);
    color = lerp(color, again.rgb * .5, again.a * smoothstep(.35, -.25, u.y) * exp(-over * .8));

    // The thin ring of light that has gone around many times.
    float thread = (b - SHADOW - .05) / max(.045, 1.2 * pixel), nearer = 1 / (1 + .32 * u.x);
    color = color * smoothstep(SHADOW - pixel, SHADOW + pixel, b);
    color += (float3(16, 9.8, 5.2) * exp(-thread * thread) + float3(2.4, .78, .18) * step(SHADOW, b) * exp(-over / .20)) * nearer * nearer;
    color = lerp(color, front.rgb, front.a);

    // The rail shines on the haze in the opening. While the way opens, its edge burns.
    float place = length(p.xy - float2(0, 9)), open = openAt(t);
    color += float3(.10, .32, 1.0) * (.85 * exp((place - 10.2) / .40) + .07 * exp((place - 10.2) / 2.4));
    return color + float3(9, 17, 30) * 4 * open * (1 - open) * exp(-max(place - RIM * (1 - open), 0) / .30);
}

void materialVertex(MaterialVertexInput i, inout MaterialVertex v) {
    if (i.color.r > .5) return;
    // The disc stands in the ring, while the dome has 850 m around the eye. See land.hpp.
    float turn = 2 * PI * i.uv.y, r = RIM * (1 - i.uv.x * openAt(i.parameters.x));
    v.position = (float3(r * cos(turn), 9 + r * sin(turn), -.2) - i.origin) / 850;
}
void materialSurface(MaterialInput i, inout MaterialSurface s) { s.color = 1; s.alpha = 1; }
float3 materialColor(MaterialInput i, MaterialSurface s, float3 view, float3 lit) {
    float turned = length(fwidth(view)), moved = length(fwidth(i.position));
    if (i.color.r < .5) return beyond(i.position, -view, i.parameters.x, moved);
    return skyColor(-view, i.parameters, turned);
}
