// The Drowned Choir
// Metres, +Y up, the apse is at Z = 0. No textures or additional bindings.
fn hash(p:vec3f) -> f32 {
    var a = fract(p * vec3f(0.1031, 0.11369, 0.13787));
    a += vec3f(dot(a, a.yzx + vec3f(19.19)));
    return fract((a.x + a.y) * a.z);
}

fn noise(p:vec3f) -> f32 {
    let i = floor(p);
    let r = fract(p);
    let s = r*r*(vec3f(3) - 2.0*r);
    let a = mix(vec4f(hash(i),hash(i+vec3f(0,1,0)),hash(i+vec3f(0,0,1)),hash(i+vec3f(0,1,1))),
                vec4f(hash(i+vec3f(1,0,0)),hash(i+vec3f(1,1,0)),hash(i+vec3f(1,0,1)),hash(i+vec3f(1,1,1))),s.x);
    return mix(mix(a.x,a.y,s.y), mix(a.z,a.w,s.y), s.z);
}

fn fbm(p:vec3f) -> f32 {
    return 0.53*noise(p) + 0.27*noise(p.yzx*2.08)
        + 0.135*noise(p.zxy*4.29) + 0.065*noise(p*9.41);
}

fn square(x:f32) -> f32 { return x*x; }
fn rep(x:f32, span:f32) -> f32 { return x-span*floor(x/span+0.5); }
fn edge(p:vec2f) -> f32 { return max(p.x,p.y); }
fn pointed(x:f32, y:f32, rise:f32) -> f32 {
    return length(vec2f(abs(x)+rise,max(0.0,y)));
}

fn arcade(p:vec3f,yStretch:f32) -> f32 {
    let x = abs(p.x);
    let y = p.y;
    let z = abs(rep(p.z,8.0));
    // Bundled shafts, octagonal footings and flared capitals.
    let col = abs(x - 5.55);
    let v = vec2f(col,z);
    let oct = max(edge(v),dot(v,vec2f(0.707107)));
    let flutes = length(vec2f(max(v.x,v.y) - 0.52,min(v.x,v.y)));
    let diagonal = length(v - vec2f(0.35));
    let radius = min(flutes - 0.158,diagonal - 0.115);
    var d = min(radius, oct - 0.505);
    let band = min(abs(y-1.42),min(abs(y-3.86),abs(y-5.0)));
    d = min(d, max(oct-0.678,band-0.062));
    let foot = max(oct-0.83,y-0.91);
    d = min(d,min(foot, max(oct - 1.02,y - 0.32)));
    d = min(d,max(oct-0.93, min(abs(y-0.43),abs(y-0.87))-0.09));
    let cap = max(oct-0.89,abs(y-5.49)-0.165);
    d = min(d,min(cap, length(vec2f(oct-0.56,y-5.24))-0.245));
    d = min(d,max(oct-0.775,abs(y-1.055)-0.092));

    // Carved bosses on the capitals.
    let rr = max(v.x,v.y);
    let boss = length(vec2f(rr-0.739,rep(min(v.x,v.y),0.228)));
    d = min(d,length(vec2f(boss,y-5.31))-0.139);
    d = min(d,max(oct-0.91,abs(y-5.56)-0.037));
    d = min(d,max(length(v)-0.623,abs(y-5.17)-0.088));

    // Mouldings around the side arches and along the high string course.
    let arch = 5.05-pointed(4.0-z, y-5.58,1.66);
    d = min(d,max(max(arch+0.30,col-0.36),5.58-y));
    d = min(d,max(max(arch+0.12,col-0.488),5.58-y));
    d = min(d,max(max(arch,col-0.58),5.58-y));
    d = min(d,max(length(vec2f(col-0.60,arch+0.12))-0.086,5.58-y));
    d = min(d,max(length(vec2f(col-0.48,arch+0.44))-0.064,5.58-y));
    d = min(d,max(col-0.548,abs(y-11.12)-0.13));

    // Vault ribs cross in the central bay. Lower lancets open onto the side aisles.
    let vault = 7.61-pointed(x,y-8.42,2.0);
    let rib = min(z,abs(z+0.72*x-4.0)*0.81);
    let inset = max(0.0,rib-0.13);
    let roof = min(vault, max(vault-0.27,inset-0.058));
    let bead = length(vec2f(vault-0.26,rib-0.093))-0.101;
    let aperture = length(p.xz-vec2f(1.37,10.38));
    let rimSpokes = abs(rep(atan2(p.x-1.37,p.z-10.38+0.00001),0.523599));
    let pinnacle = max(max(rimSpokes*1.82-0.029,1.18-aperture),abs(y-15.59)-0.07);
    d = min(d,max(pinnacle,aperture-2.51));
    d = min(d,length(vec2f(aperture-1.21,y-15.59))-0.07);
    let dome = max(min(roof,bead),max(x-5.62,8.42-y));
    d = min(d,max(dome,2.426-aperture));
    d = min(d,max(max(abs(aperture-2.522)-0.125,dome-0.18),8.36-y));
    d = min(d,16.22-y);
    let aisle = 4.81-pointed(x-9.11,y-6.94,1.19);
    d = min(d,max(min(aisle,max(aisle-0.24,z-0.28)),max(5.57-x,6.94-y)));
    let buttress = max(11.57-x,z-0.745);
    d = min(d,min(buttress,max(11.31-x,z-0.48)));
    let w = pointed(4.0-z,y-6.15,1.16);
    let lancet = max(w-3.52,1.6-y);
    d = min(d, max(12.04-x,-lancet));
    d = min(d, max(11.88-x,0.22-lancet));
    d = min(d,max(max(12.19-x,abs(z-3.11)-0.086),lancet));
    let divider = abs(rep(p.z,2.0));
    let triforium = 1.45-pointed(1.0-divider,p.y-4.95,0.581);
    d = min(d,max(max(abs(x-10.21)-0.115,(abs(y-4.16)-3.11)*yStretch),triforium));
    d = min(d,max(10.03-x,(abs(y-1.11)-0.11)*yStretch));
    d = min(d,max(abs(x-10.14)-0.24,abs(y-7.18)-0.145));
    d = min(d,max(max(abs(x-10.25)-0.125,abs(y-4.48)-2.87),divider-0.118));
    d = min(d,max(9.56-x,(y-0.778)*yStretch));
    d = min(d,max(8.97-x,(y-0.538)*yStretch));
    d = min(d,max(8.32-x,(y-0.293)*yStretch));
    return min(d,12.58-x);
}

