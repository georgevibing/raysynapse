// Does in a game made from the starter what a guide says under "Turn it on", word for word. So a check can build and draw what
// a reader gets who follows the guide.
//   node tools/turn-on.mjs GAME_FOLDER open-sky rain-and-snow
import { readFileSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';
import { pathToFileURL } from 'node:url';

const guides = join(import.meta.dirname, '..', 'docs');

/** What the guide tells to add: a line for CMakeLists.txt, and for each function of raster.hpp lines after or before another. */
export function wordsOf(guide) {
  const text = readFileSync(join(guides, `${guide}.md`), 'utf8');
  const said = /^\*\*[^*]+ (?:is|are) off\*\*.*$/m.exec(text.slice(text.indexOf('\n## Turn it on')))?.[0] ?? '';
  const build = /Add `([^`]+)` to CMakeLists\.txt/.exec(said), setup = /In `raster\.hpp` (?:include `([^`]+)` and )?add `([^`]+)` after `([^`]+)` in `(\w+)`/.exec(said);
  const frame = /In `(\w+)` add (`[^`]+`(?:(?:,| and) `[^`]+`)*) before `([^`]+)`/.exec(said);
  if (!build || !setup || !frame) throw Error(`docs/${guide}.md does not say what to add to CMakeLists.txt and raster.hpp`);
  return { build: build[1], include: setup[1], setup: { add: [setup[2]], after: setup[3], in: setup[4] },
    frame: { add: [...frame[2].matchAll(/`([^`]+)`/g)].map(([, line]) => line), before: frame[3], in: frame[1] } };
}

// A function of the starter begins at the left edge and ends with a bracket there.
function addTo(source, { add, after, before, in: name }) {
  const lines = source.split('\n'), starts = lines.flatMap((line, i) => new RegExp(`^inline .*\\b${name}\\(`).test(line) ? [i] : []);
  for (const start of starts) {
    const end = lines.indexOf('}', start), at = lines.findIndex((line, i) => i > start && i < end && line.trim() === (after ?? before));
    if (at < 0) continue;
    lines.splice(at + (after ? 1 : 0), 0, ...add.map((line) => /^\s*/.exec(lines[at])[0] + line));
    return lines.join('\n');
  }
  throw Error(`${name} in raster.hpp has no line ${after ?? before}`);
}

// Changes a file and keeps its line endings. Git writes those of Windows there.
function change(file, how) {
  const text = readFileSync(file, 'utf8'), windows = text.includes('\r\n'), changed = how(text.replaceAll('\r\n', '\n'));
  writeFileSync(file, windows ? changed.replaceAll('\n', '\r\n') : changed);
}

export function turnOn(folder, names) {
  for (const { build, include, setup, frame } of names.map(wordsOf)) {
    change(join(folder, 'CMakeLists.txt'), (text) => {
      const lines = text.split('\n');
      lines.splice(lines.findLastIndex((line) => /^raysynapse_stage_(?!material)\w+\(game\)/.test(line)) + 1, 0, build);
      return lines.join('\n');
    });
    change(join(folder, 'raster.hpp'), (text) => {
      const source = addTo(addTo(text, setup), frame);
      return include ? source.replace(/^#include/m, `#include <${include}>\n$&`) : source;
    });
  }
}

if (import.meta.url === pathToFileURL(process.argv[1] ?? '').href) {
  const [folder, ...names] = process.argv.slice(2);
  if (!folder || !names.length) throw Error('Usage: node tools/turn-on.mjs GAME_FOLDER GUIDE ...');
  turnOn(folder, names);
}
