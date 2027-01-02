// SPDX-License-Identifier: MIT
// Automatic resolution on simulated displays and graphics cards. node --test examples/orbit/pace.test.mjs
import assert from "node:assert/strict"
import {test} from "node:test"
import {firstBudget, firstStep, ladder} from "./pace.mjs"
import {names, play} from "../starter/review/displays.mjs"
import {pacer, renderSize, startTier} from "../starter/template/host/web/support.js"

const FULL = 2560 * 1440
const start = (step = 0, full = FULL) => {
    const steps = ladder(full)
    return [pacer({steps, step}), steps]
}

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
        // The estimate assumes that all time grows with the pixels. The second step corrects the constant part.
        assert.deepEqual(names(first.moves), ["slow 2", "slow 3"])
        assert(first.moves[0].at < 2.5 && first.moves.at(-1).at < 4, JSON.stringify(first.moves))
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
    const {moves} = play(pace, steps, {seconds: 1200, cap: 30, cost: share => 1 + 4 * share})
    assert.deepEqual(names(moves), ["slow 2", "slow 3", "limited 0"])
    assert(moves.at(-1).at < 5 && pace.limited, JSON.stringify(moves))
    // The limit goes away when the laptop is plugged in. The card is still fast.
    assert.deepEqual(play(pace, steps, {seconds: 30, cost: share => 1 + 4 * share}).moves, [])
    assert(!pace.limited)
})
test("without the time of the graphics card the 30 Hz limit is checked again after 1 and 4 minutes", () => {
    const [pace, steps] = start()
    const {moves} = play(pace, steps, {seconds: 1200, cap: 30, cost: share => 1 + 4 * share, waits: false})
    // The card can have become slow by then. Every pixel is back a few seconds after each try.
    assert.deepEqual(names(moves), Array(3).fill(["slow 2", "slow 3", "limited 0"]).flat())
    const [first, second, third] = [0, 3, 6].map(at => ({from: moves[at].at, to: moves[at + 2].at}))
    assert(first.to < 5 && second.from - first.to > 60 && second.from - first.to < 75, JSON.stringify(moves))
    assert(third.from - second.to > 240 && third.from - second.to < 300, JSON.stringify(moves))
    for (const {from, to} of [first, second, third]) assert(to - from < 5, JSON.stringify(moves))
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
    for (let i = 0; i < 16; ++i) assert.equal(pace.frame(60), null) // One second.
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
    const steps = ladder(FULL), run = top => play(pacer({steps, step: 2, ...top && {top}}), steps, {seconds: 90, cost: film}).moves
    assert.equal(names(run())[0], "room 1")
    assert.deepEqual(run(() => 2), [])
    // A busy spell still leads down, and back up to that step only.
    const pace = pacer({steps, step: 1, top: () => 1})
    const {moves} = play(pace, steps, {seconds: 60, cost: (share, time) => time < 6 ? 45 * share : 6 * share})
    assert(moves.some(({reason}) => reason === "slow") && pace.step === 1, JSON.stringify(moves))
})
test("a film does not live with a few late frames for long", () => {
    // About one frame in twenty is one refresh late. That is acceptable for a game, and too much for a
    // film.
    const cost = share => 17.6 * share, film = {often: .04}
    const [game, sizes] = start()
    assert.deepEqual(play(game, sizes, {seconds: 60, cost}).moves, [])
    const steps = ladder(FULL), pace = pacer({steps, ...film}), {moves} = play(pace, steps, {seconds: 300, cost})
    assert.equal(names(moves)[0], "slow 1")
    assert(moves[0].at < 9 && moves.length <= 3 && pace.step === 1, JSON.stringify(moves))
    // Where the card is idle, fewer pixels would not help.
    const jank = pacer({steps, ...film})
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
test("small windows have fewer steps, large ones have more, and none goes below 960 by 540", () => {
    assert.equal(ladder(FULL).length, 4)
    assert.equal(ladder(3840 * 2160).length, 7)
    assert(ladder(3840 * 2160).at(-1) < 1.6e6, "a slow card reaches the same pixels on a 4K display")
    assert.deepEqual(ladder(960 * 540), [960 * 540])
    assert.deepEqual(ladder(640 * 360), [640 * 360])
    for (const full of [1688 * 780, 1280 * 720, FULL, 3840 * 2160]) assert(ladder(full).at(-1) >= 960 * 540)
    const [pace] = start(3)
    assert.equal(pace.resize(ladder(640 * 360)), 0)
    assert.equal(pace.frame(16), null)
})
test("the first size is a guess from the device and the window", () => {
    const air = renderSize({width: 1440, height: 789, ratio: 2}), steps = ladder(air.width * air.height)
    const {tier} = startTier({limits: {maxTextureDimension2D: 16384, maxBufferSize: 2 ** 32}, cores: 8})
    assert.deepEqual(air, {width: 2880, height: 1578}) // Every pixel of the window
    assert.equal(tier, "high")
    assert.equal(firstStep(steps, firstBudget(tier, true)), 3) // Shared memory and a Retina window
    assert.equal(firstStep(steps, firstBudget(tier, false)), 0)
    assert.equal(firstStep(ladder(1280 * 720), firstBudget("medium", true)), 0)
    assert.equal(firstStep(steps, firstBudget("low", false)), steps.length - 1)
})
