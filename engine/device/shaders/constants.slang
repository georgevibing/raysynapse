struct Constants {
    Transform vp, previous, sun, inverseSun;
    float4 eyeTime, ambientExposure, direction, radiance, pointPosition, pointIntensity;
    float4 screen, filterData, bounce, temporal, clear, jitter;
    float4 reserved[4];
    float4 finishTone, finishBloom;
    float4 fog, optics;
    float4 probeLower, probeUpper, probeCenter, probeIrradiance[8];
    float4 occlusion; // Ambient occlusion: x strength or 0, zw field size. transport.slang, occlusionScale.
    // Effects::cutaways: place and radius, then softness, margin, strength and the turn of the grain.
    float4 cutaways[8];
    // Contact shadows: x first word, y width of the view, z strength of the sun's or 0, w height of the view with
    // those of lamps or 0. transport.slang, sunContact.
    float4 contact;
    float4 contactLamps, contactStrengths; // Up to four lamps and how strong theirs are. lights.slang, lampContact.
    float4 rays; // x: rays shade the sun. y: and those lamps. z: some casters are in the maps alone, so those count too. ray-shadows.slang.
    float4 spare[4];
};
[[vk::binding(0,0)]] ConstantBuffer<Constants> frame : register(b0);
// The camera programs that know the air of the open sky, clouds and weather. See fog.slang. On Windows they are programs
// of their own, SKY and WEATHER, and all others stay as they are. The browser leaves the same code out without PART_AIR.
#if defined(PHOTOMETRIC) && !defined(ATMOSPHERE) && !defined(RAY) && (defined(WEB) || defined(SKY) || defined(WEATHER))
#define OPEN_AIR 1
#endif
// What a camera program holds, one bit each. detail::cameraParts in transport.hpp picks them for a
// frame, and a WebGPU pipeline leaves out the rest. A branch that is never taken is not enough: the
// code behind it still takes registers from every pixel.
static const uint PART_RARE=1u;       // See detail::PART_RARE for the list.
static const uint PART_REFLECT=2u;    // Reflection captures and what reads them.
static const uint PART_LAMP_PAGES=4u; // Shadows of lamps.
static const uint PART_SPOTS=8u;      // The short loop for spots without shadows.
static const uint PART_BOUNCE=16u;    // One bounce from the light's own map.
static const uint PART_SUN_PAGES=64u; // Sun cascades that are nested or refined. See fittedSun.
static const uint PART_LAMP_LISTS=128u; // Lamp lists that localLights cannot read tile by tile.
static const uint PART_COATS=256u;    // Clear coat and brushed grain. See Packet::coated.
static const uint PART_EFFECTS=512u;  // Fog, ambient occlusion and the reflection box of a room.
static const uint PART_DETAIL=1024u;  // What the resolve reads to rebuild fine detail, and the tint of widened views.
static const uint PART_PROBES=2048u;  // The search for probes at every pixel. Without it the light points are read.
static const uint PART_CUTAWAYS=8192u; // Soft holes in what hides a place. See cutaway.slang.
static const uint PART_CONTACT=16384u; // Contact shadows of the sun. See contact-shadows.slang.
static const uint PART_CONTACT_LAMPS=32768u; // And those of lamps. See lampContact.
static const uint PART_SURFACE=4096u; // The reflection pass alone: only the surface it records. No other frame has it.
static const uint PART_WEATHER=65536u; // Wet, snowy and dusty surfaces. See weather-ground.slang. Never on without a frame that needs it.
static const uint PART_AIR=131072u; // The clear air, clouds and weather in front of surfaces. Never on without Quality::openSky or Quality::weather.
static const uint PART_LAYERS=32768u; // A layer of the picture. With PART_SURFACE nothing else. See layerParts.
#ifdef WEB
[[vk::constant_id(14)]] const uint cameraParts = 61407u;
#else
#ifdef WEATHER
static const uint airParts = PART_AIR|PART_WEATHER;
#elif defined(SKY)
static const uint airParts = PART_AIR;
#else
static const uint airParts = 0u;
#endif
#ifdef SURFACE_ONLY
static const uint cameraParts = 13571u|airParts; // detail::surfaceParts of all.
#else
static const uint cameraParts = 61407u|airParts;
#endif
#endif
bool holds(uint part) { return (cameraParts&part)!=0u; }
// Mirrors PictureLayer and Finish::inspectsSurface. The mode is uniform across a draw.
bool inspectingMip() { return frame.finishBloom.y==7.; }
bool inspectingLayers() { return frame.finishBloom.y==8.; }
bool inspectingSurface() { return frame.finishBloom.y>=6. && frame.finishBloom.y<32.; }
bool showingLightOnly() { return frame.finishBloom.y==32.; }
bool showingFaults() { return frame.finishBloom.y==33.; }
float2 projectUV(float4 clip) {
    return clip.xy/max(1e-6,clip.w)*float2(.5,-.5)+.5;
}
