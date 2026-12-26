// SPDX-License-Identifier: MIT
// npx raysynapse model: what is in a file, and one picture of it from three sides beside a person of 1.8 metres.
import { existsSync, statSync } from 'node:fs';
import { basename, dirname, join, resolve, sep } from 'node:path';
import { Trouble } from './browser.mjs';
import { files } from './serve.mjs';
import { shoot } from './shot.mjs';

const own = resolve(import.meta.dirname, '..');

export async function inspectModel(path, { out = 'out/models', timeout = 60 } = {}) {
  if (!path) throw new Trouble('model needs a file.', 'For example npx raysynapse model public/robot.glb.');
  const file = resolve(path);
  if (!existsSync(file) || !statSync(file).isFile()) throw new Trouble(`${path} does not exist.`);
  const folder = dirname(file), server = await files(folder, (at) => {
    if (at === '/') return { file: join(import.meta.dirname, 'model.html') };
    if (!at.startsWith('/-raysynapse/')) return null;
    const inside = resolve(own, '.' + sep + at.slice(13));
    return inside.startsWith(own + sep) ? { file: inside } : null;
  });
  try {
    const name = basename(file).replace(/\.\w+$/, ''), report = await shoot({ target: `${server.url}?file=${encodeURIComponent(basename(file))}`, steps: [{ do: 'eval', code: 'globalThis.found' }, { do: 'shot', name, view: null }], out, height: 560, timeout: Number(timeout) });
    const found = report.answers[0]?.value, [picture] = report.pictures;
    if (!found) return { ok: false, text: `FAILED: ${report.errors[0] ?? report.notes[0] ?? 'The model did not load'}`, data: report };
    const lines = [report.errors.length ? `FAILED: ${report.errors.join('. ')}` : 'ok', `${basename(file)}  ${(statSync(file).size / 1e6).toFixed(2)} MB`, `Size ${found.size.join(' x ')} m (width, height, depth). Its origin is ${found.origin}`];
    if (found.hint) lines.push(found.hint);
    if (found.clips.length) lines.push(`Clips: ${found.clips.map(({ name, seconds }) => `${name} ${seconds} s`).join(', ')}`);
    lines.push(`Materials: ${found.materials.map(({ name, base, roughness, metallic }) => `${name} (base ${base.join(' ')}, roughness ${roughness}, metallic ${metallic})`).slice(0, 20).join(', ')}${found.materials.length > 20 ? `, ${found.materials.length - 20} more` : ''}`);
    if (found.joints.length) lines.push(`Joints: ${found.joints.slice(0, 40).join(', ')}${found.joints.length > 40 ? `, ${found.joints.length - 40} more` : ''}`);
    for (const note of found.notes) lines.push(`Left out: ${note}`);
    lines.push(`Picture, look at it: ${picture.file.startsWith(process.cwd()) ? picture.file.slice(process.cwd().length + 1).replaceAll('\\', '/') : picture.file}  its front (+Z), its left side and its back, beside a person of 1.8 m`);
    return { ok: !report.errors.length, text: lines.join('\n'), data: { ...found, picture: picture.file } };
  } finally {
    await server.close();
  }
}