// Rose window cut into the east wall. Two concentric orders of cusped tracery.
fn apse(p:vec3f) -> f32 {
    let c = p.xy-vec2f(0.0,9.45);
    let r = length(c);
    let h = p.z;
    var d = max(h+0.57,3.98-r);
    d = min(d,max(h+0.23,4.27-r));
    d = min(d,max(h,4.61-r));
    d = min(d,length(vec2f(r-4.34,h+0.146))-0.157);
    d = min(d,length(vec2f(r-4.64,h))-0.145);
    if (r<4.37) {
        let a = atan2(c.y,abs(c.x)+0.00001);
        let petal = rep(a,0.52359878);
        let q = r*vec2f(cos(petal),sin(petal));
        let inner = abs(length(q-vec2f(1.63,0.0))-0.451)-0.067;
        let outer = abs(length(q-vec2f(3.045,0.0))-0.868)-0.095;
        let root = abs(length(q-vec2f(2.81,0.0))-0.384)-0.058;
        let tips = abs(length(vec2f(q.x-3.34,abs(q.y)-0.271))-0.28)-0.054;
        let stem = min(min(root,tips),max(abs(q.y)-0.071,max(1.96-r,r-2.235)));
        let wheel = min(abs(r-1.124)-0.12,abs(r-2.101)-0.081);
        d = min(d,max(min(min(inner,outer),min(stem,wheel)),abs(h+0.72)-0.205));
    }
    let lower = max(h-0.61, p.y-4.54);
    d = min(d,min(lower,max(h-0.83,abs(p.y-4.31)-0.167)));
    d = min(d,max(h-0.46,abs(abs(p.x)-4.96)-0.335));
    return min(d,h+1.01);
}

