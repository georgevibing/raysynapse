// The gate lies in the XY plane. The dolly climbs as the sun goes out,
// then races back across the basin with the pressure wave.
const turn = Math.PI / 9;
const lerp = (a, b, t) => a + (b - a) * t;

export function camera(t, aspect = 16 / 9) {
  const phase = turn * t;
  const cycle = 0.5 - 0.5 * Math.cos(phase);
  const reach = cycle * cycle * (3 - 2 * cycle);
  const radius = 81 + 5.3 * Math.sin(phase) - 36 * reach;
  const orbit = 0.373 + 0.232 * Math.sin(phase) - 0.343 * cycle;
  const altitude = 6.0 - 1.15 * Math.sin(phase) + 6.0 * reach;
  const eye = [radius * Math.sin(orbit), altitude, radius * Math.cos(orbit)];
  const framing = Math.max(0, Math.min(1, (aspect - 1) / 0.78));
  const fov = Math.max(35.2 + 5.4 * cycle, 2 * Math.atan(0.39 / aspect) * 180 / Math.PI);
  const look = orbit + 0.199 * framing * (1 - 0.95 * cycle);
  return {
    eye,
    target: [
      eye[0] - radius * Math.sin(look),
      lerp(8.15, 8.82, cycle),
      eye[2] - radius * Math.cos(look),
    ],
    fov,
    speed: 8,
  };
}

export function shot(t, aspect, variant) {
  const base = camera(t, aspect);
  if (variant === "clutch") {
    const a = (t - 5) * 0.19;
    return {
      ...base,
      eye: [-15.98 + 10 * a, 16.7 + 7.6 * a, 8.8],
      target: [-10.5 + 6 * a, 17.3 + 8.3 * a, 1],
      fov: 46,
    };
  }
  if (variant === "dune") {
    const z = 41 - 5.7 * t;
    return {
      ...base,
      eye: [20 - 3.18 * t, 3.1 + t * 0.85, z],
      target: [0, 9, 0],
      fov: 49,
    };
  }
  return base;
}
