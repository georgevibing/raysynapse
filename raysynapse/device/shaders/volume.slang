// Appearance of simulated fire and smoke: shared by the lighting and the drawing of a volume. See volume-step.slang for
// the gas and its units, raysynapse/device/volume.hpp for the constant blocks and docs/volumes.md for the guide.
struct VolumeLook {
    float4 edge;  // colour of cooling soot, brightness of the flame
    float4 body;  // colour of a hot flame, strength of the clean flame at its base
    float4 core;  // colour of the hottest soot, extinction of dense smoke per metre
    float4 foot;  // colour of the clean flame, strength of heat refraction
    float4 smoke; // colour, forward scattering g of the phase function
};
struct VolumeFrame {
    float4 grid;    // cells, spacing in box units
    float4 origin;  // lower corner in the world (m), metres in a box unit
    float4 anchor;  // origin of the noise, height of the base of the fire
    float4 time;    // time of the gas, time since its last step, pre-exposure, phase of the ray steps
    float4 eye;     // in box units, 1 for an orthographic view
    float4 forward, right, up; // Rays through the picture, one axial metre long. w: step scale, layer pixels in a scene pixel, haze in pixels
    float4 depth;   // clip z and w as linear functions of axial depth: a, b, c, e
    float4 screen;  // scene pixels, layer pixels
    float4 options; // 1 volumetric fog, scene samples, 1 a new layer, 0
    float4 ambient; // ambient light, lamps in `lamps`
    uint4 lamps;    // Their indices in the list of lamps.
    uint4 own;      // Indices of the lamps that follow the flame, follow.x of them.
    float4 follow;  // number of those lamps, scale of their light, scale of the light on its own smoke, 0
    float4 near[4]; // Their positions, in box units.
    float4 sparks;  // number, brightness, exposure time of a streak, 0
    VolumeLook look;
};

float3 sootColour(VolumeLook look,float heat) {
    float h=saturate(heat);
    return lerp(lerp(look.edge.rgb,look.body.rgb,smoothstep(.2,.58,h)),look.core.rgb,smoothstep(.54,1.1,h));
}
// Light that a metre of burning gas emits in all directions. It is strongest in the thin shell around rich gas, and hot
// products continue to emit. `carry` is the tracer, which breaks the sheet.
float3 flameLight(VolumeLook look,float4 gas,float carry) {
    float h=gas.y;
    float lean=smoothstep(.002,.047,gas.w);
    float r=(gas.x-.046)*26.;
    float front=lean*exp(-r*r);
    float hot=smoothstep(.23,.72,h);
    float carrier=saturate(.34+.68*front+.29*carry);
    float products=hot*(gas.w+.10*h*h)*(.085+1.39*front)*(.34+.95*carrier);
    float3 light=sootColour(look,h*.93)*(products*(9.+81.*h*h));
    // Fresh gas that burns before soot forms.
    float clean=smoothstep(.02,.22,gas.x)*smoothstep(.006,.107,gas.w)*(1.-smoothstep(.41,.86,h));
    light+=look.foot.rgb*(clean*look.body.w);
    return light*(.45*look.edge.w);
}
float smokeExtinction(VolumeLook look,float4 gas) { return gas.z*look.core.w+1.5*gas.w; }
