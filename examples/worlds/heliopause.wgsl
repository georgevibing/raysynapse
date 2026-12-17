// Heliopause. Distances are in metres, with Y up.
const LOOP_SECONDS = 18.;
const TAU = 6.28318530718;
const GATE = vec3f(0, 9.0, 0);
const LIGHT = vec3f(1, 0.63, 0.30);
const GOLD = vec3f(1, 0.35, 0.045);

fn hash2(p: vec2f) -> f32 {
    let v = bitcast<vec2u>(vec2i(p));
    var h = v.x * 1597334677u + v.y * 3812015801u;
    h = (h ^ (h >> 16u)) * 2246822519u;
    return f32(h ^ (h >> 13u)) * 2.3283064e-10;
}

fn noise(p: vec2f) -> f32 {
    let base = bitcast<vec2u>(vec2i(floor(p)));
    let origin = base.x * 1597334677u + base.y * 3812015801u;
    var h = origin + vec4u(0, 1597334677u, 3812015801u, 1114383182u);
    h = (h ^ (h >> vec4u(16))) * 2246822519u;
    let v = vec4f(h ^ (h >> vec4u(13))) * 2.3283064e-10;
    let d = fract(p);
    let s = d * d * (3 - 2*d);
    let a = mix(v.xz, v.yw, s.x);
    return mix(a.x, a.y, s.y);
}

fn fbm(p: vec2f) -> f32 {
    let warp = mat2x2f(1.7, 1.26, -1.26, 1.7);
    var uv = p;
    var a = 0.52;
    var v = 0.;
    for (var i = 0; i < 6; i++) {
        v += noise(uv) * a;
        uv = warp * uv + 9.5;
        a *= 0.51;
    }
    return v;
}

fn square(x: f32) -> f32 {
    return x*x;
}

fn safeInv(v: vec3f) -> vec3f {
    return select(vec3f(-1), vec3f(1), v >= vec3f(0)) / max(abs(v), vec3f(1e-6));
}

fn sky(ro: vec3f, rd: vec3f, sun: vec3f, t: f32) -> vec3f {
    let d = length(rd - sun);
    let glow = 1.0 / (0.18 + 1.55*d);
    let up = max(0., rd.y);
    let wind = 0.075 * vec2f(cos(t*TAU/LOOP_SECONDS), sin(t*TAU/LOOP_SECONDS));
    let uv = rd.xz / (0.084 + up);
    let medium = smoothstep(0.01,0.12,up);
    let high = smoothstep(0.04,0.25,up);
    let scatter = vec3f(1,0.302,0.071);
    let air = mix(vec3f(1.95,0.56,0.12), vec3f(0.48,0.104,0.034),high) * (0.61+glow*0.49);
    var trans = 1.;
    var lighting = vec3f(0.);
    // Intersect a bank of illuminated dust clouds. The horizon offset compresses
    // the layer in the distance and keeps the grazing view finite.
    for (var i = 0; i < 13; i++) {
        let v = f32(i)/12.;
        let q = uv * (1.84 + 0.067*v) + ro.xz*0.0016 + wind + 33.;
        let swirl = fbm(q*2.24 + 7. + v*0.047);
        let life = fbm(q*1.6 + swirl*1.32 + v*0.076);
        let bank = noise(q*0.63 + 3.8);
        let fine = fbm(q*9.7 + swirl*1.6);
        let fill = life*0.57 + swirl*0.19 + bank*0.16 + fine*0.08;
        let cover = 0.49 - 0.035*medium - 0.084*high + 0.015*smoothstep(-0.88,-0.41,rd.x);
        let density = max(0., fill - cover - 0.56*square(v-0.44));
        let opacity = 1.-exp(-density*7.1);
        let hot = square(1.-smoothstep(0.0,0.18,density)) * square(0.11+1.24*v);
        let bounce = mix(vec3f(0.025,0.009,0.007),vec3f(0.068,0.022,0.015),life);
        let radiance = bounce * (0.32+fine*1.12) + scatter * glow*hot*(1.+3.*square(fine));
        lighting += trans*opacity*radiance;
        trans *= 1.-opacity;
    }
    let sunDisk = 46.*(1.-smoothstep(0.008,0.010,d));
    let glint = vec3f(1,0.55,0.19) * (0.00049 / (0.00008 + d*d) + sunDisk);
    let clouds = lighting + air*trans + scatter * (0.018 + 0.16*(1.-high))*glow;
    return mix(vec3f(1.37,0.44,0.13), clouds, smoothstep(0.,0.042,up)) + glint;
}

// Drifts wind across the basin. Height and slope change gradually on the windward
// side, with a much sharper lip on the crest and overlapping lee slopes.
fn dunes(xz: vec2f) -> f32 {
    let v = noise(xz * 0.051 + vec2f(18, 19));
    let bank = noise(xz * 0.025 + 17.);
    let u = (xz.y * 0.36 - xz.x * 0.069) + v * 3.2 + bank * 4.9;
    let ridge = 1. - sqrt(0.018 + 0.5 + 0.5 * sin(u));
    let minor = noise(xz * vec2f(0.086, 0.13) + v);
    let ripple = 0.155*sqrt(square(sin(u*1.98+v*2.16)) + 0.07);
    let drift = 2.1*bank + (1.22 + 0.39*v)*ridge + 0.48*minor + ripple - 1.62;
    // Wind packs a continuous apron over the lower ring and its foundation.
    let apron = (1.-smoothstep(4.,12.,abs(xz.y-2.8))) * (1.-smoothstep(17.,25.,abs(xz.x)));
    let mound = smoothstep(4.,11.4,abs(xz.x)) * (0.32+0.69*minor);
    return mix(drift,max(drift,-0.26+0.16*v)+mound,apron);
}

fn edgeOfBasin(xz: vec2f) -> f32 {
    return max(abs(xz.x)*1.6 - 50., abs(xz.y+4.) - 80.);
}

fn cliffHeight(xz: vec2f) -> f32 {
    let p = xz*vec2f(0.029, 0.023) + 35.;
    let main = noise(p+0.19*noise(p*2.7));
    let cleft = noise(p*3.48 + 0.13*main);
    let scree = noise(p*9.24);
    let bed = 13. * smoothstep(0.32, 0.72, main + (cleft - 0.5) * 0.26 + (scree-0.5)*0.16) + 2.8*cleft + 1.48*scree;
    let valley = smoothstep(13., 82., abs(xz.x-0.37*xz.y));
    return (0.43 + 0.57*valley) * (bed + 0.20*sin(4.2*bed)) * smoothstep(0., 64., edgeOfBasin(xz));
}

// Broken caprock emerges through the drifts. Bias the largest ledge towards
// the near side of the basin, with smaller, partially buried stones below.
fn rubble(xz: vec2f) -> f32 {
    if (xz.y < -12. || xz.y > 84.) { return 0.; }
    let ledge = 1.-smoothstep(0.37,1.19,length((xz-vec2f(5.,58.))/vec2f(8.,4.)));
    let outcrop = noise(xz * vec2f(0.21,0.32) + 2.71);
    let pocket = smoothstep(0.61,0.85,outcrop);
    if (ledge + pocket <= 0.) { return 0.; }
    let rock = noise(xz * vec2f(0.68,0.86));
    let split = noise(xz * vec2f(2.4,2.8));
    let crumble = noise(xz*15.3);
    let bed = max(0.,0.78*rock + 0.19*split + 0.065*crumble - 0.44);
    let shard = smoothstep(0.06,0.24,bed);
    let plateau = (0.42 + 0.36*shard + 0.024*crumble + 0.083*split) * ledge;
    let broken = 0.23 * (0.46*shard + 0.47*bed) * pocket;
    return (plateau + broken)*smoothstep(-12.,0.,xz.y)*(1.-smoothstep(74.,84.,xz.y));
}

fn height(xz: vec2f) -> f32 {
    let sand = dunes(xz) + rubble(xz);
    if (edgeOfBasin(xz) < 0.) { return sand; }
    return sand + cliffHeight(xz);
}

