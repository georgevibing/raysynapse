// The button and the download. playback.hpp plays the four tracks, as it does on Windows.
const tracks = ["fire", "embers", "wind", "score"]
const modes = ["Sound off", "Fire + music", "Fire only"]
const states = ["off", "loading", "blocked", "muted", "silent", "playing", "failed"]

export function soundPlayer(host, button, request) {
    let mode = 0, state = "off", paused = true, loading = false, loaded = false, closed = false
    const signal = new AbortController()

    const label = (text = modes[mode]) => {
        const waiting = Boolean(mode && paused && !loading)
        button.querySelector("span").textContent = text
        button.dataset.mode = String(mode)
        button.classList.toggle("waiting", waiting)
        button.classList.toggle("playing", state === "playing" && !loading)
        button.title = (waiting ? "Press Play to hear audio. " : "") + "M · " + modes[(mode + 1) % modes.length]
        button.setAttribute("aria-label", text + (waiting ? ". Press Play to hear audio." : "") +
            " Next mode: " + modes[(mode + 1) % modes.length])
    }
    function update(seconds = 0) {
        if (closed) return
        const now = states[host._soundUpdate(seconds, paused || document.hidden)]
        if (now === "failed") return fail(Error("Cannot play the tracks"))
        if (now === state) return
        state = now
        if (!loading) label()
    }
    function fail(error) {
        if (closed) return
        host._soundClose()
        mode = 0
        state = "off"
        loaded = false
        label("Retry sound")
        console.warn("The fire can continue silently.", error)
    }
    async function cycle() {
        if (closed || loading) return
        mode = (mode + 1) % modes.length
        // Opens the speakers inside the click, before the first network wait.
        host._soundMode(mode)
        if (loaded) return label()
        loading = true
        button.disabled = true
        label("Loading…")
        let problem
        try {
            const files = await Promise.all(tracks.map(async name => {
                const response = await request("audio/" + name + ".mp3")
                if (!response.ok) throw Error("Missing audio layer " + name)
                return new Uint8Array(await response.arrayBuffer())
            }))
            if (closed) return
            for (const [index, file] of files.entries()) {
                const at = host._malloc(file.length)
                host.HEAPU8.set(file, at)
                host._soundFile(index, at, file.length)
                host._free(at)
            }
            loaded = true
        } catch (error) {
            problem = error
        } finally {
            loading = false
            button.disabled = closed
        }
        if (problem) fail(problem)
        else label()
    }
    function close() {
        if (closed) return
        closed = true
        signal.abort()
        host._soundClose()
    }
    label()
    button.disabled = false
    button.addEventListener("click", cycle, {signal: signal.signal})
    document.addEventListener("visibilitychange", () => update(), {signal: signal.signal})
    window.addEventListener("pagehide", event => { if (!event.persisted) close() }, {signal: signal.signal})
    return {
        update, close,
        pause(value) {
            if (paused === value) return
            paused = value
            update()
            label()
        },
        restart: () => { if (!closed) host._soundRestart() },
        // What plays, how loud, and why something does not. For tools and tests.
        inspect: () => JSON.parse(host.UTF8ToString(host._soundState()))
    }
}
