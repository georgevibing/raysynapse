// SPDX-License-Identifier: MIT
// Double-precision, one diffuse bounce. Trace from a known receiver through
// stratified points on a quad, then to the sun or point source (next-event
// estimation). Integrate radiance in area measure. No disk or distance clamp.
const pi = Math.PI;
const dot = (a, b) => a[0]*b[0]+a[1]*b[1]+a[2]*b[2];
const sub = (a, b) => [a[0]-b[0], a[1]-b[1], a[2]-b[2]];
const mul = (a, k) => [a[0]*k, a[1]*k, a[2]*k];

// Segment / closed box slabs, including the 10 cm separator and ceiling.
function blocked(origin, ray, end, boxes) {
  for (const [low, high] of boxes) {
    let a = 1e-8, b = end;
    for (let k = 0; k < 3; k++) {
      if (!ray[k]) {
        if (origin[k] < low[k] || origin[k] > high[k]) b = -1;
        continue;
      }
      const t = (low[k] - origin[k]) / ray[k], u = (high[k] - origin[k]) / ray[k];
      a = Math.max(a, Math.min(t, u));
      b = Math.min(b, Math.max(t, u));
    }
    if (a < b) return true;
  }
  return false;
}

function source(f, p, boxes) {
  if (f === 'panel') return [2, 1, .4];
  if (f === 'point' || f === 'spot') {
    const d = sub([0, 1, 1.5], p), r2 = dot(d, d), cos = d[2]/Math.sqrt(r2);
    const cone = Math.max(0, Math.min(1, (cos - Math.cos(.95))/(Math.cos(.45)-Math.cos(.95))));
    const power = f === 'spot' ? 20 * cone * cone : 6;
    return blocked(p, d, 1, boxes) ? [0,0,0] : mul([.06, .55, .82], power*cos/(pi*r2));
  }
  const d = f === 'rooms' ? [0,2,1] : [0,0,1];
  return blocked(p, d, Infinity, boxes) ? [0,0,0] :
    mul([.8,.08,.035], (f === 'rooms' ? 10 : 5)/(pi*Math.sqrt(dot(d,d))));
}

// Fixed quadrature over a rectangular set of actual pixel centres. All points equally weighted.
export function receivers(f, sealed = false, strip = 'full') {
  const result = [], wall = f === 'spot' || f === 'point';
  // The sun camera looks down at z = 0.6 m. Cover 0.02–0.98 m from the wall,
  // isolating the first 0.29 m for contact and retaining the original mid strip.
  const [first, last, step] = f !== 'sun' || strip === 'mid' ? [-18, 18, 6]
    : [-35, strip === 'near' ? -19 : 23, 2];
  for (let dx = -39; dx <= 39; dx += 6)
    for (let j = first; j <= last; j += step) {
      const dy = f === 'rooms' ? (sealed ? 39 : -39) + j : j;
      const x = dx * 2.4/145, y = dy * 2.4/145;
      result.push({ x:128+dx, y:72+dy, p:wall ? [-x,1-y,2] : [x,0,y+(f === 'sun' ? .6 : 0)] });
    }
  return result;
}

export function trace(f, side, locations = receivers(f)) {
  const boxes = f === 'rooms' ? [
    [[-1.5,0,-.05],[1.5,2,.05]], [[-1.5,2,.05],[1.5,2.1,2.05]],
    [[-1.6,0,-2.05],[-1.5,2,2.05]], [[1.5,0,-2.05],[1.6,2,2.05]],
    [[-1.5,0,2.05],[1.5,2,2.15]],
  ] : [];
  const nr = f === 'spot' || f === 'point' ? [0,0,-1] : [0,1,0];
  const ns = f === 'panel' ? [0,-1,0] : [0,0,1];
  const area = f === 'panel' ? 2.8 : 6;
  const sum = [0,0,0];
  for (let i = 0; i < side; i++)
    for (let j = 0; j < side; j++) {
      const u = (i+.5)/side-.5, v = (j+.5)/side-.5;
      const q = f === 'panel' ? [2*u,1.8,1.4*v] : [3*u,1+2*v,f === 'rooms' ? -2.05 : 0];
      const radiance = source(f,q,boxes);
      for (const { p } of locations) {
        const d = sub(q,p), r2 = dot(d,d);
        if (blocked(p,d,1,boxes)) continue;
        const g = Math.max(0,dot(nr,d))*Math.max(0,-dot(ns,d))/(r2*r2);
        for (let k=0;k<3;k++) sum[k] += radiance[k]*g;
      }
    }
  return mul(sum,area/(side*side*locations.length));
}
