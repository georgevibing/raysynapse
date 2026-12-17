// The scene shaders return display-referred colours. Keep their exposure
// and spread only bright scattered light, using a pyramid at half to 1/32.
struct Vert {
    @builtin(position) clip: vec4f,
    @location(0) uv: vec2f,
}
@vertex fn triangle(@builtin(vertex_index) n: u32) -> Vert {
    let v = vec2f(f32((n<<1u)&2u),f32(n&2u));
    return Vert(vec4f(v*2.-1.,0.,1.),vec2f(v.x,1.-v.y));
}
@group(0) @binding(0) var source: texture_2d<f32>;
@group(0) @binding(1) var linearClamp: sampler;
@group(0) @binding(2) var halo: texture_2d<f32>;

fn tap(uv: vec2f) -> vec3f {
    return textureSampleLevel(source,linearClamp,uv,0).rgb;
}

fn luma(c: vec3f) -> f32 { return dot(c,vec3f(0.2126,0.7152,0.0722)); }

// Overlapping, normalized footprints stop single-pixel sparks jumping
// between reduction cells as the camera moves.
override extract: bool = false;
@fragment fn reduce(v: Vert) -> @location(0) vec4f {
    let p = v.uv;
    let d = 1./vec2f(textureDimensions(source));
    let a = d*vec2f(1,1);
    let b = d*vec2f(-1,1);
    let x = vec2f(d.x*2.,0.);
    let y = vec2f(0.,d.y*2.);
    let inside = tap(p+a)+tap(p-a)+tap(p+b)+tap(p-b);
    let edges = tap(p+x)+tap(p-x)+tap(p+y)+tap(p-y);
    let corners = tap(p+a*2.)+tap(p-a*2.)+tap(p+b*2.)+tap(p-b*2.);
    var c = (tap(p)+inside)*0.125 + edges*0.0625 + corners*0.03125;
    if (extract) {
        let y0 = max(luma(c),0.77*max(c.x,max(c.y,c.z)));
        c = c*c*smoothstep(0.58,0.99,y0);
    }
    return vec4f(c,1.);
}

fn glow(uv: vec2f, lod: f32) -> vec3f {
    return textureSampleLevel(halo,linearClamp,uv,lod).rgb;
}

@fragment fn finish(v: Vert) -> @location(0) vec4f {
    let p = v.uv;
    let d = 1./vec2f(textureDimensions(source));
    let x = vec2f(d.x,0.);
    let y = vec2f(0.,d.y);
    let c = tap(p);
    let l = tap(p-x);
    let r = tap(p+x);
    let t = tap(p-y);
    let b = tap(p+y);
    let delta = vec2f(luma(t-b),luma(r-l));
    let strength = length(delta);
    let axis = 0.59*d*delta/max(strength,0.001);
    let blend = (tap(p+axis)+tap(p-axis))*0.5;
    // Smooth only across isolated stair steps. Give low contrast surface
    // detail a small boost within the observed neighbourhood range.
    let low = min(min(t,b),min(l,r));
    let high = max(max(t,b),max(l,r));
    let crisp = clamp(c+0.14*(c-(t+b+l+r)*0.25),min(low,c),max(high,c));
    let resolved = mix(crisp,blend,0.62*smoothstep(0.12,0.5,strength));
    let scatter = 0.15*glow(p,0.)+0.24*glow(p,1.)+0.27*glow(p,2.)+
        0.21*glow(p,3.)+0.13*glow(p,4.);
    let streak = 0.54*(glow(p+11.*x,1.)+glow(p-11.*x,1.))+
        0.3*(glow(p+30.*x,2.)+glow(p-30.*x,2.))+
        0.16*(glow(p+68.*x,3.)+glow(p-68.*x,3.));
    let optics = scatter*0.115+streak*vec3f(0.014,0.016,0.021);
    let graded = sqrt(resolved*resolved+optics*(1.-saturate(resolved)));
    return vec4f(graded,1.);
}
