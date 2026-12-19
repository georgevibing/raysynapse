// SPDX-License-Identifier: MIT
// Added to the page by ./dev --web only. Puts saved files into the running game and
// restarts the page after a C++ edit, keeping what the game saves. See live.mjs.
const KEEP = 'raysynapse-live-state';
const frames = (count) => new Promise((done) => {
  const step = () => (--count < 0 ? done() : requestAnimationFrame(step));
  step();
});

async function follow() {
  // The game puts its runtime here once it has started. See host.js.
  while (!window.game?.runtime && window.game?.state !== 'failed') await new Promise((done) => setTimeout(done, 50));
  const runtime = window.game?.runtime;
  if (!runtime?.FS || !runtime._liveGame) return; // A project made before live editing.
  const { FS } = runtime;
  try {
    FS.mkdir('/live');
  } catch { /* Already there. */ }
  const kept = sessionStorage.getItem(KEEP);
  if (kept !== null) {
    sessionStorage.removeItem(KEEP);
    FS.writeFile('/live/state.txt', kept);
    runtime._restoreGame();
  }
  runtime._liveGame();
  const answer = async (serial) => {
    for (let tries = 0; tries < 600; ++tries) {
      await frames(1);
      let text = '';
      try {
        text = FS.readFile('/live/commands.txt.shown', { encoding: 'utf8' });
      } catch { /* Not drawn yet. */ }
      if (Number(text.split(' ')[0]) === serial) return text;
    }
    return null;
  };
  let chain = Promise.resolve();
  new EventSource('./__dev/events').onmessage = (event) => {
    const change = JSON.parse(event.data);
    chain = chain.then(async () => {
      if (change.restart) {
        FS.writeFile('/live/commands.txt', `${change.serial}\nquit /live/state.txt\n`);
        await frames(2);
        try {
          sessionStorage.setItem(KEEP, FS.readFile('/live/state.txt', { encoding: 'utf8' }));
        } catch { /* Nothing to keep. */ }
        return location.reload();
      }
      for (const file of change.files) {
        const response = await fetch(`./__dev/file/${file.from}?v=${change.serial}`, { cache: 'no-store' });
        if (!response.ok) throw Error(`Could not fetch ${file.from}`);
        const folder = file.to.slice(0, file.to.lastIndexOf('/'));
        try {
          FS.mkdirTree(folder);
        } catch { /* Already there. */ }
        FS.writeFile(file.to, new Uint8Array(await response.arrayBuffer()));
      }
      FS.writeFile('/live/commands.txt', change.commands);
      const shown = await answer(change.serial);
      if (shown) await fetch('./__dev/shown', { method: 'POST', body: shown });
    }).catch((error) => console.error('Live update failed.', error));
  };
}
follow();
