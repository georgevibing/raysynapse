import assert from "node:assert/strict"
import {test} from "node:test"
import {BUTTONS, EDGE_KEYS, HANDLED_KEYS, createInput} from "./input.mjs"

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

test("unrelated keys are left to the browser", () => {
    const input = createInput()
    assert.equal(input.keyDown("KeyZ"), false)
    assert.equal(input.keyDown("Tab"), false)
    assert.equal(HANDLED_KEYS.has("Escape"), false)
    assert.equal(input.take(0.016).buttons, 0)
    assert.throws(() => createInput({turnRate: 0}), RangeError)
})
