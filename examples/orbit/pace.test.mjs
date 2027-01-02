// SPDX-License-Identifier: MIT
// Automatic resolution with made-up displays and graphics cards. node --test examples/orbit/pace.test.mjs
import assert from "node:assert/strict"
import {test} from "node:test"
import {firstStep, ladder, pacer} from "./pace.mjs"
import {TIERS, renderSize, startTier, tuner} from "../starter/template/host/web/support.js"

const FULL = 2560 * 1440
// Plays seconds of frames. cost(share, time) is the GPU's milliseconds at a share of the full pixels.
// A frame shows at the first refresh after the GPU has finished it. The GPU works one frame ahead.
function play(pace, steps, {seconds, hz = 60, cap = hz, cost, from = 0, waits = true}) {
    const period = 1000 / cap, moves = []
    let shown = 0, done = 0, frames = 0
    while (shown < seconds * 1000) {
        const work = cost(steps[pace.step] / steps[0], from + shown / 1000)
        done = Math.max(done, shown - period) + work
        const next = Math.max(shown + period, Math.ceil(done / (1000 / hz) - 1e-6) * 1000 / hz)
        const change = pace.frame(next - shown, waits ? work + 2 : 0)
        shown = next
        ++frames
        if (change) moves.push({...change, at: +(from + shown / 1000).toFixed(2)})
    }
    return {moves, fps: frames / seconds}
}
const start = (step = 0, full = FULL) => {
    const steps = ladder(full)
    return [pacer({tuner, steps, step}), steps]
}
const names = moves => moves.map(({step, reason}) => reason + " " + step)

