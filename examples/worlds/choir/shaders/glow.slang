// SPDX-License-Identifier: MIT
// Flames, lantern panes, falling water, dust and birds. parameters.w: 0 flame, 1 pane, 2 stream, 3 dust, 4 bird, 5 sky

void glowVertex(MaterialVertexInput i, inout MaterialVertex v) {
    float kind = i.parameters.w;
    float angle = i.time * TAU / 18, own = dot(i.origin, float3(1.7, 2.3, 3.1));
    if (kind < .5) {
        float h = saturate(i.position.y / .08);
        v.position.x += h * h * .012 * (sin(23 * angle + own * 5) + .5 * sin(41 * angle + own * 11));
        v.position.z += h * h * .010 * sin(19 * angle + own * 7);
        v.position.y *= 1 + .16 * sin(31 * angle + own * 3);
    } else if (kind > 2.5 && kind < 3.5) {
        // Each mote wanders on its own closed path.
        float a = i.uv.x * 311 + i.uv.y * 97, b = i.uv.x * 73 + i.uv.y * 419;
        v.position += float3(.30 * sin(angle + a) + .10 * sin(4 * angle + b), .26 * sin(2 * angle + b), .28 * cos(angle + b) + .12 * sin(3 * angle + a));
    } else if (kind > 3.5 && kind < 4.5) {
        float beat = sin(i.parameters.y);
        float x = abs(i.position.x);
        v.position.y += x * beat * .95 + x * x * 1.2 * cos(i.parameters.y);
        v.position.x *= 1 - .22 * beat * beat;
    }
}
void glowSurface(MaterialInput i, inout MaterialSurface s) {
    float kind = i.parameters.w;
    float glow = i.parameters.y;
    if (kind < .5) {
        s.emissive *= lerp(float3(.25, .45, 1.6), 1, saturate(i.local.y / .03)) * glow;
    } else if (kind < 1.5) {
        // Old glass is brightest where the flame stands behind it.
        float h = (i.local.y + .74) / .14;
        float bright = exp(-h * h * .8) * 1.5 + .07;
        float rib = .75 + .25 * noise(i.local * 38);
        s.emissive *= bright * rib * glow * float3(.42, .40, .06);
        s.color = float3(.10, .05, .02);
        s.roughness = .3;
    } else if (kind < 2.5) {
        // Falling water breaks into beads on its way.
        float t = i.parameters.x / TAU * 18;
        float fall = i.parameters.z - i.position.y; // Metres since it left the ring.
        float since = sqrt(max(fall, 0) / 4.9);
        float phase = (since - t) * 9;
        float strand = noise(float3(i.position.x * 26, phase, i.position.z * 26));
        float bead = noise(float3(i.position.x * 60, phase * 3.1, i.position.z * 60));
        float broken = saturate(fall / clamp(i.parameters.z, .2, 3.2)); // A short fall is thin and breaks up sooner.
        float cover = smoothstep(.30 + .28 * broken, .62 + .2 * broken, strand * .65 + bead * .4);
        s.alpha = cover * glow * lerp(.45, .80, smoothstep(1, 2.4, i.parameters.z));
        s.color = .55;
        s.roughness = .12;
        s.metallic = 0;
        s.emissive = float3(.34, .41, .44) * glow;
        s.normal = normalize(s.normal + (float3(strand, bead, strand) - .5) * 1.1);
    } else if (kind < 3.5) {
        // Motes flash when they turn towards the light.
        float own = hash(float3(i.uv * 91, 4));
        float flash = .5 + .5 * sin(i.parameters.x * floor(5 + own * 9) + own * 40);
        s.emissive = float3(1.0, .98, .90) * (.15 + 1.5 * flash * flash * flash) * i.parameters.z;
        s.color = .1;
    } else if (kind > 4.5) {
        // Thin morning cloud, brightest towards the sun.
        float3 way = normalize(i.position - float3(0, 0, 20));
        float cloud = noise(way * 5 + .3 * noise(way * 17)) * .6 + noise(way * 13) * .4;
        s.color = 0;
        s.roughness = 1;
        s.emissive = lerp(float3(1.5, 2.2, 3.1), float3(3.6, 3.7, 3.6), smoothstep(.3, .7, cloud) * .8 + .2 * way.y) * i.parameters.z;
    } else {
        // Pale doves with dark tips.
        s.color = lerp(float3(.66, .64, .60), .16, smoothstep(.16, .30, abs(i.local.x)));
        s.roughness = .8;
    }
}
