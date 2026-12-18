// The C++ QualitySession owns the choice and the actual pipeline size.
// These IDs match QualityPreset. Reference is deliberately unavailable in real time.
const labels = ['Performance', 'Balanced', 'High', 'Cinematic', 'Reference'];
export const LIVE_QUALITY_PRESET_COUNT = labels.length - 1;
export const QUALITY_PRESET = Object.freeze({ CINEMATIC: 3, REFERENCE: 4 });

export function getQualityPresetInfo(index) {
  if (!Number.isInteger(index) || index < 0 || index >= labels.length) return null;
  const label = labels[index];
  return { index, label, id: label.toLowerCase(), offlineOnly: index === QUALITY_PRESET.REFERENCE };
}

export function readQualityPlan(mod) {
  const read = mod._rs_quality_info;
  const requested = read(0);
  const effective = read(1);
  const reason = read(2);
  if (!getQualityPresetInfo(requested) || !Number.isInteger(effective) ||
      effective < -1 || effective >= LIVE_QUALITY_PRESET_COUNT || reason < 0) {
    throw Error('Invalid viewer quality state');
  }
  return {
    requested, effective: effective === -1 ? null : effective,
    reasonText: reason ? mod.UTF8ToString(mod._rs_quality_reason()) : '',
    extent: { width: read(3), height: read(4) },
    shadowResolution: read(5), sceneSamples: read(6), stage: read(8) === 1,
  };
}

// Match the actual pipeline settings in QualitySession::apply. The requested
// label can change even when a stage or a device cap keeps every draw identical.
export function sameQualityOutput(before, after) {
  return Boolean(before && after && before.effective !== null && after.effective !== null &&
    before.stage === after.stage && before.sceneSamples === after.sceneSamples &&
    before.shadowResolution === after.shadowResolution &&
    before.extent.width === after.extent.width && before.extent.height === after.extent.height);
}

export function selectQuality(mod, index) {
  const info = getQualityPresetInfo(index);
  if (!info || info.offlineOnly) return { ok: false, plan: readQualityPlan(mod) };
  // On failure display the actual recovered pipeline. Never assume a request succeeded.
  const ok = mod._rs_set_quality(index) === 1;
  return { ok, plan: readQualityPlan(mod) };
}

export function formatQualitySummary(plan) {
  if (!plan) return 'Loading quality settings…';
  const requested = labels[plan.requested];
  if (plan.effective === null) return requested + ' unavailable · ' + plan.reasonText;
  const label = plan.effective === plan.requested ? requested : requested + ' → ' + labels[plan.effective];
  const { width, height } = plan.extent;
  const mode = plan.stage ? 'stage' : plan.sceneSamples > 1 ? 'photometric' : 'raster';
  return [label, width + ' × ' + height, plan.sceneSamples + '× ' + mode,
    plan.shadowResolution + ' shadow', plan.reasonText].filter(Boolean).join(' · ');
}

// Interactive presentation only. Capture and timing clients still call the
// strict draw export. Viewport dimensions precede the quality cap and may
// differ from the actual canvas size.
export class InteractiveViewport {
  width = 0;
  height = 0;
  rejected = null;
  changed = false;

  submit(mod, width, height, camera, preset) {
    return mod._rs_draw(width, height, camera.yaw, camera.pitch, camera.zoom, camera.lightAzimuth, preset) === 1;
  }

  draw(mod, width, height, camera, preset, readError) {
    this.changed = false;
    if (this.rejected?.width === width && this.rejected.height === height) {
      return this.submit(mod, this.width, this.height, camera, preset);
    }
    const resizing = width !== this.width || height !== this.height;
    const canRecover = resizing && this.width > 0 && typeof mod._rs_recoveries === 'function' &&
      typeof mod._rs_has_scene === 'function';
    const before = canRecover ? mod._rs_recoveries() : null;
    if (this.submit(mod, width, height, camera, preset)) {
      this.changed = resizing || this.rejected !== null;
      this.width = width;
      this.height = height;
      this.rejected = null;
      return true;
    }
    // Only a successful pipeline restoration authorizes a second draw. Do
    // this inside the same animation callback so time and input advance once.
    if (!canRecover || !(mod._rs_recoveries() > before) || !mod._rs_has_scene()) return false;
    const reason = readError(mod);
    if (!this.submit(mod, this.width, this.height, camera, preset)) return false;
    this.rejected = { width, height, reason };
    this.changed = true;
    return true;
  }
}
