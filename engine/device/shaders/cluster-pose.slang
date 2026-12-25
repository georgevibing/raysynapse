// A corner of a cluster that follows joints, posed as skin.slang poses a vertex. Include it where CLUSTER_WORD(i) reads
// the pool and CLUSTER_ROW(i) the tree. Format: ../../render/clusters.hpp.
struct CornerPose { float4 x,y,z; }; // (column0.xyz, t.x), (column1.xyz, t.y), (column2.xyz, t.z)

// `draw` is that of the drawn cluster. Its last number names the matrices of the body, six rows for each joint: three of
// this frame and three of the last one, which start at `row` 0 and 3. The upper bits say how many joints a corner has. The
// weights stand behind the triangles, and behind those the joints of the cluster.
CornerPose cornerPose(uint4 draw,uint corner,uint row) {
    uint most=draw.w>>28,wide=(most+1)>>1,first=(draw.w&0xfffffffu)+row;
    uint weights=draw.z+(draw.y&0xffffu),names=weights+(draw.y>>16)*wide;
    CornerPose m;
    m.x=float4(0.);
    m.y=float4(0.);
    m.z=float4(0.);
    [loop] for(uint k=0;k<most;++k) {
        uint slot=(CLUSTER_WORD(weights+corner*wide+(k>>1))>>(16*(k&1)))&0xffffu,name=slot&31u;
        if(slot<32u) continue; // It fills the list of a corner with fewer joints.
        uint at=first+6*((CLUSTER_WORD(names+(name>>1))>>(16*(name&1)))&0xffffu);
        float w=float(slot>>5)/2047.;
        m.x+=CLUSTER_ROW(at)*w;
        m.y+=CLUSTER_ROW(at+1)*w;
        m.z+=CLUSTER_ROW(at+2)*w;
    }
    return m;
}
float3 posedPoint(CornerPose m,float3 p) {
    return m.x.xyz*p.x+m.y.xyz*p.y+m.z.xyz*p.z+float3(m.x.w,m.y.w,m.z.w);
}
