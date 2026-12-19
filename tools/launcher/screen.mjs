import { stripVTControlCharacters } from 'node:util';
import { preview } from './art.mjs';
import { fieldNames, groups, label } from './library.mjs';
import { intent, results } from './menu.mjs';

// Draws one frame of the menu as terminal cells.
const ink = 0x0d1018,
  slate = 0x191f2c,
  white = 0xf5f6fb,
  dim = 0x99a6bf,
  quiet = 0x7988a2;
const line = 0x31394a,
  amber = 0xff925c,
  mint = 0x66e0bc,
  lilac = 0xb3a3ff,
  red = 0xff7885;
const tabs = [...groups, 'Starred'];
const clip = (s, w) => (s.length > w ? `${s.slice(0, Math.max(0, w - 1))}…` : s);
const clean = (text) => stripVTControlCharacters(String(text)).replace(/[\p{Cc}\p{Cf}]/gu, ' ');
const rgb = (n) => `${n >> 16};${(n >> 8) & 255};${n & 255}`;

// Build a complete frame in memory. Only changed spans reach the terminal,
// so the scene can animate without clearing the menu or scrolling the shell.
function canvas(width, height) {
  const cells = Array.from({ length: height }, () => Array(width).fill([' ', white, ink]));
  function put(x, y, text, fg = white, bg = ink, bold = false, max = width - x) {
    if (!cells[y] || max <= 0) return;
    for (const c of clip(clean(text), max)) {
      if (x >= 0 && x < width) cells[y][x] = [c, fg, bg, bold];
      x++;
    }
  }
  return { cells, put };
}

export function paint(frame, last, color = true) {
  let output = '',
    style = '';
  const full = !last || last.length !== frame.length || last[0].length !== frame[0].length;
  if (full) output += '\x1b[2J';
  for (let y = 0; y < frame.length; y++) {
    let position = -1;
    for (let x = 0; x < frame[y].length; x++) {
      const [c, fg, bg, strong] = frame[y][x];
      const old = !full && last[y][x];
      if (old && old[0] === c && old[1] === fg && old[2] === bg && old[3] === strong) continue;
      if (x !== position) output += `\x1b[${y + 1};${x + 1}H`;
      const next = color ? `${strong ? 1 : 22};38;2;${rgb(fg)};48;2;${rgb(bg)}` : '';
      if (style !== next) {
        output += `\x1b[${next}m`;
        style = next;
      }
      output += c;
      position = x + 1;
    }
  }
  return output;
}

function wrap(text, width) {
  const lines = [];
  for (let part of clean(text).split(/\s+/)) {
    if (lines.length && lines.at(-1).length + part.length < width)
      lines[lines.length - 1] += ` ${part}`;
    else {
      while (part.length > width) {
        lines.push(part.slice(0, width));
        part = part.slice(width);
      }
      lines.push(part);
    }
  }
  return lines;
}

function dialog(state, item) {
  const action = item?.action;
  if (state.modal === 'help')
    return [
      'Keyboard shortcuts',
      '↑ ↓  or  K J     Select an entry',
      '← →  or  1–3     Switch sections',
      '/  or  Ctrl K    Search all commands',
      'Tab              Focus options or inspect',
      '↑ ↓  then  ← →   Pick and change an option',
      'Enter            Start with current settings',
      'F                Star or unstar an entry',
      'I                Show commands and paths',
      'X                Reset selected options',
      'R                Check for new builds',
      `M                Motion · ${state.motion ? 'on' : 'off'}`,
      'Esc              Back or quit',
      'Q                Quit the launcher',
      '',
      'Settings and stars stay in out/launcher/preferences.json.',
    ];
  return [
    `${state.modal === 'confirm' ? 'Confirm' : 'Details'}  /  ${item.title}`,
    ...(action.state === 'build' ? ['The first build can take a few minutes. Later builds only redo what changed.'] : []),
    item.detail,
    ...(action.missing.length ? ['', `Missing    ${action.missing.join(', ')}`, ...action.advice] : []),
    ...action.notes,
    '',
    ...action.commands.map((command) => `›  ${command}`),
    '',
    ...(item.hint ? [item.hint] : []),
  ];
}

