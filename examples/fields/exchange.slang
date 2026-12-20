// A stream of unit-mass particles hits a sprung paddle. Integer positions
// use 256 units/cell. The graph supplies resource offsets for each kernel.
static const uint width=64, height=32, cells=width*height;
#ifdef FIELD_GRAPH
uint cellOf(int2 p) {return uint(p.y/256)*width+uint(p.x/256);}
void deposit(uint i) {
    int4 host=int4(fieldInput(0));
    int4 p=host.z==0 ? int4(int(i*709u%16384u),int(i*337u%8192u),90+int(i%53u),0)
                     : asint(fieldBits(0,i));
    // Relax toward a driven inlet. Reflect normal velocity in body space.
    p.z+=(116-p.z)/12;
    p.w-=p.w/12;
    if(p.x<host.x && p.x+p.z>=host.x+host.y && abs(p.y-4096)<2420) {
        int change=2*(p.z-host.y);
        p.z-=change;
        p.w+=p.y<4096 ? -49 : 49;
        fieldAdd(3,0,1,asuint(change));
        fieldAdd(3,0,3,1u);
    }
    p.xy=(p.xy+p.zw+int2(16384,8192))%int2(16384,8192);
    uint k=cellOf(p.xy);
    fieldAdd(1,k,0,1u);
    fieldAdd(1,k,1,asuint(p.z));
    fieldAdd(1,k,2,asuint(p.w));
    // A one-to-one permutation is safe even though lane i writes elsewhere.
    fieldScatterBits(2,fieldLength(2)-1u-i,asuint(p));
}
void fieldKernel(uint i,uint kernel) {
    if(kernel==0u) {
        fieldScatterBits(0,i,0u);
        if(i<2u) fieldScatterBits(1,i,0u);
    } else if(kernel==1u) {
        deposit(i);
    } else if(kernel==2u) {
        int4 p=asint(fieldBits(0,i));
        int3 bin=asint(fieldBits(1,cellOf(p.xy)).xyz);
        p.zw+=(bin.yz/max(1,bin.x)-p.zw)/4;
        fieldScatterBits(2,i,asuint(p));
        uint check=asuint(p.x+3*p.y+7*p.z+19*p.w)&1023u;
        fieldAdd(3,0,2,check);
    } else if(kernel==3u) {
        int3 bin=asint(fieldBits(0,i).xyz);
        fieldScatter(1,i,float4(float(bin.x),float2(bin.yz)/float(max(1,bin.x)),1.));
        fieldAdd(2,0,0,uint(bin.x));
    } else if(kernel==4u) {
        int4 totals=asint(fieldBits(0,0));
        totals.x=int(fieldBits(0,1).x);
        fieldScatter(1,0,float4(totals));
    }
}
#else
bool fieldShade(FieldRay ray,inout float3 radiance) {
    if(ray.limit<1.e7) return false;
    float2 q=(ray.pixel-float2(0.,20.))*.1;
    if(q.y<0. || q.y>=32.) return false;
    float2 p=q-.5;
    float4 cell=fieldBilinear(p,uint2(width,height),0);
    float4 center=fieldRead(uint(q.y)*width+uint(q.x));
    float disturbed=saturate(length(cell.yz-float2(116.,0.))*.008);
    float3 tint=lerp(float3(.012,.22,.35),float3(1.7,.32,.045),disturbed);
    float3 c=tint*(.06+.21*cell.x);
    float2 v=center.yz/max(1.,length(center.yz));
    float2 d=frac(q)-.5;
    float along=dot(d,v);
    float arrow=length(d-v*clamp(along,-.28,.28));
    c+=float3(.31,.72,.84)*saturate((.09-arrow)*12.)*saturate(center.x);
    float paddle=float(fieldInput(0).x)/256.;
    float2 edge=abs(q-float2(paddle,16.))-float2(.21,2420./256.);
    c=lerp(c,float3(3.,2.4,1.3),1.-smoothstep(.0,.11,length(max(edge,0.))));
    radiance=c;
    return true;
}
#endif
