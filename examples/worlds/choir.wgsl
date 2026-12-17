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

// Carved cushion capitals and ringed colonnettes. Fold the octagonal
// pier at its mitres so adjacent leaves share a cove across the seam.
fn capital(v:vec2f,oct:f32,y:f32) -> f32 {
    let band = max(oct-0.987,min(abs(y-5.298)-0.46,abs(y-0.96)-0.48));
    if (band>0.42) { return band; }
    let flat = min(v.x,v.y);
    let tangent = min(flat,0.707107*abs(v.x-v.y));
    let foil = vec2f(rep(tangent,0.197),oct-0.661);
    let axis = vec2f(oct-0.728,y-5.097);
    let undercut = length(axis)-0.191;
    let volute = length(vec2f(undercut,tangent-0.184))-0.052;
    let scroll = length(vec2f(undercut,rep(tangent,0.178)))-0.028;
    let fin = length(vec2f(foil.x,foil.y+0.017))-0.032;
    let neck = max(fin,abs(y-5.016)-0.168);
    let ribbon = length(vec2f(oct-0.886,abs(y-5.486)-0.136))-0.037;
    let collar = length(vec2f(oct-0.683,y-4.839))-0.042;
    let finials = max(length(vec2f(oct-0.853,rep(tangent,0.189)))-0.044,abs(y-0.661)-0.147);
    let torus = length(vec2f(oct-0.782,y-1.159))-0.034;
    let cove = length(vec2f(oct-0.856,y-1.009))-0.055;
    return min(min(min(neck,collar),min(volute,scroll)),
               min(min(ribbon,finials),min(torus,cove)));
}

// The smaller pair of lancets meets a pierced quatrefoil at its crown.
// The shaft, base and lower rail carry the screen over the flooded steps.
fn gallery(x:f32,y:f32,z:f32) -> f32 {
    let u = abs(rep(z-1.0,2.0));
    let behind = x-10.073;
    let bound = max(abs(behind)-0.237,max(0.827-y,y-6.46));
    if (bound>0.82) { return bound; }
    let opening = 1.45-pointed(u,y-4.95,0.581);
    let arch = length(vec2f(opening-0.029,behind+0.019))-0.065;
    let archlet = 0.595-pointed(u-0.414,y-4.313,0.181);
    let mullion = max(max(abs(archlet)-0.038,abs(behind)-0.062),1.136-y);
    let flank = length(vec2f(archlet-0.007,behind+0.064))-0.019;
    let cusp = vec2f(u,abs(y-5.234));
    let petal = abs(length(vec2f(min(cusp.x,cusp.y),max(cusp.x,cusp.y)-0.203))-0.148)-0.026;
    let flower = max(min(petal,abs(length(cusp)-0.417)-0.042),abs(behind)-0.071);
    let fillet = length(vec2f(length(cusp)-0.436,behind+0.065))-0.028;
    let foot = max(length(vec2f(u-0.278,behind))-0.052,abs(y-4.9)-0.125);
    let saddle = length(vec3f(u-0.278,behind,y-4.876))-0.083;
    let crown = max(length(vec2f(u,behind))-0.052,abs(y-5.974)-0.346);
    let stud = length(vec3f(u,behind,y-5.943))-0.092;
    let join = min(min(foot,saddle),min(crown,stud));
    let pier = length(vec2f(u,behind));
    let support = max(pier-0.068,max(1.064-y,y-4.371));
    let ring = max(pier-0.142,min(abs(y-1.319),abs(y-4.128))-0.077);
    let shoulder = length(vec2f(pier-0.098,abs(y-4.128)-0.109))-0.044;
    let threshold = max(abs(behind)-0.204,abs(y-1.145)-0.094);
    let window = min(min(arch,mullion),min(max(flank,1.138-y),min(flower,fillet)));
    let jamb = min(min(support,threshold),min(ring,shoulder));
    return min(min(window,jamb),join);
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
    let boss = length(vec2f(oct-0.813,rep(min(v.x,v.y),0.229)));
    d = min(d,length(vec2f(boss,y-5.31))-0.139);
    // Turned brass clasp around the bundled shafts, held by the stone collars.
    let banding = min(abs(y-1.42),abs(y-3.86));
    let fob = length(vec2f(oct-0.682,rep(min(v.x,v.y),0.213)));
    let brass = min(length(vec2f(oct-0.674,banding-0.064))-0.021,
                    length(vec2f(fob,banding))-0.052);
    d = min(d,min(brass,capital(v,oct,y)));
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

    // Stepped voussoirs and beaded mouldings on the soffit.
    if (y>5.03 && col<1.46) {
        let rise = max(y-5.58,0.0);
        let angle = atan2(rise,5.66-z);
        let voussoir = abs(rep(angle,0.0818))*5.04;
        let beading = length(vec2f(length(vec2f(col-0.609,arch+0.137)),voussoir))-0.116;
        let line = length(vec2f(col-0.347,arch+0.018))-0.057;
        let course = max(abs(arch+0.502)-0.079,max(col-0.538,0.022-voussoir));
        d = min(d,max(5.58-y,min(beading,min(line,course))));
    }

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
    d = min(d,gallery(x,y,p.z));
    d = min(d,length(vec2f(x-8.337,y-0.294))-0.037);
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
        // Stacked ogees and raised roundels catch oblique light across the lead.
        let circle = abs(length(q-vec2f(3.045,0.0))-0.863);
        let bead = length(vec2f(circle-0.063,h+0.498))-0.052;
        let shoulder = length(vec2f(length(q-vec2f(1.63,0.0))-0.45,h+0.53))-0.058;
        let claw = max(abs(length(vec2f(q.x-1.141,q.y))-0.173)-0.026,abs(h+0.449)-0.086);
        let cap = length(vec3f(q.x-2.117,q.y,h+0.505))-0.145;
        let vein = length(vec2f(length(vec2f(q.x-0.65,q.y*2.35))-0.429,h+0.744))-0.044;
        let center = length(vec2f(r-0.215,h+0.744))-0.052;
        d = min(d,min(min(bead,shoulder),min(min(claw,cap),min(vein,center))));
    }
    let lower = max(h-0.61, p.y-4.54);
    d = min(d,min(lower,max(h-0.83,abs(p.y-4.31)-0.167)));
    d = min(d,max(h-0.46,abs(abs(p.x)-4.96)-0.335));
    return min(d,h+1.01);
}

