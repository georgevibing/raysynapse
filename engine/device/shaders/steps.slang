// Dither against banding of smooth gradients on an 8-bit display: interleaved gradient noise (Jimenez 2014) of half a
// step, constant over time. Apply it where a program writes display codes, after any temporal history. Black and white
// are unchanged.
float3 hideSteps(float3 codes,float2 at) { return codes+(frac(52.9829189*frac(dot(floor(at),float2(.06711056,.00583715))))-.5)/255.; }
