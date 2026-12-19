import assert from "node:assert/strict"
import {spawnSync} from "node:child_process"
import {fileURLToPath} from "node:url"
import {test} from "node:test"
import {gzipSync} from "node:zlib"
import {decodePackage, maxStationBytes} from "./station.mjs"
import {BUTTONS, EDGE_KEYS, HANDLED_KEYS, HELD_KEYS, createInput, gradeURL, parseGrade, sizedCanvas} from "./input.mjs"

test("fit the viewport uniformly within the canvas area and both device axes", () => {
    for (const [w, h] of [[3840, 2160], [5120, 1440], [1279, 719]]) {
        assert.deepEqual(sizedCanvas(w, h, 8192), [w, h])
    }
    assert.deepEqual(sizedCanvas(10240, 720, 8192), [8192, 576])
    assert.deepEqual(sizedCanvas(720, 10240, 4096), [288, 4096])
    assert.deepEqual(sizedCanvas(0, 1, 8192), [16, 16])
    for (const [w, h] of [[4032.5, 2269], [2880, 5123], [10560, 1624]]) {
        const [u, v] = sizedCanvas(w, h, 8192)
        assert.ok(u * v <= 3840 * 2160)
        assert.ok(Math.abs(u * h - v * w) <= 2 * Math.max(w, h))
    }
})

test("the web station accepts gzip and raw packs, and rejects corrupt or oversized bodies", async () => {
    const original = Uint8Array.from({length: 73051}, (_, i) => (i * 13) & 255)
    const packed = Uint8Array.from(gzipSync(original))
    assert.equal(await decodePackage(original.buffer), original.buffer)
    assert.deepEqual(new Uint8Array(await decodePackage(packed.buffer)), original)
    await assert.rejects(decodePackage(packed.slice(0, 10).buffer), RangeError)
    packed[packed.length - 8] ^= 1
    await assert.rejects(decodePackage(packed.buffer))
    new DataView(packed.buffer).setUint32(packed.length - 4, maxStationBytes + 1, true)
    await assert.rejects(decodePackage(packed.buffer), /expanded/)
})

