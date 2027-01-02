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

// Port of AMD SDK 2.4.0 7539ae8b, fsr3/include/gpu/fsr3upscaler/ffx_fsr3upscaler_reproject.h.
// FP32 algorithm retained; each behavioral/storage adaptation is marked beside it.

// AMD upscalers/fsr3/include/gpu/fsr3upscaler/ffx_fsr3upscaler_reproject.h:27.
FfxFloat32x4 WrapHistory(FfxInt32x2 iPxSample)
{
    return LoadHistory(iPxSample);
}

// AMD upscalers/fsr3/include/gpu/fsr3upscaler/ffx_fsr3upscaler_reproject.h:32 (instantiated function).
DeclareCustomFetchBicubicSamples(FetchHistorySamples, WrapHistory)
// AMD upscalers/fsr3/include/gpu/fsr3upscaler/ffx_fsr3upscaler_reproject.h:33 (instantiated function).
DeclareCustomTextureSample(HistorySample, Lanczos2, FetchHistorySamples)

// AMD upscalers/fsr3/include/gpu/fsr3upscaler/ffx_fsr3upscaler_reproject.h:45.
FfxFloat32x2 GetMotionVector(FfxInt32x2 iPxHrPos, FfxFloat32x2 fHrUv)
{
    const FfxFloat32x2 fDilatedMotionVector = LoadDilatedMotionVector(FfxInt32x2(fHrUv * RenderSize()));

    return fDilatedMotionVector;
}

// AMD upscalers/fsr3/include/gpu/fsr3upscaler/ffx_fsr3upscaler_reproject.h:56.
void ComputeReprojectedUVs(FFX_PARAMETER_INOUT AccumulationPassCommonParams params)
{
    params.fReprojectedHrUv = params.fHrUv + params.fMotionVector;

    params.bIsExistingSample = IsUvInside(params.fReprojectedHrUv);
}

// AMD upscalers/fsr3/include/gpu/fsr3upscaler/ffx_fsr3upscaler_reproject.h:63.
void ReprojectHistoryColor(const AccumulationPassCommonParams params, FFX_PARAMETER_INOUT AccumulationPassData data)

{
    const FfxFloat32x4 fReprojectedHistory = HistorySample(params.fReprojectedHrUv, PreviousFrameUpscaleSize());

    data.fHistoryColor = fReprojectedHistory.rgb;
    data.fHistoryColor *= DeltaPreExposure();
    data.fHistoryColor *= Exposure();

    data.fHistoryColor = RGBToYCoCg(data.fHistoryColor);

    data.fLock = fReprojectedHistory.w;
}
