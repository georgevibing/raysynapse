// The gate lies in the XY plane. Keep its axis right of centre during the orbit.
export function camera(t, aspect = 16 / 9) {
  const phase = t * Math.PI / 9;
  const radius = 79 + 7 * Math.sin(phase - 0.55);
  const orbit = 0.37 + 0.073 * Math.sin(phase);
  const altitude = 7.6 + 1.9 * Math.sin(phase - 1.15);
  const fov = Math.max(34, 2 * Math.atan(0.39 / aspect) * 180 / Math.PI);
  const look = orbit + Math.atan(Math.min(0.27, Math.max(0, aspect - 1) * 0.27));
  const eye = [radius * Math.sin(orbit), altitude, radius * Math.cos(orbit)];
  return {
    eye,
    target: [
      eye[0] - radius * Math.sin(look),
      7.5 + 0.5 * Math.sin(phase + 0.5),
      eye[2] - radius * Math.cos(look),
    ],
    fov,
    speed: 8,
  };
}
