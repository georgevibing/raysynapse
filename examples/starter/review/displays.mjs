// SPDX-License-Identifier: MIT
// A display and a graphics card for the tests of pacer() in ../template/host/web/support.js.

/** Plays seconds of frames and returns the changes of step with the mean frames a second.
 *  cost(work, time) is the GPU's milliseconds for a step with that relative work. A frame shows at the first refresh
 *  after the GPU has finished it, and the GPU works one frame ahead. cap is the rate at which the browser asks for
 *  frames. waits says whether the page knows the GPU time. */
export function play(pace, steps, { seconds, hz = 60, cap = hz, cost, from = 0, waits = true }) {
  const period = 1000 / cap, moves = [];
  let shown = 0, done = 0, frames = 0;
  while (shown < seconds * 1000) {
    const work = cost(steps[pace.step] / steps[0], from + shown / 1000);
    done = Math.max(done, shown - period) + work;
    const next = Math.max(shown + period, Math.ceil(done / (1000 / hz) - 1e-6) * 1000 / hz);
    const change = pace.frame(next - shown, waits ? work + 2 : 0);
    shown = next;
    ++frames;
    if (change) moves.push({ ...change, at: +(from + shown / 1000).toFixed(2) });
  }
  return { moves, fps: frames / seconds };
}
/** The changes as words, such as "slow 1". */
export const names = (moves) => moves.map(({ step, reason }) => `${reason} ${step}`);
