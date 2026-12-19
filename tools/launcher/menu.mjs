// Menu state and keys. Adapted from the Launchpad of the earlier RaySynapse workspace.
import { groups, selections } from './library.mjs';

export function menu(items, preferences = {}) {
  const state = {
    items,
    group: 0,
    index: 0,
    field: -1,
    search: null,
    modal: null,
    scroll: 0,
    motion: preferences.motion !== false,
    notice: '',
  };
  const stars = Array.isArray(preferences.stars) ? preferences.stars : [];
  for (const item of items) {
    const saved = preferences.options?.[item.id];
    item.values = selections(item, saved);
    item.star = stars.includes(item.id);
    item.action = item.plan(item.values);
  }
  return state;
}

export function preferences(state) {
  return {
    motion: state.motion,
    stars: state.items.filter((item) => item.star).map((item) => item.id),
    options: Object.fromEntries(
      state.items
        .filter((item) => Object.keys(item.fields).length)
        .map((item) => [item.id, item.values]),
    ),
  };
}

export function results(state) {
  if (state.search === null)
    return state.items.filter((item) =>
      state.group === groups.length ? item.star : item.group === state.group,
    );
  const words = state.search.toLowerCase().trim().split(/\s+/);
  return state.items.filter((item) => {
    const text =
      `${item.id} ${item.title} ${item.subtitle} ${groups[item.group]} ${item.detail}`.toLowerCase();
    return words.every((word) => text.includes(word));
  });
}

export function selected(state) {
  return results(state)[state.index];
}

function selectGroup(state, index) {
  Object.assign(state, { group: index, index: 0, field: -1, search: null });
}

function cycle(index, delta, length) {
  return length ? (index + delta + length) % length : 0;
}

export function intent(item) {
  if (!item) return 'Search';
  const { state, verb } = item.action;
  if (state === 'setup') return 'View setup';
  return verb ?? (state === 'build' ? 'Build & play' : 'Play');
}

// Key handling returns effects. No keystroke can turn search text into a shell command.
export function navigate(state, key) {
  const list = results(state);
  const item = list[state.index];
  const fields = Object.keys(item?.fields ?? {});
  const name = key.name;
  if (key.meta && name === 'return') return;
  state.notice = '';
  if (key.ctrl && name === 'c') return 'quit';
  if (state.modal) {
    if (name === 'up' || name === 'down')
      state.scroll = Math.max(0, state.scroll + (name === 'up' ? -1 : 1));
    else if (name === 'return' && state.modal === 'confirm') {
      state.modal = null;
      return 'run';
    } else if (['return', 'escape', 'q', 'backspace'].includes(name) || key.sequence === '?')
      state.modal = null;
    return;
  }
  if (state.field >= 0) {
    if (name === 'escape' || name === 'backspace') state.field = -1;
    else if (name === 'up' || name === 'down')
      state.field = cycle(state.field, name === 'up' ? -1 : 1, fields.length);
    else if (['left', 'right', 'space'].includes(name)) {
      const field = fields[state.field],
        choices = item.fields[field];
      item.values[field] =
        choices[
          cycle(choices.indexOf(item.values[field]), name === 'left' ? -1 : 1, choices.length)
        ];
      item.action = item.plan(item.values);
      return 'save';
    } else if (name === 'tab')
      state.field = cycle(state.field + 1, key.shift ? -1 : 1, fields.length + 1) - 1;
    else if (name !== 'return' && name !== 'x' && name !== 'q' && key.sequence !== '?') return;
    if (['escape', 'backspace', 'tab', 'up', 'down'].includes(name)) return;
  } else if (state.search !== null) {
    if (name === 'escape') return selectGroup(state, state.group);
    if (name === 'backspace' || (key.ctrl && name === 'u')) {
      state.search = key.ctrl ? '' : state.search.slice(0, -1);
      state.index = 0;
      return;
    }
    if (!key.ctrl && !key.meta && /^[ -~]$/.test(key.sequence)) {
      if (state.search.length < 48) state.search += key.sequence;
      state.index = 0;
      return;
    }
  }
  if (name === 'escape' && state.group === groups.length && !item) return selectGroup(state, 0);
  if (name === 'q' || name === 'escape') return 'quit';
  if (key.sequence === '?') {
    state.modal = 'help';
    state.scroll = 0;
  } else if (key.sequence === '/' || (key.ctrl && name === 'k')) {
    state.search = '';
    state.index = 0;
  } else if (/^[1-3]$/.test(name)) selectGroup(state, Number(name) - 1);
  else if (name === 'left' || name === 'right')
    selectGroup(state, cycle(state.group, name === 'left' ? -1 : 1, groups.length + 1));
  else if (['up', 'down', 'j', 'k'].includes(name))
    state.index = cycle(state.index, name === 'up' || name === 'k' ? -1 : 1, list.length);
  else if (name === 'home' || name === 'end')
    state.index = name === 'home' ? 0 : Math.max(0, list.length - 1);
  else if (name === 'm') {
    state.motion = !state.motion;
    state.notice = state.motion ? 'Motion on' : 'Motion paused';
    return 'save';
  } else if (name === 'r') return 'refresh';
  else if (!item) return;
  else if (name === 'tab') {
    if (fields.length) state.field = key.shift ? fields.length - 1 : 0;
    else {
      state.modal = 'info';
      state.scroll = 0;
    }
  } else if (name === 'x') {
    item.values = selections(item);
    item.action = item.plan(item.values);
    state.notice = 'Defaults restored';
    return 'save';
  } else if (name === 'f') {
    item.star = !item.star;
    if (state.group === groups.length)
      state.index = Math.min(state.index, Math.max(0, list.length - 2));
    return 'save';
  } else if (name === 'i' || name === 'return') {
    item.action = item.plan(item.values);
    state.scroll = 0;
    if (name === 'i' || item.action.state === 'setup') state.modal = 'info';
    else if (item.action.state === 'build' || item.action.confirm)
      state.modal = 'confirm';
    else return 'run';
  }
}