test("a grade is optional, bounded and preserved across a clean link", () => {
    const read = query => parseGrade(new URLSearchParams(query))
    assert.equal(read("pipeline"), null)
    assert.deepEqual(read("temperature=-.25"), [0, -0.25, 1.13, 1.07])
    const values = read("temperature=1&exposure=-4&contrast=1.8&saturation=0")
    assert.deepEqual(values, [-4, 1, 1.8, 0])
    const shared = new URL(gradeURL("https://example.org/game/?forward&smoke=1#test", values))
    assert.ok(shared.searchParams.has("pipeline"))
    assert.deepEqual(parseGrade(shared.searchParams), values)
    assert.doesNotMatch(shared.href, /smoke|forward|#/)
    assert.equal(parseGrade(new URL(gradeURL(shared, null)).searchParams), null)
    for (const q of ["exposure=", "exposure=1&exposure=0", "contrast=0.49", "temperature=1.1",
        "exposure=Infinity", "exposure=0xf", "saturation=2.1", "contrast=1x", "saturation=1e999"])
        assert.throws(() => read(q), RangeError)
    assert.throws(() => gradeURL(shared, [0, 0, 1, NaN]), RangeError)
})

test("J compares the current grade once per press", () => {
    const input = createInput()
    input.keyDown("KeyJ")
    assert.equal(input.take(0).buttons, 1 << 17)
    input.keyDown("KeyJ", true)
    assert.equal(input.take(0).buttons, 0)
})

test("movement keys map to axes in [-1, 1]", () => {
    const input = createInput()
    for (const code of ["KeyW", "KeyD", "Space"]) assert.equal(input.keyDown(code), true)
    assert.deepEqual(input.take(1 / 60), {forward: 1, right: 1, up: 1, yaw: 0, pitch: 0, buttons: 0})
    input.keyDown("KeyS")
    input.keyDown("KeyQ")
    input.keyDown("KeyA")
    const both = input.take(1 / 60)
    assert.equal(both.forward, 0)
    assert.equal(both.right, 0)
    assert.equal(both.up, 0)
    input.keyUp("KeyW")
    input.keyUp("KeyD")
    input.keyUp("Space")
    const back = input.take(1 / 60)
    assert.deepEqual([back.forward, back.right, back.up], [-1, -1, -1])
})

test("edge keys fire once per press and ignore repeats", () => {
    const input = createInput()
    assert.equal(BUTTONS.layers, 1 << 18)
    assert.equal(EDGE_KEYS.KeyI, "layers")
    assert.equal(BUTTONS.portrait, 8192)
    assert.equal(EDGE_KEYS.KeyC, "portrait")
    for (const [code, name] of Object.entries(EDGE_KEYS)) {
        input.keyDown(code)
        input.keyDown(code, true)
        assert.equal(input.take(0.016).buttons, BUTTONS[name], code)
        input.keyDown(code, true)
        assert.equal(input.take(0.016).buttons, 0, code + " repeat")
        input.keyUp(code)
    }
    input.keyDown("KeyE")
    input.keyDown("KeyF")
    assert.equal(input.take(0.016).buttons, BUTTONS.interact | BUTTONS.flashlight)
})

test("presses survive release on blur, held keys do not", () => {
    const input = createInput()
    input.keyDown("KeyW")
    input.keyDown("KeyV")
    input.release()
    const frame = input.take(0.016)
    assert.equal(frame.forward, 0)
    assert.equal(frame.buttons, BUTTONS.split)
})

test("P and G toggle independently without interrupting flight or held zoom", () => {
    assert.equal(BUTTONS.freeze, 16384)
    assert.equal(BUTTONS.stats, 32768)
    assert.equal(EDGE_KEYS.KeyP, "freeze")
    assert.equal(EDGE_KEYS.KeyG, "stats")
    const input = createInput()
    for (const code of ["KeyP", "KeyG", "KeyW", "Space", "KeyZ", "ArrowRight"])
        assert.equal(input.keyDown(code), true)
    const first = input.take(1 / 60)
    assert.equal(first.buttons, BUTTONS.freeze | BUTTONS.stats | BUTTONS.zoom)
    assert.equal(first.forward, 1)
    assert.equal(first.up, 1)
    assert.ok(first.yaw > 0)
    input.keyUp("KeyP")
    input.keyUp("KeyG")
    assert.equal(input.take(1 / 60).buttons, BUTTONS.zoom)
    input.keyDown("KeyG")
    input.keyDown("Backquote")
    assert.equal(input.take(1 / 60).buttons, BUTTONS.stats | BUTTONS.fly | BUTTONS.zoom)
})

test("K retains its high bit alongside split, stats and render scale", () => {
    assert.equal(BUTTONS.keep, 65536)
    assert.equal(EDGE_KEYS.KeyK, "keep")
    const input = createInput()
    for (const code of ["KeyK", "KeyV", "KeyG", "Digit1", "Digit2"])
        assert.equal(input.keyDown(code), true)
    assert.equal(input.take(1 / 60).buttons, BUTTONS.keep | BUTTONS.split | BUTTONS.stats | BUTTONS.scaleNative)
    input.keyDown("KeyK", true)
    assert.equal(input.take(1 / 60).buttons, 0)
})

test("mouse and arrows produce radian deltas positive right and up", () => {
    const input = createInput({mouseSensitivity: 0.01, turnRate: 2})
    input.look(10, -20)
    let frame = input.take(0.05)
    assert.ok(Math.abs(frame.yaw - 0.1) < 1e-12)
    assert.ok(Math.abs(frame.pitch - 0.2) < 1e-12)
    assert.equal(input.take(0.05).yaw, 0)
    input.keyDown("ArrowRight")
    input.keyDown("ArrowUp")
    frame = input.take(0.05)
    assert.ok(Math.abs(frame.yaw - 0.1) < 1e-12)
    assert.ok(Math.abs(frame.pitch - 0.1) < 1e-12)
})

test("non-finite and extreme values stay bounded", () => {
    const input = createInput()
    input.look(Number.NaN, Infinity)
    input.keyDown("ArrowLeft")
    let frame = input.take(Number.NaN)
    assert.equal(frame.yaw, 0)
    assert.equal(frame.pitch, 0)
    input.look(1e9, -1e9)
    frame = input.take(10)
    assert.equal(frame.yaw, Math.PI)
    assert.equal(frame.pitch, Math.PI)
})

test("render scale keys use edge bits and last press before frame wins", () => {
    assert.equal(BUTTONS.scaleLow, 256)
    assert.equal(BUTTONS.scaleNative, 512)
    assert.equal(BUTTONS.scaleHigh, 1024)
    assert.equal(BUTTONS.scaleReset, 2048)
    const input = createInput()
    input.keyDown("Digit1")
    input.keyDown("KeyE")
    input.keyDown("Digit3")
    input.keyDown("Digit2", true)
    assert.equal(input.take(0.016).buttons, BUTTONS.interact | BUTTONS.scaleHigh)
    assert.equal(input.take(0.016).buttons, 0)
    input.keyDown("Digit2")
    input.keyDown("Digit0")
    assert.equal(input.take(0.016).buttons, BUTTONS.scaleReset)
})

test("KeyZ holds zoom bit each frame until released or blurred", () => {
    assert.equal(BUTTONS.zoom, 4096)
    assert.equal(HELD_KEYS.KeyZ, "zoom")
    const input = createInput()
    assert.equal(input.keyDown("KeyZ"), true)
    assert.equal(input.take(0.016).buttons, BUTTONS.zoom)
    assert.equal(input.take(0.016).buttons, BUTTONS.zoom)
    input.keyDown("Digit1")
    assert.equal(input.take(0.016).buttons, BUTTONS.scaleLow | BUTTONS.zoom)
    assert.equal(input.take(0.016).buttons, BUTTONS.zoom)
    assert.equal(input.keyUp("KeyZ"), true)
    assert.equal(input.take(0.016).buttons, 0)
    input.keyDown("KeyZ")
    input.keyDown("Digit3")
    input.release()
    assert.equal(input.take(0.016).buttons, BUTTONS.scaleHigh)
})

test("unrelated keys are left to the browser", () => {
    const input = createInput()
    assert.equal(input.keyDown("KeyU"), false)
    assert.equal(input.keyDown("Tab"), false)
    assert.equal(HANDLED_KEYS.has("Escape"), false)
    assert.equal(input.take(0.016).buttons, 0)
    assert.throws(() => createInput({turnRate: 0}), RangeError)
})

const REVIEW = fileURLToPath(new URL("./review.mjs", import.meta.url))

function runReview(args) {
    const result = spawnSync(process.execPath, [REVIEW, ...args], {encoding: "utf8"})
    assert.ifError(result.error)
    return result
}

test("--help documents --smoke-scale and --keep-split for scripted mode", () => {
    const result = runReview(["--help"])
    assert.equal(result.status, 0)
    assert.match(result.stdout, /--smoke-scale/)
    assert.match(result.stdout, /--keep-split.*--pipeline/)
    assert.match(result.stdout, /scripted/i)
})

test("the scripted retention check requires Pipeline", () => {
    const result = runReview(["--keep-split"])
    assert.equal(result.status, 2)
    assert.match(result.stderr, /--keep-split with --pipeline/)
})

for (const value of ["0", "2.1", "NaN", "Infinity", "abc", "1.5x", ""]) {
    test(`rejects invalid --smoke-scale value ${JSON.stringify(value)}`, () => {
        const result = runReview(["--smoke-scale", value])
        assert.equal(result.status, 2)
        assert.match(result.stderr, /--smoke-scale/)
        assert.match(result.stderr, /0\.25 to 2/)
    })
}
