// Night Shift keyboard and mouse mapping. DOM free so Node can test it.
// Codes are KeyboardEvent.code values, i.e. physical key positions.

// Bit layout shared with stepGame in main.cpp. Zoom is held. All other bits are edges.
export const BUTTONS = Object.freeze({
    interact: 1, flashlight: 2, spawn: 4, remove: 8, fly: 16, reset: 32, split: 64, weather: 128,
    scaleLow: 256, scaleNative: 512, scaleHigh: 1024, scaleReset: 2048, zoom: 4096, portrait: 8192,
    freeze: 16384, stats: 32768, keep: 1 << 16, grade: 1 << 17, layers: 1 << 18
})

// Keep the camera and HUD at the same aspect ratio, even across several displays.
// Apply the pixel budget *after* rounding too, as in scaledTarget.
export function sizedCanvas(width, height, limit) {
    const pixels = 3840 * 2160
    const scale = Math.min(1, limit / Math.max(1, width, height),
        Math.sqrt(pixels / Math.max(1, width * height)))
    const w = Math.max(16, Math.round(width * scale))
    const h = Math.max(16, Math.round(height * scale))
    return w > h ? [Math.min(w, Math.floor(pixels / h)), h]
        : [w, Math.min(h, Math.floor(pixels / w))]
}

// Match the four Studio controls. Defaults belong to this station, not the renderer.
export const gradeFields = [
    ["exposure", "Exposure EV", -4, 4, 0],
    ["temperature", "Temperature", -1, 1, 0],
    ["contrast", "Contrast", 0.5, 1.8, 1.13],
    ["saturation", "Saturation", 0, 2, 1.07]
]

export function parseGrade(params) {
    if (!gradeFields.some(([key]) => params.has(key))) return null
    return gradeFields.map(([key, label, low, high, initial]) => {
        if (!params.has(key)) return initial
        const values = params.getAll(key)
        const token = values[0]
        const number = Number(token)
        if (values.length !== 1 || !/^[+-]?(?:\d+(?:\.\d*)?|\.\d+)(?:[eE][+-]?\d+)?$/.test(token)
            || !Number.isFinite(number) || number < low || number > high)
            throw new RangeError(label + " needs one value from " + low + " to " + high)
        return number
    })
}

// A share link starts a normal shift, without automation or other launch parameters.
export function gradeURL(source, values) {
    const url = new URL(source)
    url.hash = ""
    url.search = "?pipeline"
    if (values) {
        if (values.length !== gradeFields.length) throw new RangeError("Incomplete grade")
        gradeFields.forEach(([key], i) => url.searchParams.set(key, String(values[i])))
        parseGrade(url.searchParams)
    }
    return url.href
}

const SCALE_MASK = BUTTONS.scaleLow | BUTTONS.scaleNative | BUTTONS.scaleHigh | BUTTONS.scaleReset

export const EDGE_KEYS = Object.freeze({
    KeyE: "interact", KeyF: "flashlight", KeyN: "spawn", KeyX: "remove",
    Backquote: "fly", KeyR: "reset", KeyV: "split", KeyC: "portrait", KeyT: "weather",
    KeyP: "freeze", KeyG: "stats", KeyK: "keep", KeyJ: "grade", KeyI: "layers",
    Digit1: "scaleLow", Digit2: "scaleNative", Digit3: "scaleHigh", Digit0: "scaleReset"
})

export const HELD_KEYS = Object.freeze({KeyZ: "zoom"})

const AXIS_KEYS = ["KeyW", "KeyA", "KeyS", "KeyD", "KeyQ", "Space",
    "ArrowUp", "ArrowDown", "ArrowLeft", "ArrowRight"]

export const HANDLED_KEYS = new Set([...Object.keys(EDGE_KEYS), ...Object.keys(HELD_KEYS), ...AXIS_KEYS])

const LIMIT = Math.PI
const clamp = (value, min, max) => Math.min(max, Math.max(min, value))
const finite = value => Number.isFinite(value) ? value : 0

// mouseSensitivity in radians per CSS pixel, turnRate in radians per second.
export function createInput({mouseSensitivity = 0.0025, turnRate = 1.8} = {}) {
    if (!(mouseSensitivity > 0) || !(turnRate > 0)) throw new RangeError("Use positive look rates")
    const held = new Set()
    let edges = 0, dx = 0, dy = 0
    const axis = (plus, minus) => Number(held.has(plus)) - Number(held.has(minus))
    return {
        // Returns true when the key belongs to the game so the caller can
        // prevent the browser default, such as Space scrolling.
        keyDown(code, repeat = false) {
            if (!HANDLED_KEYS.has(code)) return false
            held.add(code)
            const name = EDGE_KEYS[code]
            if (name && !repeat) {
                const bit = BUTTONS[name]
                if (bit & SCALE_MASK) edges &= ~SCALE_MASK
                edges |= bit
            }
            return true
        },
        keyUp(code) {
            held.delete(code)
            return HANDLED_KEYS.has(code)
        },
        // Pointer movement in CSS pixels, x right and y down.
        look(x, y) {
            dx += finite(x)
            dy += finite(y)
        },
        // Release held keys and pending look, e.g. on blur. Pending presses stay.
        release() {
            held.clear()
            dx = dy = 0
        },
        held: () => [...held],
        // Consume one frame of input. dt in seconds.
        take(dt) {
            const step = clamp(finite(dt), 0, 0.1)
            const yaw = dx * mouseSensitivity + axis("ArrowRight", "ArrowLeft") * turnRate * step
            const pitch = -dy * mouseSensitivity + axis("ArrowUp", "ArrowDown") * turnRate * step
            const buttons = edges | (held.has("KeyZ") ? BUTTONS.zoom : 0)
            const frame = {
                forward: axis("KeyW", "KeyS"),
                right: axis("KeyD", "KeyA"),
                up: axis("Space", "KeyQ"),
                yaw: clamp(yaw, -LIMIT, LIMIT),
                pitch: clamp(pitch, -LIMIT, LIMIT),
                buttons
            }
            edges = 0
            dx = dy = 0
            return frame
        }
    }
}
