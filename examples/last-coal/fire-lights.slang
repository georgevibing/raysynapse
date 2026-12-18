#include "pyro-render.slang"

// Six cells in a 3 x 2 horizontal partition. Integrate every voxel once.
// Preserve position and intensity with fixed reduction order across backends.
[[vk::binding(0,0)]] ConstantBuffer<FlameGrid> lightGrid : register(b0);
[[vk::binding(2,0)]] StructuredBuffer<float4> products : register(t2);
[[vk::binding(3,0)]] RWStructuredBuffer<float4> regions : register(u3);
groupshared float4 moments[128];

[numthreads(128,1,1)]
void lightMain(uint3 group:SV_GroupID,uint3 thread:SV_GroupThreadID) {
    uint i=thread.x;
    uint3 n=uint3(lightGrid.grid.xyz);
    if(group.x>=6) {
        // At half linear resolution each sample serves both the direct and
        // reflected views. The first six records remain the lights.
        uint3 size=(n+1)/2;
        uint key=(group.x-6)*128+i;
        if(key<size.x*size.y*size.z) {
            uint3 c=uint3(key%size.x, (key/size.x)%size.y, key/(size.x*size.y));
            float3 q=float3(c)*2.+1.;
            float3 delta=(q-float3(n)*float3(.5,.16,.5))*lightGrid.grid.w;
            float3 toBed=normalize(-delta+float3(0.,-.025,0.));
            float3 sunRay=normalize(float3(-.72,.55,-.84));
            float2 depth=0.;
            [unroll] for(int j=1;j<=3;j++) {
                float d=float(j*4);
                depth.x+=sampleField(products,q+sunRay*d,int3(n)).z;
                depth.y+=sampleField(products,q+toBed*d,int3(n)).z;
            }
            // One diffuse bounce on six equal solid angles. In each
            // direction integrate two disjoint 5-cell intervals. Pack
            // sky and unit-power bed separately so cuts stay synchronous.
            float2 indirect=0.;
            if((uint(lightGrid.options.x)&16u)!=0u) {
                const float h=lightGrid.grid.w;
                [loop] for(int j=0;j<6;++j) {
                    float3 axis=float3(j<2?1.:0.,j>=2&&j<4?1.:0.,j>=4?1.:0.)*(j%2==0?1.:-1.);
                    float tau=0.;
                    [unroll] for(int k=0;k<2;++k) {
                        float3 offset=axis*(2.5+5.*float(k));
                        float3 s=q+offset;
                        if(all(s>=0.) && all(s<float3(n))) {
                            float rho=max(0.,sampleField(products,s-.5,int3(n)).z);
                            float dt=rho*10.5*5.*h;
                            float3 bed=delta+offset*h;
                            float3 incident=float3(1.,.009/(.011+dot(bed,bed)),0.);
                            // Local half-interval approximates the incoming
                            // attenuation before scattering toward this cell.
                            indirect+=indirectIncident(incident*exp(-.5*dt),5.7/10.5,dt,tau,2.0943951).xy;
                            tau+=dt;
                        }
                    }
                }
            }
            regions[6+key]=float4(depth,indirect);
        }
        return;
    }
    uint column=group.x%3, row=group.x/3;
    uint2 lo=uint2(column,row)*n.xz/uint2(3,2);
    uint2 hi=uint2(column+1,row+1)*n.xz/uint2(3,2);
    uint2 size=hi-lo;
    float4 m=0.;
    for(uint k=i;k<size.x*size.y*n.y;k+=128) {
        uint3 c=uint3(lo.x+k%size.x, k/(size.x*size.y),lo.y+(k/size.x)%size.y);
        float4 v=products[c.x+n.x*(c.y+n.y*c.z)];
        float edge=smoothstep(.22,.85,v.y);
        float hot=v.y*lerp(.42,1.11,edge)*(1.-.64*smoothstep(.05,.4,v.x));
        float watts=smoothstep(.18,.72,hot)*(v.w+.22*hot*hot)*(.10+hot*hot);
        m+=float4(float3(c)+.5,1.)*watts;
    }
    moments[i]=m;
    GroupMemoryBarrierWithGroupSync();
    [unroll] for(uint offset=64;offset>0;offset>>=1) {
        if(i<offset) moments[i]+=moments[i+offset];
        GroupMemoryBarrierWithGroupSync();
    }
    if(i==0) {
        float4 sum=moments[0];
        float h=lightGrid.grid.w;
        float3 p=lightGrid.origin.xyz+h*sum.xyz/max(.000001,sum.w);
        regions[group.x]=float4(p,sum.w*(h*h*h));
    }
}
