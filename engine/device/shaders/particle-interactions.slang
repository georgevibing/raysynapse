// Optional replacement for particleStep. No changes to the custom simulation ABI.
#include "particles.slang"

[[vk::binding(2,0)]] StructuredBuffer<float4> rules : register(t2);
[[vk::binding(5,0)]] RWStructuredBuffer<uint4> counters : register(u5);

struct SweepHit {
    float fraction;
    float3 point;
    float3 normal;
    float3 drift;
    bool stopped;
};

float entering(float3 offset, float3 delta, float r) {
    float b = dot(offset,delta);
    if (b >= 0.) return 2.;
    float c = dot(offset,offset) - r*r;
    if (c <= 0.) return 0.;
    // Subtracting two large squared distances loses small radii on long sweeps.
    float3 area = cross(offset,delta);
    float discriminant = dot(delta,delta)*(r*r)-dot(area,area);
    if (discriminant <= 0.) return 2.;
    return c/(sqrt(discriminant)-b);
}

void consider(inout SweepHit hit, float t, float3 p, float3 n) {
    if (t <= 1. && t < hit.fraction) {
        hit.fraction = t;
        hit.point = p;
        hit.normal = n;
    }
}

// Cast the sphere centre against a two-sided face, three finite edge cylinders
// and three vertex caps. Constrain each to its closest-feature region.
void triangleHit(inout SweepHit hit, float3 start, float3 delta, float r,
                 float3 a, float3 b, float3 c) {
    float3 lo = min(start,start+delta)-r, hi = max(start,start+delta)+r;
    if (any(lo > max(a,max(b,c))) || any(hi < min(a,min(b,c)))) return;
    float3 n = normalize(cross(b-a,c-a));
    float d = dot(start-a,n), speed = dot(delta,n);
    if (abs(d)>r && (d*speed >= 0. || abs(d)-r > abs(speed))) return;
    if (speed != 0. && d*speed <= 0.) {
        float t = max(0.,(abs(d)-r)/abs(speed));
        if (t <= 1. && t < hit.fraction) {
            float3 centre = start+t*delta;
            float3 p = centre-dot(centre-a,n)*n;
            if (dot(cross(b-a,p-a),n)>=0. && dot(cross(c-b,p-b),n)>=0. && dot(cross(a-c,p-c),n)>=0.) {
                consider(hit,t,p,speed<0. ? n : -n);
                return;
            }
        }
    }
    [loop] for (uint j=0; j<3; ++j) {
        float3 edge = b-a, offset = start-a;
        float len2 = dot(edge,edge);
        float te = entering(offset-dot(offset,edge)/len2*edge,delta-dot(delta,edge)/len2*edge,r);
        if (te <= 1. && te < hit.fraction) {
            float3 q = offset+te*delta;
            float u = dot(q,edge)/len2;
            float3 radial = q-u*edge;
            if (u>=0. && u<=1. && dot(q,cross(edge,n))>=0. && dot(radial,radial)>0.)
                consider(hit,te,a+u*edge,normalize(radial));
        }
        float tv = entering(offset,delta,r);
        if (tv <= 1. && tv < hit.fraction) {
            float3 q = offset+tv*delta;
            if (dot(q,edge)<=0. && dot(q,c-a)<=0. && dot(q,q)>0.) consider(hit,tv,a,normalize(q));
        }
        float3 swap = a;
        a = b; b = c; c = swap;
    }
}

// Closest point on a finite triangle with the sphere centre at the origin.
// Returning the material coordinates also gives the receiver velocity, even
// on an edge. If the face collapses inside a tick, the edges remain defined.
float3 edgeWeights(float3 a, float3 b) {
    float3 e=b-a;
    float t = saturate(-dot(a,e) / max(1.e-30,dot(e,e)));
    return float3(1.-t,t,0.);
}

float3 closestWeights(float3 a, float3 b, float3 c, out float3 separation) {
    float3 u=b-a, v=c-a;
    float3 n=cross(u,v);
    float nn=dot(n,n);
    if (nn>1.e-28) {
        float s=dot(cross(-a,v),n)/nn;
        float t=dot(cross(u,-a),n)/nn;
        if (s>=0. && t>=0. && s+t<=1.) {
            separation = -n*(dot(a,n)/nn);
            return float3(1.-s-t,s,t);
        }
    }
    float3 ab=edgeWeights(a,b), bc=edgeWeights(b,c), ca=edgeWeights(c,a);
    float3 x=-a-ab.y*u, y=-b-bc.y*(c-b), z=-c-ca.y*(a-c);
    float3 w=ab;
    separation=x;
    if (dot(y,y)<dot(x,x)) { separation=y; w=bc.zxy; }
    if (dot(z,z)<dot(separation,separation)) { separation=z; w=ca.yzx; }
    return w;
}