test("a fast card keeps every pixel at 60, 120 and 144 Hz", () => {
    for (const hz of [60, 120, 144]) {
        const [pace, steps] = start()
        assert.deepEqual(play(pace, steps, {seconds: 60, hz, cost: share => 1 + 4 * share}).moves, [])
    }
})
test("a slow card steps down within seconds and then holds", () => {
    for (const hz of [60, 120]) {
        const [pace, steps] = start()
        const first = play(pace, steps, {seconds: 10, hz, cost: share => 3 + 32 * share})
        assert.deepEqual(names(first.moves), ["slow 1", "slow 2", "slow 3"])
        assert(first.moves[0].at < 3.5 && first.moves[2].at < 6.5, JSON.stringify(first.moves))
        const later = play(pace, steps, {seconds: 300, hz, from: 10, cost: share => 3 + 32 * share})
        assert(later.fps > 50 && later.moves.length <= 2, JSON.stringify(later))
    }
})
test("45 frames a second is a miss after about a second, 55 is not", () => {
    const [pace, steps] = start()
    play(pace, steps, {seconds: 1.2, cost: () => 5})
    const {moves} = play(pace, steps, {seconds: 6, cost: share => share === 1 ? 22.3 : 12})
    assert.deepEqual(names(moves), ["slow 1"])
    assert(moves[0].at < 2.2, JSON.stringify(moves))
    const [fine, same] = start()
    assert.deepEqual(play(fine, same, {seconds: 60, cost: () => 17.6}).moves, [])
})
test("a browser that stops at 30 Hz is tried once and then keeps every pixel", () => {
    const [pace, steps] = start()
    const {moves} = play(pace, steps, {seconds: 120, cap: 30, cost: share => 1 + 4 * share})
    assert.deepEqual(names(moves), ["slow 1", "slow 2", "slow 3", "limited 0"])
    assert(moves[3].at < 7 && pace.limited, JSON.stringify(moves))
    // The limit goes away when the laptop is plugged in. The card is still fast.
    assert.deepEqual(play(pace, steps, {seconds: 30, cost: share => 1 + 4 * share}).moves, [])
    assert(!pace.limited)
})
test("a 30 Hz limit does not hide a card that is slower still", () => {
    const [pace, steps] = start()
    const {moves, fps} = play(pace, steps, {seconds: 60, cap: 30, cost: share => 70 * share})
    assert.equal(pace.step, 3)
    assert(fps > 26 && moves.length <= 6, JSON.stringify({moves, fps}))
})
test("one hitch, a hidden tab and a stop change nothing", () => {
    const [pace, steps] = start()
    play(pace, steps, {seconds: 3, cost: () => 5})
    for (const ms of [140, 33, 50, 16.7, 16.7]) assert.equal(pace.frame(ms), null)
    assert.deepEqual(play(pace, steps, {seconds: 5, cost: () => 5}).moves, [])
    assert.equal(pace.frame(45_000), null)
    pace.pause()
    assert.deepEqual(play(pace, steps, {seconds: 20, cost: () => 5}).moves, [])
})
test("slow first frames do not count", () => {
    const [pace, steps] = start()
    for (let i = 0; i < 50; ++i) assert.equal(pace.frame(60), null)
    assert.deepEqual(play(pace, steps, {seconds: 20, cost: () => 5}).moves, [])
})
test("after a busy spell the size comes back one step at a time", () => {
    const [pace, steps] = start()
    const busy = (share, time) => time < 8 ? 45 * share : 9 * share
    const {moves} = play(pace, steps, {seconds: 60, cost: busy})
    assert.equal(pace.step, 0)
    const up = moves.filter(({reason}) => reason === "room")
    assert.deepEqual(up.map(({step}) => step), [2, 1, 0])
    for (let i = 1; i < up.length; ++i) assert(up[i].at - up[i - 1].at >= 6, JSON.stringify(up))
})
test("a step that fails is not tried again", () => {
    // Without the GPU's time a step up is a guess. It may fail once.
    const [pace, steps] = start(2)
    const {moves, fps} = play(pace, steps, {seconds: 600, waits: false, cost: share => 27 * share})
    assert.deepEqual(names(moves), ["room 1", "slow 2"])
    assert(fps > 59)
    // With it, a step that cannot hold waits for a long calm first.
    const [patient, same] = start(2)
    const known = play(patient, same, {seconds: 600, cost: share => 27 * share}).moves
    assert(known.length <= 2 && known[0].at >= 30, JSON.stringify(known))
})
test("a calm stretch does not lead above the highest step that the page allows", () => {
    // A film with one dear second. The page has measured that second and found step 2.
    const film = (share, time) => (time % 18 > 12 && time % 18 < 13 ? 27 : 14) * share
    const steps = ladder(FULL), run = top => play(pacer({tuner, steps, step: 2, ...top && {top}}), steps, {seconds: 90, cost: film}).moves
    assert.equal(names(run())[0], "room 1")
    assert.deepEqual(run(() => 2), [])
    // A busy spell still leads down, and back up to that step only.
    const pace = pacer({tuner, steps, step: 1, top: () => 1})
    const {moves} = play(pace, steps, {seconds: 60, cost: (share, time) => time < 6 ? 45 * share : 6 * share})
    assert(moves.some(({reason}) => reason === "slow") && pace.step === 1, JSON.stringify(moves))
})
test("a film does not live with a few late frames for long", () => {
    // About one frame in twenty is one refresh late. That is acceptable for a game, and too much for a
    // film.
    const cost = share => 17.6 * share, film = {often: .04}
    const [game, sizes] = start()
    assert.deepEqual(play(game, sizes, {seconds: 60, cost}).moves, [])
    const steps = ladder(FULL), pace = pacer({tuner, steps, ...film}), {moves} = play(pace, steps, {seconds: 300, cost})
    assert.equal(names(moves)[0], "slow 1")
    assert(moves[0].at < 9 && moves.length <= 3 && pace.step === 1, JSON.stringify(moves))
    // Where the card is idle, fewer pixels would not help.
    const jank = pacer({tuner, steps, ...film})
    for (let i = 0; i < 6000; ++i) assert.equal(jank.frame(i % 15 ? 16.7 : 33.3, 5), null)
})
test("a load that comes and goes cannot make the size swing", () => {
    const [pace, steps] = start()
    const {moves} = play(pace, steps, {seconds: 3600, cost: (share, time) => (Math.floor(time / 15) % 2 ? 40 : 8) * share})
    assert(moves.length <= 16, String(moves.length))
    assert(moves.every(({at}) => at < 400), JSON.stringify(moves.at(-1)))
})
test("a device below four frames a second still steps down", () => {
    const [pace, steps] = start()
    for (let i = 0; i < 400 && pace.step < 3; ++i) pace.frame(400 * steps[pace.step] / FULL)
    assert.equal(pace.step, 3)
})
test("small windows have fewer steps and never go below 960 by 540", () => {
    assert.equal(ladder(FULL).length, 4)
    assert.deepEqual(ladder(960 * 540), [960 * 540])
    assert.deepEqual(ladder(640 * 360), [640 * 360])
    for (const full of [1688 * 780, 1280 * 720, FULL]) assert(ladder(full).at(-1) >= 960 * 540)
    const [pace] = start(3)
    assert.equal(pace.resize(ladder(640 * 360)), 0)
    assert.equal(pace.frame(16), null)
})
test("the first size is a guess from the device and the window", () => {
    const air = renderSize({width: 1440, height: 789, ratio: 2}), steps = ladder(air.width * air.height)
    assert.equal(startTier({limits: {maxTextureDimension2D: 16384, maxBufferSize: 2 ** 32}, cores: 8}).tier, "high")
    assert.equal(firstStep(steps, TIERS.medium.pixels), 2) // Shared memory and a Retina window
    assert.equal(firstStep(steps, Infinity), 0)
    assert.equal(firstStep(ladder(1280 * 720), TIERS.medium.pixels), 0)
    assert.equal(firstStep(steps, 1), 3)
})
