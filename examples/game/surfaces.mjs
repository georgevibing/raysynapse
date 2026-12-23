// SPDX-License-Identifier: MIT
// Optional authoring step. The game builds from surfaces.bin, without FFmpeg.
import {execFileSync} from "node:child_process";
import {createHash} from "node:crypto";
import {writeFileSync} from "node:fs";

const [, , source, output] = process.argv;
if (!source || !output || process.argv.length !== 4) {
    console.error("Usage: node examples/game/surfaces.mjs <square-2x2-swatches.png> <surfaces.bin>");
    process.exit(1);
}
const edge = 256, border = 32, side = edge + border;
const linear = x => x <= .04045 ? x / 12.92 : ((x + .055) / 1.055) ** 2.4;
const srgb = x => x <= .0031308 ? x * 12.92 : 1.055 * Math.min(x, 1) ** (1 / 2.4) - .055;
const mix = (a, b, t) => a + t * (b - a);
function fade(i) {
    const t = Math.min(1, i / (border - 1));
    return t * t * (3 - 2 * t);
}

function swatch(id, gain) {
    // Omit the gutters. A smooth overlap on both axes makes the sampling footprint periodic.
    const crop = `crop=iw/2-8:ih/2-8:4+iw/2*${id & 1}:4+ih/2*${id >> 1}`;
    const bytes = execFileSync("ffmpeg", ["-v", "error", "-i", source, "-frames:v", "1",
        "-vf", `${crop},scale=${side}:${side}:flags=area+accurate_rnd`, "-pix_fmt", "rgb24", "-f", "rawvideo", "-"]);
    const samples = Float64Array.from(bytes, c => linear(c / 255));
    const pixels = new Float64Array(3 * edge * edge);
    for (let y = 0; y < edge; ++y)
        for (let x = 0; x < edge; ++x)
            for (let c = 0; c < 3; ++c) {
                const read = (u, v) => samples[3 * (v * side + u) + c];
                const row = v => x < border ? mix(read(x + edge, v), read(x, v), fade(x)) : read(x, v);
                const color = y < border ? mix(row(y + edge), row(y), fade(y)) : row(y);
                pixels[3 * (y * edge + x) + c] = Math.min(1, gain[c] * color);
            }

    // Average each mip in linear light. Quantize the whole chain to a shared
    // palette once, so the player only expands byte indices before upload.
    const length = (4 * edge * edge - 1) / 3, height = Math.ceil(length / edge);
    const rgb = Buffer.alloc(edge * height * 3);
    let cursor = 0;
    for (let n = edge; n; n >>= 1) {
        for (let i = 0; i < n * n * 3; ++i)
            rgb[cursor++] = Math.round(srgb(pixels[i]) * 255);
        for (let y = 0; y < (n >> 1); ++y)
            for (let x = 0; x < (n >> 1); ++x)
                for (let c = 0; c < 3; ++c) {
                    const a = 6 * (y * n + x) + c, b = a + 3 * n;
                    pixels[3 * (y * (n >> 1) + x) + c] =
                        .25 * (pixels[a] + pixels[a + 3] + pixels[b] + pixels[b + 3]);
                }
    }
    const pal = execFileSync("ffmpeg", ["-v", "error", "-f", "rawvideo", "-pix_fmt", "rgb24",
        "-s", `${edge}x${height}`, "-i", "-", "-vf",
        "split[a][b];[a]palettegen=reserve_transparent=0[p];[b][p]paletteuse=dither=none",
        "-f", "rawvideo", "-pix_fmt", "pal8", "-"], {input: rgb});
    if (pal.length !== edge * height + 1024) throw Error("Unexpected FFmpeg pal8 layout");
    // FFmpeg writes 256 BGRA entries after the indices. Store only RGB.
    const palette = Buffer.alloc(768);
    for (let i = 0; i < 256; ++i)
        for (let c = 0; c < 3; ++c)
            palette[3 * i + c] = pal[edge * height + 4 * i + 2 - c];
    return Buffer.concat([palette, pal.subarray(0, length)]);
}

// Linear tints keep the packed station's dark floor and warm metal response.
const bytes = Buffer.concat([
    swatch(0, [1.50, 1.50, 1.72]), // Verde marble
    swatch(1, [.44, .455, .47]),   // Grey marble
    swatch(2, [1.70, 1.70, 1.70]), // Walnut
    swatch(3, [1.43, 1.43, 1.65]), // Brushed brass
]);
writeFileSync(output, bytes);
console.log(`${output}  ${bytes.length} bytes  SHA256 ${createHash("sha256").update(bytes).digest("hex")}`);
