// SPDX-License-Identifier: MIT
// GitHub Pages and the local static server can serve this as ordinary binary.
// An HTTP server that already decoded Content-Encoding returns the package without its gzip layer.
export const maxStationBytes = 256 * 1024 * 1024

// The first bytes of a package whose lists slim.mjs rearranged.
export const SORTED = "NSSORT01"

// Put every list back in order. A rule holds the first byte, the number of records, the bytes per
// record, whether whole numbers hold their growth, and how far back a byte's difference reaches.
function restore(bytes) {
    for (let i = 0; i < SORTED.length; ++i) if (bytes[i] !== SORTED.charCodeAt(i)) return bytes.buffer
    const view = new DataView(bytes.buffer, bytes.byteOffset), rules = view.getUint32(8, true)
    const head = 12 + rules * 20
    if (head > bytes.length) throw new RangeError("Incomplete game.data rules")
    const data = bytes.slice(head)
    for (let r = 0; r < rules; ++r) {
        const [start, count, stride, growing, back] = [0, 4, 8, 12, 16].map(at => view.getUint32(12 + r * 20 + at, true))
        if (!count || !stride || start + count * stride > data.length || (growing && stride !== 4))
            throw new RangeError("Invalid game.data rule")
        const planes = data.slice(start, start + count * stride)
        if (back)
            for (let b = 0; b < stride; ++b)
                for (let i = b * count + back, end = (b + 1) * count; i < end; ++i) planes[i] += planes[i - back]
        for (let b = 0; b < stride; ++b)
            for (let i = b * count, to = start + b, end = i + count; i < end; ++i, to += stride) data[to] = planes[i]
        if (!growing) continue
        const whole = new DataView(data.buffer, start, count * 4)
        for (let i = 4, last = whole.getInt32(0, true); i < count * 4; i += 4)
            whole.setInt32(i, last = (last + whole.getInt32(i, true)) | 0, true)
    }
    return data.buffer
}

export async function decodePackage(buffer) {
    const bytes = new Uint8Array(buffer)
    if (!bytes.length || bytes.length > maxStationBytes) throw new RangeError("Invalid game.data size")
    if (bytes[0] !== 0x1f || bytes[1] !== 0x8b) return restore(bytes)
    if (bytes.length < 18) throw new RangeError("Incomplete gzip header")
    const size = new DataView(buffer).getUint32(bytes.length - 4, true)
    if (!size || size > maxStationBytes) throw new RangeError("Invalid expanded game.data size")

    // Allocate just the declared output. Never trust a footer by itself.
    const decoded = new Uint8Array(size)
    const source = new Response(bytes).body.pipeThrough(new DecompressionStream("gzip"))
    let position = 0
    await source.pipeTo(new WritableStream({
        write(chunk) {
            if (chunk.length > size - position) throw new RangeError("game.data exceeds declared size")
            decoded.set(chunk, position)
            position += chunk.length
        }
    }))
    if (position !== size) throw new RangeError("Incomplete game.data")
    return restore(decoded)
}
