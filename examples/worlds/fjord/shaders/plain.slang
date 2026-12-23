// SPDX-License-Identifier: MIT
// A part of solid.slang: the stock surface seen through the air of the fjord. A material that glows is a lamp or a lit room: its light is the
// colour of the points, and a channel of 1 marks a bare bulb.
void plainSurface(MaterialInput i, inout MaterialSurface s) {
    if (s.emissive.r <= 0)
        return;
    float3 c = i.color.rgb;
    float bulb = step(.985, max(c.r, max(c.g, c.b)));
    s.color = 0;
    s.emissive = c * lerp(1.7, 9, bulb);
}
