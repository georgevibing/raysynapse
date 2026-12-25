// Makes the sounds of Sound Walk from numbers. The build runs it:
//   node examples/sound-walk/sounds.mjs <folder>
// No recording is used here. The fire and the radio are the CC0 recordings of The Last Coal.
import { mkdirSync, writeFileSync } from 'node:fs'
import { dirname, join, resolve } from 'node:path'
import { wav } from '../starter/sounds.mjs'

const RATE = 24000, TAU = 2 * Math.PI
const noise = (seed) => () => (seed = (Math.imul(seed, 1664525) + 1013904223) >>> 0) / 2147483648 - 1
const make = (seconds, sample) => Array.from({ length: Math.round(seconds * RATE) }, (_, i) => sample(i / RATE, i))
const scaled = (samples, top) => {
  const peak = samples.reduce((most, x) => Math.max(most, Math.abs(x)), 1e-9)
  return samples.map((x) => x / peak * top)
}
// Noise between two tones that repeats without a gap: the filter runs around the loop twice.
function band(seconds, seed, low, high) {
  const random = noise(seed), raw = make(seconds, random), out = []
  const a = 1 - Math.exp(-TAU * high / RATE), b = 1 - Math.exp(-TAU * low / RATE)
  let top = 0, bottom = 0
  for (let turn = 0; turn < 2; ++turn) raw.forEach((x, i) => { top += (x - top) * a, bottom += (top - bottom) * b, out[i] = top - bottom })
  return out
}
const ring = (seed, tones, fall, click) => () => {
  const random = noise(seed)
  return make(0.25, (t) => Math.min(1, t * 2000) * Math.min(1, (0.25 - t) * 60) *
    (tones.reduce((sum, tone, k) => sum + Math.sin(TAU * tone * t) * Math.exp(-fall * (1 + k * 0.4) * t) / (k + 1), 0) * 0.4 + click * random() * Math.exp(-300 * t)))
}
const drip = (from, to) => () => make(0.18, (t) => Math.min(1, t * 700) * 0.6 * Math.exp(-28 * t) * Math.sin(TAU * (from * t + (to - from) * t * t / 0.36)) * Math.min(1, (0.18 - t) * 80))
const spark = (seed, tone) => () => {
  const random = noise(seed)
  return make(0.3, (t) => Math.min(1, t * 3000) * Math.min(1, (0.3 - t) * 40) * (0.5 * random() * Math.exp(-40 * t) + 0.35 * Math.sin(TAU * (tone * t - tone * 0.8 * t * t)) * Math.exp(-14 * t)))
}
// Every tone turns a whole number of times in the second.
const rotor = (tone, bright) => () => scaled(make(1, (t) => {
  let sum = 0
  for (let k = 1; k <= 24; ++k) sum += Math.sin(TAU * tone * k * t + k * k * 0.7) * bright ** k * (1 + 0.5 * Math.sin(TAU * 13 * t + k))
  return sum
}), 0.6)

// Four bars at 120 beats a minute. A note that is still ringing at the end goes on at the start.
const BEAT = RATE / 2, SONG = 16 * BEAT
const song = (write, top) => () => {
  const out = new Array(SONG).fill(0)
  write((beat, seconds, sample) => {
    const from = Math.round(beat * BEAT)
    for (let i = 0; i < seconds * RATE; ++i) out[(from + i) % SONG] += sample(i / RATE)
  })
  return scaled(out, top)
}
const key = (n) => 440 * 2 ** (n / 12)
const chords = [[-24, -12, -9, -5], [-28, -16, -12, -9], [-21, -9, -5, -2], [-26, -14, -10, -7]] // A minor, F, C, G.
const soft = (tone, t) => Math.sin(TAU * tone * t) + 0.35 * Math.sin(TAU * tone * 2 * t) + 0.12 * Math.sin(TAU * tone * 3 * t)
const kick = (t) => 1.1 * Math.sin(TAU * (48 * t - 4.5 * Math.exp(-28 * t))) * Math.exp(-9 * t) * Math.min(1, t * 900)
const hiss = (seed, fall) => { const random = noise(seed); let last = 0; return (t) => { const x = random(), y = x - last; last = x; return 0.18 * y * Math.exp(-fall * t) } }
const beatOfDrums = (note, busy) => {
  for (let beat = 0; beat < 16; beat += busy ? 1 : 2) note(beat, 0.5, kick)
  for (let half = 0; half < 32; ++half) if (busy || half % 2) note(half / 2, 0.12, hiss(50 + half, 45))
  for (let beat = 1; beat < 16; beat += 2) note(beat, 0.3, hiss(90 + beat, 16)), note(beat, 0.2, (t) => 0.3 * Math.sin(TAU * 185 * t) * Math.exp(-25 * t))
}