fn groundHit(ro: vec3f, rd: vec3f, until: f32) -> f32 {
    if (rd.y >= 0. && ro.y > 24.) { return until; }
    var along = max(0.04, (ro.y-24.) / max(-rd.y, 1.e-6));
    var before = 0.;
    // Keep successive samples aligned along each ridge. A variable step driven by
    // the height error can skip a narrow peak for just one row of grazing rays.
    let stride = 0.0076 * max(length(rd.xz),0.84);
    for (var i = 0; i < 610; i++) {
        let p = ro + rd * along;
        if (along >= until || (rd.y > 0. && p.y > 24.)) { return until; }
        let edge = edgeOfBasin(p.xz);
        if (p.y < 5.2 || edge > 0.) {
            if (p.y - height(p.xz) < 0.003) {
                var a = before;
                var b = along;
                for (var j = 0; j < 6; j++) {
                    let mid = 0.5 * (a + b);
                    let u = ro + rd * mid;
                    if (u.y > height(u.xz)) { a = mid; }
                    else { b = mid; }
                }
                return 0.5*(a + b);
            }
        }
        before = along;
        along += 0.075 + stride * along;
    }
    return until;
}

fn sandPattern(xz: vec2f) -> f32 {
    let curl = noise(2.4*xz);
    let grain = noise(55.*xz);
    let stretch = noise(xz*0.54);
    let wave = dot(xz, vec2f(7.5,18.3)) + 10.1*noise(xz*0.43) + curl * 1.9;
    return sin(wave + 0.54*sin(wave)) * (0.27 + 0.47*stretch)
        + 0.46*curl + 0.25*grain + 0.1*noise(xz*13.4);
}

fn soilNormal(p: vec3f, dist: f32) -> vec3f {
    let d = vec2f(0.017 + dist * 0.0005, 0);
    var n = vec3f(height(p.xz-d.xy) - height(p.xz+d.xy),
                  2.*d.x, height(p.xz-d.yx) - height(p.xz+d.yx));
    let ripple = (1.-smoothstep(4., 39., dist)) * 0.006;
    if (ripple > 0.) {
        n += ripple * vec3f(sandPattern(p.xz-d.xy) - sandPattern(p.xz+d.xy), 0.,
                            sandPattern(p.xz-d.yx) - sandPattern(p.xz+d.yx));
    }
    return normalize(n);
}

// A trapped star contracts, punches through the iris and throws up the dunes.
// All drivers are local functions of the 18 s clock so seeking works in reverse.
fn charge(t: f32) -> f32 {
    return smoothstep(2.4,6.6,t) * (1.-smoothstep(10.3,11.9,t));
}

fn totality(t: f32) -> f32 {
    return smoothstep(4.2,7.36,t) * (1.-smoothstep(10.15,10.96,t));
}

fn burst(t: f32) -> f32 {
    return smoothstep(10.3,10.88,t) * exp(-max(0.,t-10.88)*2.16);
}

fn gearbox(t: f32) -> f32 {
    return t/LOOP_SECONDS + 4.*smoothstep(3.,11.18,t);
}

// Each loop advances the main drive by five of its 24 sections.
// The gate is built from turned profiles, interrupted by segmented casings and
// the four pairs of long clamps. The pass through the middle stays open.
fn crossSection(p: vec2f, halfExtents: vec2f) -> f32 {
    let v = abs(p) - halfExtents;
    return max(max(v.x, v.y), (v.x + v.y + min(0.113, min(halfExtents.x,halfExtents.y)*0.43))*0.707107);
}

fn sector(turn: f32, radius: f32, count: f32, halfWidth: f32) -> f32 {
    return (abs(fract(turn*count + 0.5)-0.5) - halfWidth) * radius * (TAU/count);
}

fn gateSdf(p: vec3f, t: f32) -> f32 {
    let r = length(p.xy);
    let z = abs(p.z);
    let rz = vec2f(r, z);
    if (r < 8. || r > 25.) { return abs(r-16.) - 7.1; }
    let turn = atan2(p.y, p.x) / TAU;
    let travel = gearbox(t);
    let spin = turn + travel/24.;
    let flare = charge(t);
    let lock = sector(turn + 0.0625, r, 8., 0.068);
    let rim = min(crossSection(rz - vec2f(18.8,0), vec2f(1.89,2.52)),
                  crossSection(rz - vec2f(13.13,0), vec2f(2.56,1.55)));
    let cap = max(crossSection(rz - vec2f(18.9,0), vec2f(1.97, 2.89)),
                  sector(turn, r, 32., 0.488));
    let casing = max(crossSection(rz - vec2f(19.1,0), vec2f(1.98, 3.12)),
                   sector(turn, r, 16., 0.37));
    let jaw = max(crossSection(rz - vec2f(19.4,0), vec2f(2.49, 3.28)),
                  sector(turn+0.0625, r, 8., 0.048));
    let strut = max(crossSection(rz - vec2f(16.1,0), vec2f(1.03, 1.22)),
                    sector(turn+0.0625, r, 8., 0.021));
    let rib = max(crossSection(rz - vec2f(14.32,0), vec2f(1.49, 1.95)),
                  sector(spin, r, 24., 0.486));
    let inner = min(crossSection(rz - vec2f(11.62,0), vec2f(0.88,1.82)),
                    crossSection(rz - vec2f(10.24,0), vec2f(0.073,0.12)));
    let outer = min(crossSection(rz - vec2f(21.5,0), vec2f(0.24,1.65)),
                    crossSection(rz - vec2f(16.15,0), vec2f(0.82,0.82)));
    // Stacked casings carry a crown of deep heat sinks. The broad relief is
    // real geometry so each turbine still reads in silhouette at sundown.
    let crown = max(crossSection(rz - vec2f(21.83,0), vec2f(0.73,2.1)),
                    max(sector(turn+0.0625,r,8.,0.166),sector(turn,r,144.,0.31)));
    let edge = crossSection(rz - vec2f(20.8,2.64),vec2f(0.32,0.73));
    let rail = crossSection(rz - vec2f(17.16,2.65),vec2f(0.19,0.72));
    let lug = max(crossSection(rz - vec2f(19.95,2.84),vec2f(2.97,1.14)),(lock + 0.30*abs(r-19.8))*0.83);
    let key = max(crossSection(rz - vec2f(19.08+flare*0.68,3.8),vec2f(2.12,0.69)), lock + 0.52);
    let manifold = max(crossSection(rz - vec2f(18.9,3.08),vec2f(1.34,0.28)),
                     max(sector(turn,r,32.,0.42),sector(turn,r,160.,0.31)));
    // Travelling ratchets, radial scoops and counter-rotating intake blades.
    let weave = spin + (r-14.2)*0.006;
    let ratchet = max(crossSection(rz - vec2f(14.55,1.98),vec2f(1.53,0.4)),
                      sector(weave,r,24.,0.35)*0.76);
    let boss = max(crossSection(rz - vec2f(14.98,2.43),vec2f(0.77,0.31)),
                   sector(weave+0.007,r,24.,0.075)*0.74);
    let race = crossSection(rz - vec2f(16.34,0.71),vec2f(0.14,0.47));
    let lip = crossSection(rz - vec2f(12.49,1.79),vec2f(0.18,0.46));
    let scoop = max(crossSection(rz - vec2f(11.62,1.84),vec2f(0.67,0.29)),
                    sector(turn-travel/16.,r,64.,0.352));
    let nozzle = max(crossSection(rz - vec2f(10.87-0.64*flare,1.95),vec2f(0.74,0.42)),
                     sector(turn - travel/16.,r,16.,0.13));
    let drive = min(min(ratchet,boss),min(scoop,nozzle));
    let rims = min(min(crown,edge),min(rail,lip));
    let core = min(min(min(rim, cap), min(casing, jaw)), min(min(rib, strut), min(inner,outer)));
    return min(min(min(lug,key),min(manifold,race)),min(core,min(drive,rims)));
}

