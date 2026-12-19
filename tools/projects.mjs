// Projects beside this checkout. A folder is known when ./dev new or the menu created
// it, or when the user agreed to run it. Its own files cannot make it known.
import { mkdirSync, readdirSync, readFileSync, writeFileSync } from 'node:fs';

const record = (host) => host.path.join(host.root, 'out/launcher/projects.json');

function known(host) {
  try {
    const list = JSON.parse(readFileSync(record(host), 'utf8'));
    return Array.isArray(list) ? list.filter((folder) => typeof folder === 'string') : [];
  } catch {
    return [];
  }
}

export function remember(host, folder) {
  const list = new Set(known(host)).add(host.path.resolve(folder));
  try {
    mkdirSync(host.path.dirname(record(host)), { recursive: true });
    writeFileSync(record(host), JSON.stringify([...list], null, 2) + '\n');
  } catch {
    // Not remembered. The menu asks again next time.
  }
}

export function projects(host) {
  const p = host.path, parent = p.dirname(host.root), trusted = new Set(known(host));
  let names = [];
  try {
    names = readdirSync(parent, { withFileTypes: true }).filter((entry) => entry.isDirectory()).map((entry) => entry.name);
  } catch {
    return [];
  }
  const json = (file) => JSON.parse(readFileSync(file, 'utf8'));
  return names.flatMap((name) => {
    try {
      const folder = p.join(parent, name);
      const { title, root } = json(p.join(folder, 'raysynapse.json'));
      // Projects name this checkout in raysynapse.local.json. Earlier ones used "root".
      const local = root ?? json(p.join(folder, 'raysynapse.local.json')).renderer;
      return typeof title === 'string' && typeof local === 'string' && p.resolve(folder, local) === p.resolve(host.root)
        ? [{ title, folder, name, trusted: trusted.has(folder), entry: root === undefined ? 'dev.mjs' : 'run.mjs' }] : [];
    } catch {
      return [];
    }
  });
}
