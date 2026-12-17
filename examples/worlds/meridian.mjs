// The camera skims the inlet, follows the leap and climbs to reveal the wash.
function ease(lo, hi, t) {
  const x = Math.max(0, Math.min(1, (t - lo) / (hi - lo)));
  return x * x * (3 - 2 * x);
}

export function camera(t, aspect = 16 / 9) {
  const time = t % 18;
  const phase = time * (2 * Math.PI / 18);
  const x = Math.sin(phase);
  const z = Math.cos(phase);
  const portrait = Math.max(0, Math.min(1, (1.3 - aspect) / 0.73));
  const arc = ease(5.1, 8.3, time) * (1 - ease(8.7, 11.6, time));
  const lift = ease(8.5, 12.25, time) * (1 - ease(12.25, 16.8, time));
  const follow = ease(4.5, 6.2, time) * (1 - ease(11.25, 14.6, time));
  const eye = [
    -4 - 2.8 * z + 4.65 * x,
    2.0 + 0.58 * x + 7.5 * lift,
    10.1 * z + 12.6 * portrait * follow,
  ];
  return {
    eye,
    target: [
      -2 + 3 * z + (4 - 2.8 * follow) * portrait + follow * (1.6 + 4.45 * (time - 8.1)),
      5.4 + 0.32 * z + 3.75 * portrait + 6.5 * arc - 1.65 * lift,
      -48,
    ],
    fov: 51.4 - 1.4 * z + Math.max(0, 1.52 - aspect) * 15 + 23 * portrait ** 2,
    speed: 10,
  };
}

// A second operator tracks the animal's eye from the waterline in the reel.
export function shot(t, aspect = 16 / 9, variant = 1) {
  if (variant === 2) {
    return {
      eye: [-8.4, 2.24, 4.74],
      target: [-15.8, 11.0, -48],
      fov: 47.6, speed: 10,
    };
  }
  if (variant !== 1) return camera(t, aspect);
  const a = t - 8.35;
  const pitch = Math.max(-1.16, Math.min(1.22, 0.19 - 0.53 * a));
  const yaw = 0.31 + 0.065 * a;
  const bank = 0.34 + 0.38 * Math.sin(a * 1.46 - 0.4);
  const x = 1 + a * 6.5;
  const y = 13.25 - 4.2 * a * a;
  const z = -48 + a * 1.6;
  const side = 3.42 * Math.cos(bank) + 0.51 * Math.sin(bank);
  const top = 3.42 * Math.sin(bank) - 0.51 * Math.cos(bank);
  const along = 7.76 * Math.cos(pitch) - top * Math.sin(pitch);
  const target = [
    x + along * Math.cos(yaw) - side * Math.sin(yaw),
    y + 7.76 * Math.sin(pitch) + top * Math.cos(pitch),
    z + along * Math.sin(yaw) + side * Math.cos(yaw),
  ];
  const wide = 1 - ease(7.43, 8.08, t);
  const eye = [
    target[0] + 4.15 - a * 1.24,
    Math.max(1.2, target[1] - 1.36),
    target[2] + 9.2 + 11.6 * wide,
  ];
  target[1] += 1.1 * wide;
  target[0] += 0.63 * wide;
  return { eye, target, fov: 40 + 4 * Math.max(0, -a), speed: 10 };
}
