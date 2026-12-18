// SPDX-License-Identifier: MIT
// GitHub Pages and the local static server can serve this as ordinary binary.
// An HTTP server that already decoded Content-Encoding returns the raw pack.
export const maxStationBytes = 256 * 1024 * 1024

export async function decodePackage(buffer) {
    const bytes = new Uint8Array(buffer)
    if (!bytes.length || bytes.length > maxStationBytes) throw new RangeError("Invalid game.data size")
    if (bytes[0] !== 0x1f || bytes[1] !== 0x8b) return buffer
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
    return decoded.buffer
}
