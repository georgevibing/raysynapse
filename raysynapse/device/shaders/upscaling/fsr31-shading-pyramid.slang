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

// FSR 3.1.6 FP32 port; binding contract: ../../upscaling/fsr31.hpp.
// Compile twice: no defines for narrow; FSR31_WIDE=1 for wide storage.
#define FSR31_REDUCTION 1
#define FSR31_TEX_CURRENT_LUMA 0
#define FSR31_TEX_PREVIOUS_LUMA 1
#define FSR31_TEX_DILATED_MOTION 2
#define FSR31_TEX_EXPOSURE 3
#define FSR31_OUT_SHADING_MIP0 0
#define FSR31_OUT_SHADING_MIP1 1
#define FSR31_OUT_SHADING_MIP2 2
#include "fsr31-interface.slang"
#include "fsr31-callbacks.slang"
#include "algorithm-common.slang"
#include "algorithm-shading-change-pyramid.slang"
#include "algorithm-spd.slang"

// AMD spd.h:527–554: preserve remap and FP32 LDS tree. The split removes
// only the global atomic election; an encoder boundary makes mip5 visible.
[numthreads(256,1,1)]
void main(uint3 group:SV_GroupID,uint lane:SV_GroupIndex) {
    uint2 xy=ffxRemapForWaveReduction(lane%64);
    uint x=xy.x+8*((lane>>6)%2),y=xy.y+8*(lane>>7);
    uint2 tile=group.xy+WorkGroupOffset();
    SpdDownsampleMips_0_1(x,y,tile,lane,3u,0);
    SpdDownsampleNextFour(x,y,tile,lane,2,3u,0);
}
