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
#define FSR31_LINEAR_SAMPLER 1
#define FSR31_TEX_EXPOSURE 0
#define FSR31_TEX_DILATED_REACTIVE 1
#define FSR31_TEX_DILATED_MOTION 2
#define FSR31_TEX_COLOR_HISTORY 3
#define FSR31_TEX_FARTHEST_MIP1 4
#define FSR31_TEX_INSTABILITY 6
#define FSR31_TEX_COLOR 7
#define FSR31_TEX_DEPTH 8
#define FSR31_OUT_COLOR_HISTORY 0
#define FSR31_OUT_RESULT 1
#define FSR31_READ_LOCKS 2
#include "fsr31-interface.slang"
#include "fsr31-callbacks.slang"
#include "algorithm-common.slang"
#include "algorithm-sample.slang"
#include "algorithm-upsample.slang"
#include "algorithm-reproject.slang"
#include "algorithm-accumulate.slang"

// AMD pass wrappers dispatch full 8x8 groups. Explicit bounds match discarded
// texture stores and avoid out-of-range buffer accesses on odd dimensions.
[numthreads(8,8,1)]
void main(uint3 p:SV_DispatchThreadID){if(all(p.xy<uint2(UpscaleSize()))) Accumulate(int2(p.xy));}