// A material point on the moving triangle travels linearly for this tick.
// Translation has a closed form in the receiver frame. Otherwise advance by
// at most the clear distance divided by maximum projected closing speed.
// Every barycentric velocity lies inside this bound (Tang et al., 2010).
void movingHit(inout SweepHit hit, float3 p, float3 delta, float r, float left,
               float3 a, float3 b, float3 c, float3 fromA, float3 fromB, float3 fromC) {
    float3 da=a-fromA, db=b-fromB, dc=c-fromC;
    if (all(da==db) && all(da==dc)) {
        float3 travel=da*left;
        triangleHit(hit,p+travel,delta-travel,r,a,b,c);
        if (hit.fraction<=1.) {
            hit.point -= travel*(1.-hit.fraction);
            hit.drift=da;
        }
        return;
    }
    float3 startA=lerp(a,fromA,left), startB=lerp(b,fromB,left), startC=lerp(c,fromC,left);
    float3 lo=min(min(a,min(b,c)),min(startA,min(startB,startC)));
    float3 hi=max(max(a,max(b,c)),max(startA,max(startB,startC)));
    if (any(min(p,p+delta)-r>hi) || any(max(p,p+delta)+r<lo)) return;
    float3 va=da*left-delta, vb=db*left-delta, vc=dc*left-delta;
    float t=0.;
    [loop] for (uint iteration=0; iteration<48; ++iteration) {
        float3 sep;
        float3 w=closestWeights((startA-p)+t*va,(startB-p)+t*vb,(startC-p)+t*vc,sep);
        float distance=length(sep);
        if (distance<=1.e-14) break;
        float3 n=sep/distance;
        float3 drift=w.x*da+w.y*db+w.z*dc;
        float gap=distance-r;
        float closing=max(dot(va,n),max(dot(vb,n),dot(vc,n)));
        if (closing<=0.) return;
        float next=t+gap/closing;
        if (gap<=max(5.e-8,5.e-6*r) || (next<=t && gap<=max(2.e-7,1.e-3*r))) {
            if (dot(drift*left-delta,n)<=0.) return;
            consider(hit,t,p+t*delta-sep,n);
            hit.drift=drift;
            return;
        }
        if (next<=t) break;
        if (next>1.) return;
        t=next;
    }
    // Never invent an impact at the iteration limit. Keep the last clear
    // centre and report the unresolved step in the diagnostic record.
    hit.fraction=t;
    hit.stopped=true;
}

uint contacts(inout Particle s, float dt, out float3 point, out float3 normal, out float speed,
              out float4 report) {
    report = float4(-1.,0.,0.,0.);
    float stepSeconds=dt;
    float3 p = s.priorSize.xyz, v = s.velocityLife.xyz;
    float r = s.priorSize.w;
    if (config.reserved[1].y > 0.) {
        p.y = max(p.y,config.physics.y+r);
        s.priorSize.y = p.y;
    }
    point = normal = 0.;
    speed = 0.;
    uint impacts = 0;
    [loop] for (uint bounce=0; bounce<3 && dt>0.; ++bounce) {
        float3 delta = dt*v;
        SweepHit hit = (SweepHit)0;
        hit.fraction = 2.;
        if (config.reserved[1].y > 0. && delta.y < 0.) {
            float t = max(0.,(config.physics.y+r-p.y)/delta.y);
            float3 q = p+t*delta;
            consider(hit,t,float3(q.x,config.physics.y,q.z),float3(0.,1.,0.));
        }
        uint n = min(32768u,uint(config.reserved[0].w));
        uint nodes = min(16383u,uint(config.reserved[1].z));
        uint best = 0u; // On equal fractions the floor wins, then original input order.
        uint cursor = 0u;
        float3 lo = min(p,p+delta)-r, hi = max(p,p+delta)+r;
        [loop] while (cursor<max(1u,nodes)) {
            uint first = 0u, end = n;
            if (nodes>0u) {
                uint branch = 45u+3u*n+2u*cursor;
                float4 low = rules[branch], high = rules[branch+1u];
                if (any(lo>high.xyz) || any(hi<low.xyz)) {
                    cursor = max(cursor+1u,uint(low.w));
                    continue;
                }
                uint run = uint(high.w);
                first = run >> 3u;
                end = min(n,first+(run & 7u));
            }
            ++cursor;
            [loop] for (uint i=first; i<end; ++i) {
                uint k = 45u+3u*i;
                float4 a = rules[k];
                uint priority = 1u+(nodes>0u ? uint(a.w) : i);
                SweepHit candidate = (SweepHit)0;
                candidate.fraction = 2.;
                if (config.reserved[1].w>1.) {
                    uint old=k+3u*n+2u*nodes;
                    movingHit(candidate,p,delta,r,dt/stepSeconds,a.xyz,rules[k+1].xyz,rules[k+2].xyz,
                              rules[old].xyz,rules[old+1].xyz,rules[old+2].xyz);
                } else triangleHit(candidate,p,delta,r,a.xyz,rules[k+1].xyz,rules[k+2].xyz);
                if (candidate.fraction < hit.fraction ||
                    (candidate.fraction == hit.fraction && priority < best)) {
                    hit = candidate;
                    best = priority;
                }
            }
        }
        if (hit.fraction>1.) {
            p += delta;
            break;
        }
        if (hit.stopped) {
            p += hit.fraction*delta;
            report.x=-2.;
            break;
        }
        float3 surface=hit.drift/stepSeconds;
        float3 relative=v-surface;
        if (impacts == 0) {
            // Children appear at tick end. Carry the impacted material
            // point there even if the particle itself bounces away.
            point = hit.point+surface*(dt*(1.-hit.fraction));
            normal = hit.normal;
            speed = max(0.,-dot(relative,normal));
            report = float4(1.-(dt/stepSeconds)*(1.-hit.fraction),surface);
        }
        ++impacts;
        float3 perpendicular = min(0.,dot(relative,hit.normal))*hit.normal;
        v = surface+(relative-perpendicular)*(1.-config.reserved[1].x)-perpendicular*config.options.w;
        p = hit.point + hit.normal*r;
        dt *= 1.-hit.fraction;
    }
    s.positionAge.xyz = p;
    s.velocityLife.xyz = v;
    return impacts;
}