fn gateHit(ro: vec3f, rd: vec3f, t: f32, limit: f32) -> f32 {
    let a = ro - GATE;
    let inv = safeInv(rd);
    let mid = -a * inv;
    let delta = abs(inv) * vec3f(23.3,23.3,4.52);
    let start = mid - delta;
    let finish = mid + delta;
    let end = min(limit, min(finish.x, min(finish.y, finish.z)));
    var along = max(0.04, max(start.x, max(start.y, start.z)));
    for (var i = 0; i < 68; i++) {
        if (along > end) { break; }
        let d = gateSdf(a + rd * along, t);
        if (d < max(0.001, along * 0.00013)) { return along; }
        along += d * 0.93;
    }
    return limit;
}

fn gateNormal(p: vec3f, t: f32, dist: f32) -> vec3f {
    // Chamfer the meeting edges with a physically sized normal footprint.
    let v = vec2f(min(0.064, 0.021 + 0.00054 * dist), 0.);
    let n = vec3f(gateSdf(p+v.xyy,t) - gateSdf(p-v.xyy,t),
                  gateSdf(p+v.yxy,t) - gateSdf(p-v.yxy,t),
                  gateSdf(p+v.yyx,t) - gateSdf(p-v.yyx,t));
    return normalize(n + vec3f(0,0,1e-6));
}

// Tapered mineral needles around the gate. Four planes meet at each tip.
// The terrain buries the bases. Their silhouettes also cast shadows.
struct Needle {
    d: f32,
    n: vec3f,
}

fn obelisk(ro: vec3f, rd: vec3f, base: vec2f, h: f32, radius: f32, limit: Needle) -> Needle {
    let v = ro.xz - base;
    let taper = radius/h;
    let side = vec4f(1,1,-1,-1);
    let dotN = side * rd.xzxz + rd.y*taper;
    let top = vec4f(radius) - side*v.xyxy - ro.y*taper;
    let roots = top / select(dotN, vec4f(1e-6), abs(dotN) < vec4f(1e-6));
    let near = select(vec4f(-1e5), roots, dotN < vec4f(0));
    let far = select(vec4f(1e5), roots, dotN > vec4f(0));
    let d = max(max(near.x, near.y), max(near.z, near.w));
    if (d >= limit.d || d < 0.01 || d > min(min(far.x, far.y), min(far.z, far.w))) { return limit; }
    var n = vec3f(1, taper, 0);
    if (d == near.y) { n = vec3f(0, taper, 1); }
    if (d == near.z) { n = vec3f(-1, taper, 0); }
    if (d == near.w) { n = vec3f(0, taper, -1); }
    return Needle(d, normalize(n));
}

fn field(ro: vec3f, rd: vec3f, limit: f32) -> Needle {
    var hit = Needle(limit, vec3f(0));
    hit = obelisk(ro, rd, vec2f(-20.,39.), 10., 0.83, hit);
    hit = obelisk(ro, rd, vec2f(-20.67,39.19), 6.4, 0.42, hit);
    hit = obelisk(ro, rd, vec2f(-19.1,39.03), 3.8, 0.46, hit);
    hit = obelisk(ro, rd, vec2f(18.47,30.86), 3.6, 0.29, hit);
    hit = obelisk(ro, rd, vec2f(25.71,22.26), 5.2, 0.37, hit);
    hit = obelisk(ro, rd, vec2f(5.4,56.9), 4.12, 0.73, hit);
    hit = obelisk(ro, rd, vec2f(6.11,56.73), 2.97, 0.42, hit);
    hit = obelisk(ro, rd, vec2f(4.71,57.04), 3.57, 0.39, hit);
    hit = obelisk(ro, rd, vec2f(7.7,56.76), 2.17, 0.33, hit);
    hit = obelisk(ro, rd, vec2f(-29.,21.), 5., 0.53, hit);
    hit = obelisk(ro, rd, vec2f(-24.,15.), 4., 0.41, hit);
    hit = obelisk(ro, rd, vec2f(-39.,1.), 6., 0.61, hit);
    hit = obelisk(ro, rd, vec2f(-31.,-10.), 8., 0.69, hit);
    hit = obelisk(ro, rd, vec2f(-25.,-9.), 4.7, 0.45, hit);
    hit = obelisk(ro, rd, vec2f(18.,31.), 5., 0.37, hit);
    hit = obelisk(ro, rd, vec2f(16.5,31.), 3., 0.22, hit);
    hit = obelisk(ro, rd, vec2f(-10.,-18.), 3.8, 0.28, hit);
    hit = obelisk(ro, rd, vec2f(1.,-10.), 3.1, 0.26, hit);
    hit = obelisk(ro, rd, vec2f(25.,22.), 7.3, 0.71, hit);
    return hit;
}

// The buried footing has octagonal terraces, projecting parapets, stacked
// masonry tanks and twin grounding spires. Slabs are intersected analytically.
fn parapet(ro: vec3f, rd: vec3f, center: vec3f, size: vec3f, bevel: f32, limit: f32) -> f32 {
    let a = center-ro;
    let axis = vec4f(a.x,a.z,a.x+a.z,a.x-a.z);
    let extent = vec4f(size.xz,size.x+size.z-bevel,size.x+size.z-bevel);
    let d = vec4f(rd.x,rd.z,rd.x+rd.z,rd.x-rd.z);
    let inv = 1./select(d,vec4f(1e-6),abs(d)<vec4f(1e-6));
    let entry = axis*inv - abs(inv)*extent;
    let exit = axis*inv + abs(inv)*extent;
    let div = safeInv(rd).y;
    let near = max(a.y*div-abs(div)*size.y,max(max(entry.x,entry.y),max(entry.z,entry.w)));
    let far = min(a.y*div+abs(div)*size.y,min(min(exit.x,exit.y),min(exit.z,exit.w)));
    return select(limit,min(limit,near),near > 0.02 && far > near);
}

fn gallery(ro: vec3f, rd: vec3f, x: f32, limit: f32) -> f32 {
    var hit = limit;
    let broad = parapet(ro,rd,vec3f(x,1.63,5.63),vec3f(5.4,4.7,3.8),0.,limit);
    if (broad >= limit && length(vec3f(x,1.63,5.63)-ro)>8.4) { return hit; }
    for (var i = 0; i < 3; i++) {
        let v = f32(i);
        let roof = 0.96 + 0.65*v;
        let width = vec2f(4.95,3.05) - vec2f(0.69,0.42)*v;
        let masonry = vec3f(x,roof-1.96,5.55);
        hit = parapet(ro,rd,masonry,vec3f(width.x,1.96,width.y),1.33,hit);
        hit = parapet(ro,rd,vec3f(x,roof,5.55),vec3f(width.x+0.12,0.081,width.y+0.13),1.32,hit);
    }
    let facing = sign(x);
    for (var i = 0; i < 5; i++) {
        let v = f32(i)-2.;
        let top = 0.51-abs(v)*0.38;
        let jetty = vec3f(x+1.6*v,top,8.35-0.18*abs(v));
        hit = parapet(ro,rd,jetty,vec3f(0.29,1.52,0.57),0.18,hit);
    }
    let plinth = x + facing*0.68;
    hit = parapet(ro,rd,vec3f(plinth,2.38,5.76),vec3f(1.03,1.24,1.25),0.54,hit);
    hit = parapet(ro,rd,vec3f(plinth,3.57,5.76),vec3f(1.19,0.11,1.35),0.56,hit);
    hit = parapet(ro,rd,vec3f(x-facing*1.65,2.42,5.18),vec3f(0.74,0.58,0.92),0.34,hit);
    var tower = Needle(hit,vec3f(0));
    tower = obelisk(ro,rd,vec2f(plinth,5.7),6.12,0.71,tower);
    tower = obelisk(ro,rd,vec2f(x-facing*1.63,5.12),4.56,0.56,tower);
    tower = obelisk(ro,rd,vec2f(plinth+facing*0.68,6.03),4.69,0.36,tower);
    return tower.d;
}

