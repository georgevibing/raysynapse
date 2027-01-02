// SPDX-License-Identifier: MIT
// Rays through the triangle trees of diffuse-grid.slang, for the capture passes and the
// traced occlusion pass.
#ifdef DIFFUSE_CAPTURE
#define GRID diffuseData
#else
#define GRID lightSet
#endif
static const uint miss=fieldMiss;
// The tree of an animated mesh holds its rest pose, which is wrong for rays from its own surface.
#ifdef FIELD_ONLY
#define POSED(at) (GRID[(at)+30u]>=GRID[GRID[base+23u]+27u])
// These rays start on the surface that the camera sees. A simplified version of that mesh can lie slightly in front of
// it, so the ray starts inside and must leave it: back faces do not count within this distance.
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
uint meshIntersection(uint root,float3 o,float3 v,float leave,inout float distance,inout uint visits,uint budget,bool anyHit=false,float stopAt=-1.) {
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
                if(triangleHit(first+9u*j,o,v,leave,distance)) {
                    closest=first+9u*j;
                    if(anyHit || distance<=stopAt) return closest;
                }
        }
    }
    return node<stop?65534u:closest;
}

#if defined(CONTACT_QUERY) || (defined(AT_POINTS) && defined(HORIZON) && !defined(WEB) && !defined(RAYSYNAPSE_EXPERIMENTAL_PANEL_GI) && !defined(FIELD_QUERY) && !defined(DIFFUSE_QUERY))
#define FLAT_CONTACT 1
#endif
#if defined(FLAT_CONTACT) || defined(POINT_SKY)
// The attenuation of an aperture shadow is flat to the near distance
// and zero by the far one. A late blocker has lower confidence. As the
// budget runs out, allow less and less additional shadow. Keep every
// earlier hit at its original strength. A return value of true means
// even a closer hit cannot darken the ray further. Only for visibility,
// never use this upper bound as a geometric distance.
bool skyVisibility(float reach,uint index,float trial,inout float distance) {
    float fade=saturate((float(index)-191.)/64.);
    float bound=reach*lerp(fieldSkyReach,fieldSkyCorner,fade);
    distance=min(distance,max(trial,bound));
    return distance<=bound;
}
// An 8x8 block of points can enter dozens of meshes at different times. Walk
// just one node per lane per iteration. Entering a mesh saves one return address,
// so neighbouring lanes can continue through the top tree while this one descends.
// Reuse the same box and triangle tests, order, visit budget and incomplete-hit rules.
uint pointTrace(uint base,uint self,float3 p,float3 d,inout float distance,uint budget,
                bool surface,bool anyHit,out float3 normal,out bool back,float skyReach=0.) {
    normal=-d; back=false;
    float3 worldInv=inverseDirection(d);
    float3 o=p,v=d,inv=worldInv;
    float leave=0.;
    uint node=GRID[base+9u],end=GRID[base+4u];
    uint resume=0u,stop=end,instance=miss,nearest=0u;
    uint hit=miss,winning=0u;
    [loop] for(uint visits=0u;visits<budget && node<stop;++visits) {
        uint next=GRID[node+3u],leaf=GRID[node+7u],first=node+8u;
        bool overlap=intersectsNode(node,o,inv,distance);
        node=overlap?first:next;
        [branch] if(overlap && leaf!=0u) {
            if(instance==miss) {
                uint id=leaf-1u,at=gridShape(base,id),root=GRID[at+31u];
                if(POSED(at) || (!surface && id==self && root==1u)) continue;
                SurfaceBound b=gridBound(at+28u);
                float3 from=b.local(p-gridRGB(at)),dir=b.local(d),reciprocal=inverseDirection(dir);
                if(root!=1u) {
                    o=from;v=dir;inv=reciprocal;leave=LEAVE(at);
                    instance=id;resume=node;node=root;stop=GRID[root+3u];
                } else {
                    float t;
                    if(interval(from,reciprocal,-b.radii(),b.radii(),distance,t)) {
                        if(anyHit) return id;
                        if(surface) {
                            float3 lo=(-b.radii()-from)*reciprocal,hi=(b.radii()-from)*reciprocal;
                            float3 entry=min(lo,hi),exit=max(lo,hi);
                            bool within=t<-.001;
                            float gone=min(exit.x,min(exit.y,exit.z));
                            if(within && gone>=distance) continue;
                            distance=within?gone:max(t,0.);
                            back=within;
                            uint k=within?(exit.x<=min(exit.y,exit.z)?0u:(exit.y<=exit.z?1u:2u)):
                                          (entry.x>=max(entry.y,entry.z)?0u:(entry.y>=entry.z?1u:2u));
                            float3 local=0.;
                            local[k]=(dir[k]>0.)==within?1.:-1.;
                            normal=normalize(b.world(local));
                        } else if(skyReach>0.) {
                            if(skyVisibility(skyReach,visits,max(t,0.),distance)) return id;
                        } else distance=max(t,0.);
                        hit=id;winning=0u;
                    }
                }
            } else {
                node=next;
                [loop] for(uint j=0u;j<leaf;++j) {
                    uint tri=first+9u*j;
                    float trial=distance;
                    if(triangleHit(tri,o,v,leave,trial)) {
                        if(skyReach>0.) {
                            if(skyVisibility(skyReach,visits,trial,distance)) return instance;
                        } else distance=trial;
                        if(anyHit) return instance;
                        nearest=tri;
                    }
                }
            }
        }
        if(instance!=miss && node>=stop) {
            if(nearest!=0u) {
                hit=instance;
                winning=nearest;
                nearest=0u;
            }
            instance=miss;
            node=resume;stop=end;o=p;v=d;inv=worldInv;
        }
    }
    // A partial mesh reduces the limit but cannot replace the last complete hit.
    if(!surface && node<stop) return miss-1u;
    if(surface && winning!=0u) {
        uint at=gridShape(base,hit);
        SurfaceBound b=gridBound(at+28u);
        normal=normalize(b.world(cross(gridRGB(winning+3u),gridRGB(winning+6u))));
        back=fieldBack(GRID[at+26u],d,normal);
    }
    return hit;
}
#endif
// A light point can stop sooner. On exhaustion return the reserved
// incomplete result even if the walk has found a hit so far.
// A distance fade can stop once all nearer hits give the same answer.
// Keep the nested software walk as a reference for the flat version.
// Leave stopAt negative when a caller needs the actual closest hit.
uint firstSurface(uint base,uint self,float3 p,float3 d,inout float distance,bool anyHit=false,uint cap=1024u,float stopAt=-1.) {
    if(!(distance>.0001)) return miss;
#ifdef FLAT_CONTACT
#ifdef CONTACT_QUERY
    // A simplified mesh may lie in front of the ray origin. The closest hit
    // alone cannot tell what lies behind it when triangleHit rejects it.
    if(self==miss && cap==1024u) {
        RayDesc ray={p,.0001,d,distance};
        RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES | RAY_FLAG_FORCE_OPAQUE> q;
        // Visibility alone can stop at any unambiguous blocker. Lamp
        // attribution still needs the closest surface.
        q.TraceRayInline(diffuseScene,anyHit?RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH:0u,1,ray);
        while(q.Proceed()) {}
        if(q.CommittedStatus()!=COMMITTED_TRIANGLE_HIT) return miss;
        uint winner=gridSlot(base,q.CommittedInstanceID());
        if(winner<miss-1u) {
            uint at=gridShape(base,winner);
            float limit=q.CommittedRayT();
            if(GRID[at+31u]>2u && !POSED(at) && limit>max(.0001,LEAVE(at)) && limit<distance) {
                distance=limit;
                return winner;
            }
        }
    }
#endif
    float3 unused;
    bool ignored;
    return pointTrace(base,self,p,d,distance,min(cap,(GRID[base+10u]&4u)!=0u?1024u:256u),false,anyHit,unused,ignored);
#elif defined(DIFFUSE_QUERY)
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
    uint budget=min(cap,(GRID[base+10u]&4u)!=0u?1024u:256u);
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
                if(anyHit) return id;
                distance=max(t,0.);
                if(distance<=stopAt) return id;
                hit=id;
            }
            continue;
        }
        uint triangle=meshIntersection(root,o,v,LEAVE(at),distance,visits,budget,anyHit,stopAt);
        if(triangle==65534u) return 65534u;
        if(triangle!=0u) {
            if(anyHit || distance<=stopAt) return id;
            hit=id;
        }
    }
    return top<end?65534u:hit;