// A worn semicircular stair rising from the flood.
fn chancel(p:vec3f,yStretch:f32) -> f32 {
    let r = length(vec2f(p.x,max(p.z-1.82,0.0)));
    if (p.z>10.9) { return p.z-9.171; }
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
    let reach = 0.32+2.775*seed;
    let stem = max(length(fall)-(0.019-0.008*u/3.0),u-reach);
    // Opposed leaves, with the two leaf tips pitched away from each other.
    let pair = floor((u+0.131)/0.262);
    let angle = 2.507*pair + seed*5.82;
    let axis = vec2f(cos(angle),sin(angle));
    let side = dot(axis,fall);
    let sx = abs(side);
    let offset = 0.39*sin(pair*12.98+seed*3.1)*side;
    let sz = dot(vec2f(axis.y,-axis.x),fall);
    let up = u-0.262*pair+offset;
    let mid = 0.836*sx+0.549*up-0.077;
    let along = clamp(mid*11.11,-1.0,1.0);
    let width = (0.064-0.021*along+0.009*sin(pair*7.31+seed*10.0))*max(0.0,1.0-along*along);
    let bend = 0.836*up-0.549*sx-0.439*abs(sz) + 2.85*mid*mid;
    let leaf = max(abs(sz)-width,abs(bend)-0.011);
    let cut = max(abs(mid)-0.09,pair*0.262-reach);
    let blade = max(0.83*leaf,cut);
    // Each second stem grows from the same capital. It curls away from
    // the leader with longer petioles and staggered pointed leaf tips.
    let curl = 0.106*sin(0.65*u)*vec2f(cos(2.07*u+4.41*seed),sin(1.6*u));
    let trail = v + 0.42*sway + curl;
    let secondary = max(length(trail)-0.011,u-1.742+0.78*seed);
    let node = floor(u/0.201);
    let twist = node*2.35+seed*3.1;
    let radial = vec2f(cos(twist),sin(twist));
    let offset2 = dot(radial,trail);
    let along2 = dot(vec2f(-radial.y,radial.x),trail);
    let height = u-node*0.201;
    let bow = 0.049*sin(height*15.3);
    let taper = (height-0.087)*10.61;
    let width2 = 0.048*max(0.0,1.0-taper*taper);
    let blade2 = max(abs(along2)-width2,abs(offset2-bow-0.34*height+0.46*abs(along2))-0.009);
    let frond = max(max(0.684*blade2,abs(height-0.087)-0.091),u-1.79+0.78*seed);
    let pairOfStems = min(min(stem,blade),min(secondary,frond));
    return max(pairOfStems,max(max(-u,u-3.15),length(v)-0.265));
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
    // The broken slab exposes lobed tracery on both faces. Cut a wedge
    // through one fracture, keeping the arris on the neighbouring stone.
    let f = abs(q.z);
    let hollow = length(vec2f(abs(q.x)-0.946,q.y-0.52));
    let notch = min(hollow-0.178,length(vec2f(abs(q.x)-1.44,q.y-0.51))-0.113);
    let bead = length(vec2f(hollow-0.208,f-0.329))-0.041;
    let fleur = length(vec2f(length(vec2f(abs(q.x)-1.445,q.y-0.502))-0.155,f-0.331))-0.044;
    let ogee = length(vec2f(opening-1.687,f-0.318))-0.036;
    let drip = length(vec2f(q.y-0.819,f-0.385))-0.043;
    let frame = max(min(ogee,drip),max(abs(q.x)-1.732,max(0.07-q.y,q.y-0.88)));
    let fracture = max(abs(q.x-1.274+0.304*q.y)-0.039,0.654-q.y);
    let chamfer = (q.y+f-1.328)*0.707107;
    d = max(d,max(-notch,chamfer));
    d = max(min(d,min(frame,min(bead,fleur))),-fracture);
    let blocks = v + vec3f(0.18,-0.202,0.939);
    let shifted = vec3f(blocks.x+0.424*blocks.z,blocks.y-0.15*blocks.x,blocks.z-0.424*blocks.x);
    d = min(d,max(abs(shifted.x)-1.136,max(abs(shifted.z)-0.485,shifted.y-0.149)));
    d = min(d,max(abs(shifted.x)-1.185,max(abs(shifted.z)-0.508,abs(shifted.y-0.146)-0.059)));
    return max(d,bound);
}

// The organ runs up each side of the choir. Flue mouths are recessed
// beneath the beveled lips, with two pairs of brass retaining rails.
fn organ(p:vec3f) -> f32 {
    let v = vec3f(abs(p.x)-2.94,p.y,p.z-2.125);
    let box = max(abs(v.x)-2.05,max(abs(v.z)-0.398,v.y-7.81));
    if (box>0.71) { return box; }
    let lane = floor(v.x/0.254+0.5);
    let height = 4.12+0.11*abs(lane)+max(0.0,lane-2.0)*0.566;
    let u = vec3f(v.x-lane*0.254,v.y-height,v.z-0.085*sin(lane*0.792));
    let r = length(u.xz);
    let tube = max(r-0.115,u.y);
    let mouth = max(abs(u.x)-0.072,abs(u.y+0.45)-0.081);
    let bore = max(0.016-u.z,mouth);
    let flute = max(max(tube,-bore),min(u.y+0.13,0.091-r));
    let lip = length(vec2f(r-0.11,u.y))-0.015;
    let collars = max(r-0.128,min(abs(v.y-2.49),abs(v.y-3.618))-0.044);
    let rails = max(abs(v.z-0.235)-0.078,min(abs(v.y-2.51),abs(v.y-3.618))-0.055);
    let base = max(abs(v.z)-0.334,p.y-2.06);
    return max(box,min(base,min(min(lip,rails),min(flute,collars))));
}

