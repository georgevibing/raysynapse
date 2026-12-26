#ifndef ROWS
#define ROWS
// An array in a block of constants that a program reads at an index it works out. The index stays inside, so a read that
// a compiler moves in front of the test around it finds a row too. Laid out as `float4 row[N]`.
struct Rows<let N:int> {
    float4 row[N];
    __subscript(int i)->float4 { get { return row[min(uint(i),uint(N-1))]; } }
};
#endif
