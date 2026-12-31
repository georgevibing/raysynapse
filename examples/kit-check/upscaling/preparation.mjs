// SPDX-License-Identifier: MIT
// The wait until a page has built all its programs. It precedes a check and measures nothing.
//
// The browser builds two programs of a page at a time, also those that no picture needs yet. Chromium on
// Windows takes 4 to 20 s for each of the largest 37 of the starter's 103. With an empty cache the last one
// arrives about 70 s after the page opens, and after about 113 s if the driver has not seen them either.
// The page says when it is done. Only two faults end the wait earlier: a program that never arrives, and a
// queue that never ends.
export const PREPARATION = Object.freeze({ stuckMs: 60000, mostMs: 240000 });

// Give the returned function what the page shows from time to time: its clock, how many programs it has
// asked for, the names of those still open and whether it is quiet. The answer is the length of the wait
// once it is over, before that undefined.
export function preparationWait({ stuckMs, mostMs } = PREPARATION) {
  let began, moved, last;
  return ({ now, asked, open, quiet }) => {
    began ??= now;
    const state = `${asked} ${open.length}`;
    if (state !== last) { last = state; moved = now; }
    if (quiet) return now - began;
    const names = open.map((name) => name || 'unnamed').join(', ') || 'none';
    if (now - moved > stuckMs) throw Error(`no program arrived for ${stuckMs / 1000} s, still open: ${names}`);
    if (now - began > mostMs) throw Error(`programs were still arriving after ${mostMs / 1000} s, still open: ${names}`);
  };
}
