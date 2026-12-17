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
    let ridge = 1. - sqrt(max(0.001, 0.5 + 0.5 * sin(u)));
    let minor = noise(xz * vec2f(0.086, 0.13) + v);
    return 2.1*bank + (1.22 + 0.39*v)*ridge + 0.48*minor - 1.58 + 0.19*abs(sin(u*2.18+v*2.1)) - 0.12;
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
    let ledge = 1.-smoothstep(0.42,1.08,length((xz-vec2f(5.,58.))/vec2f(8.,4.)));
    let outcrop = noise(xz * vec2f(0.21,0.32) + 2.71);
    let pocket = smoothstep(0.61,0.85,outcrop);
    if (ledge + pocket <= 0.) { return 0.; }
    let rock = noise(xz * vec2f(0.92,1.26));
    let split = noise(xz * vec2f(4.5,6.1));
    let crumble = noise(xz*15.3);
    let bed = max(0.,0.78*rock + 0.19*split + 0.065*crumble - 0.44);
    let shard = smoothstep(0.06,0.24,bed);
    let plateau = (0.34 + 0.75*shard + 0.083*crumble + 0.24*split) * ledge;
    let broken = 0.35 * (0.66*shard + 0.47*bed) * pocket;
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
    let stride = 0.0105 * max(length(rd.xz),0.84);
    for (var i = 0; i < 430; i++) {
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
    let wave = dot(xz, vec2f(9.5, 25.)) + 3.5*noise(xz*0.8) + curl * 1.5;
    return sin(wave + 0.4*sin(wave)) * 0.66 + 0.24*curl + 0.22*grain;
}

fn soilNormal(p: vec3f, dist: f32) -> vec3f {
    let d = vec2f(0.017 + dist * 0.0005, 0);
    var n = vec3f(height(p.xz-d.xy) - height(p.xz+d.xy),
                  2.*d.x, height(p.xz-d.yx) - height(p.xz+d.yx));
    let ripple = (1.-smoothstep(8., 55., dist)) * 0.007;
    if (ripple > 0.) {
        n += ripple * vec3f(sandPattern(p.xz-d.xy) - sandPattern(p.xz+d.xy), 0.,
                            sandPattern(p.xz-d.yx) - sandPattern(p.xz+d.yx));
    }
    return normalize(n);
}

// Each loop advances the 24 ribs by one section.
// The gate is built from turned profiles, interrupted by segmented casings and
// the four pairs of long clamps. The pass through the middle stays open.
fn crossSection(p: vec2f, halfExtents: vec2f) -> f32 {
    let v = abs(p) - halfExtents;
    return max(v.x, v.y);
}

fn sector(turn: f32, radius: f32, count: f32, halfWidth: f32) -> f32 {
    return (abs(fract(turn*count + 0.5)-0.5) - halfWidth) * radius * (TAU/count);
}

fn gateSdf(p: vec3f, t: f32) -> f32 {
    let r = length(p.xy);
    let z = abs(p.z);
    let rz = vec2f(r, z);
    if (r < 8. || r > 24.) { return abs(r-16.) - 6.5; }
    let turn = atan2(p.y, p.x) / TAU;
    let spin = turn + t/(24.*LOOP_SECONDS);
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
    return min(min(min(rim, cap), min(casing, jaw)), min(min(rib, strut), min(inner,outer)));
}

