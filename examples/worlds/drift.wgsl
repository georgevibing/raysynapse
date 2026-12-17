// Folded gold leaf, windblown mica and ice crystals in metres. The field wraps
// beyond the fade radius. Moving the eye changes parallax, never the seed.
struct Camera {
    vp: mat4x4f,
    inv: mat4x4f,
    prev: mat4x4f,
    screen: vec4f,
    eyeTime: vec4f,
}
@group(0) @binding(0) var<uniform> camera: Camera;
override climate: u32 = 0u;
const tau = 6.28318530718;

struct Flake {
    @builtin(position) clip: vec4f,
    @location(0) tint: vec4f,
    @location(1) uv: vec2f,
}

fn sampleSeed(seed: u32) -> f32 {
    let v = seed * 747796405u + 2891336453u;
    let bits = ((v >> ((v >> 28u) + 4u)) ^ v) * 277803737u;
    return f32((bits >> 22u) ^ bits) * 2.3283064e-10;
}

@vertex fn wind(@builtin(vertex_index) v: u32, @builtin(instance_index) index: u32) -> Flake {
    let id = index * 6u;
    let seed = vec3f(sampleSeed(id), sampleSeed(id+1), sampleSeed(id+2));
    let spin = sampleSeed(id+3);
    let gust = sampleSeed(id+4);
    let mass = sampleSeed(id+5);
    let eye = camera.eyeTime.xyz;
    let t = fract(camera.eyeTime.w / 18.);
    let wave = tau * (t + spin);
    let yaw = wave * (3. + floor(gust*5.));
    let blade = tau * (seed.y + t * (4.+floor(mass*5.)));
    var center: vec3f;
    var light: vec3f;
    var tint: vec3f;
    var alpha: f32;
    var radius: f32;
    var aspect: f32;
    var bend: f32;
    if (climate == 1u) {
        // An updraft lifts loose gilding. The curling flakes spin and settle.
        let launch = 0.21 + seed.y * 0.32;
        let age = saturate((t - launch) / (0.32 + mass * 0.15));
        let turn = tau * (seed.x + 0.43 * age) + 0.19*sin(wave*2.);
        let r = 1.4 + (2.8 + age*4.4)*seed.z;
        let lift = 4.*age*(1.-age);
        center = vec3f(r*cos(turn),0.05 + lift*(1.9+6.6*gust),14.+r*sin(turn)+age*11.);
        center += lift * vec3f(0.26*sin(yaw),0.27*cos(yaw),0.44*cos(blade));
        alpha = smoothstep(0.,0.15,lift) * (1.-smoothstep(4.5,6.1,abs(center.x)));
        radius = (0.016 + 0.033*mass)*smoothstep(0.,0.12,lift);
        aspect = 0.32 + gust*0.26;
        bend = 0.35;
        tint = vec3f(1.0,0.64,0.18);
        light = normalize(vec3f(0,3.1,12)-center);
    } else {
        let snow = climate == 2u;
        let extent = select(vec3f(40,24,40),vec3f(38,30,38),snow);
        let front = smoothstep(0.625,0.754,t);
        let surge = front*(1.-smoothstep(0.755,0.89,t));
        // The extra turn in the pressure front is a whole box at the seam.
        let sand = vec3f(t + 0.09*sin(wave),0.027*sin(yaw)+0.085*surge,front);
        let ice = vec3f(t+0.035*sin(wave*2.),-t*(1.+floor(gust*2.)),0.052*sin(wave));
        let q = seed + select(sand,ice,snow);
        center = eye+(fract(q-eye/extent+0.5)-0.5)*extent;
        let dist = length(center-eye);
        let visibility = 1.-smoothstep(0.29,0.485,max(max(abs(center.x-eye.x)/extent.x,
            abs(center.y-eye.y)/extent.y),abs(center.z-eye.z)/extent.z));
        alpha = visibility * smoothstep(0.4,1.3,center.y) * select(0.58+0.4*surge,0.58,snow);
        radius = (0.006 + 0.019*mass*mass) * select(0.75+0.51*surge,1.,snow);
        radius = max(radius,dist*0.0014);
        aspect = select(0.42,0.76,snow);
        bend = select(0.27,0.19,snow);
        tint = select(vec3f(1.,0.57,0.21),vec3f(0.75,0.91,1.),snow);
        light = normalize(select(vec3f(-0.2,0.08,-1.),vec3f(0.5,0.83,-0.27),snow));
    }
    let facing = normalize(eye-center);
    let d = distance(center,eye);
    alpha *= smoothstep(1.5,3.6,d) * (1.-smoothstep(25.,40.,d));
    let axis = vec3f(cos(yaw),0.,sin(yaw));
    let up = vec3f(-axis.z*sin(blade),cos(blade),axis.x*sin(blade));
    let normal = cross(axis,up);
    // Eight thin facets around a slightly offset keel. Adjacent triangles
    // share rim positions so the glints turn with the fold.
    let a = tau * f32(v/3u) / 8.;
    let b = a + tau / 8.;
    let uvA = vec2f(cos(a),sin(a));
    let uvB = vec2f(cos(b),sin(b));
    let uv = select(select(uvA,uvB,v%3u==2u),vec2f(0),v%3u==0u);
    let fold = bend * abs(uv.y);
    let pos = center+radius*(axis*uv.x + up*aspect*uv.y + normal*fold);
    let n = normalize(normal - up*(bend/aspect)*sign(uvA.y+uvB.y));
    let spec = pow(abs(dot(n,normalize(light+facing))),12.);
    let diffuse = 0.56+0.49*abs(dot(n,light));
    let color = tint*diffuse + mix(tint,vec3f(1.),0.4)*spec*1.6;
    return Flake(camera.vp * vec4f(pos,1.),vec4f(color,alpha),uv);
}

@fragment fn glint(f: Flake) -> @location(0) vec4f {
    let edge = 1.-smoothstep(0.47,1.,dot(f.uv,f.uv));
    return vec4f(f.tint.rgb, f.tint.a*edge);
}
