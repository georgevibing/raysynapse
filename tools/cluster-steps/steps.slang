// SPDX-License-Identifier: MIT
// The steps of raysynapse/device/shaders/clusters.slang that one thread runs between the walks down the trees. See main.cpp.
struct Plain {
    uint n;
    uint load() { return n; }
    [mutating] void store(uint value) { n=value; }
    [mutating] uint add(uint value) { uint was=n; n+=value; return was; }
    [mutating] void or(uint bits) { n|=bits; }
};
#define COUNTER Plain
#define AGAIN 1
#define RETRY 1
#define BIN 1
#include "raysynapse/device/shaders/clusters.slang"

[numthreads(1,1,1)]
void clusterSteps(uint3 id:SV_DispatchThreadID) {
    if(id.x==0u) clusterAgain();
    else if(id.x==1u) clusterRetry();
    else clusterBins();
}
