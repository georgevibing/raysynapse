struct Constants {
    Transform vp, previous, sun, inverseSun;
    float4 eyeTime, ambientExposure, direction, radiance, pointPosition, pointIntensity;
    float4 screen, filterData, bounce, temporal, clear, jitter;
    float4 reserved[4];
    float4 finishTone, finishBloom;
    float4 fog, optics;
    float4 probeLower, probeUpper, probeCenter, probeIrradiance[8];
    float4 occlusion; // Ambient occlusion: x strength or 0, zw field size. transport.slang, occlusionScale.
    // Effects::cutaways: place and radius, then softness, margin, strength and the rotation of the grain.
    float4 cutaways[8];
    // Contact shadows: x first word, y width of the view, z strength of the sun's or 0, w height of the view with
    // those of lamps or 0. transport.slang, sunContact.
    float4 contact;
    float4 contactLamps, contactStrengths; // Up to four lamps, strengths of their shadows. See lampContact.
    float4 rays; // ray-shadows.slang. x: traced sun. y: traced lamps. z: some casters are only in maps.
    float4 scene; // x: samples in a pixel of the scene, 1 or 4.
    float4 spare[3];
};
[[vk::binding(0,0)]] ConstantBuffer<Constants> frame : register(b0);
// Programs with the air of the open sky, clouds and weather. See fog.slang. An application that stages neither has none
// of them. Windows has cameras with SKY and with WEATHER beside its plain ones. In the browser WEATHER replaces the
// plain ones, and a pipeline leaves out the parts that a frame does not need.
#if defined(PHOTOMETRIC) && !defined(ATMOSPHERE) && !defined(RAY) && (defined(SKY) || defined(WEATHER))
#define OPEN_AIR 1
#endif
// Parts of a camera program, one bit each. detail::cameraParts in transport.hpp selects them for a frame, and a WebGPU
// pipeline leaves out the rest, because an untaken branch still costs registers in every pixel.
static const uint PART_RARE=1u;       // See detail::PART_RARE for the list.
static const uint PART_REFLECT=2u;    // Reflection captures and the code that reads them.
static const uint PART_LAMP_PAGES=4u; // Shadows of lamps.
static const uint PART_SPOTS=8u;      // The reduced loop for spots without shadows.
static const uint PART_BOUNCE=16u;    // One bounce from the light's own map.
static const uint PART_SUN_PAGES=64u; // Sun cascades that are nested or refined. See fittedSun.
static const uint PART_LAMP_LISTS=128u; // Lamp lists that localLights cannot read tile by tile.
static const uint PART_COATS=256u;    // Clear coat and brushed grain. See Packet::coated.
static const uint PART_EFFECTS=512u;  // Fog, ambient occlusion and the reflection box of a room.
static const uint PART_DETAIL=1024u;  // Data for fine detail in the resolve, and the tint of widened views.
static const uint PART_PROBES=2048u;  // Probe lookup at every pixel. Without it the light points are read.
static const uint PART_CUTAWAYS=8192u; // Soft holes in surfaces that hide a place. See cutaway.slang.
static const uint PART_CONTACT=16384u; // Contact shadows of the sun. See contact-shadows.slang.
static const uint PART_CONTACT_LAMPS=32768u; // And those of lamps. See lampContact. The same bit as PART_LAYERS.
static const uint PART_SURFACE=4096u; // The reflection pass alone: only the surface it records.
static const uint PART_WEATHER=65536u; // Wet, snowy and dusty surfaces. See weather-ground.slang. Set only for frames that need it.
static const uint PART_AIR=131072u; // The clear air, clouds and weather in front of surfaces. Set only with Quality::openSky or Quality::weather.
static const uint PART_FLASH=262144u; // Light of a bolt of lightning on surfaces. Browsers only. See open-sky-flash-surface.slang.
// A diagnostic layer. See layerParts. Shares its bit with PART_CONTACT_LAMPS. With PART_SURFACE it means the layer alone:
// the program ends with it and has no contact shadows. Without PART_SURFACE it means both, and the mode of the frame
// selects the layer.
static const uint PART_LAYERS=32768u;
static const uint PART_CLUSTERS=524288u; // PictureLayer::clusters, for draws from virtual geometry alone.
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