fn gateHit(ro: vec3f, rd: vec3f, t: f32, limit: f32) -> f32 {
    let a = ro - GATE;
    let inv = safeInv(rd);
    let mid = -a * inv;
    let delta = abs(inv) * vec3f(22.1,22.1,3.3);
    let start = mid - delta;
    let finish = mid + delta;
    let end = min(limit, min(finish.x, min(finish.y, finish.z)));
    var along = max(0.04, max(start.x, max(start.y, start.z)));
    for (var i = 0; i < 50; i++) {
        if (along > end) { break; }
        let d = gateSdf(a + rd * along, t);
        if (d < max(0.001, along * 0.00013)) { return along; }
        along += d;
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
    hit = obelisk(ro, rd, vec2f(-20.,39.), 10., 0.76, hit);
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

// Terraced service galleries and beacon masts give the buried ring a scale.
fn gallery(ro: vec3f, rd: vec3f, x: f32, limit: f32) -> f32 {
    let inv = safeInv(rd);
    var hit = limit;
    for (var i = 0; i < 4; i++) {
        let v = f32(i);
        let halfSize = vec3f(4.75 - 0.85*v, 1.94 + 0.145*v, 2.56 - 0.52*v);
        let center = vec3f(x,halfSize.y-3.,5.35);
        let axis = (center-ro)*inv;
        let delta = abs(inv)*halfSize;
        let a = axis-delta;
        let b = axis+delta;
        let near = max(a.x,max(a.y,a.z));
        if (near > 0.02 && near < min(b.x,min(b.y,b.z))) { hit = min(hit,near); }
    }
    var tower = Needle(hit,vec3f(0));
    tower = obelisk(ro,rd,vec2f(x,5.4),4.71,0.32,tower);
    tower = obelisk(ro,rd,vec2f(x+1.35,5.63),3.27,0.21,tower);
    tower = obelisk(ro,rd,vec2f(x-1.6,5.31),3.02,0.19,tower);
    return tower.d;
}

fn galleryColor(p: vec3f) -> vec3f {
    let uv = p.xz + p.y*0.09;
    let u = abs(fract(uv.x*2.7)-0.5);
    let stone = vec3f(0.076,0.033,0.017) * (0.32+0.87*fbm(uv*5.25));
    let seam = smoothstep(0.43,0.49,u);
    let roof = smoothstep(0.47,0.49,abs(fract((p.y-0.88)/0.29)-0.5));
    let mast = smoothstep(1.75,1.82,p.y);
    let lamp = 0.027 + smoothstep(0.48,0.88,noise(uv*7.4 + p.y*4.6));
    let wire = roof*1.12 + 0.046*seam;
    return stone * (0.32+0.68*roof) * (1.-seam) + GOLD*lamp*(wire+mast*3.4);
}

fn gateColor(p: vec3f, rd: vec3f, sun: vec3f, dist: f32, t: f32) -> vec3f {
    let n = gateNormal(p,t,dist);
    let r = length(p.xy);
    let turn = atan2(p.y, p.x) / TAU;
    let z = abs(p.z);
    let weather = fbm(p.xy*1.1 + z*0.88);
    let detail = fbm(p.xy*9.5 + z*4.2);
    let angular = turn*24.;
    let rim = select(angular + 0.5 + t/LOOP_SECONDS, turn*32. + 0.5, r > 16. || r < 12.8);
    let tile = floor(vec2f(angular+0.5, r*0.72));
    let variation = hash2(tile);
    let oxide = smoothstep(0.415, 0.55, weather*0.68 + detail*0.39 + variation*0.048);
    let bronze = mix(vec3f(0.76,0.328,0.080), vec3f(0.175,0.117,0.10), oxide);
    let face = max(0., dot(-rd,n));
    let occlusion = clamp(gateSdf(p + n*0.48, t)*2.1,0.,1.);
    let gap = max(1.-smoothstep(1.05,1.57,z), 1.-smoothstep(0.36,0.87,abs(r-16.24)));
    let climb = smoothstep(0.34,0.93, n.z*n.z);
    let radial = fract(r * 0.74 + 0.32);
    let groove = smoothstep(0.465,0.49,abs(radial - 0.5));
    let seam = smoothstep(0.476,0.493,abs(fract(rim)-0.5));
    let edge = (1.-smoothstep(0.,0.019,abs(radial-0.052)));
    let stud = length((fract(vec2f(rim,radial)) - vec2f(0.06,0.79))*vec2f(3.1,1.));
    let bolt = 1.-smoothstep(0.019,0.038, stud);
    let wear = mix(0.17,1.4,detail) * mix(0.66,1.30,variation);
    let patina = bronze * wear * (1.-max(max(groove, seam),bolt)*0.84);
    let reflection = reflect(rd,n);
    let sheen = pow(max(0., dot(reflection,sun)), 46.);
    let inner = max(0., -dot(p.xy/r,n.xy));
    let fill = (0.18 + 0.28*max(0.,n.y) + 0.024*n.z) * (0.12 + 0.88*occlusion);
    // Warm sky reflected in the two opposing banks of curved metal.
    let a = turn*TAU + 0.025*(weather-0.5) + 0.034*variation;
    let streak = sin(2.*a + rd.x*0.39 - 0.24);
    let broad = exp(-square(streak)*3.2);
    let specular = exp(-square(streak)*51.) * (0.075 + 1.7*square(1.-oxide) + 0.225*detail);
    let metallic = patina * fill + LIGHT * (0.024 + patina) * (0.05*inner + 1.6*max(0., dot(n,sun)) + 3.5*sheen);
    let sidelight = square(1.-face)*0.38 + 0.24*broad + specular + 0.38*edge;
    let metal = (metallic + patina*sidelight) * (0.27 + 0.73*climb) * (1.-0.81*gap);
    let circuit = noise(vec2f(turn*450.,r*3.2));
    let band = max(exp(-abs(r - 12.59)*21.),exp(-abs(r - 16.91)*28.));
    let etch = max(exp(-abs(r - 17.45)*24.),exp(-abs(r - 11.03)*27.));
    let energy = smoothstep(0.29,0.47,circuit);
    let sparks = smoothstep(0.836,0.98,circuit) * smoothstep(0.53,0.63,detail);
    let heat = 0.48*exp(-abs(r-10.24)*2.9) + 0.39*band*energy*(0.1+0.9*climb) + 0.38*etch*sparks + 0.85*sparks;
    let molten = select(0., 11., r < 10.44);
    return metal + vec3f(1,0.21,0.022)*(heat + molten) + LIGHT * (molten*0.12);
}

fn groundColor(p: vec3f, rd: vec3f, sun: vec3f, dist: f32) -> vec3f {
    let n = soilNormal(p, dist);
    let rugged = vec2f(p.x+p.z*0.63,p.y*0.79);
    let strata = fbm(rugged*2.1);
    let grit = fbm(4.1*p.xz + 23.8*p.y);
    let fleck = noise(27.*p.xz);
    let ledge = smoothstep(0.021,0.094,rubble(p.xz));
    let rock = max(1.-smoothstep(0.45,0.82,n.y), smoothstep(2.4,4.,p.y));
    let iron = mix(vec3f(0.29,0.14,0.099), vec3f(0.75,0.35,0.22),strata);
    let sand = mix(vec3f(0.61,0.12,0.047), iron,rock);
    let albedo = sand * (0.25 + 0.82*grit + 0.51*fleck);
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
    let direct = select(0.34+0.66*shadow,0.,occulted) * terrain * LIGHT * (3.7*albedo*diffuse + 0.084*sparkle);
    let scatter = 0.13*albedo * (0.14 + 0.86*smoothstep(-0.2,0.27,dot(n,sun)));
    let stone = iron * (0.02 + 0.04*strata + 0.46*diffuse*(0.5*strata+0.4*grit));
    let slope = smoothstep(0.,0.42,n.y);
    let grazing = max(0., dot(n,normalize(vec3f(0.1,0.16,-1.))));
    let rimLight = 0.65 * albedo * square(grazing)*vec3f(1,0.64,0.32);
    let caprock = vec3f(0.13,0.088,0.064) * (0.045 + 0.71*slope*grit + 1.77*diffuse*terrain)*(0.26 + 0.92*strata);
    return mix(mix(albedo * bounce + direct + scatter + rimLight, stone, rock),caprock,ledge);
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
        else if (dist < marker.d) { color = galleryColor(p); }
        else if (dist < gate) {
            let streak = fbm(vec2f(p.x+p.z,p.y*0.16)*8.5);
            let gleam = pow(max(0.,dot(-rd,marker.n)),4.)*smoothstep(0.52,0.92,streak);
            color = vec3f(0.17,0.084,0.065) * (0.12 + 2.5*max(dot(sun,marker.n),0.)) * streak + GOLD*gleam*0.41;
        } else { color = gateColor(p-GATE,rd,sun,dist,t); }
        let haze = square(dist*0.0021) + (0.005 + 0.017*noise(p.xz*0.09))*square(dist*0.064)*exp(-abs(p.y)*0.45);
        let dust = vec3f(0.77,0.25,0.095) * (0.27 + 0.053/(0.12+s));
        color = mix(color,dust,1.-exp(-haze));
        let hotSand = vec3f(0.96,0.26,0.063) * (0.42+0.17/(s+0.089));
        color = mix(color,hotSand,driftingSand(ro,rd,dist,t));
    }
    let projection = -ro.z * safeInv(rd).z;
    if (projection > 0. && projection < dist + 5.) {
        let plane = ro + rd*projection - GATE;
        let delta = abs(length(plane.xy)-10.24);
        let halo = 0.021/(0.21 + delta) + 0.75*exp(-delta*5.);
        color += GOLD * halo * smoothstep(-5., -2., dist-projection);
    }
    let toSteps = (5.4-ro.z) * safeInv(rd).z;
    if (toSteps > 0. && toSteps < dist + 8.) {
        let local = ro + rd*toSteps;
        let delta = min(abs(local.x-14.4),abs(local.x+12.9));
        let fume = exp(-0.10*square(delta)-0.58*square(local.y-2.02));
        let lamps = exp(-1.04*square(delta)-1.96*square(local.y-3.54));
        color += GOLD*(0.14*fume + 0.15*lamps)*smoothstep(-8.,1.,dist-toSteps);
    }
    let offset = rd - sun;
    let angle = atan2(offset.y,offset.x+0.000001);
    let streak = pow(abs(cos(angle*6.)),12.) + 0.32*pow(abs(cos(angle*18.)),17.);
    let sunGlow = (0.00034 + 0.00072*streak) / (0.0012+s*s);
    color += vec3f(1,0.45,0.11) * sunGlow * smoothstep(0.,0.12,0.14-s);
    return clamp(film(color*0.76) + (hash2(frag)-0.5)/190., vec3f(0), vec3f(1));
}
