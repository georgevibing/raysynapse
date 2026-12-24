// SPDX-License-Identifier: MIT
// Rays through the triangle trees of diffuse-grid.slang, for the capture passes and the
// traced occlusion pass.
#ifdef DIFFUSE_CAPTURE
#define GRID diffuseData
#else
#define GRID lightSet
#endif
static const uint miss=65535u;
// The tree of an animated mesh holds its rest pose. Seen from its own surface that is wrong.
#ifdef FIELD_ONLY
#define POSED(at) (GRID[(at)+30u]>=GRID[GRID[base+23u]+27u])
// These rays start on what the camera sees. A simpler version of that mesh can lie a little in front of it.
// Then the ray starts inside and must get out: back faces do not count this far.
#define LEAVE(at) (4.*asfloat(GRID[(at)+44u]))
#else
#define LEAVE(at) 0.
#define POSED(at) false
#endif
// Intersect a world or mesh-local ray without normalizing its transformed
// direction. Segment ends and the closest hit stay in world metres.
float3 inverseDirection(float3 d) {
    return 1./select(abs(d)<1.e-12,float3(1.e-12),d);
}
bool interval(float3 p,float3 inv,float3 lo,float3 hi,float limit,out float nearHit) {
    float3 a=(lo-p)*inv,b=(hi-p)*inv;
    float3 start=min(a,b),end=max(a,b);
    nearHit=max(start.x,max(start.y,start.z));
    return nearHit<limit && min(end.x,min(end.y,end.z))>=max(.0001,nearHit);
}
bool intersectsNode(uint node,float3 p,float3 inv,float limit) {
    float start;
    return interval(p,inv,gridRGB(node)-.00001,gridRGB(node+4u)+.00001,limit,start);
}
bool triangleHit(uint at,float3 o,float3 d,float leave,inout float distance) {
    float3 a=gridRGB(at),u=gridRGB(at+3u),v=gridRGB(at+6u);
    float3 h=cross(d,v),s=o-a,q=cross(s,u);
    float det=dot(u,h);
    if(abs(det)<1.e-12) return false;
    float3 t=float3(dot(s,h),dot(d,q),dot(v,q))/det;
    if(min(t.x,t.y)< -1.e-6 || t.x+t.y>1.000001 || !(t.z>.0001 && t.z<distance)) return false;
#ifdef FIELD_ONLY
    if(det<0. && t.z<leave) return false;
#endif
    distance=t.z;
    return true;
}
// All addresses in the triangle page exceed the reserved miss values.
uint meshIntersection(uint root,float3 o,float3 v,float leave,inout float distance,inout uint visits,uint budget) {
    float3 inv=inverseDirection(v);
    uint closest=0u;
    uint node=root,stop=GRID[root+3u];
    [loop] while(node<stop && visits<budget) {
        ++visits;
        uint skip=GRID[node+3u],triangles=GRID[node+7u];
        bool test=intersectsNode(node,o,inv,distance);
        uint first=node+8u;
        node=test && triangles==0u?first:skip;
        if(test) {
            [loop] for(uint j=0u;j<triangles;++j)
                if(triangleHit(first+9u*j,o,v,leave,distance)) closest=first+9u*j;
        }
    }
    return node<stop?65534u:closest;
}

uint firstSurface(uint base,uint self,float3 p,float3 d,inout float distance) {
    if(!(distance>.0001)) return miss;
#ifdef DIFFUSE_QUERY
    RayDesc ray={p,.0001,d,distance};
    RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES | RAY_FLAG_FORCE_OPAQUE> q;
    q.TraceRayInline(diffuseScene,0,1,ray);
    while(q.Proceed()) {}
    if(q.CommittedStatus()==COMMITTED_TRIANGLE_HIT) {
        distance=q.CommittedRayT();
        return gridSlot(base,q.CommittedInstanceID());
    }
    return miss;
#else
    uint hit=miss;
    float3 worldInv=inverseDirection(d);
    uint top=GRID[base+9u],end=GRID[base+4u];
    uint visits=0u;
    uint budget=(GRID[base+10u]&4u)!=0u?1024u:256u;
    [loop] while(top<end && visits<budget) {
        ++visits;
        uint next=GRID[top+3u],leaf=GRID[top+7u];
        bool overlap=intersectsNode(top,p,worldInv,distance);
        top=overlap?top+8u:next;
        if(!overlap || leaf==0u) continue;
        uint id=leaf-1u,at=gridShape(base,id),root=GRID[at+31u];
        if((id==self && root==1u) || POSED(at)) continue;
        SurfaceBound b=gridBound(at+28u);
        float3 o=b.local(p-gridRGB(at)),v=b.local(d),inv=inverseDirection(v);
        float t;
        if(root==1u) {
            if(interval(o,inv,-b.radii(),b.radii(),distance,t)) {
                distance=max(t,0.);
                hit=id;
            }
            continue;
        }
        uint triangle=meshIntersection(root,o,v,LEAVE(at),distance,visits,budget);
        if(triangle==65534u) return 65534u;
        if(triangle!=0u) hit=id;
    }
    return top<end?65534u:hit;
#endif
}
// The closest surface with its outward normal. Back is set when the ray meets a surface from
// behind, or starts inside a closed box.
uint fieldTrace(uint base,float3 p,float3 d,inout float distance,out float3 normal,out bool back) {
    normal=-d;
    back=false;
    uint hit=miss,visits=0u;
    float3 worldInv=inverseDirection(d);
    uint top=GRID[base+9u],end=GRID[base+4u];
    [loop] while(top<end && visits<1024u) {
        ++visits;
        uint next=GRID[top+3u],leaf=GRID[top+7u];
        bool overlap=intersectsNode(top,p,worldInv,distance);
        top=overlap?top+8u:next;
        if(!overlap || leaf==0u) continue;
        uint id=leaf-1u,at=gridShape(base,id),root=GRID[at+31u];
        if(POSED(at)) continue;
        SurfaceBound b=gridBound(at+28u);
        float3 o=b.local(p-gridRGB(at)),v=b.local(d),inv=inverseDirection(v);
        if(root==1u) {
            float t;
            if(interval(o,inv,-b.radii(),b.radii(),distance,t)) {
                float3 lo=(-b.radii()-o)*inv,hi=(b.radii()-o)*inv,entry=min(lo,hi),leave=max(lo,hi);
                bool within=t<-.001;
                float gone=min(leave.x,min(leave.y,leave.z));
                if(within && gone>=distance) continue;
                distance=within?gone:max(t,0.);
                hit=id;
                back=within;
                uint k=within?(leave.x<=min(leave.y,leave.z)?0u:(leave.y<=leave.z?1u:2u)):
                              (entry.x>=max(entry.y,entry.z)?0u:(entry.y>=entry.z?1u:2u));
                float3 local=0.;
                local[k]=(v[k]>0.)==within?1.:-1.;
                normal=normalize(b.world(local));
            }
            continue;
        }
        uint tri=meshIntersection(root,o,v,LEAVE(at),distance,visits,1024u);
        if(tri==65534u) break;
        if(tri!=0u) {
            hit=id;
            normal=normalize(b.world(cross(gridRGB(tri+3u),gridRGB(tri+6u))));
            back=dot(normal,d)>0.;
        }
    }
    return hit;
}
#undef GRID
#undef POSED
#undef LEAVE
