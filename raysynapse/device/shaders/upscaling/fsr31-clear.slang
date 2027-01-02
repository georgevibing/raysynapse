// This file is part of the FidelityFX SDK.
//
// Copyright (C) 2026 Advanced Micro Devices, Inc.
// 
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files(the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and /or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions :
//
// The above copyright notice and this permission notice shall be included in
// all copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
// THE SOFTWARE.

// AMD ffx_fsr3upscaler.cpp:1070–1081; reconstructed depth clears every frame.
// Packed locks replace per-pixel clearing in accumulate.h:171. This pass must
// finish before prepare-inputs/reactivity, with a separate buffer usage scope.
#define FSR31_RW_RECONSTRUCTED_DEPTH 0
#define FSR31_RW_LOCKS 1
#include "fsr31-interface.slang"
#include "fsr31-callbacks.slang"
[numthreads(256,1,1)]
void main(uint3 group:SV_GroupID,uint lane:SV_GroupIndex) {
    // At 4096² the one-dimensional dispatch would need 65536 groups. The
    // backend uses at most 256 groups per row, retaining core WebGPU limits.
    uint i=(group.x+256*group.y)*256+lane;
    uint renderPixels=uint(RenderSize().x)*uint(RenderSize().y);
    uint outputPixels=uint(UpscaleSize().x)*uint(UpscaleSize().y);
    if(i<renderPixels) reconstructedDepth[i].store(asuint(InvertedDepth()?0.0f:1.0f));
    if(i<(outputPixels+3)/4) locks[i].store(0u);
}