fn galleryColor(p: vec3f, t: f32) -> vec3f {
    let x = select(-12.9,14.4,p.x>0.);
    let delta = abs(p.xz-vec2f(x,5.55));
    let facing = delta.x > delta.y+1.4;
    let env = select(delta.x,delta.y,facing);
    let row = fract((p.y-0.96)/0.65);
    let sediment = fbm(p.xz*1.16 + p.y*0.63);
    let roof = 1.-smoothstep(0.005,0.017,abs(row-0.12462));
    let block = vec2f(env*1.24,p.y*3.1);
    let trim = smoothstep(0.44,0.49,abs(fract(block.x)-0.5));
    let stone = vec3f(0.25,0.119,0.054)*(0.11+0.54*sediment)*(0.74+0.26*noise(p.xz*11.));
    let relief = 0.18 + 0.45*trim + roof*0.94;
    let grime = noise(vec2f(env*4.74,p.y));
    let twigs = 1.-smoothstep(0.16,0.34,abs(fract(env*2.18)-0.5));
    let window = twigs * (1.-smoothstep(0.08,0.18,abs(row-0.54))) * (1.-roof);
    let lit = smoothstep(0.19,0.86,noise(floor(block)*3.76));
    let roofTrim = (1.-smoothstep(0.031,0.082,min(row,1.-row))) * mix(0.16,0.94,grime);
    let tip = smoothstep(3.69,5.96,p.y);
    let service = smoothstep(0.53,0.77,noise(vec2f(env*1.62+0.61*p.z,p.y*2.4)));
    let shutters = smoothstep(0.14,0.24,abs(fract(env*0.68)-0.5));
    let lights = window * lit * shutters * service * 2.71 + roofTrim*service*0.31 + tip*1.04;
    let under = max(0.,2.61-delta.y);
    let shade = 0.47*exp(-under*1.5) + 0.53;
    let accent = smoothstep(0.41,0.49,abs(fract(env*0.64)-0.5));
    let lining = vec3f(0.29,0.131,0.057)*accent*(0.08+0.78*grime);
    let bevel = (stone*(relief+0.91*sediment) + lining) * (0.44+0.41*fbm(p.xz*4.76 + p.y*7.26));
    let footing = 0.19 + 0.81*smoothstep(-0.02,0.64,p.y-dunes(p.xz));
    let lamps = mix(GOLD,vec3f(.12,.58,1.),totality(t));
    let strata = .32+.68*smoothstep(.03,.94,sediment);
    let mineral = vec3f(.28,.11,.053)*strata*smoothstep(3.72,4.2,p.y);
    return footing*shade*(bevel + mineral + lamps*(lights-.94*tip)*(1.+charge(t)));
}

fn needleSurface(p: vec3f, normal: vec3f, rd: vec3f, sun: vec3f, t: f32) -> vec3f {
    let bearing = vec2f(normal.z,-normal.x);
    let u = dot(p.xz,bearing);
    let lamina = fbm(vec2f(u*5.31,p.y*0.76));
    let slate = fbm(p.xz*7.7+p.y*2.13);
    let seam = abs(fract(0.63*p.y+u*0.064)-0.5);
    let edge = smoothstep(0.456,0.492,seam);
    let gold = smoothstep(0.56,0.94,lamina*0.65+slate*0.45);
    let veins = noise(vec2f(u*16.,p.y*0.96));
    let channels = smoothstep(0.562,0.785,veins);
    let grit = pow(1.-abs(dot(rd,normal)),2.);
    let rim = max(dot(sun,normal),0.);
    let stone = mix(vec3f(0.088,0.051,0.042),LIGHT,gold*0.41)*(0.1+rim*1.6+grit*0.47);
    let cracks = smoothstep(0.44,0.5,seam)*0.36 + gold*0.42;
    let weld = (0.32*veins+channels) * (cracks+0.06);
    return stone*(1.-edge*0.64) + GOLD*weld*(0.39 + 0.68*charge(t));
}

