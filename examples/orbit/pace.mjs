// SPDX-License-Identifier: MIT
// Sizes of Tidal Relay for the automatic resolution. pacer() of the starter's support.js chooses between them from
// measured frame times. The build adds both files to orbit.js. No page and no graphics, so pace.test.mjs runs it alone.

const SHARES = [1, .75, .56, .42] // Of the full pixel count
const SMALLEST = 960 * 540        // Text stays readable down to here
const ENOUGH = 1.6e6              // Pixels. In a larger window the steps continue until they are below this

// Pixel counts from full size down. A small window has fewer steps and a large one has more.
export function ladder(full) {
    const steps = [], least = Math.min(full, SMALLEST)
    const add = pixels => { if (!steps.length || pixels < steps.at(-1) * .95) steps.push(pixels) }
    for (const share of SHARES) add(Math.max(least, full * share))
    while (steps.at(-1) > ENOUGH) add(Math.max(least, steps.at(-1) * .75))
    return steps
}

// Pixels that suit the device before anything is measured. tier is startTier().tier. A graphics card that shares its
// memory with the processor is slower than its limits suggest.
export const firstBudget = (tier, shared) =>
    tier === "low" ? 1280 * 720 : tier === "high" && !shared ? Infinity : 1920 * 1080

// The first step to try. budget is the pixel count of firstBudget().
export const firstStep = (steps, budget) => {
    const found = steps.findIndex(pixels => pixels <= budget * 1.01)
    return found < 0 ? steps.length - 1 : found
}