function outputPanel(state, item, put, x, width, top, bottom) {
  const job = state.job;
  const [title, ...lines] = job ? [job.title, ...job.lines] : dialog(state, item);
  put(x, top, title, white, ink, true, width - 12);
  const badge = job?.status ?? '';
  put(x + width - badge.length, top, badge, job?.failed ? red : mint, ink, true);
  const content = lines.flatMap((text) =>
    /^\s|^.{0,17} {2}/.test(text) && text.length <= width ? [text] : wrap(text, width),
  );
  const size = Math.max(1, bottom - top - 1);
  const skip = Math.max(0, content.length - size);
  state.scroll = Math.min(skip, state.scroll);
  const start = job ? skip - state.scroll : state.scroll;
  content.slice(start, start + size).forEach((text, i) => {
    const fg =
      text.startsWith('›') || text.startsWith('http')
        ? amber
        : text.startsWith('Missing')
          ? red
          : dim;
    put(x, top + 2 + i, text, fg, ink, false, width);
  });
  if (skip) put(x + width - 14, top + 1, ` ↑↓ ${start + 1}/${skip + 1} `, white);
}

function card(state, item, screen, x, w, top, bottom, seconds, color) {
  const { put, cells } = screen;
  const fields = Object.entries(item.values);
  const height = bottom - top + 1;
  const text = wrap(item.detail, w);
  const detail = height >= fields.length + text.length + (color ? 11 : 4) ? text : [];
  const hint = item.hint && height >= fields.length + 6 ? item.hint : null;
  const space = height - 2 - fields.length - detail.length - (hint ? 2 : 0);
  const rows = color && space >= 4 ? Math.min(space, Math.max(6, Math.floor(w * 0.27))) : 0;
  let y = top;
  if (rows) {
    for (const row of preview(item.art, w, rows, seconds))
      cells[y++].splice(x, w, ...row);
    y++;
  }
  const status = { ready: '●  Ready', build: '◐  Not built yet', setup: '○  Needs tools' }[item.action.state] ?? '';
  put(x, y, item.title, white, ink, true, w - status.length - 1);
  put(x + w - status.length, y++, status, item.action.state === 'ready' ? mint : amber);
  for (const s of detail) put(x, y++, s, dim);
  if (y + fields.length < bottom - (hint ? 1 : 0)) y++;
  fields.forEach(([field, value], i) => {
    const active = state.field === i;
    const bg = active ? slate : ink;
    const valueText = label(value);
    const setting = active ? `‹ ${valueText} ›` : `${valueText}  `;
    put(
      x,
      y,
      `${active ? '› ' : '  '}${fieldNames[field]}`.padEnd(w),
      active ? amber : dim,
      bg,
      active,
    );
    put(x + w - setting.length - 1, y++, setting, active ? amber : white, bg, true);
  });
  if (hint) put(x, bottom, hint, dim, ink, false, w);
  if (!fields.length && y < bottom - 1)
    put(x, y, item.action.commands.at(-1), lilac, ink, false, w);
}

function footer(put, x, w, y, button, keys) {
  const first = ` ${button} `;
  put(x, y, first, ink, amber, true, w);
  let next = x + first.length + 2;
  for (const [key, text] of keys) {
    if (next + key.length + text.length + 1 > x + w) continue;
    put(next, y, key, white, ink, true);
    put(next + key.length + 1, y, text, dim);
    next += key.length + text.length + 3;
  }
}

