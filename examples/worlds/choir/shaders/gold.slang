// SPDX-License-Identifier: MIT
// Gilded brass, gems and the planet: water runs off, and the emission grows with the charge. parameters.w: 10 brass, 11
// engraved, 12 gem, 13 planet, 14 dark works

void goldSurface(MaterialInput i, float4 map, inout MaterialSurface s) {
    float kind = i.parameters.w - 10, charge = i.parameters.y;
    float hollow = i.color.r;
    s.occlusion *= lerp(.25, 1, hollow);
    if (kind < 1.5) {
        float3 colour = map.rgb * lerp(float3(1, .88, .62), float3(.75, .98, 1.28), charge); // Copper in the lantern light, yellow gold in its own.
        float band = step(.5, kind); // The engraved rings face the cool light from above. They stay warm and lose their green.
        colour *= lerp(1, float3(1.06, .80, .66), band);
        float old = noise(i.local * 3.1) * .6 + noise(i.local * 9.7) * .4;
        // Green and brown sit in the corners.
        float patina = saturate((1 - hollow) * 1.7 + old * .8 - .62);
        colour = lerp(colour, float3(.10, .085, .045), patina * .75 * (1 - .5 * band));
        colour = lerp(colour, float3(.09, .17, .12), smoothstep(.62, .85, old) * (1 - hollow) * .8 * (1 - band));
        float3 to = i.position - float3(0, 5.8, 12);
        s.emissive += colour * hollow * float3(1.0, .62, .30) * charge * (.012 + .07 * smoothstep(5.6, 3.2, length(to))) * smoothstep(-.3, .5, i.position.y); // Light that goes back and forth between the rings.
        s.metallic = lerp(1, .55, patina * .7);
        s.roughness = saturate((kind < .5 ? map.a : .26 + .3 * (1 - map.a)) * lerp(.85, 1.25, old) + patina * .3);
        s.color = colour;
        if (kind > .5) {
            // The engraving fills with golden light.
            float line = saturate((1 - map.a) * 1.5 - .2);
            s.color *= lerp(1, .30, line);
            s.emissive += float3(1.0, .50, .12) * line * charge * .8;
        }
    } else if (kind < 2.5) {
        s.emissive = float3(.012, .07, .60) * (.25 + 2.6 * charge);
        s.roughness = .07;
    } else if (kind < 3.5) {
        float3 colour = map.rgb;
        float sea = saturate((colour.b - colour.r) * 3);
        s.color = colour * 1.15;
        s.roughness = lerp(.6, .12, sea);
        s.metallic = 0;
        s.emissive = colour * (.22 + .30 * charge);
        s.occlusion = 1;
    }
    else if (kind > 3.5) s.color = lerp(float3(.40, .27, .11), float3(.31, .27, .14), charge);
    if (i.position.y < .25 + .1 * noise(i.position * 6)) s.roughness *= .75;
}