export const sounds = {
  'roll/grass': () => scaled(band(2, 11, 60, 420), 0.5),
  'roll/stone': () => scaled(band(2, 12, 180, 2600), 0.5),
  'roll/wood': () => { const low = band(2, 13, 70, 260), high = band(2, 14, 500, 1500); return scaled(low.map((x, i) => x + 0.35 * high[i]), 0.5) },
  'stone/clack1': ring(1, [1180, 2210, 3420], 60, 0.5), 'stone/clack2': ring(2, [1090, 2080, 3610], 66, 0.45),
  'stone/clack3': ring(3, [1260, 2330, 3180], 58, 0.55), 'stone/clack4': ring(4, [1140, 1990, 3890], 70, 0.5),
  'wood/clack1': ring(5, [210, 540, 910], 34, 0.25), 'wood/clack2': ring(6, [196, 590, 840], 38, 0.2),
  'wood/clack3': ring(7, [228, 510, 990], 32, 0.3), 'wood/clack4': ring(8, [204, 560, 870], 36, 0.25),
  'drip1': drip(1100, 2100), 'drip2': drip(1350, 2500), 'drip3': drip(950, 1750),
  'spark1': spark(21, 2100), 'spark2': spark(22, 1700), 'spark3': spark(23, 2500),
  'clap': () => { const random = noise(31); return make(0.2, (t) => 0.8 * random() * (Math.exp(-90 * t) + 0.5 * Math.exp(-70 * Math.abs(t - 0.012)) * (t > 0.012)) * Math.min(1, (0.2 - t) * 50)) },
  'drone-low': rotor(82, 0.72), 'drone-high': rotor(164, 0.84),
  'beacon': () => make(2, (t) => 0.35 * (Math.sin(TAU * 110 * t) + 0.5 * Math.sin(TAU * 165 * t)) * (0.55 + 0.45 * Math.sin(TAU * 1.5 * t))),
  // A small robot talks: a buzz through two bands that move with each syllable. Nobody's voice.
  'message': () => {
    const vowels = [[730, 1090], [270, 2290], [300, 870], [530, 1840], [660, 1720], [440, 1020]], order = [3, 0, 1, 4, 2, 0, 5, 1, 3, 0]
    const state = [[0, 0], [0, 0]], random = noise(41)
    let phase = 0
    return scaled(make(2.8, (t) => {
      const at = Math.min(t / 0.27, order.length - 0.001), n = Math.floor(at), part = at - n
      const open = Math.min(1, part * 9) * Math.min(1, (1 - part) * 5) * (t < 2.7 ? 1 : 0)
      phase += (165 + 35 * Math.sin(n * 2.4) - 25 * part) / RATE
      const buzz = (2 * (phase % 1) - 1) * open + 0.25 * random() * Math.exp(-40 * part)
      return vowels[order[n]].reduce((sum, tone, k) => { // Two resonators.
        const r = Math.exp(-Math.PI * 90 / RATE), s = state[k], y = buzz + 2 * r * Math.cos(TAU * tone / RATE) * s[0] - r * r * s[1]
        s[1] = s[0], s[0] = y
        return sum + y * (k ? 0.6 : 1)
      }, 0)
    }), 0.8)
  },
  'music/pad': song((note) => chords.forEach((chord, bar) => chord.forEach((n) => note(bar * 4, 2.6, (t) =>
    soft(key(n), t) * Math.min(1, t * 2.2) * Math.min(1, (2.6 - t) * 1.6)))), 0.5),
  'music/plucks': song((note) => chords.forEach((chord, bar) => { for (let i = 0; i < 8; ++i) note(bar * 4 + i / 2, 0.7, (t) => soft(key(chord[1 + i * 2 % 3] + 12), t) * Math.exp(-7 * t) * Math.min(1, t * 500)) }), 0.4),
  'music/drums': song((note) => beatOfDrums(note, false), 0.6),
  'music/fight': song((note) => {
    beatOfDrums(note, true)
    chords.forEach((chord, bar) => { for (let i = 0; i < 16; ++i) note(bar * 4 + i / 4, 0.16, (t) => 0.55 * Math.tanh(3 * Math.sin(TAU * key(chord[0] + (i % 8 === 6 ? 3 : 0)) * t)) * Math.exp(-9 * t) * Math.min(1, t * 700)) })
  }, 0.7)
}

if (process.argv[1] && resolve(process.argv[1]) === import.meta.filename) {
  const folder = process.argv[2]
  if (!folder) throw Error('Name the folder for the sounds, or --list for their names')
  if (folder === '--list') console.log(Object.keys(sounds).join(';')) // Read by CMakeLists.txt.
  else for (const [name, samples] of Object.entries(sounds)) {
    const file = join(folder, name + '.wav')
    mkdirSync(dirname(file), { recursive: true })
    writeFileSync(file, wav(samples()))
  }
}
