// SPDX-License-Identifier: MIT
// Wet skin, a part of solid.slang. Water runs back along the grooves and drains away in the seconds after the whale has left the sea.
// uv.x runs from the jaw to the tail, uv.y round the body. parameters.xyz = eye, w = time.

// How much water still runs over the skin at time t.
float running(float t) {
    float leap = smoothstep(6.5, 6.8, t) * exp(-max(t - 7.2, 0) * .55) * (1 - smoothstep(11.5, 13, t));
    float back = smoothstep(13.3, 13.9, t) * .8 + (1 - smoothstep(1.5, 3, t)) * .9;
    return saturate(leap + back);
}

// Where the surface turns within a pixel, a sharp glint would come and go. It becomes a wider, softer one. across and down
// are the steps of the normal to the next pixels.
void whaleSurface(MaterialInput i, float3 across, float3 down, inout MaterialSurface s) {
    float turns = min(.35 * (dot(across, across) + dot(down, down)), .16);
    float t = i.parameters.w, wet = running(t);
    t += t < 13.2 ? LOOP : 0; // The film starts anew while the whale is under water, not where the loop closes.
    float2 q = float2(i.uv.x * 24 - t * 2.6, i.uv.y * 150);
    // Threads of water, and a slower film between them.
    float a = value(q), b = value(q * float2(2.7, 1.9) + float2(-t * 3.1, 9)), c = value(float2(i.uv.x * 9 - t * 1.4, i.uv.y * 37));
    float thread = smoothstep(.58, .86, a * .65 + b * .35) * wet;
    float side = value(q + float2(0, .35)) - value(q - float2(0, .35));
    float3 up = float3(0, 1, 0), along = normalize(cross(i.normal, up) + 1e-4);
    float close = saturate(1.4 - length(i.position - i.parameters.xyz) / 26);
    // The film is uneven, so a glint on it breaks up into streaks and beads.
    float2 u = float2(i.uv.x * 62, i.uv.y * 120) + .6 * float2(b, a);
    float e = value(u) + .6 * value(u * 2.6 + 7) - .8, f = value(u.yx * float2(1.3, .8) + 5) + .6 * value(u.yx * 2.1 + 3) - .8, film = wet * saturate(1.6 - length(i.position - i.parameters.xyz) / 40);
    s.normal = normalize(s.normal + along * side * .30 * wet * close + (c - .5) * .10 * wet * close * up + (along * e * .30 + cross(normalize(i.normal), along) * f * .20) * film);
    s.roughness = clamp(lerp(s.roughness, .14 + .24 * c * value(u * .31 + 11), .45 + .45 * wet) - .06 * thread, .07, .8);
    s.roughness = sqrt(sqrt(square1(square1(s.roughness)) + turns));
    s.color = lerp(s.color * lerp(1, .80, wet), float3(.52, .60, .66), thread * .34);
}
float3 whaleColor(MaterialInput i, MaterialSurface s, float3 lit) {
    float3 look = normalize(i.position - i.parameters.xyz), n = normalize(s.normal);
    // Snow and ice all round send soft blue light to its flank, so that grooves and marks can be read.
    float soft = square1(.5 + .5 * dot(n, normalize(float3(-.45, .50, .74))));
    // White skin shows its form: darker behind the front edge, away from the planet and where it sees dark water below it.
    float pale = smoothstep(.05, .30, dot(s.color, float3(.3, .5, .2)));
    float form = lerp(.34, 1, s.occlusion) * (.50 + .50 * saturate(.45 + .75 * dot(n, normalize(float3(.70, .45, .15))))) * (1 - .45 * saturate(.2 - n.y) * exp(-max(i.position.y, 0) / 4));
    lit += (s.color * 1.5 + .012) * float3(.12, .52, 1.0) * 1.5 * soft * (.35 + .65 * s.occlusion);
    lit *= lerp(1, max(form, .30), pale);
    // The planet stands behind it and draws a narrow line along its back. The aurora lies green on the wet skin.
    float grazing = .04 + .96 * pow(saturate(1 + dot(look, n)), 5), air = saturate(i.position.y * 2 + 1);
    lit += skyGlint(reflect(look, n), s.roughness) * min(grazing, .09) * air * saturate(s.normal.y * 2 + .6);
    lit += float3(.40, .76, 1.0) * 3.2 * pow(saturate(1 + dot(look, n)), 10) * saturate(dot(n, PLANET) * 1.8 - .25) * air;
    return lit;
}