fn gateColor(p: vec3f, rd: vec3f, sun: vec3f, dist: f32, t: f32) -> vec3f {
    let n = gateNormal(p,t,dist);
    let r = length(p.xy);
    let turn = atan2(p.y, p.x) / TAU;
    let z = abs(p.z);

    let angular = turn*24.;
    let travel = gearbox(t);
    let spin = turn + travel/24.;
    let rotating = r > 12.76 && r < 16.1;
    let blade = r < 12.33 && z > 1.83;
    let drive = select(select(turn,turn-travel/16.,blade),spin,rotating);
    let rim = select(angular + 0.5 + travel, drive*32. + 0.5, !rotating);
    let moving = rotating || blade;
    // Use angle and depth on the cylindrical walls, radius and depth on
    // cut ends. Hold the material coordinates to the turning assembly.
    let radialFace = abs(dot(n.xy,p.xy/r)) > abs(dot(n.xy,vec2f(-p.y,p.x)/r));
    let end = abs(n.z)<0.6;
    let wall = select(r,fract(rim)*3.9,radialFace);
    let shell = select(select(p.xy,vec2f(3.9*fract(rim),r),moving),vec2f(wall,z),end);
    let weather = fbm(shell*1.1 + z*0.88);
    let detail = fbm(shell*9.5 + z*4.2);
    let tile = floor(vec2f(select(fract(turn)*24.+0.5,fract(rim)*3.,moving), r*0.72));
    let variation = hash2(tile);
    let oxide = smoothstep(0.415, 0.55, weather*0.68 + detail*0.39 + variation*0.048);
    let bronze = mix(vec3f(0.76,0.328,0.080), vec3f(0.175,0.117,0.10), oxide);
    let face = max(0., dot(-rd,n));
    let occlusion = clamp(gateSdf(p + n*0.48, t)*2.1,0.,1.);
    let gap = max(1.-smoothstep(1.05,1.57,z), 1.-smoothstep(0.36,0.87,abs(r-16.24)));
    let climb = smoothstep(0.34,0.93, n.z*n.z);
    let radial = fract(select(r,z,end) * 0.74 + 0.32);
    let groove = smoothstep(0.465,0.49,abs(radial - 0.5));
    let seam = smoothstep(0.476,0.493,abs(fract(select(rim,wall*0.34,end))-0.5));
    let edge = (1.-smoothstep(0.,0.019,abs(radial-0.052)));
    let stud = length((fract(vec2f(rim,radial)) - vec2f(0.06,0.79))*vec2f(3.1,1.));
    let bolt = (1.-smoothstep(0.019,0.038, stud))*climb;
    let wear = mix(0.17,1.4,detail) * mix(0.66,1.30,variation);
    let patina = bronze * wear * (1.-max(max(groove, seam),bolt)*0.84);
    let reflection = reflect(rd,n);
    let sheen = pow(max(0., dot(reflection,sun)), 46.);
    let inner = max(0., -dot(p.xy/r,n.xy));
    let fill = (0.18 + 0.28*max(0.,n.y) + 0.024*n.z) * (0.12 + 0.88*occlusion);
    // Warm sky reflected in the two opposing banks of curved metal.
    let a = turn*TAU + 0.024*(weather-0.5) + 0.034*variation;
    let streak = sin(2.*a + rd.x*0.39 - 0.24);
    let broad = exp(-square(streak)*3.2);
    let specular = exp(-square(streak)*51.) * (0.075 + 1.7*square(1.-oxide) + 0.225*detail);
    let metallic = patina * fill + LIGHT * (0.024 + patina) * (0.05*inner + 1.6*max(0., dot(n,sun)) + 3.5*sheen);
    let sidelight = square(1.-face)*0.38 + 0.24*broad + specular + 0.38*edge;
    let metal = (metallic + patina*sidelight) * (0.27 + 0.73*climb) * (1.-0.81*gap);
    let circuit = noise(vec2f(select(turn*450.,fract(rim)*18.,moving),r*3.2));
    let band = max(exp(-abs(r - 12.59)*21.),exp(-abs(r - 16.91)*28.));
    let etch = max(exp(-abs(r - 17.45)*24.),exp(-abs(r - 11.03)*27.));
    let energy = smoothstep(0.29,0.47,circuit);
    let eclipse = totality(t);
    let flux = charge(t);
    // Recessed service panels, rows of louvres and brass locking bolts. The
    // patina is chipped back to bright metal along the edges of each panel.
    let panel = select(vec2f(rim*2., r*1.53 + 0.35*z),vec2f(wall*0.59,z*1.53),end);
    let local = abs(fract(panel)-0.5);
    let footprint = max(0.012,dist*0.00044);
    let notch = max(local.x - 0.36,local.y - 0.33);
    let bezel = 1.-smoothstep(0.,footprint*1.5,abs(notch));
    let recess = 1.-smoothstep(-footprint,footprint,notch);
    let washer = (local-vec2f(0.41,0.38))*vec2f(2.7,1.);
    let head = length(washer);
    let counterbore = 1.-smoothstep(0.047,0.059+footprint,head);
    let fastener = 1.-smoothstep(0.026,0.037+footprint*0.5,head);
    let grill = smoothstep(0.22,0.36,abs(fract(panel.x*7.)-0.5)) * recess;
    let tileId = floor(vec2f(select(fract(turn)*48.,fract(rim)*2.,moving),panel.y));
    let vent = smoothstep(0.42,0.72,hash2(tileId)) * climb;
    let copper = vec3f(0.91,0.49,0.19);
    let lacquer = metal * (1.-(grill*0.8 + recess*0.12)*vent) * (1.-0.74*bezel);
    let index = 1.-smoothstep(0.025,0.09,abs(r-17.82));
    let tick = step(0.3,abs(fract(turn*128.)-0.5));
    let chrome = 0.5+0.5*sin(25.*(washer.x-washer.y)+a);
    let brushed = noise(vec2f(fract(rim)*3. + z*11.,r*76. + z*69.));
    let scratch = 0.08*brushed*(1.-smoothstep(8.,34.,dist)) * (0.2+detail);
    let edgeWear = smoothstep(0.07,0.45,abs(n.z))*(1.-smoothstep(0.75,0.99,abs(n.z)));
    let polish = (0.085 + 0.35*sheen + 0.22*pow(max(0.,dot(reflection,normalize(-p))),5.))*edgeWear;
    let trim = copper * (0.24*chrome*fastener + 0.061*bezel + index*tick*0.42 + scratch + polish);
    let led = smoothstep(0.79,0.95,noise(tileId)) * recess * vent * grill;
    let wave = 0.5+0.5*cos(8.*TAU*turn - TAU*travel);
    let chase = select(0.,1.,r < 16.1) * (0.26+flux*4.9) * pow(wave,4.);
    let rotor = exp(-12.*abs(r - 16.31))*(1.+chase);
    let nozzle = (1.-smoothstep(11.,11.6,r)) * smoothstep(1.82,2.12,z);
    let tip = 1.-smoothstep(0.043,0.14,abs(r-10.29+0.64*flux));
    let nozzleGlow = nozzle * (tip + 0.37*grill + 0.27*vent*fastener);
    let ion = mix(GOLD,vec3f(0.07,0.42,1.),eclipse);
    let reflectionGlow = pow(max(0.,dot(n,-normalize(p))),1.8);
    let blast = burst(t);
    let reflectionLight = (0.05+reflectionGlow+0.24*square(1.-face))*(flux*0.69+2.6*blast);
    let cold = mix(vec3f(1),vec3f(0.59,0.72,1.47),eclipse);
    let detailLight = (lacquer * (1.-0.82*counterbore) + trim)*cold + ion*patina*reflectionLight + ion*(rotor*0.22+led*0.29);
    let vents = (0.35+chase) * band * 1.5 + nozzleGlow * (0.18 + flux*1.4);
    let sparks = smoothstep(0.836,0.98,circuit) * smoothstep(0.53,0.63,detail);
    let heat = 0.15*exp(-abs(r-10.24)*2.9) * (0.42+0.86*energy) + 0.39*band*energy*(0.1+0.9*climb) + 0.38*etch*sparks + 0.071*sparks;
    let molten = select(0., 9., r < 10.44 && z < 0.25);
    return detailLight + ion*(heat + molten + vents*(0.12+detail*0.72)) + LIGHT*(molten*0.12);
}

fn groundColor(p: vec3f, rd: vec3f, sun: vec3f, dist: f32) -> vec3f {
    let n = soilNormal(p, dist);
    let rugged = vec2f(p.x+p.z*0.63,p.y*0.79);
    let strata = fbm(rugged*2.1);
    let grit = fbm(4.1*p.xz + 23.8*p.y);
    let fleck = noise(27.*p.xz);
    let ledge = smoothstep(0.024,0.189,rubble(p.xz));
    let rock = max(1.-smoothstep(0.45,0.82,n.y), smoothstep(2.4,4.,p.y));
    let iron = mix(vec3f(0.29,0.14,0.099), vec3f(0.75,0.35,0.22),strata);
    let sand = mix(vec3f(0.61,0.12,0.047), iron,rock);
    let sediment = fbm(p.xz * vec2f(1.02,2.1) + 0.49*noise(p.xz*0.71));
    let albedo = sand * (0.074 + 0.79*grit + 0.31*fleck + 0.63*sediment);
    let origin = p + n*0.038;
    var shadow = 1.;
    // Use a soft annular shadow for the gate and trace the individual needles.
    let atGate = origin - GATE + sun*(origin.z / -sun.z);
    let gateShade = smoothstep(4.5,14.,abs(length(atGate.xy)-16.));
    if (origin.z > 0.) { shadow *= mix(0.17,1.,gateShade); }
    let occulted = field(origin, sun, 80.).d < 80.;
    var stepSize = 0.23;
    var terrain = 1.;
    for (var i = 0; i < 13; i++) {
        let q = origin + sun*stepSize;
        terrain = min(terrain, clamp(8.*(q.y-dunes(q.xz)-rubble(q.xz))/stepSize,0.,1.));
        stepSize *= 1.48;
    }
    let bounce = (0.018+0.016*n.y) * mix(vec3f(1.,0.74,0.65),vec3f(0.38,0.38,0.51),rock);
    let diffuse = max(0.,dot(n,sun));
    let sparkle = pow(max(0.,dot(n,normalize(sun-rd))), 24.) * grit;
    // The root zones are wider than the tapered needles. Darken the
    // scree contact and extend its soft penumbra down the sun vector.
    let roots = array<vec2f,9>(vec2f(-20,39),vec2f(18,31),vec2f(25,22),vec2f(5.4,56.9),
        vec2f(-29,21),vec2f(-24,15),vec2f(-10,-18),vec2f(-31,-10),vec2f(-25,-9));
    var shadowDist = 140.;
    for(var k=0;k<9;k++){
        let delta=p.xz-roots[k];
        let along=clamp(-dot(delta,sun.xz),0.,14.);
        let away=delta+sun.xz*along;
        shadowDist=min(shadowDist,dot(away,away)+0.01*along*along);
    }
    let nearby = smoothstep(0.11,4.7,shadowDist);
    let direct = nearby*select(0.34+0.66*shadow,0.,occulted) * terrain * LIGHT * (3.7*albedo*diffuse + 0.084*sparkle);
    let scatter = 0.093*albedo * (0.14 + 0.86*smoothstep(-0.2,0.27,dot(n,sun)));
    let stone = iron * (0.02 + 0.04*strata + 0.46*diffuse*terrain*(0.5*strata+0.4*grit));
    let slope = smoothstep(0.,0.42,n.y);
    let grazing = max(0., dot(n,normalize(vec3f(0.1,0.16,-1.))));
    let rimLight = 0.65 * albedo * square(grazing)*vec3f(1,0.64,0.32);
    let caprock = vec3f(0.13,0.088,0.064) * (0.045 + 0.71*slope*grit + 1.77*diffuse*terrain)*(0.26 + 0.92*strata);
    let shelf = mix(mix(albedo * bounce + direct + scatter + rimLight, stone, rock),caprock,ledge);
    let ore = smoothstep(0.52,0.77,sediment);
    let chips = smoothstep(0.51,0.91,noise(p.xz*7.53 + 0.89*sediment));
    let shimmer = smoothstep(0.82,0.97,fleck) * (1.-smoothstep(11.,48.,dist));
    let grained = 1. - 0.48*chips*ore;
    let base = abs(p.xz-vec2f(select(-12.9,14.4,p.x>0.),5.55));
    let edge = max(max(base.x-5.,base.y-3.1), (base.x+base.y-6.78)*.707);
    let penumbra = mix(.09,1.,smoothstep(-.1,1.82,edge));
    return penumbra*(shelf*grained + vec3f(0.76,0.35,0.11) * shimmer * diffuse * terrain);
}

