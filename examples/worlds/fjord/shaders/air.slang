// SPDX-License-Identifier: MIT
// Shared by everything in the fjord. parameters.xyz is the eye in world metres, parameters.w the time in seconds.
static const float TAU = 6.2831853;
static const float LOOP = 18;                                    // Seconds. Everything repeats after it.
static const float3 PLANET = float3(.3942, .3355, -.8557);       // Toward the middle of the planet.

// One shader draws several kinds of surface, because the browser needs as long to compile a small shader as a larger one.
// The kind stands in parameters.w as 32 * kind on top of the time. This takes it off and leaves the time.
float takeKind(inout float4 parameters) {
    float kind = floor(parameters.w / 32);
    parameters.w -= 32 * kind;
    return kind;
}

float square1(float x) { return x * x; }
float hash1(float2 p) { p = frac(p * float2(.1031, .1030)); p += dot(p, p.yx + 33.33); return frac((p.x + p.y) * p.x); }
float3 hash3(float3 p) {
    p = frac(p * float3(.1031, .1030, .0973));
    p += dot(p, p.yxz + 33.33);
    return frac((p.xxy + p.yxx) * p.zyx);
}
float value(float2 p) {
    float2 c = floor(p), f = p - c;
    f = f * f * (3 - 2 * f);
    return lerp(lerp(hash1(c), hash1(c + float2(1, 0)), f.x), lerp(hash1(c + float2(0, 1)), hash1(c + float2(1, 1)), f.x), f.y);
}

// The light that haze sends to the eye along a way: deep blue, brighter below the planet and greener under the aurora.
float3 airLight(float3 way) {
    float toward = saturate(dot(way, PLANET)), left = saturate(-way.x - .1) * saturate(.6 - way.z);
    return (float3(.0045, .0500, .1280) + float3(.014, .090, .155) * pow(toward, 6) + float3(.000, .034, .014) * left) * lerp(1, .40, saturate(way.y * 3.2));
}
// How much of a layer that thins out with height h lies between the eye at a and the point at b, from 0 to 1.
float layered(float a, float b, float h) {
    a = max(a, 0); b = max(b, 0);
    return abs(b - a) > .01 ? h * (exp(-a / h) - exp(-b / h)) / (b - a) : exp(-a / h);
}
// Cold haze that fills the fjord, and banks of mist that lie on the water, thickest before the glacier. They drift in
// slow circles, so that the loop closes.
float3 throughAir(float3 light, float3 p, float3 eye, float time) {
    float3 d = p - eye;
    float far = length(d), turn = TAU * time / LOOP;
    float thick = far * .00150 * layered(eye.y, p.y, 75);
    float2 drift = 9 * float2(cos(turn), sin(turn));
    float mist = 0;
    if (far > 30)
        for (int i = 0; i < 4; ++i) {
            float3 q = eye + d * ((i + .6) / 4);
            float bank = value((q.xz + drift) / float2(47, 23)) * .6 + value((q.xz * 2.6 - drift.yx) / float2(41, 19)) * .4;
            float out1 = length(q.xz), low = max(q.y, 0);
            mist += (.35 + 1.1 * smoothstep(.30, .75, bank)) * exp(-low / (1.5 + 4.5 * bank * bank)) * smoothstep(35, 150, out1)
                  + .55 * exp(-low / 30) * smoothstep(215, 330, out1); // Between the rows of the mountains.
        }
    float row = smoothstep(190, 400, far) * exp(-max(p.y, 0) / 190); // The far row stands behind much more air.
    thick += far * .25 * mist * .0135 + 1.25 * row;
    float3 way = d / max(far, .001);
    return lerp(airLight(way) * (1 + 2.6 * saturate(mist * .5)) + float3(.030, .030, .020) * saturate(mist * .5) + float3(.012, .062, .120) * row, light, exp(-thick));
}

// Bearing and height of a way, both in radians. The planet stands at .43 and .34, its lit side at .31 and .33.
float2 bearing(float3 way) { return float2(atan2(way.x, -way.z), asin(clamp(way.y, -1, 1))); }
// What wet skin and ice mirror of the lit side of the planet and of the aurora, softer on a rougher surface.
float3 skyGlint(float3 way, float rough) {
    float2 b = bearing(way), p = (b - float2(.31, .33)) / (float2(.17, .27) + rough), a = (b - float2(-.30, .40)) / (float2(.22, .12) + rough);
    return float3(.50, .88, 1.10) * 5 * exp(-dot(p, p)) / (1 + 14 * rough) + float3(.01, .95, .34) * 4 * exp(-dot(a, a)) / (1 + 5 * rough);
}