// A worn semicircular stair rising from the flood.
fn chancel(p:vec3f,yStretch:f32) -> f32 {
    let r = length(vec2f(p.x,max(p.z-1.82,0.0)));
    let profile = max(r-5.06,(p.y-1.42)*yStretch);
    var d = profile;
    for (var i = 1; i < 7; i++) {
        let k = f32(i);
        d = min(d,max(r-5.06-0.377*k,(p.y-1.42+0.21*k)*yStretch));
    }
    // Altar and the slender pinnacles flanking the stair.
    let x = abs(p.x);
    let balustrade = max(abs(p.z-1.42)-0.217,abs(p.y-4.44)-0.124);
    d = min(d,balustrade);
    let pier = length(vec2f(rep(p.x,1.43),p.z-1.42));
    d = min(d,max(pier-0.134,p.y-4.43));
    let spandrel = 0.929-pointed(0.715-abs(rep(p.x,1.43)),p.y-3.23,0.324);
    d = min(d,max(max(spandrel,abs(p.z-1.42)-0.117),p.y-4.43));
    let base = max(x-1.24,abs(p.z-4.9)-0.625);
    d = min(d,max(base,p.y-2.38));
    d = min(d,max(base-0.132,abs(p.y-2.45)-0.07));
    d = min(d,max(base-0.107,p.y-1.78));
    let u = abs(vec2f(x-3.68,p.z-4.23));
    let oct = max(edge(u),dot(u,vec2f(0.707107)));
    d = min(d,max(oct-0.383,p.y-2.38));
    d = min(d,max(oct-0.241,p.y-4.1));
    d = min(d,max(oct-0.328,abs(p.y-4.12)-0.11));
    d = min(d,max(max(oct-0.381+0.216*(p.y-4.24),p.y-5.98),4.21-p.y));
    let steps = max(x-0.573,abs(p.z-3.81)-0.327);
    d = min(d,max(steps,p.y-2.42));
    d = min(d,max(steps-0.11,abs(p.y-2.45)-0.09));
    let tower = length(vec2f(x-0.53,p.z-3.79));
    d = min(d,max(tower-0.107,p.y-3.29));
    d = min(d,max(tower-0.172,abs(p.y-3.36)-0.044));
    return d;
}

// Trailing plants rooted in the joints of the capitals.
fn tendril(p:vec3f) -> f32 {
    let v = vec2f(abs(p.x)-4.912,abs(rep(p.z,8.0))-0.47);
    let bound = max(length(v)-0.272,abs(p.y-4.0)-1.61);
    if (bound > 0.16) { return bound; }
    let seed = hash(vec3f(sign(p.x),round(p.z/8.0),sign(rep(p.z,8.0))));
    let u = 5.51 - p.y;
    let sway = u*0.039*vec2f(sin(u*2.7+seed*11.41),cos(3.43*u+seed*15.46));
    let fall = v+sway;
    let width = 0.016+0.036*square(sin(u*24.16+4.0*seed));
    let a = max(length(fall)-width, u-0.16-2.94*seed);
    let b = max(length(fall+vec2f(0.054,-0.109))-width*0.62, u-1.13-0.89*seed);
    return max(min(a,b),-u);
}

// Fallen window sections in the flood, leaning toward the nave.
fn remnants(p:vec3f) -> f32 {
    let left = p.x < 0.0;
    let v = select(vec3f(p.x-5.17,p.y+0.22,rep(p.z-3.13,32.0)),
                   vec3f(-p.x-5.38,p.y+0.152,rep(p.z-9.76,32.0)),left);
    let bound = max(abs(v.x)-2.15,max(v.y-1.32,abs(v.z)-1.594));
    if (bound > 0.42) { return bound; }
    let r = select(vec3f(v.x*0.945+v.z*0.327,v.y,v.z*0.945-v.x*0.327),
                   vec3f(v.x*0.832-v.z*0.554,v.y,v.z*0.832+v.x*0.554),left);
    let q = vec3f(0.922*r.x+0.387*r.y,0.922*r.y-0.387*r.x,r.z);
    let cut = max(abs(q.z)-0.316,max(q.y-0.943,abs(q.x)-1.73));
    let opening = length(vec2f(q.x,q.y+0.775));
    var d = max(cut,1.423-opening);
    d = min(d,max(abs(q.x)-1.751,max(abs(q.z)-0.394,abs(q.y-0.924)-0.061)));
    d = min(d,max(length(vec2f(opening-1.409,abs(q.z)-0.317))-0.086,q.y-0.914));
    let cusps = abs(length(vec2f(abs(q.x)-0.518,q.y+0.034))-0.413)-0.071;
    d = min(d,max(cusps,abs(q.z)-0.215));
    let blocks = v + vec3f(0.18,-0.202,0.939);
    let shifted = vec3f(blocks.x+0.424*blocks.z,blocks.y-0.15*blocks.x,blocks.z-0.424*blocks.x);
    d = min(d,max(abs(shifted.x)-1.136,max(abs(shifted.z)-0.485,shifted.y-0.149)));
    d = min(d,max(abs(shifted.x)-1.185,max(abs(shifted.z)-0.508,abs(shifted.y-0.146)-0.059)));
    return max(d,bound);
}