// Grazing sunlight picks up suspended dust in the lee of each dune. Integrate
// in world space so the haze moves in front of the needles and the footing.
fn driftingSand(ro: vec3f, rd: vec3f, dist: f32, t: f32) -> f32 {
    if (ro.y > 4. && rd.y >= 0.) { return 0.; }
    let travel = min(116., dist);
    let stride = 2.;
    let phase = t*TAU/LOOP_SECONDS;
    let gust = vec2f(2.4*sin(phase), 0.48*cos(phase));
    var total = 0.;
    for (var k = 0; k < 58; k++) {
        let remain = travel - f32(k)*stride;
        if (remain <= 0.) { break; }
        let q = ro + rd*((f32(k)+0.58)*stride);
        if (q.y < 5.) {
            let clearance = q.y - dunes(q.xz);
            let wind = q.xz * vec2f(0.27,0.54) + gust + vec2f(0.12*q.y,1.3*q.y);
            let density = noise(wind*0.52)*0.63 + 0.37*noise(wind*1.72);
            let amount = smoothstep(0.44,0.78,density);
            total += min(1.,remain/stride)*amount*exp(-abs(clearance-0.42)*1.5)*smoothstep(0.,1.24,5.-q.y);
        }
    }
    return 1.-exp(-total*stride*0.048);
}

// The rotating disc is seen twice. Rays through the near side meet the
// equatorial plane directly. The image of the far side wraps around the
// photon ring, with the bend falling away outside its radius.
fn discColor(rad: f32, theta: f32, t: f32, lens: f32) -> vec3f {
    if (rad > 3.25 || rad < 0.6) { return vec3f(0); }
    let azimuth = theta - 1.37*t - 2.4*rad;
    let v = vec2f(cos(azimuth),sin(azimuth));
    let turbulence = fbm(v*(0.62+rad) + 1.14*t);
    let rip = rad + 0.13*(turbulence-0.5);
    let wave = fbm(vec2f(8.*rip, 1.25*turbulence + dot(v,vec2f(0.42,0.49))));
    let feather = noise(vec2f(rip*29.,turbulence*2.7));
    let edge = (1.-smoothstep(1.56,2.77,rip)) * smoothstep(0.74,1.08,rip);
    let filaments = 1.33*pow(wave+0.47*feather,3.8);
    let hot = edge*(0.038+filaments)*mix(0.35,1.26,turbulence);
    let doppler = max(0.,0.5+0.5*cos(theta+0.12));
    let tint = mix(vec3f(1,0.232,0.064),vec3f(0.108,0.49,1),smoothstep(0.22,0.80,doppler));
    let heat = 1.45*exp(-abs(rip-1.11)*4.8);
    return (0.32+lens*0.68)*hot*(tint*2.66 + (tint+vec3f(0.32))*heat*6.7);
}

fn accretion(eye: vec3f, rd: vec3f, t: f32, color: vec3f, radius: f32) -> vec3f {
    let gravity = totality(t);
    if (gravity < 0.0001 || radius > 10.67) { return color; }
    let wave = burst(t);
    let size = 3.87 * gravity + 0.23;
    let camera = normalize(eye + vec3f(0.001));
    let right = normalize(cross(vec3f(0,1,0),camera)+vec3f(1.e-6,0,0));
    let up = cross(camera,right);
    let tilt = -0.14 + 0.33*sin(0.78*t) + 0.071*(t-8.);
    let side = right*cos(tilt)+up*sin(tilt);
    let vertical = up*cos(tilt)-right*sin(tilt);
    let impact = eye - rd*dot(eye,rd);
    let pos = vec2f(dot(side,impact),dot(vertical,impact))/size;
    let r = max(1.e-4,length(pos));
    let a = atan2(pos.y,pos.x+0.000001);
    let curl = a-0.52*t+1.19*sqrt(r) + 0.15*sin(3.*a+0.79*t);
    let magnetic = vec2f(cos(curl),sin(curl));
    let streak = fbm(magnetic * 4.1 + r*1.72 + t*0.35);
    let plasma = fbm(magnetic*11. + 4.7*streak + t + pos*1.85);
    let turbulence = max(0.,1.61*streak + 0.94*plasma - 0.65);
    let disk = smoothstep(0.984,1.005,r);
    let beam = mix(vec3f(1.,0.24,0.056),vec3f(0.064,0.39,1.),smoothstep(-0.88,0.85,pos.x));
    let abyss = vec3f(0.0008,0.00096,0.0024);
    let lapse = 1.-smoothstep(8.9,10.36,radius);
    let corona = 1.07*exp(-abs(r-1.12)*2.9) * square(turbulence);
    // Turbulent magnetosphere fed by the illuminated drive teeth.
    let wake = 0.64*exp(-abs(radius-9.98)*0.84);
    let bolt = 1.-smoothstep(0.002,0.052,abs(0.25*plasma + 0.44*streak - 0.38));
    let braid = bolt * smoothstep(0.41,0.76,streak) * square(plasma*1.9);
    let veil = (0.031+0.29*plasma)*wake + braid*0.86;
    let jet = vec2f(cos(a + 1.64*r - t), sin(a + 1.64*r - t));
    let rayon = square(noise(3.2*jet+0.3*t));
    let cloud = square(fbm(4.1*jet+11.7*streak));
    let arc = max(0.,cloud + 0.58*rayon - 0.43);
    let flame = beam * (0.64*corona + veil + 1.19*square(arc) * exp(-abs(r-1.35)))*disk;
    let rim = beam * 10.*exp(-abs(r-1.0)*78.);
    let ring = mix(abyss,vec3f(0.007,0.012,0.048),disk);
    let farRadius = 0.94 + (r-1.)*mix(6.7,3.8,0.5+0.5*sin(a));
    let farDisk = discColor(farRadius,a,t,1.)*disk;
    // The thin plane tilts toward the camera. Lift the rear strands toward
    // the horizon, splitting them into the two arcs at the photon ring.
    let inclination = 0.206 + 0.087 * sin(t*1.65);
    let plane = vec2f(pos.x,(pos.y-0.023+0.031*streak)/inclination);
    let radius2 = length(plane);
    let azimuth = atan2(plane.y,plane.x+1.e-6);
    let see = smoothstep(0.,0.25,-plane.y) + smoothstep(1.,1.4,r)*smoothstep(0.,0.3,plane.y);
    let observed = discColor(radius2,azimuth,t,0.99)*see;
    let diffused = (0.013 + 0.016*streak)/(0.032+square(pos.y)) * (1.-smoothstep(1.55,2.52,r));
    let glare = 0.009/(0.041+abs(pos.y))*smoothstep(-3.,-0.5,pos.x);
    let lit = (beam+0.24)*diffused*(0.045+0.55*disk) + beam*glare*0.34;
    let shade = ring + flame + rim + farDisk + observed + lit;
    let edge = smoothstep(0.59,2.25,r)*0.94+0.06;
    let dissolve = smoothstep(0.,0.34,gravity) * lapse;
    return mix(color,shade,dissolve) + LIGHT * (wave * 1.45 + edge*0.034*plasma);
}

