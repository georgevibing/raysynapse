// SPDX-License-Identifier: MIT
// Shadow of the clouds of an open sky for sun and moon, for programs that light the hits of rays. The including file
// declares the map of cloud shadow as cloudMap. Only programs with SKY or WEATHER include clouds. Others compile
// unchanged.
#ifdef CLOUD_SHADE
#define FOG_PASS 1
#define AIR_DATA cloudMap
#include "fog.slang"
// `flags`: word 10 of the header of bounced light. Bit 4 is set when there is a map this frame. Otherwise another
// buffer is bound in its place.
float cloudShade(uint flags,float3 p) { return (flags&16u)!=0u?cloudSun(p,0u):1.; }
#define UNDER_CLOUDS(flags,p) *cloudShade(flags,p)
#else
#define UNDER_CLOUDS(flags,p)
#endif