fn sceneDistance(p:vec3f,yStretch:f32) -> f32 {
    var d = min(arcade(p,yStretch),min(hanging(p),tendril(p)));
    if (p.z < 4.0) { d = min(d,apse(p)); }
    else { d = min(d,p.z-1.01); }
    return min(d,min(chancel(p,yStretch),remnants(p)));
}

fn sdist(p:vec3f) -> f32 { return sceneDistance(p,1.0); }

fn normalAt(p:vec3f, e:f32) -> vec3f {
    let a = vec2f(e,-e);
    let g = a.xyy*sdist(p+a.xyy) + a.yyx*sdist(p+a.yyx) +
            a.yxy*sdist(p+a.yxy) + a.xxx*sdist(p+a.xxx);
    return g*inverseSqrt(max(1.e-14,dot(g,g)));
}

fn trace(ro:vec3f, rd:vec3f, end:f32) -> f32 {
    // Stretch the vertical bound of the treads along near-horizontal rays.
    // 1 / |rd.y| is the distance a ray moves to gain one metre in height.
    let yStretch = clamp(0.884 / max(0.0001,abs(rd.y)),1.0,128.0);
    var travel = 0.025;
    for (var i = 0; i < 149; i++) {
        let d = sceneDistance(ro+rd*travel,yStretch);
        if (d < 0.00048 + 0.00031 * travel) { return travel; }
        travel += d*0.91;
        if (travel > end) { return end; }
    }
    return min(travel,end);
}

// Pairs of bronze sanctuary lamps hung from the vault.
fn hanging(p:vec3f) -> f32 {
    let v = abs(vec2f(abs(p.x)-4.21,rep(p.z,8.0)));
    let r = length(v);
    let y = p.y-2.52;
    let bowl = max(length(vec2f(r,y+0.026))-0.219,y+0.113);
    let rim = min(length(vec2f(r-0.185,y+0.12))-0.028,length(vec2f(r-0.15,y-0.17))-0.029);
    let fillet = min(length(vec2f(r-0.147,y+0.176))-0.021,length(vec2f(r-0.064,y+0.248))-0.015);
    let foot = min(max(r-0.041,abs(y+0.263)-0.115),fillet);
    let drop = min(length(vec2f(r,y+0.34))-0.055,max(r-0.019,abs(y+0.39)-0.071));
    let hanger = max(r-0.014,0.34-y);
    let post = max(length(v-vec2f(0.113))-0.018,abs(y-0.03)-0.152);
    let leaf = length(vec2f(length(v-vec2f(0.114)),abs(y-0.04)-0.099))-0.03;
    let arch = max(abs(length(vec2f(min(v.x,v.y),y-0.058))-0.079)-0.008,abs(r-0.161)-0.014);
    let pillar = min(post,min(leaf,max(arch,0.06-y)));
    let scallop = length(vec2f(r-0.107,y-0.217))-0.018;
    let finial = min(scallop,max(abs(y-0.246)-0.106,0.71*r+0.65*(y-0.17)-0.106));
    let cable = max(length(vec2f(r-0.16+0.599*(y-0.16),min(v.x,v.y)))-0.014,max(0.166-y,y-0.423));
    let chain = length(vec2f(r,y-0.43))-0.041;
    return min(min(min(bowl,rim),min(foot,drop)),min(min(hanger,cable),min(pillar,min(finial,chain))));
}

