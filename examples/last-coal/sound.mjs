// The browser owns playback. The same six C++ mix controls drive Windows
// and the recording. Keep the four compressed tracks off the startup path.
const tracks = ["fire", "embers", "wind", "score"]
const durations = [32, 23, 29, 52]
const modes = ["Sound off", "Fire + music", "Fire only"]

export function soundPlayer(host, button, request) {
    let context, bus, beds, timer, loading = false
    let mode = 0, paused = true, closed = false, running = false
    const signal = new AbortController()

    const label = (text = modes[mode]) => {
        button.querySelector("span").textContent = text
        button.dataset.mode = String(mode)
        button.classList.toggle("waiting", Boolean(mode && paused && !loading))
        button.classList.toggle("playing", Boolean(mode && !paused && !loading && !document.hidden))
        button.title = (mode && paused ? "Press Play to hear audio. " : "") + "M · " + modes[(mode + 1) % modes.length]
        button.setAttribute("aria-label", text + (mode && paused ? ". Press Play to hear audio." : "") +
            " Next mode: " + modes[(mode + 1) % modes.length])
    }
    function dispose() {
        clearTimeout(timer)
        const old = context
        context = bus = beds = null
        running = false
        if (old) void old.close().catch(() => {})
    }
    function fail(error) {
        if (closed) return
        dispose()
        mode = 0
        label("Retry sound")
        console.warn("The fire can continue silently.", error)
    }
    function cue() {
        const at = context.currentTime + .025
        for (const layer of beds) {
            layer.source?.stop(at)
            const source = context.createBufferSource()
            source.buffer = layer.buffer
            source.loop = true
            source.connect(layer.gain)
            source.start(at)
            layer.source = source
        }
    }
    const targets = new WeakMap()
    function steer(param, value, at, seconds) {
        if (targets.get(param) === value) return
        param.setTargetAtTime(value, at, seconds)
        targets.set(param, value)
    }
    function update() {
        if (!beds || !mode || paused || document.hidden) return
        const ptr = host._soundLevels()
        const levels = new Float32Array(host.HEAPU8.buffer, ptr, 6)
        const at = context.currentTime
        for (const [i, layer] of beds.entries()) {
            const level = i === 3 && mode !== 1 ? 0 : levels[i]
            steer(layer.gain.gain, level, at, i === 3 ? .075 : .03)
            if (layer.filter) {
                steer(layer.filter.frequency, levels[5], at, .035)
                steer(layer.pan.pan, levels[4], at, .025)
            }
        }
    }
    function sync() {
        if (!beds) return
        label()
        const awake = Boolean(mode && !paused && !document.hidden)
        update()
        if (running === awake) return
        running = awake
        clearTimeout(timer)
        const ctx = context
        const at = ctx.currentTime
        bus.gain.cancelAndHoldAtTime(at)
        if (running) {
            ctx.resume().catch(fail)
            bus.gain.setTargetAtTime(.94, at, .025)
        } else {
            bus.gain.setTargetAtTime(0, at, .009)
            timer = setTimeout(() => {
                if (ctx === context && !running) ctx.suspend().catch(fail)
            }, 85)
        }
    }
    async function cycle() {
        if (closed || loading) return
        mode = (mode + 1) % modes.length
        if (context) {
            sync()
            return
        }
        try {
            loading = true
            button.disabled = true
            label("Loading…")
            // Unlock from this user gesture before the first network await.
            const ctx = context = new AudioContext({sampleRate: 48000})
            const output = bus = ctx.createGain()
            output.gain.value = 0
            output.connect(ctx.destination)
            await ctx.resume()
            if (closed) return
            const buffers = await Promise.all(tracks.map(async (name, index) => {
                const response = await request("audio/" + name + ".mp3")
                if (!response.ok) throw Error("Missing audio layer " + name)
                const buffer = await ctx.decodeAudioData(await response.arrayBuffer())
                if (buffer.numberOfChannels !== 2 || buffer.duration !== durations[index])
                    throw Error("Check channel count and loop length of " + name)
                return buffer
            }))
            if (closed) return
            beds = buffers.map((buffer, i) => {
                const gain = ctx.createGain()
                gain.gain.value = 0
                if (i >= 2) {
                    gain.connect(output)
                    return {gain, buffer}
                }
                const filter = ctx.createBiquadFilter()
                filter.type = "lowpass"
                filter.Q.value = -3
                const pan = ctx.createStereoPanner()
                gain.connect(filter).connect(pan).connect(output)
                return {gain, buffer, filter, pan}
            })
            loading = false
            cue()
            running = true
            output.gain.setTargetAtTime(.94, ctx.currentTime + .025, .025)
            sync()
        } catch (error) {
            fail(error)
        } finally {
            loading = false
            button.disabled = closed
        }
    }
    function close() {
        closed = true
        signal.abort()
        dispose()
    }
    label()
    button.disabled = false
    button.addEventListener("click", cycle, {signal: signal.signal})
    document.addEventListener("visibilitychange", sync, {signal: signal.signal})
    window.addEventListener("pagehide", event => { if (!event.persisted) close() }, {signal: signal.signal})
    return {
        update, close,
        pause(value) {
            if (paused === value) return
            paused = value
            sync()
        },
        restart() {
            if (!beds) return
            const at = context.currentTime
            bus.gain.cancelAndHoldAtTime(at)
            bus.gain.linearRampToValueAtTime(0, at + .024)
            cue()
            if (running) bus.gain.setTargetAtTime(.94, at + .025, .025)
        }
    }
}
