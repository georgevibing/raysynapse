// Follow a tilted ellipse between the two ice shelves, looking down the sound.
export function camera(t, aspect = 16 / 9) {
  const phase = (t % 18) * (2 * Math.PI / 18);
  const x = Math.sin(phase);
  const z = Math.cos(phase);
  const portrait = Math.max(0, Math.min(1, (1.3 - aspect) / 0.73));
  const eye = [-4.1 - 2.7 * z + 2.7 * x, 3.4 - 1.52 * z + 0.2 * x, 9.5 * z];
  return {
    eye,
    target: [-6 - 1.7 * x + 3 * z + 6 * portrait, 11 + 0.4 * z + 6 * portrait, -118],
    fov: 53.1 - 2.1 * z + Math.max(0, 1.52 - aspect) * 15 + 23 * portrait ** 2,
    speed: 10,
  };
}