// Two tiers of fine quatrefoils set in blind spandrels above the arcade.
fn tracery(p:vec3f) -> f32 {
    let x = 5.148-abs(p.x);
    let y = p.y-9.075;
    let z = rep(p.z,8.0);
    let bound = max(abs(x)-0.304,max(abs(y)-1.905,abs(z)-1.928));
    if (bound>0.51) { return bound; }
    let q = abs(vec2f(z,y));
    let r = length(q);
    let petal = length(vec2f(min(q.x,q.y),max(q.x,q.y)-0.575));
    let stem = min(abs(petal-0.497)-0.061,abs(r-1.159)-0.072);
    let ovolo = length(vec2f(r-1.288,x-0.061))-0.084;
    let bud = abs(length(q-vec2f(0.896))-0.334)-0.047;
    let edgeTrim = min(abs(length(q-vec2f(0.883))-0.418)-0.049,bud);
    let border = min(abs(r-1.702)-0.08,min(stem,edgeTrim));
    let face = max(abs(x)-0.142,border);
    let mount = max(abs(x+0.115)-0.114,r-1.742);
    return min(mount,min(ovolo,face));
}

fn sceneDistance(p:vec3f,yStretch:f32) -> f32 {
    var d = min(arcade(p,yStretch),min(hanging(p),tendril(p)));
    d = min(d, min(organ(p),tracery(p)));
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
    if (r>0.63) { return r-0.249; }
    let y = p.y-2.52;
    let bowl = max(length(vec2f(r,y+0.026))-0.219,y+0.113);
    let rim = min(length(vec2f(r-0.185,y+0.12))-0.028,length(vec2f(r-0.15,y-0.17))-0.029);
    let fillet = min(length(vec2f(r-0.147,y+0.176))-0.021,length(vec2f(r-0.064,y+0.248))-0.015);
    let foot = min(max(r-0.041,abs(y+0.263)-0.115),fillet);
    let drop = min(length(vec2f(r,y+0.34))-0.055,max(r-0.019,abs(y+0.39)-0.071));
    let hanger = max(r-0.024,0.281-y);
    let post = max(length(v-vec2f(0.113))-0.018,abs(y-0.03)-0.152);
    let leaf = length(vec2f(length(v-vec2f(0.114)),abs(y-0.04)-0.099))-0.03;
    let arch = max(abs(length(vec2f(min(v.x,v.y),y-0.058))-0.079)-0.008,abs(r-0.161)-0.014);
    let pillar = min(post,min(leaf,max(arch,0.06-y)));
    let scallop = length(vec2f(r-0.107,y-0.217))-0.018;
    let finial = min(scallop,max(abs(y-0.246)-0.106,0.71*r+0.65*(y-0.17)-0.106));
    let cable = max(length(vec2f(r-0.16+0.599*(y-0.16),min(v.x,v.y)))-0.014,max(0.166-y,y-0.423));
    let link = max(length(vec2f(r-0.026,rep(y-0.43,0.286)))-0.019,0.43-y);
    let chain = min(link,length(vec2f(r,y-0.43))-0.051);
    let trim = length(vec2f(r-0.092,y+0.217))-0.021;
    let button = length(vec2f(r-0.047,y+0.298))-0.015;
    // Filigree hood and linked hanging bridle. Four apertures leave the
    // flame visible, with small pins locking the feet to the bowl rim.
    let pin = length(vec2f(length(v-vec2f(0.114)),y+0.106))-0.032;
    let bridle = length(vec2f(r-0.191,abs(y-0.026)-0.147))-0.013;
    let shade = max(abs(r-0.152+0.588*(y-0.167))-0.015,abs(y-0.21)-0.05);
    let vent = length(vec2f(min(v.x,v.y),y-0.207))-0.023;
    let bonnet = max(shade,-vent);
    let lug = max(length(v-vec2f(0.133))-0.025,abs(y-0.142)-0.055);
    let hood = min(min(lug,bonnet),min(pin,bridle));
    let ringlet = length(vec2f(r-0.046,abs(y-0.487)-0.064))-0.012;
    let bail = max(abs(r-0.043)-0.009,abs(y-0.487)-0.065);
    let clasp = min(length(vec2f(r-0.023,y-0.589))-0.019,min(ringlet,bail));
    // Two tiers of curls sprout from the feet, with a tiny finial at
    // each junction. Bent lower stays pick up the foot ring.
    let planar = min(v.x,v.y);
    let curls = abs(length(vec2f(planar-0.058,y+0.054))-0.041)-0.009;
    let lace = max(abs(r-0.176)-0.012,curls);
    let pearl = length(vec3f(planar-0.067,r-0.183,y+0.046))-0.017;
    let basket = length(vec2f(r-0.129,y+0.23))-0.023;
    let talon = max(length(vec2f(r-0.113-0.674*(y+0.23),planar))-0.017,abs(y+0.212)-0.08);
    let pendant = length(vec3f(planar,r-0.071,y+0.306))-0.021;
    let grill = min(min(lace,pearl),min(min(talon,pendant),basket));
    let base = min(grill,min(min(hood,clasp),min(trim,min(foot,button))));
    return min(min(min(bowl,rim),min(base,drop)),min(min(hanger,cable),min(pillar,min(finial,chain))));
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

// The glass and chancel lose their borrowed light as the instrument wakes.
fn eclipse(t:f32) -> f32 {
    return smoothstep(4.09,6.42,t)*(1.0-smoothstep(12.97,16.06,t));
}

// The tidal clock. Each frame turns about one of its parent's local axes.
// The four folded bearings are real, stepped pins that bridge the radial gaps.
struct Tide {
    center: vec3f,
    outside: mat3x3f,
    middle: mat3x3f,
    inside: mat3x3f,
    lift: f32,
    charge: f32,
    toll: f32,
    phase: f32,
    eclipse: f32,
}
var<private> tide: Tide;
const GOLD = vec3f(1.0,0.42,0.076);
const ENAMEL = vec3f(0.048,0.754,0.88);

fn wheelX(a:f32) -> mat3x3f {
    let c = cos(a); let s = sin(a);
    return mat3x3f(vec3f(1,0,0),vec3f(0,c,s),vec3f(0,-s,c));
}
fn wheelZ(a:f32) -> mat3x3f {
    let c = cos(a); let s = sin(a);
    return mat3x3f(vec3f(c,s,0),vec3f(-s,c,0),vec3f(0,0,1));
}
fn wheelY(a:f32) -> mat3x3f {
    let c = cos(a); let s = sin(a);
    return mat3x3f(vec3f(c,0,-s),vec3f(0,1,0),vec3f(s,0,c));
}

fn clockwork(t:f32) -> Tide {
    let lift = smoothstep(2.94,7.46,t)*(1.0-smoothstep(12.64,16.91,t));
    let open = smoothstep(4.05,7.81,t)*(1.0-smoothstep(12.3,15.92,t));
    let charge = smoothstep(5.41,9.75,t)*(1.0-smoothstep(10.16,14.06,t));
    let toll = exp(-square((t-9.78)/0.38)) + 0.29*exp(-square((t-10.23)/1.07));
    let center = vec3f(0,-2.77+5.88*lift+0.12*open*sin(6.0*PHASE*t),12);
    let angle = (t-5.0)*0.84 + 1.53*smoothstep(7.5,10.43,t);
    let outer = wheelZ(angle)*wheelY(0.414*sin(1.39*angle))*
                wheelX(1.48*(1.0-open)+0.255*sin(1.82*angle)*open);
    let mid = wheelX(-1.28*angle*open)*outer;
    let inner = wheelY(1.56*angle*open)*mid;
    return Tide(center,outer,mid,inner,lift,charge,toll,angle,eclipse(t));
}

// Distances carry a finish ID, 0 gilt, 1 enamel, 2 planet, 3 inlay, 4 steel.
fn insert(a:vec2f,b:vec2f) -> vec2f { return select(a,b,b.x<a.x); }
fn annulus(p:vec3f, radius:f32, width:f32, height:f32) -> f32 {
    let u = abs(vec2f(length(p.xy)-radius,p.z))-vec2f(width,height);
    return max(edge(u),dot(u,vec2f(0.707107))+0.009);
}

// In each space between the hour stones a pair of pierced wheels rides
// on two axles. Twelve and eight teeth share a 17 mm addendum. The phase
// of one cog tracks the gap on its neighbour, including on the rear deck.
fn pinion(uv:vec2f,z:f32,radius:f32,teeth:f32,phase:f32) -> vec2f {
    let r = length(uv);
    let halfTurn = atan2(uv.x,uv.y+0.00001);
    let roll = halfTurn + phase;
    let tooth = clamp(1.47*cos(roll*teeth),-1.0,1.0);
    let rim = max(0.69*radius-r,(r-radius-0.017*tooth)*0.43);
    let face = abs(z-0.143)-0.02;
    let web = abs(cos(roll*2.0))*r*0.5;
    let spokes = max(web-0.012,r-radius*0.78);
    let wheel = max(min(spokes,rim),face);
    let lip = length(vec2f(r-0.738*radius,z-0.165))-0.009;
    let bushing = length(vec2f(r-0.047,z-0.167))-0.013;
    let arbor = max(r-0.039,z-0.196);
    let collar = max(r-0.061,abs(z-0.092)-0.013);
    let head = max(max(r-0.046,z-0.203),(r+z-0.241)*0.707107);
    let slot = max(abs(uv.x)-0.009,0.191-z);
    let screw = min(min(bushing,collar),min(arbor,max(head,-slot)));
    return insert(vec2f(min(lip,screw),0.0),vec2f(wheel,4.0));
}

// Each stone is cut in eight facets, with a flat table, a polygonal girdle
// and four raised claws that loop from the round bezel onto the crown.
fn collet(v:vec3f) -> vec2f {
    let p = abs(v);
    let r = length(p.xy);
    let oct = max(edge(p.xy),dot(p.xy,vec2f(0.707107)));
    let facet = max(oct-0.157,max(p.z-0.191,0.707107*(oct+p.z-0.256)));
    let cradle = annulus(v,0.189,0.046,0.087);
    let lip = length(vec2f(r-0.159,p.z-0.099))-0.018;
    let scallop = length(vec2f(r-0.211,p.z-0.09))-0.014;
    let prong = length(vec2f(max(p.x,p.y)-0.207+0.52*p.z,min(p.x,p.y)));
    let claw = max(prong-0.026,p.z-0.16);
    let tip = length(vec3f(max(p.x,p.y)-0.123,min(p.x,p.y),p.z-0.154))-0.032;
    let setting = min(min(lip,scallop),min(min(claw,tip),cradle));
    return insert(vec2f(setting,0.0),vec2f(facet,1.0));
}

fn calendar(o:vec3f) -> vec2f {
    let r = length(o.xy);
    let theta = atan2(o.y,abs(o.x)+0.000001);
    let a = rep(theta,0.52359878);
    let v = vec3f(r*cos(a)-2.298,r*sin(a),o.z);
    let channel = annulus(o,2.284,0.094,0.047);
    let mullion = length(vec2f(abs(r-2.284)-0.098,abs(o.z)-0.046))-0.034;
    let teeth = max(annulus(o,2.439,0.053,0.025),abs(rep(theta,0.13089969))*2.4-0.032);
    let spoke = max(abs(v.x)-0.292, max(abs(v.y)+0.37*abs(v.x)-0.128,abs(v.z)-0.048));
    // Double rail and alternating cusps bridge the gaps above the settings.
    let guard = length(vec2f(r-2.501,abs(o.z)-0.031))-0.029;
    let scroll = length(vec2f(v.x-0.239,abs(v.y)-0.188));
    let eyelet = length(vec2f(scroll-0.134,o.z))-0.023;
    let frame = min(min(min(channel,mullion),min(spoke,teeth)),min(guard,eyelet));
    var obj = insert(vec2f(frame,0.0),collet(v));
    let sector = rep(theta+0.26179939,0.52359878);
    let local = vec2f(r*cos(sector)-2.281,r*sin(sector));
    let crank = tide.phase*0.584;
    let main = pinion(local+vec2f(0,0.146),abs(o.z),0.18,12.0,crank);
    let slave = pinion(local-vec2f(0,0.154),abs(o.z),0.12,8.0,0.39269908-1.5*crank);
    return insert(obj,insert(main,slave));
}

// A pair of turned bearings, split between the trunnion and the setting.
fn trunnion(radial:f32,longitudinal:f32) -> f32 {
    let u = abs(longitudinal);
    let shaft = max(radial-0.072,u-0.223);
    let shoulder = max(radial-0.108,abs(u-0.129)-0.034);
    let wheel = length(vec2f(radial-0.095,u-0.034))-0.03;
    let ring = length(vec2f(radial-0.117,u-0.138))-0.019;
    return min(min(shaft,shoulder),min(wheel,ring));
}

fn armillary(p:vec3f) -> vec2f {
    let o = tide.outside*p;
    let m = tide.middle*p;
    let i = tide.inside*p;
    let shell = length(p);
    var obj = vec2f(max(shell-2.721,1.988-shell),0.0);
    if (shell>1.931 && abs(o.z)<0.381) {
        obj = calendar(o);
    } else {
        obj.x = max(obj.x,abs(o.z)-0.211);
    }
    // Intermediate frame with plated rim rails, pierced stars and a blue filament.
    let rm = length(m.xy);
    let q = vec2f(rm-1.812,m.z);
    let mid = min(annulus(m,1.812,0.077,0.066),
        length(abs(q)-vec2f(0.081,0.059))-0.032);
    let ma = rep(atan2(m.y,abs(m.x)+0.00001),0.78539816);
    let jewel = vec3f(rm*cos(ma)-1.81,rm*sin(ma),m.z);
    let diamond = max((abs(jewel.x)+abs(jewel.y)-0.212)*0.707,abs(m.z)-0.092);
    obj = insert(obj,vec2f(min(mid,diamond),0.0));
    obj = insert(obj,vec2f(length(jewel)-0.126,1.0));
    obj = insert(obj,vec2f(length(abs(q)-vec2f(0.002,0.068))-0.016,3.0));
    // The escapement carries an eight-pointed solar face.
    let ri = length(i.xy);
    let phi = rep(atan2(i.y,abs(i.x)+0.000001),0.78539816);
    let h = ri*vec2f(cos(phi),abs(sin(phi)));
    let ray = max(max(abs(i.z)-0.047,h.x-1.336),h.y*0.94+(h.x-1.338)*0.292);
    let scallop = abs(length(h-vec2f(0.94,0.382))-0.292)-0.023;
    let sun = min(ray,max(abs(i.z)-0.034,scallop));
    let collar = min(annulus(i,1.346,0.058,0.064),length(vec2f(ri-0.69,i.z))-0.084);
    // Twin ogees arch over the blue filament, fixed into the diamond mounts.
    let bridge = vec2f(jewel.x,abs(jewel.y));
    let foot = abs(length(bridge-vec2f(0,0.343))-0.178)-0.017;
    let hook = abs(length(bridge-vec2f(0.018,0.555))-0.105)-0.014;
    let hinge = length(vec2f(length(jewel.xy)-0.123,abs(jewel.z)-0.079))-0.023;
    let brace = min(hinge,max(min(foot,hook),abs(abs(m.z)-0.092)-0.026));
    let spin = min(trunnion(length(o.yz),abs(o.x)-2.046),
                   trunnion(length(m.xz),abs(m.y)-1.594));
    let escutcheon = length(vec2f(length(h-vec2f(1.059,0))-0.117,abs(i.z)-0.034))-0.023;
    let drilled = max(sun,0.098-length(h-vec2f(1.059,0)));
    let rim = length(vec2f(ri-1.426,abs(i.z)-0.024))-0.014;
    let teeth = max(annulus(i,1.413,0.029,0.024),abs(rep(phi,0.09817477))*ri-0.025);
    let sunDial = min(min(min(rim,teeth),escutcheon),min(drilled,collar));
    obj = insert(obj,vec2f(min(sunDial,min(spin,brace)),0.0));
    obj = insert(obj,vec2f(length(i)-0.62,2.0));
    return obj;
}

// Intersect only the chord that falls inside the instrument's bounding sphere.
// Both the eye and the reflected ray see the same rotating geometry.
fn instrument(ro:vec3f,rd:vec3f,end:f32) -> f32 {
    let local = ro-tide.center;
    let mid = -dot(local,rd);
    let sep = local+rd*mid;
    let chord2 = 2.74*2.74-dot(sep,sep);
    if (chord2<=0.0 || tide.center.y < -2.74) { return end; }
    let extent = sqrt(chord2);
    let limit = min(end,mid+extent);
    var d = max(0.0,mid-extent);
    for (var k = 0; k<64; k++) {
        if (d>=limit) { break; }
        let dist = armillary(local+rd*d).x;
        if (dist<0.00052+0.0002*d) { return d; }
        d += 0.83*dist;
    }
    return end;
}

fn clockMaterial(p:vec3f, rd:vec3f, depth:f32) -> vec3f {
    let q = p-tide.center;
    let o = tide.outside*q;
    let m = tide.middle*q;
    let i = tide.inside*q;
    let radius = length(q);
    let id = armillary(q).y;
    let a = vec2f(1,-1)*(0.0016+0.00017*depth);
    let g = a.xyy*armillary(q+a.xyy).x+a.yyx*armillary(q+a.yyx).x+
            a.yxy*armillary(q+a.yxy).x+a.xxx*armillary(q+a.xxx).x;
    let normal = g*inverseSqrt(max(1.e-14,dot(g,g)));
    let lit = 0.043+0.435*tide.charge+1.524*tide.toll;
    if (id==2.0) {
        // A floating ocean beneath a thin shell of aurora. The cap drifts relative
        // to the equatorial current, and the rim burns through at the chime.
        let unit = normalize(q);
        let globe = wheelZ(-0.49)*wheelY(tide.phase*0.815)*unit;
        let flow = vec3f(globe.x,globe.y*2.15,globe.z);
        let marble = fbm(flow*2.45 + vec3f(0,tide.phase*0.267,0));
        let current = globe.y+0.162*(marble-0.5)+0.029*sin(7.5*globe.x-tide.phase);
        let bands = fbm(vec3f(globe.x*2.0,current*13.9,globe.z*2.0)+tide.phase*0.186);
        let depthTint = smoothstep(0.328,0.788,marble*0.33+bands*0.87);
        let curl = sin(current*31.1+bands*5.61+marble*7.26);
        let glints = smoothstep(0.55,0.934,bands);
        let clouds = vec3f(0.043,0.536,0.648)*square(depthTint)*(0.86+0.237*curl);
        let sea = mix(vec3f(0.001,0.006,0.036),clouds,depthTint);
        let sunlight = saturate(dot(unit,normalize(vec3f(-0.56,0.681,-0.151))));
        let limb = 1.0-saturate(dot(unit,-rd));
        let polar = smoothstep(0.624,1.02,abs(current));
        let storm = exp(-square((current+0.111+0.117*bands)*21.6));
        let rift = exp(-square((current-0.217+0.13*marble)*44.0));
        let sunlightOnSea = sea*(0.16+1.23*sunlight+0.391*tide.eclipse)+MOON*0.14*polar;
        let amber = GOLD*(0.09+0.89*glints)*(storm+rift+0.079*curl*curl);
        let atmosphere = mix(ENAMEL,GOLD*2.81,tide.charge)*pow(limb,2.4);
        return sunlightOnSea+amber*(0.3+2.76*lit)+atmosphere*(0.682+2.76*lit);
    }
    if (id==3.0) { return ENAMEL*lit*1.88; }
    let u = select(i,select(m,o,radius>2.065),radius>1.564);
    let grime = fbm(u*6.86);
    let grain = noise(u*86.0);
    let age = smoothstep(0.38,0.73,0.74*grime+0.26*grain);
    let etch = atan2(u.y,abs(u.x)+0.000001);
    let plate = select(1.346,select(1.812,2.284,radius>2.065),radius>1.564);
    let rib = abs(length(u.xy)-plate);
    let tick = abs(rep(etch,0.06544985))*plate;
    let mark = length(vec2f(rib-0.021,tick-0.043));
    let dotLine = smoothstep(0.009,0.016,abs(mark-0.023));
    let rings = smoothstep(0.008,0.014,abs(rib-0.051));
    let relief = smoothstep(0.038,0.067,abs(u.z));
    let grooves = (0.32+0.68*dotLine)*(0.29+0.71*rings)*(0.14+0.86*smoothstep(0.006,0.018,tick));
    let color = mix(vec3f(0.68,0.30,0.058),vec3f(0.044,0.124,0.116),age*0.87);
    let gold = color*(0.62+0.47*grain)*mix(1.0,grooves,relief);
    let n = normalize(normal + vec3f(noise(u*61.2),noise(u.zxy*61.3),grain)*0.046-0.023);
    let specRay = reflect(rd,n);
    let fresnel = pow(1.0-saturate(-dot(n,rd)),3.0);
    let key = normalize(vec3f(0.4,1,-0.5));
    let fill = normalize(vec3f(-0.15,0.8,0.71));
    let fire = pow(saturate(dot(specRay,key)),19.0);
    let window = pow(saturate(dot(specRay,fill)),21.0);
    let rim = pow(saturate(abs(specRay.y)),8.0);
    let interior = saturate(dot(n,-q/radius));
    let hot = pow(saturate(dot(specRay,-q/radius)),14.0);
    let occlusion = saturate(armillary(q+normal*0.093).x/0.093);
    let flash = 0.186+0.391*tide.eclipse+0.74*tide.charge+tide.toll*2.1;
    let ambient = vec3f(0.067,0.078,0.084)*(1.0+n.y*0.73);
    let diffuse = ambient+0.59*saturate(dot(n,key))+0.24*saturate(dot(n,fill));
    let sparkle = (4.31*fire+2.67*window+0.94*rim + 0.53*fresnel);
    if (id==1.0) {
        let facet = 0.79+0.21*sin(atan2(n.y,abs(n.x)+0.0001)*8.0);
        let reflection = pow(saturate(dot(specRay,normalize(vec3f(-0.56,0.61,0.31)))),29.0);
        let gem = pow(saturate(-dot(rd,n)),4.0);
        let incandescence = 0.46*flash*(0.3+gem)*square(facet)*(0.26+0.74*saturate(n.y+0.33));
        return ENAMEL*(0.029+incandescence+fresnel*0.485)+MOON*(0.105*sparkle+1.22*reflection);
    }
    let furnace = GOLD*lit*(0.19+1.55*interior+hot*4.6)/(radius*radius);
    if (id==4.0) {
        let blued = mix(vec3f(0.047,0.079,0.102),vec3f(0.256,0.44,0.42),age);
        return (blued*(0.39+diffuse+furnace)+vec3f(0.79,0.67,0.522)*sparkle)*occlusion;
    }
    return (0.53+0.47*occlusion)*(gold*(diffuse+furnace+sparkle+0.235*tide.eclipse)+GOLD*hot*lit*0.75);
}

fn flicker(t:f32) -> f32 {
    let a = t*PHASE;
    return 0.79+0.078*sin(42.0*a)+0.038*sin(25.0*a)+0.084*sin(14.0*a);
}

// Enamel and flashed glass have independent lead lines and transmitted light.
fn cathedralGlass(p:vec3f) -> vec3f {
    let ruby = vec3f(1.0,0.048,0.021);
    let lapis = vec3f(0.062,0.282,0.991);
    let brass = vec3f(1.0,0.614,0.026);
    let emerald = vec3f(0.011,0.833,0.712);
    let c = p.xy-vec2f(0,9.45);
    let grain = fbm(p*8.46);
    let fired = max(0.119,0.252+0.57*grain+1.09*noise(p*2.351));
    if (p.z < -0.981) {
        let r = length(c);
        let a = atan2(c.y,abs(c.x)+0.00001);
        let u = rep(a,0.52359878);
        let q = vec2f(cos(u),sin(u))*r;
        let petals = length(vec2f(q.x-3.34,abs(q.y)-0.271));
        let crown = length(q-vec2f(2.81,0.0));
        let stem = length(q-vec2f(1.63,0.0));
        let rhombus = abs(rep(r*1.62+sin(12.0*a)*0.376,0.458));
        let lead = min(abs(rep(a,0.13089969))*r,min(abs(rep(r,0.418)),rhombus));
        // The rose cools as the orrery charges. Each lobe has its own bezel,
        // flashed-glass veins, and a contrasting leaded quatrefoil.
        let petal = mix(ruby,brass,smoothstep(0.13,0.189,petals));
        let accent = select(lapis,emerald,crown<0.37);
        let stained = select(accent,petal,petals<0.28);
        let inner = select(lapis,mix(brass,ruby,smoothstep(0.13,0.211,stem)),stem<0.38);
        let spoke = abs(rep(a,0.52359878))*r;
        let gold = smoothstep(0.106,0.145,spoke)*(1.0-smoothstep(0.165,0.23,spoke));
        let needle = length(vec2f(q.x-0.602,q.y*2.114));
        let wheel = smoothstep(0.261,0.317,needle)*(1.0-smoothstep(0.317,0.386,needle));
        let center = mix(ruby,lapis*0.17,smoothstep(0.092,0.198,r));
        let heart = mix(select(center,mix(ruby,brass,wheel),needle<0.297),brass,wheel);
        let jewel = select(heart,select(inner,stained,r>2.116),r>1.164);
        let cloud = mix(jewel,MOON*0.373,0.02+0.076*grain);
        let leadWidth = min(lead,abs(needle-0.297));
        let sunlight = (2.43+0.54/(0.44+r*r))*(1.0-0.957*tide.eclipse);
        return (cloud+gold*brass*0.324)*fired*sunlight*mix(0.109,1.0,smoothstep(0.014,0.051,leadWidth));
    }
    let v = vec2f(rep(p.z-1.0,2.0),p.y-3.12);
    let u = v*vec2f(1.28,0.93);
    let lead = min(abs(rep(u.x+u.y,0.618)),abs(rep(u.x-u.y,0.618)));
    let tiles = floor(vec2f(u.x+u.y,u.x-u.y)/0.618+0.5);
    let rnd = hash(vec3f(tiles,0.11));
    let center = abs(v.x)<0.55;
    let lozenge = mix(emerald,lapis,smoothstep(0.36,0.69,rnd));
    let color = select(select(ruby,brass,rnd>0.52),lozenge,center);
    let mist = smoothstep(0.39,0.676,fbm(p*1.02)+0.137*v.y);
    return mix(color,MOON*1.34,0.107+0.36*mist)*fired*
        (0.32+0.98*mist)*mix(0.18,1.0,smoothstep(0.012,0.047,lead));
}

fn shade(p:vec3f, rd:vec3f, depth:f32, t:f32) -> vec3f {
    if (p.y > 16.19) {
        let c = p.xz - vec2f(1.37,10.38);
        return vec3f(1.0,0.983,0.845)*(3.0+42.0/(0.22+dot(c,c)));
    }
    if (p.z < -0.981 || abs(p.x)>12.555) { return cathedralGlass(p); }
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
    let choirShade = tide.eclipse*(1.0-smoothstep(7.86,11.27,p.z));
    let daylight = vec3f(1.0,0.782,0.396);
    li += daylight*2.84*high*sunlit*(1.0-smoothstep(5.2,8.21,abs(p.x)));
    let bounce = saturate(dot(n,normalize(vec3f(0.74,0.397,0.59))));
    let near = smoothstep(13.71,24.09,p.z)*(1.0-smoothstep(5.89,10.27,abs(p.x)));
    li += vec3f(0.87,0.893,0.777)*near*bounce*(0.113+0.376*sunlit);
    let delta = tide.center-p;
    let distance = length(delta);
    let wave = pulse(distance,t-9.72,7.53);
    let rays = saturate(dot(n,normalize(delta)));
    let resonanceLight = vec3f(1.0,0.61,0.244)*(0.19+0.83*tide.charge+2.21*tide.toll)*rays *
        smoothstep(0.45,0.75,tide.lift)/(0.35+0.125*distance*distance);
    li += resonanceLight + vec3f(0.108,0.535,0.925)*wave*(0.31+rays);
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
    let band = min(abs(p.y-1.42),abs(p.y-3.86));
    let collar = max(abs(abs(p.x)-5.55),abs(z));
    let boss = abs(p.y-5.31)<0.112 && collar>0.731 && collar<0.888;
    let fillet = band<0.087 && collar>0.588 && collar<0.748;
    if (boss || fillet || (p.z<2.61 && organ(p)<0.012) || (p.y>6.9 && tracery(p)<0.015)) {
        let sheen = pow(saturate(dot(reflected,normalize(vec3f(-0.49,0.613,0.709)))),12.0);
        let full = pow(saturate(abs(reflected.x)),17.0);
        let brass = vec3f(0.549,0.304,0.08)*(0.21+0.69*noise(p*10.0));
        return (brass*(li+0.074+ao*(0.4*rim+2.21*sheen+0.41*full))+spec)*(1.0-0.776*choirShade);
    }
    return max(vec3f(0.0),li*stone + spec*ao)*(1.0-0.899*choirShade);
}

// Closest approach to a lamp body, clipped to the segment in front of the surface.
fn fireLight(ro:vec3f,rd:vec3f,dist:f32,t:f32,position:vec3f,size:f32) -> vec3f {
    let pos = position-ro;
    let tx = dot(pos,rd);
    if (tx < 0.0 || tx>dist+0.025) { return vec3f(0); }
    let r = pos-rd*tx;
    let d = dot(r,r);
    let flame = r*vec3f(1.0,0.43,1.0);
    let wick = exp(-dot(flame,flame)*871.0/size);
    let glow = size*0.0125/(d+0.0043);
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

// A passing front after each displacement of the lake, strongest at the chime.
fn pulse(radius:f32, t:f32, speed:f32) -> f32 {
    let d = radius-t*speed;
    return exp(-square(d*0.68))*smoothstep(-0.2,0.14,t)*(1.0-smoothstep(1.5,4.0,t));
}

fn waveSlope(radius:f32,t:f32,speed:f32) -> f32 {
    let d = radius-t*speed;
    return (cos(5.1*d)+0.423*cos(14.511*d))*exp(-square((d+1.0)*0.58))
           *smoothstep(-0.2,0.29,t)*(1.0-smoothstep(1.82,3.98,t));
}

// Project the star into the scattering medium around the instrument.
// The closest-approach vector and its length stay in scene units.
fn resonance(ro:vec3f, rd:vec3f, end:f32, t:f32) -> vec3f {
    if (tide.lift<0.042) { return vec3f(0); }
    let source = tide.center-ro;
    let mid = dot(rd,source);
    let offset = source-rd*clamp(mid,0.0,end);
    let local = tide.outside*offset;
    let distance = length(offset);
    let seed = atan2(local.y,abs(local.x)+0.000001);
    let shaft = square(cos(6.0*seed+tide.phase*0.53));
    let spokes = pow(shaft,6.0)+pow(abs(cos(24.0*seed)),24.0)*0.29;
    let aura = 1.0/(0.32+distance*distance);
    let show = smoothstep(0.34,0.56,tide.lift);
    let power = 0.048+0.434*tide.charge+1.039*tide.toll;
    let scatter = smoothstep(0.51,0.84,length(source-rd*mid))*(0.49+0.51*smoothstep(-1.04,0.12,end-mid));
    let light = GOLD*aura*(0.09+spokes*0.96*tide.charge)*scatter;
    let crown = exp(-square((distance-2.3)*1.478));
    let arc = vec3f(0.18,0.692,0.831)*crown*(0.019+0.043*spokes);
    let beam = (0.074+0.116*tide.toll)*chord((ro-tide.center).xz,rd.xz,end,0.36);
    let haze = 0.067*chord((ro-tide.center).xz,rd.xz,end,1.17);
    return show*(power*(light+arc)+vec3f(1.0,0.761,0.443)*(beam+haze)*tide.toll*0.55*scatter);
}

fn atmosphere(ro:vec3f, rd:vec3f, end:f32, rgb:vec3f, t:f32) -> vec3f {
    let pEnd = ro + rd*end;
    let ground = 1.0/(0.5+0.27*max(0.0,pEnd.y+ro.y));
    let extinction = exp(-(0.0165+0.0097*ground)*end);
    var result = rgb*extinction + vec3f(0.051,0.129,0.16)*square(1.0-extinction);
    let glow = vec3f(0.0,9.45,-0.91)-ro;
    let d = glow - rd*clamp(dot(rd,glow),0.0,end);
    result += vec3f(0.977,0.417,0.182)*(0.102-0.101*tide.eclipse)/(1.17+dot(d,d));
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
    result += vec3f(1.0,0.972,0.877)*haze*(1.31-0.943*tide.eclipse);
    let halo = vec3f(1.37,15.65,10.38)-ro;
    let e = halo-rd*clamp(dot(rd,halo),0.0,end);
    result += vec3f(1.0,0.855,0.56)*1.88/(0.427+dot(e,e));
    let mist = vec3f(-3.69,0.0,19.12)-ro;
    let m = (mist-rd*clamp(dot(mist,rd),0.0,end))*vec3f(0.46,2.32,0.46);
    let veil = smoothstep(3.41,4.92,t)*(1.0-smoothstep(13.71,16.22,t));
    let spray = noise(2.07*m+vec3f(0.0,0.41*sin(t*PHASE),1.17*cos(t*PHASE)));
    result += vec3f(1.0,0.94,0.816)*mix(0.595,0.008+0.114*square(spray),veil)*exp(-dot(m,m));
    for (var j = 0; j < 7; j++) {
        let z = (floor(ro.z/8.0+0.5)+f32(j)*sign(rd.z))*8.0;
        result += fireLight(ro,rd,end,t,vec3f(4.21,2.52,z),1.0);
        result += fireLight(ro,rd,end,t,vec3f(-4.21,2.52,z),1.0);
    }
    result += fireLight(ro,rd,end,t,vec3f(0.53,3.55,3.79),0.762);
    result += fireLight(ro,rd,end,t,vec3f(-0.53,3.55,3.79),0.762);
    return result+resonance(ro,rd,end,t);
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
    let delta = p.xz - tide.center.xz;
    let radius = length(delta);
    let wake = 0.123*waveSlope(radius,t-4.89,3.8) + 0.215*waveSlope(radius,t-9.72,7.53) +
               0.131*waveSlope(radius,t-14.08,4.0);
    let slope = vec2f(0.094,0.175)*ripples+delta*(wake/max(radius,0.01));
    return normalize(vec3f(slope.x,1.0,slope.y));
}

fn world(ro:vec3f,rd:vec3f,seconds:f32,frag:vec2f) -> vec3f {
    let t = seconds - 18.0*floor(seconds/18.0);
    tide = clockwork(t);
    let limit = 61.0;
    let wet = select(limit,clamp(-ro.y/min(rd.y,-0.00001),0.0,limit),rd.y<0.0);
    let wall = trace(ro,rd,wet);
    let ray = instrument(ro,rd,wall);
    let p = ro+rd*ray;
    var c = vec3f(0.0);
    if (ray < wall) {
        c = clockMaterial(p,rd,ray);
    } else if (ray < wet) {
        c = shade(p,rd,ray,t);
    } else if (ray < limit) {
        let n = waterNormal(p,t);
        let r = reflect(rd,n);
        let refl = normalize(vec3f(r.x,max(0.008,r.y),r.z));
        let behind = trace(p,refl,limit);
        let high = instrument(p,refl,behind);
        var mirror = vec3f(0.0);
        if (high < behind) { mirror = clockMaterial(p+refl*high,refl,high+ray); }
        else if (high < limit) { mirror = shade(p+refl*high,refl,high+ray,t); }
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
        let sparkle = noise(p*9.83+vec3f(0.0,sin(4.0*t*PHASE),1.0-cos(4.0*t*PHASE)));
        let spark = pow(smoothstep(0.637,0.983,sparkle),3.0);
        let dist = length(p.xz-tide.center.xz);
        let peak = pulse(dist,t-9.72,7.53);
        let wake = pulse(dist,t-4.89,3.8)+pulse(dist,t-14.08,4.0);
        let spill = smoothstep(0.32,0.611,tide.lift)*(0.31+0.79*tide.charge+1.22*tide.toll);
        c += vec3f(1.0,0.958,0.824)*spark*glint*0.45;
        let foam = caustics(p.xz*1.41,t*PHASE);
        c += (0.052+1.27*pattern+foam+spark)*vec3f(0.01,0.53,0.89)*(peak+0.31*wake);
        c += (0.026+0.78*pattern+0.23*foam+0.54*spark)*GOLD*spill/(0.49+0.34*dist*dist);
    }
    c = atmosphere(ro,rd,ray,c,t)+motes(ro,rd,ray,t);
    let x = max(vec3f(0), c*1.075-0.0065);
    let film = saturate(x*(2.51*x+0.03)/(x*(2.43*x+0.59)+0.14));
    rsDepth = ray;
    return saturate(pow(film,vec3f(0.447)) + (hash(vec3f(frag,0.15))-0.5)*0.012);
}