fn patina(p:vec3f) -> vec3f {
    let course = 2.71*p.y;
    let cell = vec3f(p.x*1.41 + 0.41*floor(course),course,p.z*1.21 - 0.47*floor(course));
    let stone = hash(floor(cell));
    let uvw = abs(fract(cell)-0.5);
    let cracks = smoothstep(0.454,0.49,max(uvw.y,max(uvw.x,uvw.z)));
    let grime = fbm(p*2.15);
    let chips = fbm(p*15.3);
    let pores = noise(p*119.1);
    let veins = fbm(p*vec3f(2.51,0.52,2.51));
    let lush = 0.186*exp(-abs(p.y-0.714)*3.02)+0.139*exp(-abs(p.y-5.36)*3.24);
    let moss = smoothstep(0.549,0.656,veins+0.34*(chips-0.5)+lush);
    let tint = mix(vec3f(0.84,0.792,0.714),vec3f(0.141,0.176,0.027),moss);
    let bleach = 0.263 + 0.875*grime+0.251*stone + 0.82*(chips-0.5)+0.44*(pores-0.5);
    return tint * square(max(bleach,0.16)) * (1.0-0.46*cracks);
}

// Share the camera's 18 second period across water, flames, and motes.
const PHASE = 0.3490658504;
const FIRE = vec3f(1.0,0.274,0.029);
const LAGOON = vec3f(0.206,0.698,0.767);
const MOON = vec3f(0.648,0.908,1.0);

fn flicker(t:f32) -> f32 {
    let a = t*PHASE;
    return 0.89+0.078*sin(42.0*a)+0.038*sin(25.0*a)+0.084*sin(14.0*a);
}

fn shade(p:vec3f, rd:vec3f, depth:f32, t:f32) -> vec3f {
    if (p.y > 16.19) {
        let c = p.xz - vec2f(1.37,10.38);
        return vec3f(1.0,0.983,0.845)*(3.0+42.0/(0.22+dot(c,c)));
    }
    if (p.z < -0.981 || abs(p.x)>12.555) {
        let c = p.xy - vec2f(0,9.45);
        let sun = 1.0/(0.048+dot(c,c)*0.46);
        if (p.z < -0.981) {
            let rad = length(c);
            let lead = smoothstep(0.034,0.077,min(abs(rep(rad,0.417)),abs(rep(atan2(c.y,c.x),0.1309))*rad));
            let color = mix(MOON,vec3f(1.0,0.957,0.69),1.0-smoothstep(0.5,3.8,rad));
            return color*(0.372+sun*0.52+fbm(vec3f(c,0.0)*4.0)*0.63)*mix(0.43,1.0,lead);
        }
        let lead = min(abs(rep(p.z+p.y,0.642)),abs(rep(p.z-p.y,0.642)));
        let sky = smoothstep(0.39,0.676,fbm(p*1.02)+0.105*(p.y-4.1));
        return mix(vec3f(0.076,0.198,0.161),MOON*1.94,sky)*mix(0.39,1.0,smoothstep(0.01,0.049,lead));
    }
    let nm = normalAt(p,0.003+0.00029*depth);
    let oc1 = saturate(sdist(p+nm*0.19)/0.19);
    let oc2 = saturate(sdist(p+nm*0.83)/0.83);
    let ao = (0.25+0.75*oc1)*(0.33+0.67*oc2);
    let r = p*16.1;
    let a = vec3f(0.187,0.0,0.0);
    let base = noise(r);
    let bump = vec3f(noise(r+a),noise(r+a.yxz),noise(r+a.yzx))-base;
    let grain = vec3f(noise(p*64.8),noise(p.yzx*63.1),noise(p.zxy*62.5))-0.5;
    let n = normalize(nm + 1.31*bump + 0.218*grain);
    let q = vec3f(abs(p.x),p.y,p.z);
    let z = rep(q.z,8.0);
    let lamp = vec3f((4.21-q.x)*sign(p.x),2.52-p.y,-z);
    let l2 = dot(lamp,lamp);
    let rose = vec3f(0,9.45,-1.0)-p;
    let rim = pow(1.0-saturate(dot(n,-rd)),3.0);
    let bounced = max(0.0,0.46-0.4*n.y);
    let zonal = 1.0/(1.0+0.124*square(q.y-2.4));
    let side = normalize(vec3f(11.9*sign(p.x)-p.x,7.56-p.y,sign(z)*4.0-z));
    let flood = 0.6+0.7*noise(p*6.13+vec3f(0.0,-1.11*sin(t*PHASE),0.631*(1.0-cos(t*PHASE))));
    var li = MOON*(0.021 + 0.016*n.y);
    li += LAGOON*bounced*zonal*flood*0.118;
    li += MOON*(0.106+0.179*smoothstep(3.2,11.9,q.x))*saturate(dot(side,n));
    li += MOON*(13.1/(12.0+dot(rose,rose)))*(0.036+0.96*saturate(dot(n,normalize(rose))));
    li += FIRE*(0.303/(0.036+l2))*flicker(t+floor((q.z+4.0)/8.0))*(0.04+saturate(dot(n,normalize(lamp))));
    let sun = normalize(vec3f(0.41,1.0,-0.625));
    let canopy = 0.83*noise(p*0.52)+0.34*noise(p*2.7);
    let sunlit = smoothstep(0.427,0.746,canopy);
    let high = max(0.0,dot(n,sun));
    let daylight = vec3f(1.0,0.782,0.396);
    li += daylight*2.84*high*sunlit*(1.0-smoothstep(5.2,8.21,abs(p.x)));
    let bounce = saturate(dot(n,normalize(vec3f(0.74,0.397,0.59))));
    let near = smoothstep(13.71,24.09,p.z)*(1.0-smoothstep(5.89,10.27,abs(p.x)));
    li += vec3f(0.87,0.893,0.777)*near*bounce*(0.113+0.376*sunlit);
    li *= ao;
    let shine = pow(saturate(dot(reflect(rd,n),normalize(lamp))),14.0);
    var grime = select(patina(p),vec3f(0.38,0.171,0.036),hanging(p)<0.02);
    if (tendril(p)<0.018) {
        grime = vec3f(0.167,0.253,0.012)*(0.31+noise(p*15.0));
    }
    let wet = 1.0-smoothstep(0.0,0.695,p.y+0.21*noise(p*11.5));
    let stone = grime*(1.0-0.59*wet);
    let reflected = normalize(reflect(rd,n));
    let sunSpec = pow(saturate(dot(reflected,sun)),27.0);
    var spec = FIRE*shine*0.61/(0.045+l2) + MOON*rim*(0.031+0.09*wet);
    spec += daylight*sunSpec*(0.038+0.58*wet)*sunlit;
    let bronze = 1.0-smoothstep(0.009,0.022,hanging(p));
    spec += vec3f(0.923,0.618,0.162)*bronze*(pow(saturate(reflected.y),21.0)+0.344*rim);
    return max(vec3f(0.0),li*stone + spec*ao);
}

