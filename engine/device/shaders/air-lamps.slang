// Light that every lamp of the view sends toward the eye from a point in the air, through the lists of its tiles.
// Volumetric fog and falling rain share it. Needs air-light.slang first.
float3 fogLights(float3 p,float3 ray,float sigma,float g,float2 pixel,float viewDepth) {
    uint count=lightSet[0];
    if(count==0u) return 0;
    uint stride=lightSet[1];
    uint first=0u, end=(count+31u)>>5u;
    uint tile=0u, depth=0u;
    if(stride!=0u) {
        uint2 size=uint2(lightSet[2],lightSet[3]);
        uint2 coord=min(uint2(max(pixel,0.))>>uint2(lightSet[4]),size-1u);
        tile=lightSet[6]+stride*(coord.x+coord.y*size.x);
        uint span=lightSet[tile];
        if(span==0xffffffffu) {
            tile=0u;
        } else {
            float split=asfloat(lightSet[7]);
            if(split>0. && viewDepth>=split) {
                tile+=stride*(size.x*size.y+(lightSet[5]!=0u?256u:0u));
                span=lightSet[tile];
            }
            first=span&255u;
            end=(span>>8u)&255u;
            if(lightSet[5]!=0u) {
                uint bin=clamp(asuint(max(0.,viewDepth))>>20u,936u,1191u)-936u;
                depth=lightSet[5]+bin*stride;
                uint z=lightSet[depth];
                first=max(first,z&255u);
                end=min(end,(z>>8u)&255u);
            }
        }
    }
    float3 sum=0;
    [loop] for(uint word=first;word<end;++word) {
        uint bits=0xffffffffu;
        if(tile!=0u) {
            bits=lightSet[tile+1u+word];
            if(depth!=0u) bits&=lightSet[depth+1u+word];
        } else if(word+1u==end && (count&31u)!=0u) {
            bits>>=31u-((count-1u)&31u);
        }
        [loop] while(bits!=0u) {
            uint id=32u*word+uint(firstbitlow(bits));
            bits&=bits-1u;
            sum+=fogLight(id,p,ray,sigma,g);
        }
    }
    return sum;
}