// A lane owns one entire family. Visit leaves first so new children are only
// integrated on the next tick, and a parent never replaces a living child.
[numthreads(128,1,1)]
void particleInteract(uint3 id : SV_DispatchThreadID) {
    uint root = id.x, count = capacity();
    if (root >= count) return;
    uint roots = uint(config.reserved[0].x);
    uint width = uint(config.reserved[0].y);
    Particle inactive = (Particle)0;
    inactive.positionAge.w = -1.;
    if (root >= roots*width) {
        pool[root] = inactive;
        counters[root] = uint4(0);
        if (config.reserved[1].w>0.) counters[count+root]=asuint(float4(-1.,0.,0.,0.));
        order[root] = uint2(EMPTY,root);
        return;
    }
    if (root >= roots) return;
    float dt = config.origin.w;
    uint tick = uint(round(config.control.x/dt));
    bool restart = config.control.x <= dt;
    uint active = uint(config.setup.y);
    [loop] for (int generation=int(config.reserved[0].z); generation>=0; --generation) {
        uint level = uint(generation);
        uint base = level*5u;
        uint4 rule = uint4(rules[base]);
        uint2 range = uint2(rules[base+4u].xy);
        [loop] for (uint index=range.x; index<range.y; ++index) {
            uint slot = index*roots+root;
            Particle s = inactive;
            uint4 history = uint4(level,0,0,0);
            float4 report=float4(-1.,0.,0.,0.);
            if (!restart) {
                history = counters[slot];
                history.x = level;
                if (slot < active) s = pool[slot];
            }
            uint seed = mixBits(slot ^ mixBits(uint(config.control.w)) ^ (tick*0x7feb352du));
            if (s.positionAge.w >= 0.) {
                s = integrate(s,dt);
                float3 point, normal;
                float speed;
                uint hits = contacts(s,dt,point,normal,speed,report);
                bool died = s.positionAge.w >= s.velocityLife.w;
                history.y += hits;
                history.z += died ? 1u : 0u;
                if ((hits>0 && rule.x==1u && speed>=rules[base+4u].z) || (died && rule.x==2u)) {
                    [loop] for (uint i=0; i<rule.y; ++i) {
                        uint child = (rule.w + (index-range.x)*rule.y + i)*roots + root;
                        if (child >= active || pool[child].positionAge.w >= 0.) {
                            ++history.w;
                            continue;
                        }
                        float4 launch = rules[base+1u], variation = rules[base+2u];
                        float3 p = rule.x==1u ? point+normal*launch.w : s.positionAge.xyz;
                        if (config.reserved[1].y > 0.) p.y = max(p.y,config.physics.y+launch.w);
                        float3 v = launch.xyz + noise3(mixBits(seed ^ mixBits(rule.z) ^ child))*variation.xyz;
                        Particle born;
                        born.positionAge = float4(p,0.);
                        born.priorSize = float4(p,launch.w);
                        born.velocityLife = float4(v,variation.w);
                        born.style = rules[base+3u];
                        pool[child] = born;
                        order[child] = depthKey(child,born);
                    }
                }
                if (died) s.positionAge.w = -1.;
            } else if (slot < active && level==0u && config.control.y>0. &&
                       random01(seed,6u) < spawnProbability(dt)) {
                s = emitParticle(slot,seed);
                if (config.reserved[1].y>0.) {
                    s.positionAge.y = max(s.positionAge.y, config.physics.y+s.priorSize.w);
                    s.priorSize.y = s.positionAge.y;
                }
            }
            pool[slot] = s;
            counters[slot] = history;
            if (config.reserved[1].w>0.) counters[count+slot]=asuint(report);
            order[slot] = depthKey(slot,s);
        }
    }
}