// Closest approach to a lamp body, clipped to the segment in front of the surface.
fn fireLight(ro:vec3f,rd:vec3f,dist:f32,t:f32,position:vec3f,size:f32) -> vec3f {
    let pos = position-ro;
    let tx = dot(pos,rd);
    if (tx < 0.0 || tx>dist+0.025) { return vec3f(0); }
    let r = pos-rd*tx;
    let d = dot(r,r);
    let flame = r*vec3f(1.0,0.43,1.0);
    let wick = exp(-dot(flame,flame)*763.0/size);
    let glow = size*0.014/(d+0.0043);
    return flicker(t+position.x*0.31+position.z)*(FIRE*glow+vec3f(1.0,0.536,0.017)*wick*13.0);
}

// Integrate a quadratic density over a finite chord of a shaft of sunlight.
// The beam is projected along the incident light to the horizontal water plane.
fn chord(o:vec2f, d:vec2f, len:f32, radius:f32) -> f32 {
    let v2 = dot(d,d) + 1.e-7;
    let mid = -dot(o,d)/v2;
    let near = o+d*mid;
    let w = radius*radius-dot(near,near);
    let extent = sqrt(max(0.0,w)/v2);
    let a = clamp(-mid,-extent,extent);
    let b = clamp(len-mid,-extent,extent);
    return (b-a)*(w-v2*(a*a+a*b+b*b)/3.0)/(radius*radius);
}

fn sunlight(p:vec3f) -> vec2f {
    return p.xz-vec2f(0.337,-0.583)*p.y;
}

