// Small animated pictures for the menu, drawn in half-height terminal cells.
// They need no GPU and no scene files. An unknown name gets the plain signal.
const { abs, sin, cos, sqrt, max, min, floor, round, hypot, atan2 } = Math;
const clamp = (t) => min(1, max(0, t));
function blend(a, b, t) {
  t = clamp(t);
  const channel = (shift) => round(((a >> shift) & 255) * (1 - t) + ((b >> shift) & 255) * t) << shift;
  return channel(16) | channel(8) | channel(0);
}
const hash = (x, y = 0) => {
  const f = sin(x * 127.1 + y * 311.7) * 43758.5453;
  return f - floor(f);
};
function smooth(x, y) {
  const i = floor(x), j = floor(y), u = x - i, v = y - j;
  const a = u * u * (3 - 2 * u), b = v * v * (3 - 2 * v);
  const row = (k) => hash(i, k) * (1 - a) + hash(i + 1, k) * a;
  return row(j) * (1 - b) + row(j + 1) * b;
}

// Every picture returns (x, y) => 0xRRGGBB for a w by h grid at time t.
const pictures = {
  // A lit ticket window in a dark station, with a train passing behind.
  game(w, h, t) {
    const train = ((t * 0.16) % 1.8) - 0.5;
    return (x, y) => {
      const u = x / w, v = y / h, r = w / h;
      let col = blend(0x0c1020, 0x24304e, 1 - v * 1.3);
      if (v > 0.22 && v < 0.52 && u > train && u < train + 0.5) {
        col = 0x1b2238;
        if (v > 0.29 && v < 0.4 && ((u - train) * 12) % 1 < 0.68) col = blend(0xffd08a, 0xffa552, hash(floor((u - train) * 12)));
      }
      if (v > 0.78) col = blend(0x171a2a, 0xffb066, 0.5 * (1 - hypot((u - 0.36) * r, (v - 0.82) * 3)));
      if (abs(((u * 6) % 1) - 0.5) < 0.045 && v < 0.8) col = 0x10131f; // Columns.
      if (u > 0.24 && u < 0.48 && v > 0.36 && v < 0.8) {
        col = 0x3a2a24;
        if (u > 0.265 && u < 0.455 && v > 0.42 && v < 0.66) {
          col = blend(0xffe2a6, 0xf08a3c, hypot((u - 0.36) * r, v - 0.45) * 1.7);
          if (hypot((u - 0.36) * r, v - 0.54) < 0.055 || (v > 0.58 && abs(u - 0.36) < 0.045)) col = 0x2b1d22;
        }
      }
      const lamp = hypot((u - 0.72) * r, v - 0.24);
      return blend(col, 0xffd9a0, 0.9 - lamp * (6 + 0.5 * sin(t * 9)));
    };
  },
  'night-line'(w, h, t) {
    return (x, y) => {
      const u = x / w - 0.5, v = y / h;
      const depth = 0.08 + abs(v - 0.46) * 1.1, hall = abs(u) / depth;
      let col = blend(0x141a2c, 0xffc98a, 0.75 - hypot(u * 2, v - 0.42) * 1.8);
      if (v < 0.46 && (hall * 1.4 + t * 0.05) % 1 < 0.12) col = blend(col, 0x06080f, 0.7); // Roof ribs.
      if (v > 0.46) {
        col = blend(0x181c2b, col, 0.45);
        for (const rail of [0.28, 0.62]) if (abs(hall - rail) < 0.05) col = blend(0x8c98b5, 0xffe0b0, 0.5 + 0.5 * sin(t + v * 9));
        if (hall < 0.7 && (1 / (v - 0.4) + t * 1.5) % 1 < 0.22) col = blend(col, 0x3a2c28, 0.6);
      }
      if (hypot(u * w / h, v - 0.44) < 0.05) col = 0xfff2d0;
      return col;
    };
  },
  // Flames over two logs.
  fire(w, h, t) {
    return (x, y) => {
      const u = (x / w - 0.5) * (w / h), v = 1 - y / h;
      const glow = hypot(u, v - 0.2);
      let col = blend(0x0b0910, 0x6b2412, 0.9 - glow * 1.1);
      const sway = (smooth(u * 3 + 9, v * 3 - t * 2.2) - 0.5) * 0.5 * v;
      const body = 1 - abs(u + sway) / (0.34 * (1.15 - v)) - v * 0.25 + (smooth(u * 7, v * 5 - t * 4) - 0.5) * 0.9;
      if (v > 0.13) col = blend(col, body > 0.75 ? 0xfff0b4 : body > 0.4 ? 0xffb53c : 0xe8531c, body * 2.2);
      if (hash(floor(x), floor(y + t * 14)) > 0.993 && abs(u) < 0.5 && v > 0.4) col = 0xffc060;
      if (v < 0.2 && v > 0.06 && abs(u) < 0.52) col = blend(0x2a1712, 0xff6a24, smooth(u * 14, v * 20 + t * 0.6) * 1.1 - 0.35);
      return col;
    };
  },
  // A ringed planet with a small moon.
  cosmos(w, h, t) {
    return (x, y) => {
      const u = (x / w - 0.5) * (w / h), v = y / h - 0.5;
      let col = hash(x, y) > 0.975 ? blend(0x55607e, 0xffffff, 0.5 + 0.5 * sin(t * 2 + x)) : blend(0x080a16, 0x1b1638, 0.7 - hypot(u, v));
      const a = u * 0.94 + v * 0.34, b = (v * 0.94 - u * 0.34) / 0.3, ring = hypot(a, b);
      const r = hypot(u, v) / 0.29;
      const onRing = ring > 0.4 && ring < 0.66 && abs(ring - 0.54) > 0.012;
      const band = blend(0xd8b98a, 0x8f7bd0, 0.5 + 0.5 * sin(ring * 60));
      if (onRing && b < 0) col = band;
      if (r < 1) {
        const z = sqrt(1 - r * r), light = max(0.05, -0.6 * u / 0.29 - 0.35 * v / 0.29 + 0.7 * z);
        col = blend(0x0d0b1c, blend(0x3fa7a0, 0xf1c27d, 0.5 + 0.5 * sin((v * 0.94 - u * 0.34) * 34 + smooth(u * 8 + t * 0.4, v * 8) * 3)), light);
      }
      if (onRing && b >= 0) col = band;
      const moon = hypot(u - 0.82 * cos(t * 0.5), v - 0.24 * sin(t * 0.5)) / 0.05;
      if (moon < 1 && (sin(t * 0.5) > 0 || r >= 1)) col = blend(0x9aa3bd, 0xffffff, 1 - moon);
      return col;
    };
  },
  // A craft over a reef with caustic light.
  orbit(w, h, t) {
    const cx = 0.45 * sin(t * 0.6), cy = 0.18 * sin(t * 0.9 + 1);
    return (x, y) => {
      const u = (x / w - 0.5) * (w / h), v = y / h - 0.5;
      const ripple = sin(u * 9 + t + 3 * smooth(u * 4, v * 4 + t * 0.5)) * sin(v * 11 - t * 0.8 + 3 * smooth(v * 4, u * 4));
      let col = blend(0x0a3a52, 0x17a5a0, 0.45 + 0.3 * smooth(u * 2 + 5, v * 2));
      col = blend(col, 0xbff8e6, max(0, 0.5 - abs(ripple) * 3.2));
      if (smooth(u * 3.2 + 20, v * 3.2 + 7) > 0.68) col = blend(0xe86f62, 0xf2b46b, smooth(u * 14, v * 14));
      const dx = u - cx, dy = v - cy, angle = atan2(0.162 * cos(t * 0.9 + 1), 0.27 * cos(t * 0.6));
      const f = dx * cos(angle) + dy * sin(angle), s = dy * cos(angle) - dx * sin(angle);
      if (f < -0.08 && f > -0.5 && abs(s) < 0.02 - f * 0.12) col = blend(col, 0xe8fffb, 0.6 + f);
      if (f > -0.09 && f < 0.12 && abs(s) < 0.065 * (1 - max(0, f) / 0.12)) col = f > 0 && abs(s) < 0.02 ? 0x26324a : 0xffe7b0;
      return col;
    };
  },
  // Sparks thrown from a fountain.
  particles(w, h, t) {
    const sparks = Array.from({ length: 70 }, (_, i) => {
      const life = (t * 0.45 + hash(i)) % 1, angle = (hash(i, 1) - 0.5) * 1.5, speed = 0.8 + hash(i, 2) * 0.6;
      return [sin(angle) * speed * life, 0.4 - cos(angle) * speed * 1.35 * life + 1.35 * life * life, life];
    });
    return (x, y) => {
      const u = (x / w - 0.5) * (w / h), v = y / h - 0.5;
      let col = blend(0x0e0f1e, 0x3a2360, 0.75 - hypot(u, v - 0.4));
      for (const [a, b, life] of sparks) {
        const d = hypot(u - a, v - b);
        if (d < 0.045) col = blend(col, blend(0xfff0b8, blend(0xff8b4a, 0x9a6bff, life * 1.5 - 0.5), life * 1.8), (1 - d / 0.045) * (1.4 - life));
      }
      return col;
    };
  },
  // Dots and dashes on a paper strip.
  relay(w, h, t) {
    const code = '1011100010001011101000101110001110111010001';
    return (x, y) => {
      const u = x / w, v = y / h;
      let col = blend(0x1a1410, 0x5b3d22, 0.8 - hypot(u - 0.5, v - 0.5));
      if (v > 0.3 && v < 0.7) {
        col = blend(0xe9d9b4, 0xb79b68, abs(v - 0.5) * 2 + 0.15 * hash(x, y));
        if (abs(v - 0.5) < 0.07 && code[floor(u * 30 + t * 4) % code.length] === '1') col = 0x2a1c14;
      }
      const press = code[floor(0.86 * 30 + t * 4) % code.length] === '1' ? 0.03 : 0;
      if (u > 0.82 && u < 0.9 && v > 0.08 + press && v < 0.36 + press) col = blend(0xd79a45, 0xfff0c0, 1 - abs(u - 0.845) * 30);
      return col;
    };
  },
  // Three finishes under a moving light.
  viewer(w, h, t) {
    const key = 0x7df5db, fill = 0x926bff, cx = 0.5 + 0.37 * sin(t * 0.7);
    const balls = [[0.25, 0.57, 0.21, fill], [0.5, 0.45, 0.34, key], [0.75, 0.61, 0.17, 0xff815a]];
    return (x, y) => {
      const u = x / w, v = y / h;
      let col = blend(0x151633, fill, 0.56 - hypot(u - (1 - cx), v - 0.6));
      if (v > 0.78) col = blend(0x171830, key, 0.25 * (1 - abs(cx - u)));
      for (const [a, b, r, tint] of balls) {
        const dx = (x - a * w) / (r * h), dy = (v - b) / r, d = dx * dx + dy * dy;
        if (d > 1) continue;
        const z = sqrt(1 - d), light = max(0, (cx - 0.5) * 1.6 * dx - 0.64 * dy + 0.59 * z);
        col = blend(blend(0x161330, tint, light), 0xfff3e5, light ** 16);
        col = blend(col, fill, (1 - z) ** 2);
      }
      return col;
    };
  },
  // The starter robot on its tiled floor.
  project(w, h, t) {
    const hop = 0.012 * sin(t * 6), look = 0.05 * sin(t * 1.1);
    const pill = (u, v, rx, ry) => hypot(u / rx, v / ry);
    return (x, y) => {
      const u = (x / w - 0.5) * (w / h), v = y / h;
      let col = blend(0x5f86c4, 0xb9d2f2, v * 1.6);
      if (v > 0.62) {
        const z = 1 / (v - 0.5);
        col = (floor(u * z * 0.8 + 50) + floor(z * 0.7 + t * 0.8)) & 1 ? 0x8f9794 : 0x7a8380;
      }
      if (pill(u + 0.08, v - 0.9, 0.3, 0.05) < 1) col = blend(col, 0x1c2a44, 0.6);
      const b = v + hop;
      for (const side of [-1, 1]) if (pill(u - side * 0.17, v - 0.82, 0.05, 0.09) < 1) col = 0x1d1f26;
      if (pill(u, b - 0.64, 0.19, 0.22) < 1) col = blend(0xb85d1a, 0xffb05c, 0.8 - hypot(u + 0.08, b - 0.54) * 3);
      if (pill(u, b - 0.64, 0.195, 0.22) < 1 && abs(b - 0.69) < 0.025) col = 0xeadfc6;
      if (pill(u, b - 0.31, 0.17, 0.125) < 1) col = blend(0xb9ac90, 0xfff8e6, 0.9 - hypot(u + 0.07, b - 0.24) * 4);
      if (pill(u - look, b - 0.31, 0.12, 0.07) < 1) col = 0x161a26;
      for (const side of [-1, 1]) if (pill(u - look - side * 0.05, b - 0.31, 0.024, 0.028) < 1) col = 0x74f0ff;
      return col;
    };
  },
};
const signal = (w, h, t) => (x, y) => {
  const u = x / w, v = y / h;
  let col = blend(0x111528, 0x3f3866, 0.85 - hypot(u - 0.5, v - 0.5));
  for (let i = 0; i < 6; ++i)
    col = blend(col, blend(0x887afc, 0xff9052, i / 5), 1 - abs(v - 0.48 - 0.33 * sin(u * 8 + i * 0.55 + t) * sin(u * 3.14)) * h * 0.79);
  return col;
};

export function preview(art, columns, rows, seconds) {
  const picture = Object.hasOwn(pictures, art) ? pictures[art] : signal;
  const pixel = picture(columns, rows * 2, seconds);
  return Array.from({ length: rows }, (_, row) =>
    Array.from({ length: columns }, (_, x) => ['▀', pixel(x, 2 * row), pixel(x, 2 * row + 1)]));
}
