// Loads are clamped before addressing unbounded root descriptors on D3D12.
float4 fieldInput(uint index) {return fieldInputs[min(index,fieldInputCount()-1u)];}
float4 fieldRead(uint index) {return fieldState[min(index,fieldCount()-1u)];}

uint fieldIndex(int2 cell,uint2 size) {
    uint2 p=uint2(clamp(cell,int2(0),int2(size)-1));
    return p.y*size.x+p.x;
}
float4 fieldLoad(uint index,bool fromHost) {
    return fromHost ? fieldInput(index) : fieldRead(index);
}
// Continuous cell indices. Integer coordinates address cell centers.
float4 fieldBilinear(float2 cell,uint2 size,uint offset,bool fromHost=false) {
    int2 p=int2(floor(cell));
    float2 w=frac(cell);
    float4 a=fieldLoad(offset+fieldIndex(p,size),fromHost);
    float4 b=fieldLoad(offset+fieldIndex(p+int2(1,0),size),fromHost);
    float4 c=fieldLoad(offset+fieldIndex(p+int2(0,1),size),fromHost);
    float4 d=fieldLoad(offset+fieldIndex(p+int2(1,1),size),fromHost);
    return lerp(lerp(a,b,w.x),lerp(c,d,w.x),w.y);
}
float4 fieldTrilinear(float3 cell,uint3 size,uint offset,bool fromHost=false) {
    float z=clamp(cell.z,0.,float(size.z-1u));
    uint stride=size.x*size.y;
    float4 a=fieldBilinear(cell.xy,size.xy,offset+uint(z)*stride,fromHost);
    float4 b=fieldBilinear(cell.xy,size.xy,offset+min(uint(z)+1u,size.z-1u)*stride,fromHost);
    return lerp(a,b,frac(z));
}