export function render(state, columns, lines, seconds = 0, color = true) {
  // Leave the terminal's final column free on hosts with automatic wrapping.
  const width = Math.max(1, columns - 1),
    height = Math.max(1, lines);
  const screen = canvas(width, height);
  const { cells, put } = screen;
  if (width < 39 || height < 12) {
    put(1, 1, 'RaySynapse', amber);
    put(1, 3, 'Resize to 40 × 12 or larger', dim);
    put(1, 5, 'Q  Quit', white);
    return cells;
  }
  const w = Math.min(width - (width >= 65 ? 4 : 2), 122),
    x = Math.floor((width - w) / 2);
  const compact = w < 65 || height < 20;
  const tall = height >= 28;
  const top = height < 17 ? 3 : tall ? 7 : 5;
  const bottom = height - (height < 17 ? 3 : 4);
  const y = height < 17 ? 0 : 1;
  const list = results(state),
    item = list[state.index];
  const clock = state.motion ? seconds : 0;
  put(x, y, '◢◢', amber, ink, true);
  put(x + 4, y, 'RaySynapse', white, ink, true);
  if (w > 51) put(x + 16, y, '/  Launchpad', quiet);
  const meter = Array.from(
    { length: 7 },
    (_, i) => '▁▂▃▄▅▆▇'[Math.floor(3.49 + 3.45 * Math.sin(i * 1.1 + clock * 3))],
  ).join('');
  const head =
    state.notice || (state.job ? state.job.time : state.motion && color ? meter : 'Motion off');
  const headerText = clip(head, w - (w > 51 ? 30 : 16));
  put(x + w - headerText.length, y, headerText, amber, ink, false, w);
  if (height >= 17) put(x, bottom + 1, '─'.repeat(w), line);
  if (state.job || state.modal) {
    const job = state.job;
    let offset = y + 2;
    const player = job && !job.done && (job.url || (job.windowed && job.started));
    if (player && color && !compact && job.lines.length < 12) {
      const px = x + Math.max(0, Math.floor((w - 74) / 2));
      const pw = Math.min(74, w);
      const rows = Math.min(14, Math.max(4, bottom - offset - job.lines.length - 6));
      for (const row of preview(item.art, pw, rows, clock))
        cells[offset++].splice(px, pw, ...row);
      outputPanel(state, item, put, px, pw, offset + 1, bottom);
    } else outputPanel(state, item, put, x, w, offset, bottom);
    if (job?.url)
      footer(put, x, w, height - 2, 'Esc Stop server', [
        ['O', 'Open again'],
        ['↑↓', 'Scroll'],
      ]);
    else if (job && !job.done)
      footer(put, x, w, height - 2, job.stopping ? 'Y Confirm stop' : 'Esc Stop', [
        ['↑↓', 'Scroll'],
        ...(job.stopping ? [['Esc', 'Resume']] : []),
      ]);
    else if (state.modal === 'confirm')
      footer(put, x, w, height - 2, `Enter ${intent(item)}`, [
        ['Esc', 'Cancel'],
        ['↑↓', 'Scroll'],
      ]);
    else
      footer(put, x, w, height - 2, 'Esc Back', [
        ['↑↓', 'Scroll'],
        ...(job ? [['Enter', 'Back']] : []),
      ]);
    return cells;
  }
  const ty = y + (height < 17 ? 1 : 2);
  if (state.search !== null) {
    put(x, ty, `/  ${state.search}▏`, amber, slate, true, w - 10);
    put(x + w - 9, ty, `${list.length} found`, dim);
  } else {
    let tx = x;
    const narrow = w < 53;
    tabs.forEach((tab, i) => {
      const title = `${i + 1} ${narrow ? ['Play', 'Tools', '★'][i] : tab}`;
      const active = state.group === i;
      put(
        tx,
        ty,
        active ? `[${title}]` : ` ${title} `,
        active ? amber : dim,
        active ? slate : ink,
        active,
      );
      tx += title.length + (w < 58 ? 2 : 4);
    });
    if (tx + 9 <= x + w) put(x + w - 9, ty, '/  Search', dim);
  }
  if (tall) put(x, top - 2, '─'.repeat(w), line);
  if (!item) {
    put(
      x,
      top + 1,
      state.search === null ? 'No starred entries yet' : 'No matches',
      white,
      ink,
      true,
    );
    put(
      x,
      top + 3,
      state.search === null
        ? 'Press 1 and F to star a project.'
        : 'Try a shorter name or press Esc.',
      dim,
    );
    footer(put, x, w, height - 2, 'Esc Back', [['/', 'Search']]);
    return cells;
  }
  const listWidth = compact ? w : Math.min(39, Math.floor(w * 0.39));
  const editing = state.field >= 0;
  const showCard = !compact || editing;
  if (!compact) for (let y = top; y <= bottom; y++) put(x + listWidth + 1, y, '│', line);
  if (showCard)
    card(
      state,
      item,
      screen,
      compact ? x : x + listWidth + 4,
      compact ? w : w - listWidth - 4,
      top,
      bottom,
      clock,
      color,
    );
  if (!compact || !editing) {
    const limit = bottom - (compact ? 2 : 0);
    const count = limit - top + 1;
    const step = count >= list.length * 3 ? 3 : count >= list.length * 2 ? 2 : 1;
    const visible = Math.floor(count / step);
    const start = Math.max(
      0,
      Math.min(list.length - visible, state.index - Math.floor(visible / 2)),
    );
    list.slice(start, start + visible).forEach((entry, i) => {
      const active = entry === item,
        row = top + step * i;
      const bg = active ? slate : ink;
      const mark = entry.star ? '★' : ({ ready: '●', build: '◐', setup: '○' }[entry.action.state] ?? '');
      put(x, row, ' '.repeat(listWidth), dim, bg);
      put(x, row, active ? '▌›' : '  ', amber, bg, true);
      put(x + 3, row, entry.title, active ? white : dim, bg, active, listWidth - 6);
      put(x + listWidth - 2, row, mark, entry.star || entry.action.state !== 'ready' ? amber : mint, bg);
      if (step > 1) {
        put(
          x,
          row + 1,
          `${active ? '▌' : ' '}  ${entry.subtitle}`.padEnd(listWidth),
          active ? amber : quiet,
          bg,
          false,
          listWidth,
        );
      }
    });
    if (!compact && list.length * step <= count - 6 && state.search === null && state.group === 0) {
      put(x, limit - 4, '─'.repeat(listWidth), line);
      put(x + 1, limit - 2, '●  Ready', mint);
      put(x + 12, limit - 2, '◐  Not built', amber);
      put(x + 26, limit - 2, '○  Tools', amber);
      put(x + 1, limit, 'I  View launch command', quiet);
    }
    if (list.length > visible) put(x, limit + 1, ` ↑↓ ${state.index + 1} / ${list.length} `, dim);
    if (compact)
      put(
        x,
        bottom,
        item.action.state === 'setup'
          ? 'Needs tools · I for details'
          : Object.values(item.values).map(label).join(' · ') || item.subtitle,
        mint,
        ink,
        false,
        w,
      );
  }
  let keys = [
    ['↑↓', 'Select'],
    ['Tab', Object.keys(item.fields).length ? 'Options' : 'Details'],
    ['?', 'Help'],
    ['Q', 'Quit'],
    ['F', 'Star'],
    ...(color ? [['M', 'Motion']] : []),
    ['I', 'Inspect'],
    ['R', 'Refresh'],
  ];
  if (editing)
    keys = [
      ['←→', 'Change'],
      ['Esc', 'Back'],
      ['↑↓', 'Option'],
      ['X', 'Reset'],
    ];
  else if (state.search !== null)
    keys = [
      ['Esc', 'Back'],
      ['↑↓', 'Select'],
      ['Tab', 'Options'],
    ];
  footer(put, x, w, height - 2, `Enter ${intent(item)}`, keys);
  return cells;
}
