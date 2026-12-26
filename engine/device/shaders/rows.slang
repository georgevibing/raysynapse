#ifndef ROWS
#define ROWS
// An array in a block of constants that a program reads at an index it works out. Direct3D 12 gets such a block by its
// address alone, so there the index is kept inside. Then a read that a compiler moves in front of the test around it finds
// a row too. The browser does that for every array by itself. Laid out as `float4 row[N]`.
// OPEN_ROWS leaves the guard out on Direct3D 12 too, to measure what it costs: configure with
// -DENGINE_SKY_DEFINES=-DOPEN_ROWS=1.
#if defined(WEB) || defined(OPEN_ROWS)
typealias Rows<let N:int> = float4[N];
#else
struct Rows<let N:int> {
    float4 row[N];
    __subscript(int i)->float4 { get { return row[min(uint(i),uint(N-1))]; } }
};
#endif
#endif
