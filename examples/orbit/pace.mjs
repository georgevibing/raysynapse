// SPDX-License-Identifier: MIT
// Automatic resolution of Tidal Relay. Decides from frame times how many pixels to draw.
// No page, no clock and no graphics here, so pace.test.mjs runs it with made-up frames.
// The build adds this file and the starter's support.js to orbit.js. pacer() takes the starter's
// tuner, which decides when a size misses. This file adds the way back up and slow displays.

const SHARES = [1, .75, .56, .42] // Of the full pixel count
const SMALLEST = 960 * 540        // Text stays readable down to here
const SLOW = 22                   // Milliseconds. A group with a fifth of its frames above it runs below about 50 per second
const FRAME = 16                  // What a frame may take after a step up
const CALM = 6000, PATIENT = 30000
const BUSY = 12                   // Milliseconds. A card that is done sooner is not why frames come late
const GROUP = 20

// Pixel counts from full size down. A small window has fewer steps.
export function ladder(full) {
    const steps = [], least = Math.min(full, SMALLEST)
    for (const share of SHARES) {
        const pixels = Math.max(least, full * share)
        if (!steps.length || pixels < steps[steps.length - 1] * .95) steps.push(pixels)
    }
    return steps
}

// The first step to try. budget is the pixel count that suits the device at first sight.
export const firstStep = (steps, budget) => {
    const found = steps.findIndex(pixels => pixels <= budget * 1.01)
    return found < 0 ? steps.length - 1 : found
}

// Give frame() the milliseconds since the last frame and, if known, how long the GPU needed from
// submission to the end of its work. It answers null or {step, reason}. Each step can be reached
// from below at most twice, and once if it fails, so the size never swings back and forth.
// top(step) names the highest step that it may go up to from there, for a page that knows more than the last second.
// often is the share of late frames that a page puts up with while the card is busy. By default only a slow second counts.
export function pacer({tuner, steps, step = 0, warm = 60, top = () => 0, often = 1}) {
    let slow = SLOW, best = 0, raised = -1, proving = false, trial = null, gaps = 0
    let watch, recent, waits, calm, frames, late
    const listen = skip => {
        // A step up has to keep up fully until it has held for a while.
        watch = tuner("medium", {warm: skip, count: GROUP, slow, share: proving ? .05 : .2})
        recent = []
        waits = []
        calm = frames = late = 0
    }
    const go = (to, reason) => {
        step = to
        proving = reason === "room"
        listen(10)
        return {step, reason}
    }
    const lower = () => {
        const mean = recent.reduce((sum, ms) => sum + ms, 0) / recent.length
        if (raised === step) best = step + 1 // This step was tried and failed. Stay below it.
        raised = -1
        trial ??= {from: step, mean}
        const last = step === steps.length - 1, less = steps[step] <= steps[trial.from] * .45
        if ((last || less) && step > trial.from && mean > trial.mean * .9) {
            // Fewer pixels changed nothing. The display, the browser or the processor sets the pace.
            const {from} = trial
            slow = Math.max(SLOW, mean * 1.3)
            trial = null
            return go(from, "limited")
        }
        if (last) return listen(10), null
        return go(step + 1, "slow")
    }
    listen(warm)
    return {
        frame(ms, wait = 0) {
            // One long gap is a hidden tab or a stop. Several in a row are a very slow device.
            gaps = ms > 250 ? gaps + 1 : 0
            if (gaps && gaps < 3) return listen(10), null
            ms = Math.min(ms, 250)
            if (recent.push(ms) > GROUP) recent.shift()
            if (wait > 0 && waits.push(wait) > 60) waits.shift()
            if (watch.frame(ms)) return lower()
            calm += ms
            ++frames
            if (ms > slow) ++late
            if (slow > SLOW && recent.length === GROUP && recent.every(ms => ms < SLOW)) {
                slow = SLOW // The limit is gone.
                return listen(10), null
            }
            if (calm < CALM) return null
            trial = null
            // A display hides how early a frame is done. The GPU's time shows it. If a browser reports
            // that time too long, a longer calm is enough.
            const steady = late <= frames * .02, middle = [...waits].sort((a, b) => a - b)[waits.length >> 1] ?? 0
            if (late > frames * often && middle > BUSY) return lower()
            if (steady && step > Math.max(best, top(step)) && (middle * steps[step - 1] / steps[step] <= FRAME || calm >= PATIENT)) {
                raised = step - 1
                return go(raised, "room")
            }
            if (proving) return proving = false, listen(0), null
            if (!steady) calm = frames = late = 0
            return null
        },
        // The tab was hidden or the game stopped. Frames up to now do not count.
        pause() { listen(10) },
        // A resized window has new steps, and the failed ones are cleared.
        resize(next) {
            steps = next
            step = Math.min(step, steps.length - 1)
            best = 0
            raised = -1
            proving = false
            trial = null
            listen(30)
            return step
        },
        get step() { return step },
        get limited() { return slow > SLOW }
    }
}
