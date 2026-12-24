// Runs web/module.cpp twice: on the browser's audio thread and in a worker that reads files.
// output-web.cpp starts both. No SharedArrayBuffer, so any web host will do.
const start = (bytes) => {
  const imports = { env: { emscripten_notify_memory_growth() {} }, wasi_snapshot_preview1: { proc_exit() {}, fd_write: () => 0, fd_close: () => 0, fd_seek: () => 0 } }
  const { exports } = new WebAssembly.Instance(bytes instanceof WebAssembly.Module ? bytes : new WebAssembly.Module(bytes), imports)
  exports._initialize?.()
  return exports
}

if (typeof registerProcessor === 'function') {
  registerProcessor('raysynapse-sound', class extends AudioWorkletProcessor {
    constructor({ processorOptions: { wasm, voices, sounds, groups, channels } }) {
      super()
      this.mixer = start(wasm)
      this.mixer.open(voices, sounds, groups, sampleRate, 1024, channels)
      this.port.onmessage = ({ data }) => (data.samples ? this.listen(data.samples) : this.exchange(data))
      this.port.postMessage('ready')
    }
    // Commands come in one buffer a frame. It goes back with what happened, so nothing is left to collect.
    exchange(buffer) {
      const words = new Uint32Array(buffer), at = this.mixer.words(words.length)
      new Uint32Array(this.mixer.memory.buffer, at, words.length).set(words)
      const count = words[0]
      new Uint32Array(this.mixer.memory.buffer, at, count + 1).copyWithin(0, 1)
      this.mixer.exchange(count, words.length)
      words.set(new Uint32Array(this.mixer.memory.buffer, at, words.length))
      this.port.postMessage(buffer, [buffer])
    }
    // Samples come from the worker in pieces, so that a long file does not hold up the sound.
    listen(port) {
      let into = 0
      port.onmessage = ({ data }) => {
        if (data.frames) into = this.mixer.reserve(data.bytes)
        if (into && data.piece) new Uint8Array(this.mixer.memory.buffer, into + data.at, data.piece.byteLength).set(new Uint8Array(data.piece))
        if (into && data.last) this.mixer.attach(data.sound, data.version, into, data.last.frames, data.last.channels, data.last.loopStart, data.last.loopEnd, data.last.loudness, data.last.peak)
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
      return true
    }
  })
} else {
  let module, mixer, busy = false
  const files = new Map(), queue = [] // Files are kept, to read them again for a new audio thread.
  const formats = ['WAV', 'Ogg Vorbis', 'MP3']
  const PIECE = 1 << 17
  const read = (file) => { // A copy for each file, because the memory of a module never shrinks.
    let x
    try {
      x = start(module)
      const at = x.input(file.byteLength)
      new Uint8Array(x.memory.buffer, at, file.byteLength).set(new Uint8Array(file))
      const a = x.decode() >> 2, w = new Uint32Array(x.memory.buffer), f = new Float32Array(x.memory.buffer)
      if (w[a]) return { problem: new TextDecoder().decode(new Uint8Array(x.memory.buffer, w[a + 1], w[a])) }
      return {
        samples: x.memory.buffer.slice(w[a + 2], w[a + 2] + w[a + 3]), bytes: w[a + 3], frames: w[a + 4], channels: w[a + 5],
        loopStart: w[a + 6], loopEnd: w[a + 7], rate: w[a + 8], loudness: f[a + 9], peak: f[a + 10], format: formats[w[a + 11]]
      }
    } catch (error) {
      return { problem: `The browser ran out of memory while it was read (${error.message})` }
    }
  }
  // The way to one audio thread. ask() gives true, false when it has no room, or null when it is gone.
  const connect = (port) => {
    let answer = () => {}, gone = false
    port.onmessage = ({ data }) => answer(data)
    return {
      ask: (message, move) => gone ? null : new Promise((resolve) => { answer = resolve, port.postMessage(message, move) }),
      leave() { gone = true, answer(null), port.close() }
    }
  }
  const work = async () => {
    if (busy) return
    busy = true
    while (queue.length) {
      const job = queue.shift(), { sound, version } = job
      if (files.get(sound)?.version !== version) continue // Unloaded since.
      const about = job.about ?? read(files.get(sound).file)
      const { samples, ...rest } = about
      if (!job.told) postMessage({ sound, version, ...rest })
      if (about.problem) {
        files.delete(sound)
        continue
      }
      if (!mixer) { // The audio thread is still starting.
        queue.unshift({ sound, version, about, told: true })
        break
      }
      const { ask } = mixer
      let room = await ask({ frames: about.frames, bytes: about.bytes })
      for (let at = 0; room && at < about.bytes; at += PIECE) {
        const piece = samples.slice(at, at + PIECE), last = at + PIECE >= about.bytes && rest
        room = await ask({ at, piece, last, sound, version }, [piece])
      }
      if (room === false) postMessage({ sound, version, problem: 'The browser has no memory left for it' })
    }
    busy = false
  }
  onmessage = ({ data }) => {
    if (data.wasm) module = new WebAssembly.Module(data.wasm)
    if (data.file) files.set(data.sound, data), queue.push({ sound: data.sound, version: data.version })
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
