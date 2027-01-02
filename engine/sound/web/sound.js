// Runs web/module.cpp twice: on the audio thread of the browser and in a worker that reads files. The worker also runs
// web/mouth.cpp when the game asks for mouth shapes. output-web.cpp starts both. No SharedArrayBuffer, so no
// cross-origin isolation headers are needed.
const WANT = 7, PIECE = 1 << 17 // Words of a core::Want, and bytes in one message.
const start = (bytes) => {
  const imports = { env: { emscripten_notify_memory_growth() {} }, wasi_snapshot_preview1: { proc_exit() {}, fd_write: () => 0, fd_close: () => 0, fd_seek: () => 0 } }
  const { exports } = new WebAssembly.Instance(bytes instanceof WebAssembly.Module ? bytes : new WebAssembly.Module(bytes), imports)
  exports._initialize?.()
  return exports
}

if (typeof registerProcessor === 'function') {
  registerProcessor('raysynapse-sound', class extends AudioWorkletProcessor {
    constructor({ processorOptions: { wasm, voices, sounds, streams, channels } }) {
      super()
      this.mixer = start(wasm)
      this.mixer.open(voices, sounds, streams, sampleRate, channels)
      this.port.onmessage = ({ data }) => (data.samples ? this.listen(data.samples) : this.exchange(data))
      this.spare = [] // Buffers of pieces, returned and reused.
      this.port.postMessage('ready')
    }
    // One buffer of commands for each frame. It returns with the report, which avoids garbage.
    exchange(buffer) {
      const words = new Uint32Array(buffer), at = this.mixer.words(words.length)
      new Uint32Array(this.mixer.memory.buffer, at, words.length).set(words)
      const count = words[0]
      new Uint32Array(this.mixer.memory.buffer, at, count + 1).copyWithin(0, 1)
      this.mixer.exchange(count, words.length)
      words.set(new Uint32Array(this.mixer.memory.buffer, at, words.length))
      this.port.postMessage(buffer, [buffer])
    }
    // Samples arrive in pieces, so that a long file does not block the audio thread.
    listen(port) {
      let into = 0
      this.worker = port
      port.onmessage = ({ data }) => {
        if (data.want) { // A piece of a streamed file.
          new Uint32Array(this.mixer.memory.buffer, this.mixer.arrived(), WANT).set(data.want)
          new Uint8Array(this.mixer.memory.buffer, this.mixer.place(0), data.samples.byteLength).set(new Uint8Array(data.samples))
          this.mixer.have()
          return this.spare.push(data.samples)
        }
        if (data.frames) into = this.mixer.reserve(data.bytes)
        if (into && data.piece) new Uint8Array(this.mixer.memory.buffer, into + data.at, data.piece.byteLength).set(new Uint8Array(data.piece))
        if (into && data.last && !this.mixer.attach(data.sound, data.version, into, data.last.frames, data.last.channels, data.last.loopStart, data.last.loopEnd, data.last.loudness, data.last.peak, data.last.head)) into = 0
        port.postMessage(into !== 0)
      }
    }
    process(_, [out]) {
      const frames = out[0].length, at = this.mixer.pull(frames), { buffer } = this.mixer.memory
      if (this.buffer !== buffer || this.frames !== frames || this.at !== at) {
        this.buffer = buffer, this.frames = frames, this.at = at
        this.speakers = out.map((_, i) => new Float32Array(buffer, at + i * frames * 4, frames))
      }
      for (let i = 0; i < out.length; ++i) out[i].set(this.speakers[i])
      for (let count; this.worker && (count = this.mixer.wants());) {
        const spare = this.spare.splice(0)
        this.worker.postMessage({ wants: this.mixer.memory.buffer.slice(this.mixer.wanted(), this.mixer.wanted() + count * WANT * 4), spare }, spare)
      }
      return true
    }
  })
} else {
  let module, mouth, mixer, busy = false
  const files = new Map(), queue = [] // Files are kept and read again for a new audio thread.
  const formats = ['WAV', 'Ogg Vorbis', 'MP3']
  // Handles messages between two steps, so that streams are served while files load.
  const { port1, port2 } = new MessageChannel()
  const waiting = []
  port1.onmessage = () => waiting.shift()()
  const pause = () => new Promise((resolve) => { waiting.push(resolve), port2.postMessage(0) })
  const open = async (entry) => { // An instance for each file, because the memory of a module never shrinks.
    const x = start(module), at = x.input(entry.file.byteLength)
    new Uint8Array(x.memory.buffer, at, entry.file.byteLength).set(new Uint8Array(entry.file))
    x.read(entry.whole, entry.most)
    while (x.step()) await pause()
    return x
  }
  // Mouth shapes of a file, in parts. A streamed file is open already, and any other is read once more.
  const talks = []
  let hearing = false
  const hear = async () => {
    if (hearing) return
    hearing = true
    while (talks.length) {
      const { sound, version } = talks.shift(), entry = files.get(sound)
      if (entry?.version !== version) continue
      try {
        const x = entry.open ?? await open(entry), reader = start(mouth)
        for (let first = 0, more = 1; more && files.get(sound) === entry;) {
          const from = x.mono() >> 2, part = new Uint32Array(x.memory.buffer, from * 4, 3), into = reader.place(part[0])
          more = part[2]
          new Float32Array(reader.memory.buffer, into, part[0]).set(new Float32Array(x.memory.buffer, part[1], part[0]))
          const at = reader.read(!more) >> 2, [bytes, shapes] = new Uint32Array(reader.memory.buffer, at * 4, 2)
          if (bytes) postMessage({ sound, version, first, shapes: reader.memory.buffer.slice(shapes, shapes + bytes) })
          first += bytes / 15
          await pause()
        }
      } catch { } // Out of memory. The mouth stays closed.
    }
    hearing = false
  }
  const read = async (entry) => {
    try {
      entry.open ??= await open(entry)
      const x = entry.open, a = x.about() >> 2, w = new Uint32Array(x.memory.buffer), f = new Float32Array(x.memory.buffer), head = w[a + 12]
      if (w[a]) return { problem: new TextDecoder().decode(new Uint8Array(x.memory.buffer, w[a + 1], w[a])) }
      if (head) entry.file = null // A streamed file stays open and has a copy of its own.
      else entry.open = null
      return {
        samples: x.memory.buffer.slice(w[a + 2], w[a + 2] + w[a + 3]), size: w[a + 3], frames: w[a + 4], channels: w[a + 5],
        loopStart: w[a + 6], loopEnd: w[a + 7], rate: w[a + 8], loudness: f[a + 9], peak: f[a + 10], format: formats[w[a + 11]], head, bytes: w[a + 13]
      }
    } catch (error) {
      return { problem: `The browser ran out of memory while it read the file (${error.message})` }
    }
  }
  // Connection to one audio thread. ask() returns true, false when its queue is full, or null when it is closed.
  const connect = (port) => {
    let answer = () => {}, gone = false
    const spare = [], last = [] // last: the file that each stream read from.
    const serve = (want) => {
      const [sound, version, frame, loop, stream] = want, entry = files.get(sound)
      if (entry?.version !== version || !entry.open) return
      if (last[stream] && last[stream] !== entry) last[stream].open?.leave(stream)
      last[stream] = entry
      const at = entry.open.piece(stream, frame, loop), samples = spare.pop() ?? new ArrayBuffer(8192 * 4)
      new Uint8Array(samples).set(new Uint8Array(entry.open.memory.buffer, at, 8192 * 4))
      port.postMessage({ want, samples }, [samples])
    }
    port.onmessage = ({ data }) => {
      if (!data.wants) return answer(data)
      spare.push(...data.spare)
      const words = new Uint32Array(data.wants)
      for (let i = 0; i < words.length; i += WANT) serve(words.slice(i, i + WANT))
    }
    return {
      ask: (message, move) => gone ? null : new Promise((resolve) => { answer = resolve, port.postMessage(message, move) }),
      leave() { gone = true, answer(null), port.close() }
    }
  }
  const work = async () => {
    if (busy) return
    busy = true
    while (queue.length) {
      const job = queue.shift(), { sound, version } = job, entry = files.get(sound)
      if (entry?.version !== version) continue // Unloaded in the meantime.
      const about = job.about ?? await read(entry)
      const { samples, ...rest } = about
      if (!job.told) postMessage({ sound, version, ...rest })
      if (about.problem) {
        if (files.get(sound) === entry) files.delete(sound)
        continue
      }
      if (!mixer) { // The audio thread is still starting.
        queue.unshift({ sound, version, about, told: true })
        break
      }
      const { ask } = mixer
      let room = await ask({ frames: about.frames, bytes: about.size })
      for (let at = 0; room && at < about.size; at += PIECE) {
        const piece = samples.slice(at, at + PIECE), last = at + PIECE >= about.size && rest
        room = await ask({ at, piece, last, sound, version }, [piece])
      }
      if (room === false) postMessage({ sound, version, problem: 'The browser does not have enough memory for the samples of this file' })
    }
    busy = false
  }
  onmessage = ({ data }) => {
    if (data.wasm) module = new WebAssembly.Module(data.wasm)
    if (data.mouth) mouth = new WebAssembly.Module(data.mouth)
    if (data.file) files.set(data.sound, data), queue.push({ sound: data.sound, version: data.version })
    if (data.hear !== undefined) return talks.push({ sound: data.hear, version: data.version }), void hear()
    if (data.forget !== undefined && files.get(data.forget)?.version === data.version) files.delete(data.forget)
    if (data.port) {
      mixer?.leave()
      mixer = connect(data.port)
      if (data.again) {
        const told = new Set(queue.filter((job) => !job.told).map((job) => job.sound))
        queue.length = 0
        for (const { sound, version } of files.values()) queue.push({ sound, version, told: !told.has(sound) })
      }
    }
    work()
  }
}
