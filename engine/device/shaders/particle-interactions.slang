// Optional replacement for particleStep. No changes to the custom simulation ABI.
#include "particles.slang"

[[vk::binding(2,0)]] StructuredBuffer<float4> rules : register(t2);
[[vk::binding(5,0)]] RWStructuredBuffer<uint4> counters : register(u5);

struct SweepHit {
    float fraction;
    float3 point;
    float3 normal;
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

uint contacts(inout Particle s, float dt, out float3 point, out float3 normal, out float speed) {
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
                triangleHit(candidate,p,delta,r,a.xyz,rules[k+1].xyz,rules[k+2].xyz);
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
        if (impacts == 0) {
            point = hit.point;
            normal = hit.normal;
            speed = max(0.,-dot(v,normal));
        }
        ++impacts;
        float3 perpendicular = min(0.,dot(v,hit.normal))*hit.normal;
        v = (v-perpendicular)*(1.-config.reserved[1].x)-perpendicular*config.options.w;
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
                uint hits = contacts(s,dt,point,normal,speed);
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
            order[slot] = depthKey(slot,s);
        }
    }
}
