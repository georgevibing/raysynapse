// Print the described targets of a Makefile. The first ##@ section holds the everyday ones.
import { readFileSync } from 'node:fs';

const [file = 'Makefile', all] = process.argv.slice(2);
const sections = [];
for (const line of readFileSync(file, 'utf8').split(/\r?\n/)) {
  const title = /^##@ (.+)/.exec(line);
  if (title) sections.push({ title: title[1], rows: [] });
  const row = /^([\w-]+):(?!=).*?## (.+)/.exec(line);
  if (row) sections.at(-1)?.rows.push(row);
}
for (const { title, rows } of all ? sections : sections.slice(0, 1)) {
  console.log(`\n${title}\n`);
  for (const [, name, text] of rows) console.log(`  make ${name.padEnd(18)}${text}`);
}
if (!all) console.log('\nEverything is built in out/. Run make help-all for single builds.');
