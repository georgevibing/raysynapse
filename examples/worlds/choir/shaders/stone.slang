// SPDX-License-Identifier: MIT
// Limestone, wood, iron and leaves of the choir: joints, wet and green near the water, and drowned below it.
// Vertex colour: red = light in small hollows, green = how well moss holds, blue = joints between drums.

void stoneSurface(MaterialInput i, float4 map, inout MaterialSurface s) {
    float3 p = i.position;
    float own = i.color.a * 2 - 1;
    float kind = i.parameters.w; // 0 cut stone, 1 blocks, 2 wood, 3 iron, 4 leaves, 5 wax, 6 ferns
    float grain = map.a; // Where moss holds.
    s.alpha = 1;
    float hollow = i.color.r;
    float3 colour = kind < 2.5 || abs(kind - 4) < .5 ? map.rgb : kind < 3.5 ? float3(.055, .050, .045) : kind < 5.5 ? float3(.78, .70, .54) : float3(.10, .20, .045);
    float broad = noise(p * .55 + own * 17), middle = noise(p * 2.3 + own * 31), fine = noise(p * 7.1);
    s.occlusion *= lerp(.35, 1, hollow);
    if (kind < 1.5) {
        // Pale limestone, from grey to honey. Every pier and wall is a little different, and dirt runs down where rain came in.
        float pale = dot(colour, float3(.3, .59, .11));
        colour = lerp(pale * float3(1.02, 1.0, .95), colour, lerp(.25, .85, middle)) * 1.30;
        colour *= lerp(.74, 1.12, broad) * lerp(.90, 1.08, own);
        colour = lerp(colour, colour * float3(1.08, .98, .84), saturate(middle * 1.6 - .6));
        float run = noise(float3(p.x * 5.3, p.y * .45, p.z * 5.3) + own * 9);
        colour *= lerp(1, .52, saturate(run * 2.1 - 1.05) * saturate(1 - abs(i.normal.y) * 2));
        if (i.color.b > .02) {
            // Thin joints between the drums of a shaft.
            float h = p.y / .62 + own * 3.7;
            float row = abs(frac(h) - .5) * .62;
            float seam = 1 - smoothstep(.003, .009, .31 - row);
            colour *= 1 - .62 * seam * i.color.b;
            colour *= 1 + .13 * (hash(float3(floor(h), own * 50, 1)) - .5) * i.color.b;
        }
        colour *= lerp(.55, 1, hollow);
        // Moss sits on ledges, in hollows and in a belt above the water.
        float belt = smoothstep(1.35, .0, p.y + (middle - .5) * 1.1 + (fine - .5) * .3);
        float ledge = smoothstep(.45, .85, i.normal.y) * smoothstep(.42, .62, broad * .6 + middle * .5) * smoothstep(12, 6, p.y);
        float corner = smoothstep(.75, .35, hollow) * smoothstep(.45, .7, middle) * smoothstep(9, 2, p.y);
        float amount = saturate((belt * .95 + ledge * .9 + corner * .6) * i.color.g);
        float moss = smoothstep(.62 - .5 * amount, .86 - .5 * amount, grain * .7 + fine * .35) * step(.02, amount);
        float3 green = lerp(float3(.045, .075, .014), float3(.16, .20, .045), fine * .7 + grain * .3);
        colour = lerp(colour, green, moss * .92);
        s.roughness = lerp(s.roughness, .95, moss);
        // A dark wet line and pale rim just above the surface.
        float wet = smoothstep(.55, .02, p.y + (middle - .5) * .30);
        colour *= lerp(1, .42, wet);
        s.roughness = lerp(s.roughness, .34, wet * (1 - moss * .6));
        float rim = smoothstep(.055, .0, abs(p.y - .60 - (broad - .5) * .25)) * smoothstep(.4, .7, fine);
        colour = lerp(colour, float3(.42, .40, .33), rim * .22);
    } else if (kind < 2.5) {
        // Old oak that dried and drowned many times: grey on its edges, dark in its hollows.
        colour = lerp(colour * 1.6, dot(colour, .33) * float3(3.6, 3.3, 2.8), lerp(.25, .75, middle)) * lerp(1.1, 2.0, broad) * lerp(.55, 1.1, hollow);
        float slime = smoothstep(.45, -.25, p.y + (middle - .5) * .5);
        colour = lerp(colour, float3(.035, .055, .016), slime * smoothstep(.35, .7, fine) * .8);
        s.roughness = lerp(s.roughness, .3, smoothstep(.35, .0, p.y));
    } else if (abs(kind - 4) < .5 || kind > 5.5) {
        colour *= lerp(.75, 1.45, middle) * lerp(.45, 1, hollow);
        colour = lerp(colour, colour * float3(1.9, 1.35, .35), smoothstep(.72, .9, noise(p * 3.7 + 5)) * .6);
    } else if (kind > 4.5) colour *= lerp(.6, 1, hollow);
    if (p.y < 0) {
        // Silt and weed cover what has drowned.
        float silt = smoothstep(.35, .75, i.normal.y) * smoothstep(.30, .65, middle * .6 + broad * .4);
        colour = lerp(colour * float3(.62, .82, .72), float3(.10, .115, .075), silt * .55 + .12);
        s.roughness = .8;
        s.metallic *= .3;
        s.baked *= 1.7 * (.75 + 1.1 * gathered(p.xz + p.y * .5, i.parameters.x) * saturate(i.normal.y * .7 + .5));
    } else if (p.y < 3.4) {
        // The pool throws moving light on what stands in it.
        float reach = smoothstep(3.4, .2, p.y) * saturate(.65 - i.normal.y);
        float2 q = float2(p.x + p.z, p.y * 1.5 + (p.x - p.z) * .4);
        s.baked *= 1 + reach * .75 * (gathered(q, i.parameters.x) - .32);
        float2 far = p.xz - (OPENING - SUN.xz / SUN.y * 14.5);
        float near = .10 + 1.6 * exp(-dot(far, far) * .035) * i.parameters.z;
        reach *= smoothstep(8, 7, abs(p.x)); // Not on the outer walls, there it would only sparkle.
        s.emissive += colour * reach * reach * max(0, folds(q * 1.5, i.parameters.x) - .6) * (float3(.60, .78, .80) * near + float3(1.1, .60, .18) * i.parameters.y * exp(-max(0, distance(p.xz, float2(0, 12)) - 5) * .35));
    }
    // Baked light has no direction. Let the fine relief lean towards the hole and the nearest window.
    float3 from = normalize(float3(1.4 - p.x, 12.5 - p.y, 10.4 - p.z) * .06 + float3(p.x * .05, .35, .12));
    s.baked *= clamp(1 + 1.5 * (dot(s.normal, from) - dot(i.normal, from)), .3, 1.9);
    // Rain blackened the broken edge around the hole and the leaves on it. Both lie in full sun.
    float ruin = smoothstep(4.3, 3.1, distance(p.xz, OPENING)) * smoothstep(11, 13, p.y);
    if (kind < 3.5) ruin *= smoothstep(-.05, .15, dot(i.normal, SUN)); // Not the vault below it.
    colour *= lerp(1, .07, ruin);
    s.roughness = lerp(s.roughness, 1, ruin);
    // The glow of the whole planet. As a lamp of its own it would fill the mist and drown the rays.
    float3 to = float3(0, 5.8, 12) - p;
    float square = dot(to, to), reach = saturate(1 - square * square / 28000);
    s.emissive += saturate(colour) * float3(44, 23, 5.2) * i.parameters.y * lerp(.25, 1, smoothstep(10.5, 6, p.y)) * saturate(dot(s.normal, to) * rsqrt(square) + .08) * s.occlusion * reach * reach / square;
    s.color = saturate(colour) * (1 - .72 * i.parameters.y * smoothstep(5, 8, p.y)); // The lamp fades towards the vault.
    s.baked *= i.parameters.z * float3(.28, .84, .92); // The air is cool and green. Only the lanterns are warm.
    // Shadows fail on faces that run along the sun. Away from the beam such a face must not lean towards it.
    float lean = dot(s.normal, SUN);
    float outside = length(cross(p - float3(OPENING.x, 14.5, OPENING.y), SUN));
    if (p.y > 0 && lean > 0 && dot(i.normal, SUN) < .35 && outside > 3.2) s.normal = normalize(s.normal - SUN * (lean + .01));
    if (p.y < 0) {
        // The renderer's shadows know nothing of waves. Drowned stone turns its side to that sun and takes
        // another one from here, with a soft edge that moves.
        float3 sun = SUN;
        float share = shaft(p, i.parameters.x) * saturate(dot(s.normal, sun) * .8 + .2);
        float sunny = 1 - 1.95 * (1 - i.parameters.z); // The sun fades more than the rest of the day.
        float2 front = p.xz - float2(.3, 37.5);
        float ring = max(0, distance(p.xz, float2(0, 12)) - 4.2);
        float lines = max(0, folds(p.xz * 1.9, i.parameters.x) - .55) * smoothstep(.3, .7, i.normal.y);
        // Where the beam ends, in the clear water in front, and in gold around the lamp of the planetarium. Water takes
        // most of the red on the way up, so red starts high here.
        float3 bright = float3(5.3, 1.45, 1.40) * (3.4 * share * sunny + 1.15 * exp(-dot(front, front) * .05) * i.parameters.z) + float3(7.4, .80, .16) * 3.6 * i.parameters.y * exp(-ring * .55);
        s.emissive = min(s.color, .15) * (float3(1.8, 2.2, 2.1) * share * sunny + float3(.05, .42, .44) * (.10 + nave(p)) * i.parameters.z) + dot(s.color, .4) * lines * bright;
        s.normal = normalize(s.normal - sun * (dot(s.normal, sun) + .02) + float3(0, .001, 0));
    }
}