#endif
}
// Only for yes/no occlusion. Exhausting either visit budget counts as blocked.
// Keep the nearest hit for emitter identity, depth, normals and probe relocation.
bool reachesLight(uint base,uint self,float3 p,float3 d,float distance) {
    float limit=distance;
    return firstSurface(base,self,p,d,limit,true)==miss;
}
// Test just one selected instance. The software tree and inline queries use the same
// analytic exit for a closed box and the same winding and inverse transpose for triangles.
bool fieldInstance(uint base,uint id,float3 p,float3 d,inout float distance,inout uint visits,
                   inout float3 normal,inout bool back,inout uint hit,inout uint offset) {
    uint at=gridShape(base,id),root=GRID[at+31u];
    if(POSED(at)) return true;
#ifdef FIELD_QUERY
    if(root==2u) return false; // No triangles in the software tree for this draw.
#endif
    SurfaceBound b=gridBound(at+28u);
    float3 o=b.local(p-gridRGB(at)),v=b.local(d),inv=inverseDirection(v);
    if(root==1u) {
        float t;
        if(interval(o,inv,-b.radii(),b.radii(),distance,t)) {
            float3 lo=(-b.radii()-o)*inv,hi=(b.radii()-o)*inv,entry=min(lo,hi),leave=max(lo,hi);
            bool within=t<-.001;
            float gone=min(leave.x,min(leave.y,leave.z));
            if(within && gone>=distance) return true;
            distance=within?gone:max(t,0.);
            hit=id;
            offset=2u;
            back=within;
            uint k=within?(leave.x<=min(leave.y,leave.z)?0u:(leave.y<=leave.z?1u:2u)):
                          (entry.x>=max(entry.y,entry.z)?0u:(entry.y>=entry.z?1u:2u));
            float3 local=0.;
            local[k]=(v[k]>0.)==within?1.:-1.;
            normal=normalize(b.world(local));
        }
        return true;
    }
    uint tri=meshIntersection(root,o,v,LEAVE(at),distance,visits,1024u);
    if(tri==65534u) return false;
    if(tri!=0u) {
        hit=id;
        offset=tri-root;
        normal=normalize(b.world(cross(gridRGB(tri+3u),gridRGB(tri+6u))));
        back=fieldBack(GRID[at+26u],d,normal);
    }
    return true;
}
#ifdef CONTACT_QUERY
// The nearest triangle was a back face too close to the camera surface.
// Keep looking on the original segment. A second query exposes every
// triangle, so the leave test applies separately to each mesh. Do not
// commit a hit. A tied surface must remain visible for the fallback.
bool contactRetry(uint base,float3 p,float3 d,inout float distance,out float3 normal,out bool back,out uint id) {
    id=miss;
    normal=-d;
    back=false;
    RayDesc ray={p,.0001,d,distance};
    RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES | RAY_FLAG_FORCE_NON_OPAQUE> q;
    q.TraceRayInline(diffuseScene,0,1,ray);
    float best=distance;
    uint visits=0u;
    while(q.Proceed()) {
        uint candidate=gridSlot(base,q.CandidateInstanceID());
        if(candidate>=miss-1u || ++visits>1024u) return false;
        uint at=gridShape(base,candidate),primitive=q.CandidatePrimitiveIndex();
        float t=q.CandidateTriangleRayT();
        if(POSED(at) || GRID[at+31u]<=2u || primitive>=GRID[at+25u] || !(t>.0001 && t<distance)) return false;
        uint first=GRID[at+24u]+3u*primitive;
        uint3 index=uint3(fieldIndices[first],fieldIndices[first+1u],fieldIndices[first+2u]);
        if(any(index>=GRID[at+27u])) return false;
        // Recreate the centred mesh coordinates from the software tree.
        // The hardware distance alone can move a contact across a texel.
        SurfaceBound b=gridBound(at+28u);
        float3 middle=gridRGB(at);
        float3 origin=mul(q.CandidateWorldToObject3x4(),float4(middle,1.));
        if((GRID[at+26u]&1u)!=0u) index.yz=index.zy;
        float3 a=fieldVertices[4u*index.x].xyz-origin;
        float3 u=(fieldVertices[4u*index.y].xyz-origin)-a;
        float3 v=(fieldVertices[4u*index.z].xyz-origin)-a;
        float3 face=b.world(cross(u,v));
        float3 o=b.local(p-middle),dir=b.local(d);
        float3 h=cross(dir,v),s=o-a,bary=cross(s,u);
        float det=dot(u,h);
        if(abs(det)<1.e-12) return false;
        // Check the same three edges as triangleHit. A translation parallel
        // to the plane can change coverage without changing the distance.
        float3 hit=float3(dot(s,h),dot(dir,bary),dot(v,bary))/det;
        if(!all(isfinite(hit)) || min(hit.x,hit.y)< -1.e-6 || hit.x+hit.y>1.000001 ||
           !(hit.z>.0001 && hit.z<distance) || abs(hit.z-t)>max(.0001,t*.00001)) return false;
        t=hit.z;
        // A grazing ray can flip sides between spaces. Keep the original
        // tree as the authority for that boundary and for distance ties.
        float area=dot(face,face),side=dot(d,face);
        if(!(area>0. && isfinite(area)) || side==0. || (side>0.)!=(det<0.) || t==LEAVE(at)) return false;
        if(t<LEAVE(at) && side>0.) continue;
        if(id!=miss && abs(t-best)<=max(.0001,best*.00001)) return false;
        if(t>=best) continue;
        best=t;
        id=candidate;
        normal=face*rsqrt(area);
        back=fieldBack(GRID[at+26u],d,normal);
    }
    // A repeat query should encounter at least the original triangle.
    // Leave the original distance untouched for every software retry.
    if(visits==0u) return false;
    distance=best;
    return true;
}
#endif
// A back hit starts inside a box or meets a one-sided triangle from behind.
// On a two-sided triangle the normal faces the ray origin.
uint fieldTrace(uint base,float3 p,float3 d,inout float distance,out float3 normal,out bool back,out uint offset) {
    offset=0u;
    normal=-d;
    back=false;
    uint hit=miss,visits=0u;
#ifdef FIELD_QUERY
    if(!(distance>.0001)) return miss;
    uint winner,primitiveId;
    float limit;
    {
        RayDesc ray={p,.0001,d,distance};
        RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES | RAY_FLAG_FORCE_OPAQUE> q;
        q.TraceRayInline(diffuseScene,0,1,ray);
        while(q.Proceed()) {}
        if(q.CommittedStatus()!=COMMITTED_TRIANGLE_HIT) return miss;
        winner=gridSlot(base,q.CommittedInstanceID());
        primitiveId=q.CommittedPrimitiveIndex();
        limit=q.CommittedRayT();
    }
    if(winner<miss-1u) {
        uint at=gridShape(base,winner),root=GRID[at+31u];
#ifdef CONTACT_QUERY
        if(POSED(at) || limit<=.0001 || limit>=distance)
            return pointTrace(base,miss,p,d,distance,1024u,true,false,normal,back);
#endif
        if(root==1u) {
            // Closed boxes have analytic entry and exit, independent of source winding.
            float guard=max(.0001,limit*.00001);
            float exact=min(distance,limit+guard);
            if(fieldInstance(base,winner,p,d,exact,visits,normal,back,hit,offset) &&
               hit!=miss && abs(exact-limit)<=guard) {
                distance=exact;
                return hit;
            }
            hit=miss;
            normal=-d;
            back=false;
        } else if(root>2u && primitiveId<GRID[at+25u]) {
            // Primitive IDs are local to the original draw, before the software tree's sort.
            uint first=GRID[at+24u]+3u*primitiveId;
            uint3 index=uint3(fieldIndices[first],fieldIndices[first+1u],fieldIndices[first+2u]);
            if(all(index<GRID[at+27u])) {
                float3 a=fieldVertices[4u*index.x].xyz;
                float3 u=fieldVertices[4u*index.y].xyz-a;
                float3 v=fieldVertices[4u*index.z].xyz-a;
                // Match diffuseCorners on mirrored draws, then apply the inverse transpose.
                float3 face=gridBound(at+28u).world(cross(u,v));
                if((GRID[at+26u]&1u)!=0u) face=-face;
                float area=dot(face,face);
                if(area>0. && isfinite(area)) {
#ifdef CONTACT_QUERY
                    // triangleHit only rejects a close *back* face. Check
                    // before fieldBack can reverse a two-sided normal.
                    if(limit<=LEAVE(at) && dot(d,face)>=0.) {
                        uint retry;
                        if(contactRetry(base,p,d,distance,normal,back,retry)) return retry;
                        return pointTrace(base,miss,p,d,distance,1024u,true,false,normal,back);
                    }
#endif
                    normal=face*rsqrt(area);
                    back=fieldBack(GRID[at+26u],d,normal);
                    distance=limit;
                    return winner;
                }
            }
        }
    }
    // Retry ambiguous hits with the ordinary software traversal and its visit limit.
#ifdef CONTACT_QUERY
    return pointTrace(base,miss,p,d,distance,1024u,true,false,normal,back);
#else
    visits=offset=0u;
#endif
#endif
#ifndef CONTACT_QUERY
    float3 worldInv=inverseDirection(d);
    uint top=GRID[base+9u],end=GRID[base+4u];
    [loop] while(top<end && visits<1024u) {
        ++visits;
        uint next=GRID[top+3u],leaf=GRID[top+7u];
        bool overlap=intersectsNode(top,p,worldInv,distance);
        top=overlap?top+8u:next;
        if(!overlap || leaf==0u) continue;
        if(!fieldInstance(base,leaf-1u,p,d,distance,visits,normal,back,hit,offset)) {
            offset=1u;
            break;
        }
    }
    offset=fieldHitOffset(hit,offset,top<end);
    return hit;
#endif
}
uint fieldTrace(uint base,float3 p,float3 d,inout float distance,out float3 normal,out bool back) {
#if defined(FLAT_CONTACT) && !defined(CONTACT_QUERY)
    return pointTrace(base,miss,p,d,distance,1024u,true,false,normal,back);
#else
    uint ignored;
    return fieldTrace(base,p,d,distance,normal,back,ignored);
#endif
}
#if defined(DIFFUSE_FIELD) && !defined(FIELD_QUERY)
// The tree and ray are identical across the passes of this draw. Recompute
// the exact intersection instead of using the rounded visibility plane.
bool fieldRepeat(uint base,uint record,float3 p,float3 d,inout float distance,out float3 n,out bool back,out uint id) {
    uint offset=fieldHitWord(record);
    n=-d;
    back=false;
    id=miss;
    if(offset==0u) return true;
    if(offset==1u) return false;
    uint shape=fieldHitShape(record);
    if(shape>=GRID[base]) return false;
    uint at=gridShape(base,shape),root=GRID[at+31u];
    if(offset==2u) {
        uint visits=0u,unused=0u;
        fieldInstance(base,shape,p,d,distance,visits,n,back,id,unused);
        return id!=miss;
    }
    if(root<=2u || offset<8u) return false;
    if(root+offset+9u>GRID[root+3u]) return false;
    uint tri=root+offset;
    SurfaceBound b=gridBound(at+28u);
    if(!triangleHit(tri,b.local(p-gridRGB(at)),b.local(d),0.,distance)) return false;
    id=shape;
    n=normalize(b.world(cross(gridRGB(tri+3u),gridRGB(tri+6u))));
    back=fieldBack(GRID[at+26u],d,n);
    return true;
}
#endif
#undef GRID
#ifdef FLAT_CONTACT
#undef FLAT_CONTACT
#endif
#undef POSED
#undef LEAVE