fn atmosphere(ro:vec3f, rd:vec3f, end:f32, rgb:vec3f, t:f32) -> vec3f {
    let pEnd = ro + rd*end;
    let ground = 1.0/(0.5+0.27*max(0.0,pEnd.y+ro.y));
    let extinction = exp(-(0.0165+0.0097*ground)*end);
    var result = rgb*extinction + vec3f(0.104,0.226,0.238)*square(1.0-extinction);
    let glow = vec3f(0.0,9.45,-0.91)-ro;
    let d = glow - rd*clamp(dot(rd,glow),0.0,end);
    result += MOON*0.366/(1.17+dot(d,d));
    let sun = vec2f(-3.69,19.12);
    let o = sunlight(ro)-sun;
    let v = sunlight(rd);
    var haze = 0.008*chord(o,v,end,3.26);
    haze += 0.106*chord(o,v,end,0.62);
    haze += 0.064*chord(o+vec2f(0.63,-0.36),v,end,0.22);
    haze += 0.147*chord(o-vec2f(0.93,0.57),v,end,0.207);
    haze += 0.090*chord(o+vec2f(1.35,-0.26),v,end,0.27);
    haze += 0.043*chord(o-vec2f(1.08,-1.03),v,end,0.52);
    haze += 0.078*chord(o-vec2f(0.37,1.25),v,end,0.28);
    haze += 0.069*chord(o+vec2f(0.46,0.72),v,end,0.15);
    haze += 0.023*chord(o-vec2f(1.37,-1.26),v,end,0.26);
    result += vec3f(1.0,0.972,0.877)*haze*1.31;
    let halo = vec3f(1.37,15.65,10.38)-ro;
    let e = halo-rd*clamp(dot(rd,halo),0.0,end);
    result += vec3f(1.0,0.855,0.56)*1.88/(0.427+dot(e,e));
    let mist = vec3f(-3.69,0.0,19.12)-ro;
    let m = (mist-rd*clamp(dot(mist,rd),0.0,end))*vec3f(0.46,2.32,0.46);
    result += vec3f(1.0,0.94,0.816)*0.595*exp(-dot(m,m));
    for (var j = 0; j < 7; j++) {
        let z = (floor(ro.z/8.0+0.5)+f32(j)*sign(rd.z))*8.0;
        result += fireLight(ro,rd,end,t,vec3f(4.21,2.52,z),1.0);
        result += fireLight(ro,rd,end,t,vec3f(-4.21,2.52,z),1.0);
    }
    result += fireLight(ro,rd,end,t,vec3f(0.53,3.55,3.79),0.762);
    result += fireLight(ro,rd,end,t,vec3f(-0.53,3.55,3.79),0.762);
    return result;
}

fn caustics(p:vec2f, phase:f32) -> f32 {
    let q = p+0.295*vec2f(sin(p.y*1.7+phase),cos(p.x*1.7+phase));
    let u = floor(q);
    let v = fract(q);
    var best = vec2f(4.0);
    for (var j = -1; j<=1; j++) {
        for (var i = -1; i<=1; i++) {
            let g = vec2f(f32(i),f32(j));
            let jitter = vec2f(hash(vec3f(u+g,1.2)),hash(vec3f(u+g,0.17)));
            let offset = g+0.5+0.43*sin(jitter*6.28+phase)-v;
            let d = dot(offset,offset);
            best = vec2f(min(best.x,d),min(best.y,max(best.x,d)));
        }
    }
    let distance = sqrt(best.y)-sqrt(best.x);
    return 0.25*exp(-14.0*distance)+0.75*exp(-61.0*distance);
}

// Dust motes in stacked volumes. Each point lives in a fixed cell so its
// parallax follows the moving eye, even with no temporal history or textures.
fn motes(ro:vec3f, rd:vec3f, end:f32, t:f32) -> vec3f {
    var light = vec3f(0.0);
    let layer = 2.71;
    for (var k = 0; k < 14; k++) {
        let z = (floor(ro.z/layer)+f32(k)*sign(rd.z)+0.5)*layer;
        let depth = (z-ro.z)*sign(rd.z)/max(abs(rd.z),0.0001);
        if (depth < 0.02 || depth > end) { continue; }
        let p = ro+rd*depth;
        let id = vec3f(floor(p.xy/1.26),z);
        let seed = vec2f(hash(id),hash(id+vec3f(16.7)));
        let theta = seed.x*38.0+t*(2.0*PHASE);
        let drift = vec2f(sin(theta),cos(theta*0.5));
        let offset = fract(p.xy/1.26) - (0.214+0.56*seed+0.115*drift);
        let width = 0.0028+0.00088*depth;
        let dotLight = exp(-dot(offset,offset)/(width*width));
        let beam = sunlight(p)-vec2f(-3.69,19.12);
        let strength = 0.4*exp(-dot(beam,beam)*0.18)+0.046;
        let color = mix(vec3f(1.0,0.322,0.038),vec3f(1.0,0.918,0.73),seed.y);
        light += color*dotLight*strength*(0.62+0.38*sin(theta));
    }
    return light;
}

