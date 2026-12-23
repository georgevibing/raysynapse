// SPDX-License-Identifier: MIT
// The beats that effects need in their vertex programs. The same as beat() in ../timeline.hpp.
float darkAt(float t) { return smoothstep(4.6, 7.9, t) * (1 - smoothstep(13.0, 14.7, t)); }
float powerAt(float t) { return smoothstep(2.4, 6.6, t) * (1 - smoothstep(12.9, 14.4, t)); }
// How far the way to the other side is open, and how blue the rail and the lamps burn.
float openAt(float t) { return smoothstep(8.0, 8.6, t) * (1 - smoothstep(13.05, 13.6, t)); }
float coldAt(float t) { return smoothstep(7.0, 8.1, t) * (1 - smoothstep(13.1, 13.9, t)); }
// Sand runs towards the ring while it draws power.
float pullAt(float t) { return smoothstep(4.0, 7.5, t) * (1 - smoothstep(12.9, 13.3, t)); }
// Seconds that the front of a dust wave needs to come this far from the gate. See Beat::wave.
float waveDelay(float far) { return (-21 + sqrt(21 * 21 + 4 * 1.2 * max(far - 6, 0))) / (2 * 1.2); }
// Seconds since a front came past, and in y how strong it is. The first starts when the way opens.
float2 waveAt(float t, float far) {
    float delay = waveDelay(far), second = t - 13.4 - delay, first = t - 8.1 - delay;
    // By day the second one stays with the dunes at the gate and never reaches the slopes near the camera.
    return second > 0 ? float2(second, .5 * (1 - smoothstep(22, 35, far))) : float2(first, .7);
}
// All that comes of it nearer to the camera: for a second the wind takes a little more sand off the crests.
float gustAt(float t) { return smoothstep(14.6, 15.1, t) * (1 - smoothstep(15.3, 16.3, t)); }
// Height of the sun as in Beat::sun, and how much of it shows.
float sunHeightAt(float t) { return .050 + .038 * smoothstep(1.5, 8.2, t) * (1 - smoothstep(10.8, 17.2, t)); }
float sunShareAt(float t) { return 1 - smoothstep(3.6, 7.8, t) * (1 - smoothstep(13.5, 15.0, t)); }