// Project the expanding luminous shell through the dust. Constrain the
// integral to the section of the ray in front of the nearest solid hit.
fn pressureWave(ro: vec3f, rd: vec3f, dist: f32, t: f32) -> vec3f {
    if (t <= 10.67 || t > 15.7) { return vec3f(0.); }
    let dt = t-10.67;
    let front = 30.*dt + 1.9*square(dt);
    let inv = safeInv(rd);
    let enter = (vec2f(7.5,-1.7)-ro.y)*inv.y;
    let near = max(0.001,min(enter.x,enter.y));
    let far = min(max(enter.x,enter.y),min(dist,138.));
    if (near >= far) { return vec3f(0.); }
    let stride = (far-near)/40.;
    var density = 0.;
    let reach = max(0.,front-3.);
    let envelope = smoothstep(0.,0.42,dt)*(1.-smoothstep(2.4,4.95,dt));
    for (var i = 0; i < 40; i++) {
        let q = ro+rd*(near+(f32(i)+0.5)*stride);
        let d = length(q.xz)-reach;
        if (d < -26. || d > 12.) { continue; }
        let storm = noise(q.xz*0.41+vec2f(t*1.2,q.y*0.9));
        let billow = noise(q.xz*0.81+storm + q.y*0.77);
        let crest = d+storm*3.1+billow;
        let shock = exp(-abs(crest) * 0.77) + 0.16*exp(-abs(crest+4.)*0.29);
        let heightAbove = abs(q.y-0.8-1.6*storm);
        let soot = exp(-heightAbove*0.81) * (0.37 + square(billow));
        // The nozzle ring cuts the expanding cone into fans of light. Integrate
        // through the near dust only, stopping at the first piece of terrain.
        let aperture = q.xy - GATE.xy;
        let slot = 8.*atan2(aperture.y,aperture.x+0.001) - 0.5*TAU*gearbox(t);
        let focus = 1. - smoothstep(0.06,0.24,abs(sin(slot)));
        let falloff = exp(-0.027*length(q));
        let rays = 0.54 + 1.42*focus*falloff + 0.28*square(cos(slot));
        density += (shock+0.08*falloff) * soot * stride * rays;
    }
    return vec3f(1.,0.34,0.053) * envelope * (1.-exp(-density*0.33))*1.74;
}

fn ionLight(p: vec3f, rd: vec3f, t: f32) -> vec3f {
    let dist = length(p);
    let magnetic = totality(t);
    let irradiance = exp(-0.044*dist)*(1.-smoothstep(65.,129.,dist));
    let blue = vec3f(0.084,0.32,1.) * 0.94*magnetic;
    let gold = LIGHT * burst(t) * 4.77;
    let angle = max(0., dot(-normalize(p+0.001),normalize(vec3f(0,1.001,0)-rd)));
    let rim = 0.042 + 0.56*angle;
    return irradiance * (blue+gold) * rim;
}

fn film(v: vec3f) -> vec3f {
    let c = max(v,vec3f(0.));
    return pow(clamp(c*(2.51*c+0.03) / (c*(2.43*c+0.59)+0.14),vec3f(0),vec3f(1)), vec3f(0.4545));
}

fn world(ro: vec3f, rd: vec3f, time: f32, frag: vec2f) -> vec3f {
    let t = time - LOOP_SECONDS*floor(time/LOOP_SECONDS);
    let sun = normalize(vec3f(-0.387, 0.058, -1.));
    let far = 280.;
    let gate = gateHit(ro,rd,t,far);
    let marker = field(ro, rd, gate);
    let terrace = gallery(ro,rd,14.4,gallery(ro,rd,-12.9,marker.d));
    let dist = groundHit(ro,rd,terrace);
    let s = length(rd - sun);
    let isSky = dist == far;
    let p = ro + rd * dist;
    var color = vec3f(0.);
    if (isSky) {
        color = sky(ro,rd,sun,t);
    } else {
        if (dist < terrace) { color = groundColor(p,rd,sun,dist); }
        else if (dist < marker.d) { color = galleryColor(p,t); }
        else if (dist < gate) {
            color = needleSurface(p,marker.n,rd,sun,t);
        } else { color = gateColor(p-GATE,rd,sun,dist,t); }
        let haze = square(dist*0.0021) + (0.005 + 0.017*noise(p.xz*0.09))*square(dist*0.064)*exp(-abs(p.y)*0.45);
        let dust = vec3f(0.77,0.25,0.095) * (0.27 + 0.053/(0.12+s));
        let seat = smoothstep(4.,8.,abs(abs(p.x)-13.6)) + smoothstep(4.,9.,abs(p.z-5.5));
        color = mix(color,dust,1.-exp(-haze*mix(.24,1.,saturate(seat))));
        let hotSand = vec3f(0.96,0.25,0.058) * (0.34+0.16/(s+0.089));
        color = mix(color,hotSand,driftingSand(ro,rd,dist,t));
    }
    let eclipse = totality(t);
    let flash = burst(t);
    let flux = charge(t);
    // Dimming of the solar key and a spectral blue bounce from the gate.
    if (isSky) {
        let night = vec3f(0.009,0.023,0.074) + color.bgr*vec3f(0.42,0.22,0.07);
        let dust = noise(rd.xy*513.1);
        let points = 0.18*smoothstep(0.92,1.,dust)*smoothstep(0.12,0.37,rd.y);
        color = mix(color,night+points,eclipse);
    } else if (dist != gate) {
        let night = color.bgr * vec3f(1.34,0.43,0.31) + vec3f(0.009,0.017,0.031);
        color = mix(color,night,eclipse) + ionLight(p-GATE,rd,t);
    }
    let projection = -ro.z * safeInv(rd).z;
    if (projection > 0. && projection < dist + 5.) {
        let plane = ro + rd*projection - GATE;
        let delta = abs(length(plane.xy)-10.24);
        let halo = 0.021/(0.21 + delta) + 0.75*exp(-delta*5.);
        let visible = smoothstep(-5., -2., dist-projection);
        let ion = mix(GOLD,vec3f(0.086,0.38,1.),eclipse);
        color += ion * halo * visible * (0.62+4.2*flux);
        if (projection < dist && length(plane.xy)<10.67) {
            color = accretion(ro-GATE,rd,t,color,length(plane.xy));
        }
        let star = length(plane.xy);
        let phi = atan2(plane.y,plane.x+0.0001);
        let offset = vec2f(cos(phi),sin(phi));
        let shift = noise(offset*4.8 + star*0.043 + t*0.92);
        let wisps = noise(offset*42. + 2.2*shift + t*0.61);
        let streaks = pow(abs(cos(phi*8.+TAU*gearbox(t) + shift)),9.)*square(wisps*1.22);
        let glint = exp(-abs(plane.y+0.073*plane.x)*2.12);
        let flare = 8.76*exp(-star*0.291)+glint*2.4 + (0.26+streaks)*exp(-star*0.069);
        color += LIGHT*flash*flare*visible;
    }
    let toSteps = (5.4-ro.z) * safeInv(rd).z;
    if (toSteps > 0. && toSteps < dist + 8.) {
        let local = ro + rd*toSteps;
        let delta = min(abs(local.x-14.4),abs(local.x+12.9));
        let fume = exp(-0.10*square(delta)-0.58*square(local.y-2.02));
        let lamps = exp(-1.04*square(delta)-1.96*square(local.y-3.54));
        color += mix(GOLD,vec3f(.12,.38,.76),eclipse)*(.007*fume+.035*lamps)*smoothstep(-4.,1.,dist-toSteps);
    }
    let offset = rd - sun;
    let angle = atan2(offset.y,offset.x+0.000001);
    let streak = pow(abs(cos(angle*6.)),12.) + 0.32*pow(abs(cos(angle*18.)),17.);
    let sunGlow = (0.00034 + 0.00072*streak) / (0.0012+s*s);
    color += vec3f(1,0.45,0.11) * sunGlow * smoothstep(0.,0.12,0.14-s) * (1.-eclipse)
           * smoothstep(0.02,0.15,s+select(0.,0.14,isSky));
    color += pressureWave(ro,rd,dist,t);
    // Depth for the active aperture, including its initial light pulse.
    // Windblown grit or stone behind the gate must not cut a black
    // silhouette into the near image of the star.
    let apertureRadius = length((ro-GATE-rd*ro.z*safeInv(rd).z).xy);
    let sealed = projection > 0. && apertureRadius < 10.36 && (eclipse > 0.33 || flash > 0.21);
    rsDepth = select(dist,min(dist,projection),sealed);
    return clamp(film(color*0.76) + (hash2(frag)-0.5)/190., vec3f(0), vec3f(1));
}

