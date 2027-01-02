// Generates the three sounds of the starter procedurally. Run it again after a change:
//   node examples/starter/sounds.mjs
// No recording is used. The files are project work under the repository's licence.
import { writeFileSync, mkdirSync } from 'node:fs'
import { join, dirname } from 'node:path'
import { fileURLToPath } from 'node:url'

const RATE = 24000, TAU = 2 * Math.PI
const folder = join(dirname(fileURLToPath(import.meta.url)), 'template/sounds')

function noise(seed) { // Deterministic pseudo-random values for a seed.
  let state = seed
  return () => {
    state = (Math.imul(state, 1664525) + 1013904223) >>> 0
    return state / 2147483648 - 1
  }
}
function wav(samples) {
  const out = Buffer.alloc(44 + samples.length * 2)
  out.write('RIFF', 0), out.writeUInt32LE(36 + samples.length * 2, 4), out.write('WAVEfmt ', 8), out.writeUInt32LE(16, 16)
  out.writeUInt16LE(1, 20), out.writeUInt16LE(1, 22), out.writeUInt32LE(RATE, 24), out.writeUInt32LE(RATE * 2, 28)
  out.writeUInt16LE(2, 32), out.writeUInt16LE(16, 34), out.write('data', 36), out.writeUInt32LE(samples.length * 2, 40)
  samples.forEach((x, i) => out.writeInt16LE(Math.round(Math.max(-1, Math.min(1, x)) * 32767), 44 + i * 2))
  return out
}
const make = (seconds, sample) => Array.from({ length: Math.round(seconds * RATE) }, (_, i) => sample(i / RATE, i))

export const sounds = {
  // A small electric motor on wheels. Every partial has a whole number of periods in the loop, so it
  // repeats seamlessly. The game changes pitch and volume with the speed.
  'motor.wav': () => {
    const random = noise(7), raw = make(1, random), count = raw.length
    let rumble = 0
    const floor = [] // Rolling noise: low-pass noise, filtered circularly so that the loop has no seam.
    for (let turn = 0; turn < 2; ++turn) for (let i = 0; i < count; ++i) floor[i] = rumble += (raw[i] - rumble) * 0.07
    return make(1, (t, i) => {
      const wobble = 0.06 * Math.sin(TAU * 7 * t) + 0.04 * Math.sin(TAU * 11 * t)
      let hum = 0
      for (let k = 1; k <= 9; ++k) hum += Math.sin(TAU * 98 * k * t + wobble * k + k * k) / k ** 1.35
      const gears = Math.sin(TAU * 1274 * t + 2 * wobble) * (0.6 + 0.4 * Math.sin(TAU * 49 * t))
      return 0.17 * hum + 0.022 * gears + 0.55 * floor[i]
    })
  },
  // Copy placed: a soft rising pop with a short decay.
  'copy.wav': () => make(0.4, (t) => {
    const pitch = 260 * t + 420 * (t - Math.exp(-30 * t) / -30 - 1 / 30)
    const ring = Math.sin(TAU * 1318.5 * t) * Math.exp(-16 * t) * 0.16 + Math.sin(TAU * 1975.5 * t) * Math.exp(-22 * t) * 0.08
    return Math.min(1, t * 400) * (0.55 * Math.sin(TAU * pitch) * Math.exp(-13 * t) + ring) * Math.min(1, (0.4 - t) * 50)
  }),
  // Look changed: a light tick. The game raises its pitch with each look.
  'look.wav': () => {
    const random = noise(3)
    return make(0.12, (t) => Math.min(1, t * 900) * (0.4 * Math.sin(TAU * 784 * t) * Math.exp(-45 * t) + 0.12 * random() * Math.exp(-260 * t)) * Math.min(1, (0.12 - t) * 80))
  }
}

if (process.argv[1] === fileURLToPath(import.meta.url)) {
  mkdirSync(folder, { recursive: true })
  for (const [name, samples] of Object.entries(sounds)) writeFileSync(join(folder, name), wav(samples()))
}
export { wav, folder }
