#ifndef ROWS
#define ROWS
// An array in a constant buffer with a dynamic index. Direct3D 12 binds such a buffer by address only, without a bounds
// check, so the index is clamped there. A read that a compiler moves in front of its guarding branch then stays in the
// array. WebGPU clamps every array index by itself. Laid out as `float4 row[N]`.
// OPEN_ROWS removes the clamp on Direct3D 12 to measure its cost: configure with -DRAYSYNAPSE_SKY_DEFINES=-DOPEN_ROWS=1.
#if defined(WEB) || defined(OPEN_ROWS)
typealias Rows<let N:int> = float4[N];
#else
struct Rows<let N:int> {
    float4 row[N];
    __subscript(int i)->float4 { get { return row[min(uint(i),uint(N-1))]; } }
};
#endif
#endif