// Raster detail above the implicit drive. Local X points radially out,
// Y follows the rim and Z measures distance from the central plane.
struct Hardware {
    @builtin(position) clip: vec4f,
    @location(0) normal: vec3f,
    @location(1) hit: vec3f,
    @location(2) local: vec3f,
    @location(3) finish: f32,
}

@vertex fn mount(@location(0) p: vec3f, @location(1) n: vec3f, @location(2) material: f32,
                 @location(3) sectorMotion: vec2f) -> Hardware {
    let a = sectorMotion.x - sectorMotion.y*gearbox(rsFrame.eyeTime.w);
    let rot = mat2x2f(cos(a),sin(a),-sin(a),cos(a));
    let hit = GATE + vec3f(rot*p.xy,p.z);
    return Hardware(rsFrame.vp*vec4f(hit,1), vec3f(rot*n.xy,n.z), hit, p, material);
}

@fragment fn alloy(h: Hardware) -> @location(0) vec4f {
    let v = normalize(rsFrame.eyeTime.xyz-h.hit);
    let t = rsFrame.eyeTime.w;
    let n = select(-h.normal,h.normal,dot(h.normal,v)>0.);
    let rd = reflect(-v,n);
    let e = totality(t);
    let chargeLevel = charge(t);
    let hot = mix(GOLD,vec3f(0.06,0.49,1.),e);
    let radial = normalize(GATE-h.hit);
    let toGate = max(0.,dot(radial,n));
    let sun = normalize(vec3f(-0.4,0.16,-1.));
    let p = h.local;
    let crossing = -rsFrame.eyeTime.z*safeInv(-v).z;
    let delta = rsFrame.eyeTime.xyz-GATE-v*crossing;
    let through = crossing>0. && crossing<length(rsFrame.eyeTime.xyz-h.hit);
    let heatHaze = max(smoothstep(0.,0.33,e),smoothstep(0.,0.21,burst(t)));
    let veil = select(1.,1.-heatHaze*(1.-smoothstep(10.36,10.72,length(delta.xy))),through);
    let d = distance(h.hit,rsFrame.eyeTime.xyz);
    // The advancing wall of dust also crosses the foreground meshes.
    // Integrate only to this fragment, as on the traced terrain.
    let storm = pressureWave(rsFrame.eyeTime.xyz,-v,d,t);
    let brushed = noise(vec2f(p.x*11.+p.z*7.,p.y*95.+p.z*43.));
    let oxide = fbm(p.xy*7.+vec2f(113.2,0.17)+p.z);
    let exposed = smoothstep(0.17,0.77,oxide*0.82+0.22*brushed);
    let material = u32(h.finish+0.5);
    if (material >= 5u) {
        let grain = fbm(vec2f(p.x+p.z*1.1 + oxide*0.06,p.y*6.4 + oxide*0.49)*3.1);
        let vein = abs(grain-0.51);
        let fissure = 1.-smoothstep(0.005,0.049,vein);
        let hue = select(vec3f(0.19,0.087,0.049),vec3f(0.33,0.13,0.063),material==6u);
        let layers = hue * (0.33+grain*0.8+brushed*0.45)*(1.-fissure*.57);
        let ambient = mix(vec3f(0.13,0.11,0.097),vec3f(0.062,0.11,0.27),e);
        let sky = 0.53+0.47*n.y;
        let reflection = pow(saturate(dot(rd,sun)),12.);
        let glint = chargeLevel*0.14*fissure*toGate;
        let dusk = layers*(ambient*sky+(1.-e)*0.84*LIGHT*max(0.,dot(n,sun)));
        let above = h.hit.y-height(h.hit.xz);
        let occ = (0.32+0.68*smoothstep(0.,1.4,above))*(0.66+0.47*grain);
        let dust = 1.-exp(-d*d*0.000021-0.035);
        let haze = mix(vec3f(0.48,0.118,0.028),vec3f(.028,.062,.16),e);
        let dusted = mix(occ*dusk+hot*(glint+0.25*reflection),haze,dust);
        let scattered = mix(dusted,haze,driftingSand(rsFrame.eyeTime.xyz,-v,d,t));
        let groundSky = (.012+.014*grain+.006*n.y)*e*vec3f(.38,.84,2.1);
        let footDust = (1.-smoothstep(.0,.68,above))*smoothstep(8.,30.,d);
        let rockLight = mix(scattered+groundSky,haze,.14*footDust)+hot*burst(t)*.33+storm*.86;
        return vec4f(film(rockLight),veil);
    }
    let pigment = array<vec3f,5>(vec3f(0.082,0.071,0.067),vec3f(0.71,0.38,0.13),
        vec3f(0.57,0.57,0.56),vec3f(0.5,0.2,0.025),vec3f(0.16,0.094,0.065))[material];
    let base = mix(pigment,vec3f(0.059,0.073,0.067),0.66*exposed);
    let grazing = pow(1.-saturate(dot(v,n)),4.);
    let ambient = mix(vec3f(1.,0.72,0.49),vec3f(0.19,0.36,0.82),e);
    let ao = mix(0.29,1.,smoothstep(1.7,3.8,abs(p.z)));
    let skyBounce = ambient*(0.1+0.24*saturate(n.y)+0.12*saturate(n.z))*ao;
    let key = LIGHT*(1.-e)*1.3*max(0.,dot(sun,n));
    let wash = hot*toGate*(0.24+chargeLevel*1.6+burst(t)*3.1);
    let streak = exp(-abs(rd.y-0.09)*15.)*0.58+pow(saturate(dot(rd,sun)),29.)*3.;
    let spec = pow(saturate(dot(rd,radial)),18.)*(0.61+chargeLevel*1.2);
    let sheen = (streak*ambient+spec*hot+0.29*ambient*grazing)*(0.91-0.65*exposed);
    let led = select(vec3f(0.),hot*(1.+3.*chargeLevel),material==3u);
    let microscratches = noise(vec2f(148.*p.x+92.*p.y,13.*p.z+17.*p.y));
    let shine = clamp(brushed*0.54+microscratches*0.51,0.15,0.94);
    let rough = mix(shine,0.56,smoothstep(8.,23.,d));
    let fillet = pow(saturate(1.-abs(n.z)),12.)*pow(saturate(1.-abs(v.z)),0.5);
    let color = base*(skyBounce+key+wash)*(0.78+0.42*rough)
        +sheen*(base+0.24)*(0.45+rough) + led + ambient*0.15*fillet;
    let dust = (1.-exp(-d*d*0.0000028))*(0.23+1.6*burst(t));
    let rays = exp(-abs(delta.y+0.073*delta.x)*2.12);
    let spill = burst(t)*LIGHT*(0.2+0.95*rays)*exp(-max(0.,length(delta.xy)-12.)*0.07);
    let low = (1.-smoothstep(.15,4.5,h.hit.y))*smoothstep(3.,6.,p.z);
    let airborne = mix(vec3f(.21,.054,.014),vec3f(.025,.051,.098),e);
    let finish = mix(mix(color,ambient,dust),airborne,low*(.26+.26*e));
    return vec4f(film(finish*.84+spill+storm*.81),veil);
}
