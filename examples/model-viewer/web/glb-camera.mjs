// Optional metadata for packGlb. Use the same checked, parent-first world
// matrices as the active meshes. Neither path normalizes or changes axes.
import { REPORT_LIMITS } from './import-report.mjs';

const f32 = Math.fround;
const dot = (a, b) => a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
const unavailable = (cameraHint) => ({ camera: null, cameraHint });

// Propagate transform animation down the active tree once. A weights channel
// deforms a mesh without moving its children. Unknown targets (including
// animation pointers) cannot prove a static lens or pose.
function animatedNodes(json) {
  const animated = new Set();
  if (json.animations === undefined) return animated;
  if (!Array.isArray(json.animations)) return null;
  let left = REPORT_LIMITS.maxScanItems - json.animations.length;
  if (left < 0) return null;
  for (const clip of json.animations) {
    if (!Array.isArray(clip?.channels) || (left -= clip.channels.length) < 0) return null;
    for (const channel of clip.channels) {
      const t = channel?.target;
      if (!Number.isSafeInteger(t?.node) || t.node < 0 || t.node >= json.nodes.length) return null;
      if (t.path === 'weights') continue;
      if (!['translation', 'rotation', 'scale'].includes(t.path)) return null;
      animated.add(t.node);
    }
  }
  return animated;
}

// Match the finite float geometry used by the viewer. Keep absent lens fields
// explicit so the host can fit the aspect and choose its own far-plane policy.
function usableLens(p) {
  const angle = f32(p.yfov), near = f32(p.znear), aspect = f32(p.aspectRatio ?? 1);
  if (!(angle > 0 && angle < Math.PI && near > 0 && Number.isFinite(near))) return false;
  const h = f32(Math.tan(angle / 2)), w = f32(h * aspect);
  if (![h, w].every((x) => x > 0 && Number.isFinite(x) && Number.isFinite(f32(1 / x)))) return false;
  if (p.zfar === undefined) return true;
  const far = f32(p.zfar);
  const depth = f32(f32(near * far) / f32(far - near));
  return far > near && depth > 0 && Number.isFinite(depth);
}

function basis(m) {
  const axis = (i, sign) => {
    const length = Math.hypot(m[i], m[i + 1], m[i + 2]);
    return [0, 1, 2].map((j) => m[i + j] === 0 ? 0 : f32(sign * m[i + j] / length));
  };
  // Column-major glTF camera looks along local -Z. Ignore scale but retain
  // authored roll. A reflected or sheared frame has no unique rigid pose.
  const right = axis(0, 1), up = axis(4, 1), forward = axis(8, -1);
  const [x, y, z] = forward, [a, b, c] = up;
  if (!(dot(right, [y * c - z * b, z * a - x * c, x * b - y * a]) > 0.999 &&
        Math.abs(dot(forward, up)) <= 0.001 && Math.abs(dot(right, up)) <= 0.001 &&
        Math.abs(dot(right, forward)) <= 0.001)) return null;
  const eye = [m[12], m[13], m[14]];
  if (eye.every((v, i) => f32(v + forward[i]) === v)) return null;
  return { eye, forward, up, right };
}

// Called only after validateAndTraverseScene has checked all active camera
// indices, projections, hierarchy limits, parent indices and affine matrices.
export function extractCamera(json, ordered) {
  const animated = animatedNodes(json);
  if (!animated) return unavailable('Cannot verify static camera animation. Export a still scene.');
  let hint = '';
  for (const { gltfIndex: node, parent, world } of ordered) {
    if (parent >= 0 && animated.has(ordered[parent].gltfIndex)) animated.add(node);
    const raw = json.nodes[node];
    const index = raw.camera;
    if (index === undefined) continue;
    const lens = json.cameras[index];
    let pose;
    if (lens.type !== 'perspective') {
      hint ||= 'Orthographic camera. Export a perspective view.';
    } else if (animated.has(node)) {
      hint ||= 'Animated camera or parent. Export a static camera pose.';
    } else if (!usableLens(lens.perspective)) {
      hint ||= 'Camera projection exceeds viewer precision. Check field of view, aspect and clipping.';
    } else if (!(pose = basis(world))) {
      hint ||= 'Camera transform needs a rigid pose. Check reflections, shear and distance from the origin.';
    } else {
      const { yfov, aspectRatio = null, znear, zfar = null } = lens.perspective;
      const label = typeof raw.name === 'string' && raw.name ? raw.name : lens.name;
      const name = typeof label === 'string'
        ? label.slice(0, REPORT_LIMITS.maxStringLength).replace(/[\u0000-\u001f\u007f]/g, ' ').trim() : '';
      return {
        camera: { node, index, name: name || 'Camera ' + index, ...pose, yfov, aspect: aspectRatio, znear, zfar },
        cameraHint: '',
      };
    }
  }
  return unavailable(hint || 'No camera in the active scene. Export a perspective camera with the model.');
}