fn waterNormal(p:vec3f,t:f32) -> vec3f {
    let u = p.xz*vec2f(0.94,2.64);
    let angle = PHASE*t;
    let a = vec3f(0.447*sin(angle),0.315*sin(2.0*angle),0.973*(1.0-cos(angle)));
    let b = vec3f(-0.269*sin(angle),1.019*(1.0-cos(angle)),0.603*sin(2.0*angle));
    let ripples = vec2f(fbm(vec3f(u*2.8,0.0)+a),fbm(vec3f(u*2.61,0.0)+b))-0.5;
    return normalize(vec3f(0.092*ripples.x,1.0,0.216*ripples.y));
}

fn world(ro:vec3f,rd:vec3f,seconds:f32,frag:vec2f) -> vec3f {
    let t = seconds - 18.0*floor(seconds/18.0);
    let limit = 61.0;
    let wet = select(limit,clamp(-ro.y/min(rd.y,-0.00001),0.0,limit),rd.y<0.0);
    let ray = trace(ro,rd,wet);
    let p = ro+rd*ray;
    var c = vec3f(0.0);
    if (ray < wet) {
        c = shade(p,rd,ray,t);
    } else if (ray < limit) {
        let n = waterNormal(p,t);
        let r = reflect(rd,n);
        let refl = normalize(vec3f(r.x,max(0.008,r.y),r.z));
        let high = trace(p,refl,limit);
        var mirror = vec3f(0.0);
        if (high < limit) { mirror = shade(p+refl*high,refl,high+ray,t); }
        mirror = atmosphere(p,refl,high,mirror,t);
        for (var k = 0; k < 5; k++) {
            let z = (floor(p.z/8.0+0.5)+f32(k)*sign(refl.z))*8.0;
            mirror += 1.98*fireLight(p,refl,high,t,vec3f(4.21,2.52,z),0.87);
            mirror += 1.98*fireLight(p,refl,high,t,vec3f(-4.21,2.52,z),0.87);
        }
        let fresnel = pow(1.0-saturate(dot(n,-rd)),3.0);
        let depth = smoothstep(0.0,0.94,sdist(p));
        let source = p.xz-vec2f(-3.69,19.12);
        let glint = exp(-dot(source,source)*0.19);
        let dive = refract(rd,n,0.749);
        let floorUV = p.xz - dive.xz*(1.18/dive.y);
        let blocks = abs(fract(floorUV*vec2f(0.726,0.527))-0.5);
        let paving = 1.0-smoothstep(0.429,0.495,edge(blocks));
        let pattern = caustics(floorUV*1.46,t*PHASE)+0.33*caustics(floorUV.yx*2.54,-2.0*t*PHASE);
        let sky = 0.214+1.71*smoothstep(0.42,0.742,fbm(vec3f(floorUV*0.467,0.11)));
        let caustic = vec3f(0.024,0.391,0.364)*pattern + vec3f(0.76,0.756,0.228)*square(pattern);
        let submerged = (vec3f(0.0039,0.101,0.092)+caustic)*(0.23+0.77*paving)*sky*depth;
        c = mirror*vec3f(0.706,0.879,0.903)*(0.087+0.882*fresnel)
            + submerged*(1.0-fresnel)*exp(-ray*0.039);
        let spark = smoothstep(0.519,0.791,noise(p*97.6+vec3f(0.0,sin(4.0*t*PHASE),1.0-cos(4.0*t*PHASE))));
        c += vec3f(1.0,0.958,0.824)*spark*glint*3.0;
    }
    c = atmosphere(ro,rd,ray,c,t)+motes(ro,rd,ray,t);
    let x = max(vec3f(0), c*1.075-0.0065);
    let film = saturate(x*(2.51*x+0.03)/(x*(2.43*x+0.59)+0.14));
    return saturate(pow(film,vec3f(0.447)) + (hash(vec3f(frag,0.15))-0.5)*0.012);
}
