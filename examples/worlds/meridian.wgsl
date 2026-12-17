// Blue Meridian. Y points up. All lighting and water reflection use linear RGB.
const plateau = vec3f(-25.5, 2.35, -40.5);
const glacierLight = vec3f(-0.38, 0.421, -0.824);
const polarGlow = vec3f(0.038, 0.96, 1.08);
const meridianTwist = mat2x2f(0.8, 0.6, -0.6, 0.8);

fn latticeBits(seed: vec4u) -> vec4f {
    var h = seed;
    h = (h ^ (h >> vec4u(16u))) * 277803737u;
    return vec4f(h ^ (h >> vec4u(16u))) * (1.0 / 4294967296.0);
}

fn latticeHash(key: vec4u) -> vec4f {
    return latticeBits(key * 747796405u + 2891336453u);
}

fn polarNoise(p: vec2f) -> f32 {
    let ij = vec2u(vec2i(floor(p)));
    // Fold the shared affine permutation into a scalar base and corner strides.
    let key = ij.x * 461070425u + ij.y * 747796405u + 2891336453u;
    let corners = latticeBits(key + vec4u(0u, 461070425u, 747796405u, 1208866830u));
    let q = fract(p);
    let u = q * q * (3.0 - 2.0 * q);
    let strip = mix(corners.xy, corners.zw, u.y);
    return mix(strip.x, strip.y, u.x);
}

fn polarCloud(p: vec2f) -> f32 {
    var q = p;
    var a = 0.52;
    var n = 0.0;
    for (var k = 0; k < 5; k++) {
        n += a * polarNoise(q);
        q = meridianTwist * q * 2.08 + 4.2;
        a *= 0.5;
    }
    return n;
}

fn starField(q: vec2f, scale: f32, brightness: f32) -> vec3f {
    let p = q * scale;
    let ij = vec2u(vec2i(floor(p)));
    let h = latticeHash((ij.x * 1597334677u + ij.y) + vec4u(0u, 3232221u, 1234521u, 764622u));
    let d = (fract(p) - h.xy * 0.6 - 0.2) / scale;
    let r = dot(d,d);
    let light = pow(h.z, 13.0) * brightness;
    let tint = mix(vec3f(0.36, 0.63, 1.0), vec3f(0.81, 0.91, 1.0), h.w);
    return tint * light * (exp(-r * 920000.0) + light * 0.011 * exp(-r * 60000.0));
}

// Intersect the planet, its ring system and their mutual shadows in planet radii.
fn giant(rd: vec3f, stars: vec3f) -> vec3f {
    let center = normalize(vec3f(0.602, 0.321, -1)) * 4.23;
    let pole = normalize(vec3f(-0.22, 0.96, 0.032));
    let sun = normalize(vec3f(-0.86, 0.37, -0.81));
    let z = dot(rd, center);
    if (z < 3.38) { return stars; }

    let delta = rd * z - center;
    let r = length(delta);
    let horizon = max(0.0, dot(delta, sun));
    var sky = stars + vec3f(0.19, 0.47, 0.72) * (0.25 + horizon) *
        (0.092 * exp(-abs(r - 1.0) * 4.0) + 0.4 * exp(-abs(r - 1.0) * 55.0));

    var depth = 1e4;
    if (r < 1.0) {
        let v = sqrt(max(1.0 - r * r, 0.0));
        depth = z - v;
        let n = delta - rd * v;
        let latitude = dot(pole, n);
        let bands = vec2f(n.x * 2.8 + n.z * 1.5, latitude * 8.0);
        let wisps = polarCloud(bands * 2.3);
        let eddy = polarCloud(bands + 0.28 * wisps);
        let latitudeWarp = latitude + 0.143 * eddy + wisps * 0.073;
        let streaks = polarCloud(vec2f(n.x * 13.0, latitudeWarp * 57.0));
        let belts = polarCloud(vec2f(n.x * 3.8, latitudeWarp * 16.0));
        let albedo = mix(vec3f(0.062, 0.18, 0.49), vec3f(1.17, 1.32, 1.54),
            smoothstep(0.36, 0.71, 0.72 * streaks + 0.28 * belts));
        let ndl = dot(n, sun);
        let shadowT = -latitude / dot(sun, pole);
        let shadowRadius = length(n + sun * shadowT);
        let bandShadow = smoothstep(1.25, 1.34, shadowRadius) * (1.0 - smoothstep(1.69, 1.76, shadowRadius));
        let litSide = max(mix(0.0, ndl + 0.065, smoothstep(-0.15, 0.22, ndl)), 0.0);
        let light = pow(litSide, 0.86) * (1.0 - select(0.0, 0.41 * bandShadow, shadowT > 0.0));
        let blue = vec3f(0.023, 0.069, 0.159) * (0.76 + 0.47 * belts);
        let cloud = albedo * (0.18 + 0.73 * belts + 0.46 * streaks);
        let edge = (0.16 + 1.35 * horizon) * (exp(-v * 5.1) + 2.5 * exp(-v * 16.0));
        let disc = blue + cloud * light * 1.85 + vec3f(0.37, 0.73, 1.0) * edge;
        sky = mix(sky, disc, 1.0 - smoothstep(0.992, 1.0, r));
    }

    let denom = dot(rd, pole);
    if (denom > 0.01) {
        let d = dot(center, pole) / denom;
        let ring = rd * d - center;
        let radius = length(ring);
        if (d < depth && radius > 1.13 && radius < 2.08) {
            let striation = polarNoise(vec2f(radius * 76.0, 1.3));
            let density = 0.29 + 0.39 * striation + 0.32 * polarNoise(vec2f(radius * 44.0, 2));
            let band = smoothstep(1.15, 1.34, radius) * (1.0 - smoothstep(1.61, 1.63, radius));
            let outer = smoothstep(1.65, 1.67, radius) * (1.0 - smoothstep(1.83, 1.85, radius));
            let filament = exp(-abs(radius - 1.97) * 113.0);
            let block = length(ring + sun * max(-dot(ring, sun), 0.0));
            let shade = smoothstep(0.96, 1.04, block) * (0.42 + 0.58 * smoothstep(0.14, 0.28, rd.y));
            let ice = mix(vec3f(0.026, 0.054, 0.094), vec3f(0.41, 0.58, 0.82), shade);
            sky = mix(sky, ice * density, (band + 0.66 * outer + 0.39 * filament) * density);
        }
    }
    return sky;
}

// A set of luminous curtains. The fine vertical rays follow the same folds as
// the bright lower edge. Higher altitude emission shifts towards deep blue.
fn aurora(q: vec2f, phase: f32) -> vec3f {
    var light = vec3f(0);
    for (var i = 0; i < 2; i++) {
        let k = f32(i);
        let flow = 0.073 * sin(phase + k);
        let fold = exp(-430.0 * pow(abs(q.y - 0.378 - 0.043 * k - 0.025 * sin(phase)), 2.0));
        let arc = q.x + 0.164 * fold - k * 0.12 + 0.047 * sin(11.13 * q.x + 2.0 * phase + k);
        let u = vec2f(q.x + flow + 0.045 * q.y, 17.4 + k * 4.25 + 0.09 * cos(phase + k));
        let detail = polarNoise(u * vec2f(76, 1)) - 0.5;
        let fine = polarNoise(u * vec2f(264, 1)) - 0.5;
        let h = q.y - 0.24 - k * 0.124 + 0.429 * arc + 0.049 * (polarNoise(u * vec2f(7, 1)) - 0.5) + detail * 0.008;
        let rays = 0.65 + 0.49 * detail + fine * 0.47;
        let sharp = smoothstep(-0.006, 0.015, h) * exp(-max(0.0, h) * 25.0);
        let soft = exp(-abs(h) * 18.0);
        let curtain = smoothstep(-0.012, 0.026, h) * exp(-max(h, 0.0) * 11.0);
        let pulse = smoothstep(0.01, 0.99, -cos(phase));
        let lower = mix(polarGlow, vec3f(0.16, 1.21, 0.56), 0.43 + 0.24 * cos(q.x * 5.4 + phase));
        let color = mix(lower, vec3f(0.81, 0.19, 1.32), smoothstep(0.004, 0.16, h))
            * (0.87 + pulse * 0.43);
        let strength = pow(polarNoise(u * vec2f(11.9, 1)), 1.6);
        light += color * (rays * (sharp + 0.35 * curtain) + 0.11 * soft) * (0.26 + strength) *
            (1.0 - smoothstep(-0.16, 0.22 - 0.22 * k, q.x));
    }
    return light;
}

fn polarSky(rd: vec3f, phase: f32, reflected: bool) -> vec3f {
    let y = max(rd.y, 0.0);
    let u = atan2(rd.x, -rd.z);
    let q = vec2f(u, asin(clamp(y, 0.0, 1.0)));
    let twilight = exp(-y * 4.7);
    let sun = max(dot(rd, normalize(vec3f(-0.183, 0.03, -1))), 0.0);
    let flare = vec3f(0.13, 0.28, 0.53) * pow(sun, 43.0) * 1.26;
    let air = vec3f(0.0002, 0.0015, 0.009) + vec3f(0.017, 0.05, 0.15) * twilight;
    var stars = vec3f(0);
    if (!reflected) {
        let dust = polarCloud(q * 12.36);
        let nebula = exp(-abs(q.x - 0.64 * q.y + 0.19 * dust + 0.09) * 9.0);
        stars += vec3f(0.066, 0.126, 0.289) * nebula * pow(dust, 5.1) * 3.91;
        stars += starField(q, 45.0, 2.2) + starField(q, 155.0, 0.66 * (nebula + 0.51)) + starField(q, 290.0, 0.51 * nebula);
    }
    let body = giant(rd, stars);
    let rim = exp(-abs(length(cross(rd, normalize(vec3f(0.602, 0.321, -1)))) - 1.0 / 4.23) * 45.0);
    let glint = pow(max(dot(rd, normalize(vec3f(0.314, 0.329, -1))), 0.0), 112.0);
    let emission = aurora(q, phase) * 1.61;
    return air + (flare + vec3f(0.24, 0.32, 0.41)) * exp(-y * 16.0) +
        (body + emission + vec3f(0.53, 0.61, 0.81) * glint * (0.18 + rim)) * smoothstep(0.02, 0.17, y);
}

// Tilt faults towards the channel. The wrinkled rock map is shared by the
// primary ray, the light probe and the reflection ray.
fn facet(p: vec2f) -> f32 {
    return 1.0 - abs(polarNoise(p) * 2.0 - 1.0);
}

fn ridgeField(p: vec2f) -> f32 {
    // All five displacement octaves are visible in a grazing silhouette.
    // Expose independent corner hashes to the compiler in the hot trace.
    let a = facet(p);
    let q1 = meridianTwist * p * 2.17 + vec2f(3.21, 7.72);
    let b = facet(q1);
    let q2 = meridianTwist * q1 * 2.17 + vec2f(3.21, 7.72);
    let c = facet(q2);
    let q3 = meridianTwist * q2 * 2.17 + vec2f(3.21, 7.72);
    let d = facet(q3);
    let q4 = meridianTwist * q3 * 2.17 + vec2f(3.21, 7.72);
    let e = facet(q4);
    let w0 = 0.66f;
    let w1 = w0 * 0.51f;
    let w2 = w1 * 0.51f;
    let w3 = w2 * 0.51f;
    let w4 = w3 * 0.51f;
    return w0 * a * a + w1 * b * b + w2 * c * c + w3 * d * d + w4 * e * e;
}

fn seaBed(p: vec2f) -> f32 {
    let d = -p.y;
    let x = p.x;
    let blocks = polarNoise(p * vec2f(0.048, 0.027)) - 0.5;
    let q = p + vec2f(4.01, 2.92) * blocks;
    let faults = ridgeField(q * vec2f(0.089, 0.041)) - 0.46;
    let talus = ridgeField(q * vec2f(0.61, 0.48)) - 0.45;
    let bank = -x - 9.1 - max(0.0, d) * 0.262 - 5.2 * smoothstep(-3.0, 7.0, d);
    let shelf = min(bank * 0.31, 0.77) + 0.72 * faults + 0.43 * max(0.0, talus) + blocks * 1.21;
    let land = max(-x - 22.0 - 0.127 * max(d, 0.0), x - 43.0 - 0.395 * max(d, 0.0));
    let steep = select(0.35, 1.13, x < 0.0);
    let level = min(land, 23.0 + 0.05 * d);
    let rock = steep * level + 6.1 * faults + 7.9 * blocks;
    let peak = 39.0 - length((p - vec2f(-42.0, -94.0)) * vec2f(2.05, 0.94));
    let horn = 33.0 - length((p - vec2f(-44.0, -61.0)) * vec2f(2.71, 1.01));
    let ridge = max(rock, max(peak, horn) + 6.1 * faults) + 0.91 * talus;

    let iceFront = d - 148.0 - x * 0.49 + 16.0 * blocks + 14.6 * faults;
    let height = 8.6 + 7.0 * blocks + 4.4 * faults - 0.056 * x + 3.1 * sin(0.19 * x);
    var glacier = min(iceFront * 1.48 + 1.51 * talus, height) + 0.39 * talus;
    if (d > 86.0) {
        // Tilted columns of broken blue ice in front of the glacier.
        let fissure = (p.x + 0.24 * p.y + 2.67 * blocks + 1.03 * faults) * 0.107;
        let chunk = polarNoise(vec2f(floor(fissure), 22.1));
        let shear = abs(fract(fissure) - 0.5);
        let lip = d - 123.0 - x * 0.36 + 9.0 * blocks + 9.0 * faults - 15.0 * chunk;
        let crest = 3.78 + 11.42 * chunk + 3.58 * sin(x * 0.28) + 2.91 * faults;
        let slab = min(min(2.46 * lip, 12.61 - 26.0 * shear), crest) + 1.92 * talus;
        let col = (p.x - 0.32 * p.y + 1.31 * blocks) * 0.186;
        let flake = 0.57 + 0.56 * polarNoise(vec2f(floor(col), 6.32));
        let taper = 4.25 - abs(fract(col) - 0.5) * 9.18;
        // Detached plates lean across the base of the taller columns.
        let toe = d - 111.0 - x * 0.44 + 17.9 * faults - 7.52 * flake;
        let shards = min(toe * 1.87, taper + 1.16 * talus) * flake;
        glacier = max(glacier, max(slab, shards));
    }
    let range = max(d - 175.0, -d - 83.0);
    let interior = min(range * 0.46, 42.0) + faults * 5.8 + blocks * 20.8;
    let base = max(max(shelf, ridge), max(glacier, interior));
    let pad = abs(p - plateau.xz) - vec2f(5.41, 2.06);
    let edge = length(max(pad, vec2f(0.0)));
    let bench = plateau.y - 0.67 * edge;
    let apron = max(base, bench + (0.89 * faults + 0.64 * talus) * min(edge, 1.0));
    return mix(bench, apron, smoothstep(0.02, 2.88, edge));
}

fn relief(p: vec3f) -> f32 {
    let lean = smoothstep(97.0, 115.0, -p.z) * (1.0 - smoothstep(15.0, 25.0, p.y));
    if (lean <= 0.0) { return seaBed(p.xz); }
    // Raised pressure shelves, frost-heaved strata and re-entrant cracks.
    let seam = p.y + p.x * 0.148 + 0.67 * polarNoise(0.27 * p.xz);
    let strata = fract(0.48 * seam + 0.14 * sin(1.7 * seam));
    let chipped = ridgeField(p.xy * vec2f(1.28, 1.86) + p.z * 0.18);
    let crust = (smoothstep(0.02, 0.41, strata) - smoothstep(0.78, 0.97, strata))
        * smoothstep(0.18, 0.7, chipped);
    let layers = vec2f(0.037 * (crust - 0.41), 0.41 * crust + 0.17 * (chipped - 0.38));
    let q = p.xz + lean * (p.y * vec2f(0.078, -0.29) - layers);
    return seaBed(q) + 0.23 * (chipped - 0.47) * lean;
}

fn traceCoast(ro: vec3f, rd: vec3f, far: f32, reflected: bool) -> f32 {
    let budget = select(114, 75, reflected);
    let epsilon = select(0.00055, 0.0015, reflected);
    // Along a ray confined to the inlet the only possible silhouettes
    // above 27 metres are the distant ranges. Protect their valleys and
    // the opposite bank even for off-route, rear-facing cameras.
    let finish = ro + rd * far;
    let minX = min(ro.x, finish.x);
    let farZ = min(ro.z, finish.z);
    let openSky = rd.y >= 0.0 && minX > -17.0 && max(ro.z, finish.z) < 59.0 && farZ > -550.0;
    let range = max(0.0, (ro.z + 175.0) / max(-rd.z, 0.0001));
    let clear = openSky && (farZ > -175.0 || ro.y + range * rd.y > 59.0);
    let ceiling = select(77.0, 27.0, clear);
    var t = 0.064;
    var previous = 0.0;
    for (var i = 0; i < budget; i++) {
        let p = ro + rd * t;
        if ((p.y > ceiling && rd.y >= 0.0) || t >= far) { return far; }
        // In the central channel the marching distance already comes
        // from the horizontal bounds. Skip both five-octave maps only
        // when even the extreme terrain heights cannot affect that step.
        let open = max(0.0, min(min(p.x + 5.7 + max(-p.z, 0.0) * 0.148, 18.0 - p.x),
            min(116.0 + p.z, 25.0 - p.z)));
        if (open > 1.0 && t < 156.0 && p.z >= -86.0 && p.y > 2.9 && p.x < 14.0) {
            let bank = -p.x - 9.1 - max(0.0, -p.z) * 0.262 - 5.2 * smoothstep(-3.0, 7.0, -p.z);
            let bottom = min(bank * 0.31, 0.77) - 0.95;
            if (0.34 * (p.y - bottom) < open * 0.71 && i < 32) {
                previous = t;
                t += open * 0.71;
                continue;
            }
        }
        let h = p.y - relief(p);
        if (h < max(t * epsilon, 0.0015)) {
            var b = t;
            for (var j = 0; j < 5; j++) {
                let m = (previous + b) * 0.5;
                let v = ro + rd * m;
                if (v.y <= relief(v)) { b = m; } else { previous = m; }
            }
            return b;
        }
        previous = t;
        // Widen the final steps to reach the far ridge on grazing rays.
        let correction = max(0.0, f32(i) / f32(budget) - 0.58);
        let floorStep = (0.102 + t * 0.0038) * (1.0 + 300.0 * correction * correction);
        t += max(max(floorStep, h * 0.34), open * 0.71);
    }
    return far;
}

fn snowNormal(p: vec3f, e: f32) -> vec3f {
    let off = vec2f(e, 0.0);
    let x = relief(p - off.xyy) - relief(p + off.xyy);
    var y = 0.0;
    if (p.z < -97.0 && p.y - e < 25.0) { y = relief(p - off.yxy) - relief(p + off.yxy); }
    let z = relief(p - off.yyx) - relief(p + off.yyx);
    return normalize(vec3f(x, e * 2.0 + y, z));
}

fn coastLight(p: vec3f, rd: vec3f, distance: f32, reflected: bool) -> vec3f {
    let n = snowNormal(p, 0.007 + distance * 0.00152);
    let q = p.xz + p.y * vec2f(0.21, 0.427);
    let striations = polarCloud(q * vec2f(2.7, 0.84) + 0.5 * polarNoise(q * 0.54));
    let cracks = ridgeField(q * 4.7);
    let dust = striations * 0.68 + 0.32 * cracks;
    let high = smoothstep(0.0, 29.0, p.y);
    let coverage = n.y + 0.189 * high + 0.34 * (dust - 0.5) + 0.39 * (polarNoise(q * 0.19) - 0.5);
    let snow = smoothstep(0.693, 0.867, coverage) * smoothstep(0.03, 0.22, p.y);
    let glacier = smoothstep(96.0, 111.0, -p.z - p.x * 0.41) * (1.0 - smoothstep(16.0, 20.0, p.y));
    let rock = vec3f(0.041, 0.061, 0.091) * (0.092 + dust * dust * 3.2);
    let edge = pow(max(0.0, 1.0 - abs(dot(n, rd))), 4.0);
    let strata = vec2f(p.x + p.z * 0.24 + 0.17 * p.y, p.y + p.x * 0.12 + 1.23 * polarNoise(p.xz * 0.077));
    let cleft = polarCloud(strata * vec2f(0.55, 0.18) + 0.37 * striations);
    let vein = ridgeField(strata * vec2f(0.26, 1.41) + 0.27 * dust);
    let fissure = smoothstep(0.14, 0.7, cleft + 0.18 * vein - 0.1);
    let frost = vec3f(0.21, 0.81, 1.02) * (0.023 + fissure * fissure * 2.17) *
        (0.31 + dust) * (0.63 + 0.62 * vein);
    let inner = mix(rock, frost, glacier);
    let albedo = mix(inner, vec3f(0.68, 0.83, 1.0) * (0.39 + 0.83 * dust), snow);

    var visibility = select(1.0, 0.19, reflected);
    if (!reflected) {
        var ds = 0.18 + distance * 0.004;
        for (var i = 0; i < 10; i++) {
            let position = p + glacierLight * ds;
            let h = position.y - relief(position);
            visibility = min(visibility, clamp(5.5 * h / ds, 0.0, 1.0));
            if (visibility <= 0.0) { break; }
            ds *= 1.66;
        }
    }
    let sky = vec3f(0.097, 0.204, 0.431) * (0.18 + 0.8 * max(0.0, n.y) + 0.36 * high + 0.26 * dust);
    let moon = max(0.0, dot(normalize(vec3f(0.62, 0.37, -1.0)), n));
    let direct = vec3f(1.15, 1.17, 1.26) * max(0.0, dot(glacierLight, n)) * visibility +
        vec3f(0.63, 0.77, 1.0) * moon * (0.117 + 0.63 * high);
    let roughness = mix(68.0, 17.0, snow);
    let spec = pow(max(0.0, dot(n, normalize(glacierLight - rd))), roughness);
    let rim = vec3f(0.052, 0.098, 0.163) * edge * (0.13 + cracks * cracks);
    let iceGlow = vec3f(0.033, 0.49, 0.84) * glacier * fissure * fissure * smoothstep(0.0, 4.71, p.y);
    let radiance = (sky + direct) * albedo + spec * visibility * vec3f(0.44, 0.52, 0.71) + rim + iceGlow;
    let haze = vec3f(0.113, 0.225, 0.418);
    let fog = 1.0 - exp(-distance * (0.00091 + 0.0022 * exp(-p.y * 0.41)));
    return mix(radiance, haze, fog);
}


// Slab clipping gives real thickness to the deck, roof fascias and vents.
fn girder(ro: vec3f, rd: vec3f, c: vec3f, half: vec3f, albedo: vec3f, hit: vec4f) -> vec4f {
    let v = ro - c;
    let inv = select(vec3f(-1), vec3f(1), rd >= vec3f(0)) / max(abs(rd), vec3f(0.00001));
    let a = (-half - v) * inv;
    let b = (half - v) * inv;
    let enter = min(a, b);
    let leave = max(a, b);
    let d = max(enter.x, max(enter.y, enter.z));
    if (d <= 0.0 || d >= hit.w || d > min(leave.x, min(leave.y, leave.z))) { return hit; }
    let p = (v + rd * d) / half;
    let n = normalize(sign(p) * pow(abs(p), vec3f(56.0)));
    let edge = pow(clamp(1.0 - abs(dot(n, rd)), 0.0, 1.0), 4.0);
    let snow = smoothstep(0.51, 0.91, n.y) * polarNoise(17.0 * p.xz + c.xz);
    let mill = 0.72 + 0.52 * polarNoise(119.0 * p.xz + 32.4 * p.y);
    let rim = vec3f(0.31, 0.51, 0.74) * (edge + 0.46 * snow);
    let moss = vec3f(0.13, 0.053, 0.014) * smoothstep(0.61, 0.84, polarNoise(18.9 * p.xz));
    return vec4f((albedo + moss) * mill * (0.48 + 0.84 * max(dot(n, normalize(vec3f(0.6, 0.5, 0.34))), 0.0)) + rim, d);
}

// A rounded beam between two anchors. Intersect the shank, switching to
// the end caps past either anchor. Shared by the pylons and wind generator.
fn pipe(ro: vec3f, rd: vec3f, a: vec3f, b: vec3f, radius: f32, albedo: vec3f, hit: vec4f) -> vec4f {
    let v = ro - a;
    let axis = b - a;
    let scale = 1.0 / max(dot(axis, axis), 0.00001);
    let r = rd - axis * (dot(axis, rd) * scale);
    let u = clamp(-dot(v, r) / max(dot(r, r), 0.000001), 0.0, hit.w);
    let t = clamp(dot(v + rd * u, axis) * scale, 0.0, 1.0);
    let centre = v - axis * t;
    let along = -dot(centre, rd);
    let closest = centre + rd * along;
    let h = radius * radius - dot(closest, closest);
    if (h < 0.0 || along < 0.0) { return hit; }
    let d = along - sqrt(h);
    if (d >= hit.w || d <= 0.0) { return hit; }
    let rel = v + rd * d;
    let normal = normalize(rel - axis * clamp(dot(rel, axis) * scale, 0.0, 1.0));
    let spec = max(dot(normal, normalize(vec3f(0.21, 0.85, 0.56) - rd)), 0.0);
    let rim = pow(max(0.0, 1.0 - abs(dot(normal, rd))), 3.2);
    let abrasion = 0.68 + 0.54 * polarNoise(rel.xy * 13.41 + 22.0 * rel.z);
    return vec4f(albedo * abrasion * (0.59 + 0.41 * normal.y) +
        vec3f(0.29, 0.49, 0.71) * (pow(spec, 12.0) + 0.36 * rim), d);
}

fn rigging(o: vec3f, r: vec3f, phase: f32, mast: vec3f, reflected: bool, hit: vec4f) -> vec4f {
    let zinc = vec3f(0.21, 0.28, 0.37);
    let ochre = vec3f(0.57, 0.125, 0.022);
    let graphite = vec3f(0.018, 0.036, 0.049);
    let frost = vec3f(0.39, 0.53, 0.71);
    var result = hit;
    // The crane-side loading platform cantilevers over two pairs of piers.
    let landing = vec3f(3.05, 0.084, 2.71);
    result = girder(o, r, landing, vec3f(1.09, 0.093, 1.92), graphite, result);
    result = girder(o, r, vec3f(-1.04, 0.078, 1.57), vec3f(3.87, 0.089, 0.31), zinc, result);
    for (var k = 0; k < 2; k++) {
        let s = 2.0 * f32(k) - 1.0;
        let head = vec3f(3.05 + s * 0.99, 0.0, 4.52);
        let back = vec3f(head.x, 0.0, 2.83);
        result = pipe(o, r, head, head - vec3f(0, 3.21, 0), 0.096, graphite, result);
        result = pipe(o, r, back, back - vec3f(0, 3.21, 0), 0.096, graphite, result);
        result = pipe(o, r, head, back - vec3f(0, 1.88, 0), 0.054, ochre, result);
        result = pipe(o, r, head, head + vec3f(-1.98 * s, -1.96, 0), 0.058, zinc, result);
        let cap = head + vec3f(0, 0.68, 0);
        result = pipe(o, r, cap, head, 0.035, zinc, result);
        result = pipe(o, r, cap, cap - vec3f(0, 0, 3.46), 0.026, zinc, result);
        result = pipe(o, r, cap, cap + vec3f(0, 0.12, 0), 0.052, vec3f(3.7, 1.14, 0.15), result);
        result = pipe(o, r, mast - vec3f(0, 0.71, 0), vec3f(-2.71 + s * 1.12, 1.42, 0.72), 0.019, zinc, result);
        // Loom and radio cross arms terminate on the main mast.
        let arm = mast - vec3f(0, 0.49 + 0.58 * f32(k), 0);
        let reach = vec3f(0.48 + 0.17 * f32(k), 0, 0);
        result = pipe(o, r, arm - reach, arm + reach, 0.037, ochre, result);
        result = pipe(o, r, arm + reach * s, arm + reach * s + vec3f(0, 0.49, 0), 0.022, frost, result);
    }
    // A three-blade wind generator with a brake housing and swept tips.
    let hub = vec3f(4.23, 3.72, 0.62);
    let pillar = hub - vec3f(0, 0, 0.43);
    result = pipe(o, r, pillar, vec3f(pillar.x, 0, pillar.z), 0.123, zinc, result);
    result = pipe(o, r, hub, pillar - vec3f(0, 0, 0.46), 0.184, ochre, result);
    for (var k = 0; k < 3; k++) {
        let angle = phase * 7.0 + f32(k) * 2.0943951;
        let dir = vec3f(cos(angle), sin(angle), 0);
        let rake = vec3f(-dir.y, dir.x, 0);
        let root = hub + dir * 0.39;
        let elbow = hub + dir * 1.14 + rake * 0.035;
        let tip = hub + dir * 1.67 + rake * 0.137;
        result = pipe(o, r, hub, root, 0.076, zinc, result);
        result = pipe(o, r, root, elbow, 0.11, frost, result);
        result = pipe(o, r, elbow, tip, 0.067, frost, result);
        result = pipe(o, r, tip, tip + dir * 0.17 + rake * 0.042, 0.038, ochre, result);
    }
    if (reflected) { return result; }
    for (var k = 0; k <= 6; k++) {
        let bell = vec3f(-4.83 + f32(k) * 1.19, 0.66, 1.81);
        result = pipe(o, r, bell, bell - vec3f(0, 0.52, 0), 0.022, zinc, result);
        if (k < 6) {
            result = pipe(o, r, bell, bell + vec3f(1.19, 0, 0), 0.023, zinc, result);
            result = pipe(o, r, bell - vec3f(0, 0.23, 0), bell + vec3f(1.19, -0.23, 0), 0.015, zinc, result);
        }
    }
    for (var k = 0; k < 4; k++) {
        let offset = vec3f(0, 0, f32(k) * 0.79);
        let foot = vec3f(2.06, 0.146, 1.06) + offset;
        result = pipe(o, r, foot, foot + vec3f(0, 0.53, 0), 0.023, zinc, result);
        result = pipe(o, r, foot + vec3f(1.98, 0, 0), foot + vec3f(1.98, 0.53, 0), 0.023, zinc, result);
        result = pipe(o, r, foot + vec3f(0, 0.05, 0), foot + vec3f(1.98, 0.05, 0), 0.021, ochre, result);
    }
    // Raised floor grating, safety treads and ladder on the jetty.
    for (var k = 0; k < 13; k++) {
        let tread = vec3f(3.05, 0.176, 1.02 + 0.282 * f32(k));
        result = girder(o, r, tread, vec3f(1.055, 0.032, 0.13), zinc * (0.33 + 0.14 * cos(f32(k))), result);
        if (k < 9) {
            let rung = vec3f(2.78, 0.11 - 0.261 * f32(k), 4.81);
            result = pipe(o, r, rung, rung + vec3f(0.54, 0, 0), 0.024, zinc, result);
        }
    }
    for (var k = 0; k < 2; k++) {
        let handle = vec3f(2.78 + 0.54 * f32(k), 0.62, 4.81);
        result = pipe(o, r, handle, handle - vec3f(0, 2.88, 0), 0.042, ochre, result);
        result = pipe(o, r, handle, handle - vec3f(0, 0, 0.42), 0.042, ochre, result);
        result = pipe(o, r, handle - vec3f(0, 0, 0.42), handle - vec3f(0, 0.56, 0.42), 0.042, ochre, result);
    }
    // Hatch, door jambs, copper pipe runs and windscreen.
    let hatch = vec3f(3.09, 0.45, 1.11);
    result = girder(o, r, hatch, vec3f(0.36, 0.42, 0.071), ochre, result);
    result = girder(o, r, hatch + vec3f(0, 0, 0.06), vec3f(0.29, 0.38, 0.03), graphite, result);
    result = girder(o, r, hatch + vec3f(0, 0.13, 0.092), vec3f(0.21, 0.11, 0.02), vec3f(1.82, 0.64, 0.13), result);
    result = girder(o, r, hatch + vec3f(0, 0.45, 0.083), vec3f(0.47, 0.04, 0.23), zinc, result);
    result = pipe(o, r, vec3f(-4.42, 0.21, 1.32), vec3f(2.06, 0.21, 1.32), 0.058, ochre, result);
    result = pipe(o, r, vec3f(-4.42, 0.35, 1.32), vec3f(2.06, 0.35, 1.32), 0.043, graphite, result);
    for (var k = 0; k < 8; k++) {
        let riser = vec3f(-4.42 + 0.92 * f32(k), 0.32, 1.32);
        result = girder(o, r, riser, vec3f(0.029, 0.19, 0.068), zinc, result);
    }
    let vent = vec3f(-0.49, 1.28, -0.16);
    result = girder(o, r, vent, vec3f(0.31, 0.15, 0.51), zinc, result);
    result = girder(o, r, vec3f(-2.2, 1.46, 0.25), vec3f(1.34, 0.064, 1.04), frost, result);
    result = girder(o, r, vec3f(0.62, 1.18, -0.22), vec3f(1.71, 0.058, 1.02), frost, result);
    result = pipe(o, r, vec3f(-3.85, 0.71, 0.65), vec3f(-3.85, 1.91, 0.65), 0.129, zinc, result);
    result = pipe(o, r, vec3f(-3.85, 1.91, 0.65), vec3f(-3.85, 1.99, 0.65), 0.181, graphite, result);
    return result;
}

// Observation station. The bench in seaBed is the bearing surface for both
// buildings, the radome and the landing beacons.
fn station(ro: vec3f, rd: vec3f, d: f32, phase: f32, background: vec3f, reflected: bool) -> vec3f {
    let relative = ro - plateau;
    let along = clamp(-dot(relative, rd), 0.0, d);
    if (length(relative + rd * along) > 10.1) { return background; }
    var color = background;
    var travel = d;
    let bulbs = vec3f(1, 0.375, 0.106);
    let inverse = select(vec3f(-1), vec3f(1), rd >= vec3f(0)) / max(abs(rd), vec3f(0.00001));
    // Linked prefabricated modules, with dark plinths and light roof trim.
    let cabins = array<vec3f, 4>(vec3f(-2.2, 0.71, 0.26), vec3f(0.62, 0.58, -0.22),
                              vec3f(2.85, 0.36, 0.13), vec3f(-3.87, 0.44, 0.32));
    let widths = array<f32, 4>(1.23, 1.65, 0.72, 0.71);
    for (var k = 0; k < 4; k++) {
        let c = cabins[k];
        let halfSize = vec3f(widths[k], c.y, 0.94);
        let b = relative - c;
        let l = (-halfSize - b) * inverse;
        let r = (halfSize - b) * inverse;
        let front = min(l, r);
        let back = max(l, r);
        let start = max(max(front.x, front.y), front.z);
        let end = min(min(back.x, back.y), back.z);
        if (start > 0.0 && start < end && start < travel) {
            travel = start;
            let surface = b + rd * start;
            let u = select(surface.x, surface.z, front.x > front.z);
            let slats = fract(3.2 * u);
            let lamp = abs(surface.y - 0.075) < 0.109 && slats > 0.36 && abs(u) < widths[k] - 0.22;
            let lip = surface.y > c.y - 0.08;
            let seam = smoothstep(0.07, 0.19, slats) * (1.0 - smoothstep(0.87, 0.97, slats));
            let patina = 0.67 + polarNoise(surface.xy * 17.0);
            let paint = vec3f(0.056, 0.091, 0.131) * (0.21 + 0.79 * seam) * patina;
            let wall = select(paint, vec3f(0.024, 0.046, 0.072), surface.y < 0.08 - c.y);
            let trim = select(wall, vec3f(0.32, 0.44, 0.68), lip);
            let glow = 0.042 * exp(-abs(surface.y - 0.062) * 5.3);
            let room = polarNoise(vec2f(floor(3.2 * u), 4.1 * f32(k)));
            color = trim + bulbs * select(glow, 0.092 + 2.56 * room * room, lamp);
        }
    }
    let dome = relative - vec3f(0.54, 1.55, -0.38);
    let center = -dot(dome, rd);
    let delta = dome + center * rd;
    let h = 0.57 * 0.57 - dot(delta, delta);
    if (h > 0.0 && center > 0.0 && center - sqrt(h) < travel) {
        travel = center - sqrt(h);
        let n = normalize(dome + travel * rd);
        let lat = 7.0 * asin(n.y);
        let lon = 3.1831 * atan2(n.x, n.z);
        let grid = abs(fract(vec3f(lon + 0.5 * lat, lon - 0.5 * lat, lat)) - 0.5);
        let rib = smoothstep(0.41, 0.494, max(grid.x, max(grid.y, grid.z)));
        let rim = pow(max(0.0, 1.0 - abs(dot(n, rd))), 2.8) * (1.0 - 0.31 * rib);
        color = vec3f(0.34, 0.48, 0.67) * (1.0 - 0.47 * rib) * (0.31 + 0.23 * n.y + rim + max(dot(n, glacierLight), 0.0));
    }
    let mastCenter = vec3f(-2.71, 4.12, -0.33);
    let line = relative - mastCenter;
    let m = clamp(-dot(line.xz, rd.xz) / max(dot(rd.xz, rd.xz), 0.0001), 0.0, travel);
    let antenna = line + rd * m;
    let width = 0.055 - 0.048 * antenna.y;
    if (antenna.y < 0.0 && antenna.y > -3.2 && length(antenna.xz) < width) {
        color = mix(vec3f(0.018, 0.026, 0.051), vec3f(0.128, 0.098, 0.086),
            smoothstep(0.53, 0.99, sin(antenna.y * 19.0)));
        travel = m;
    }
    let support = rigging(relative, rd, phase, mastCenter, reflected, vec4f(color, travel));
    color = support.xyz;
    travel = support.w;
    let poles = array<vec3f, 8>(
        mastCenter, vec3f(-5.3, 0.28, 1.78), vec3f(-3.24, 0.21, 1.92),
        vec3f(-2.3, 1.48, 1.24), vec3f(-0.94, 0.47, 1.56), vec3f(2.1, 1.17, 0.7),
        vec3f(3.77, 0.33, 1.15), vec3f(4.2, 0.22, -1.37));
    for (var k = 0; k < 8; k++) {
        let x = relative - poles[k];
        if (k != 0) {
            let atPost = clamp(-dot(x.xz, rd.xz) / max(dot(rd.xz, rd.xz), 0.0001), 0.0, travel);
            let post = x + rd * atPost;
            if (post.y > -poles[k].y && post.y <= 0.0 && length(post.xz) < 0.024) {
                color = vec3f(0.027, 0.033, 0.041);
                travel = atPost;
            }
        }
        let closest = clamp(-dot(x, rd), 0.0, travel);
        let p = x + closest * rd;
        let radius = dot(p,p);
        let bloom = exp(-radius * 2.24);
        let core = 6.1 * exp(-radius * 170.0) + 0.31 * exp(-radius * 22.0);
        let tint = select(bulbs, vec3f(1, 0.061, 0.009) * (0.55 + 0.45 * cos(phase * 9.0)), k == 0);
        color += tint * (core + 0.091 * bloom);
    }
    let deckPoint = relative + rd * travel;
    let warm = 0.086 * exp(-abs(deckPoint.z - 1.13) * 1.61 - abs(deckPoint.y - 0.66) * 1.36);
    let berth = exp(-1.83 * length(deckPoint - vec3f(3.05, 0.37, 4.51)));
    color += vec3f(1.0, 0.41, 0.108) * (warm + 0.31 * berth);
    if (!reflected) { rsDepth = min(travel, rsDepth); }
    return color;
}


// An articulated surface in a body-fixed frame. The rostrum is +X and the
// blowholes point toward +Y. The fluke stroke trails the change in pitch.
struct Breach {
    origin: vec3f,
    basis: mat3x3f,
    beat: f32,
}

fn breach(t: f32) -> Breach {
    let a = t - 8.35;
    let pitch = clamp(0.19 - 0.53 * a, -1.16, 1.22);
    let yaw = 0.31 + 0.065 * a;
    let bank = 0.34 + 0.38 * sin(a * 1.46 - 0.4);
    let origin = vec3f(1.0 + a * 6.5, 13.25 - 4.2 * a * a, -48.0 + a * 1.6);
    let nose = vec3f(cos(yaw) * cos(pitch), sin(pitch), sin(yaw) * cos(pitch));
    let beam = vec3f(-sin(yaw), 0.0, cos(yaw));
    let back = cross(beam, nose);
    let basis = mat3x3f(nose, back * cos(bank) - beam * sin(bank),
                       beam * cos(bank) + back * sin(bank));
    return Breach(origin, basis, a);
}

fn spine(x: f32, a: f32) -> f32 {
    let bend = max(0.0, 4.0 - x) * 0.043;
    return (-5.1 + 3.2 * sin(1.91 * a + bend * 2.7)) * bend * bend
        - 0.013 * max(0.0, x - 8.0) * max(0.0, x - 8.0);
}

fn softJoin(a: f32, b: f32, radius: f32) -> f32 {
    let h = max(0.0, radius - abs(a - b));
    return min(a, b) - 0.25 * h * h / radius;
}

fn jawSeam(x: f32, side: f32) -> f32 {
    let v = clamp((x - 8.0) / 8.4, 0.0, 1.0);
    return side + 0.86 * (1.0 - v) - 0.42 * sin(v * 3.141593);
}

fn mouthFolds(p: vec3f, side: f32, a: f32) -> f32 {
    let jaw = jawSeam(p.x, side);
    let seam = exp(-abs(jaw) * 5.67) * smoothstep(7.71, 8.48, p.x);
    let rim = exp(-abs(jaw + 0.32) * 4.12) * smoothstep(8.13, 9.02, p.x);
    let socket = vec2f(p.x - 7.76, side + 0.15 + 0.024 * sin(1.7 * a));
    let eye = length(socket * vec2f(0.8, 1.23));
    let orbit = exp(-eye * eye * 1.98);
    let crease = 0.034 * sin(31.0 * eye + socket.x * 2.34) *
        smoothstep(0.41, 0.57, eye) * (1.0 - smoothstep(0.57, 0.95, eye));
    let lid = exp(-abs(eye - 0.39) * 9.8) * (1.0 + 0.37 * smoothstep(0.0, 0.36, socket.y));
    let forehead = vec2f((p.x - 9.84) * 1.07, abs(p.z) * 1.21 + 0.28 * p.x);
    let dome = length(fract(forehead) - 0.5);
    let bumps = smoothstep(8.34, 11.88, p.x) * smoothstep(0.13, 0.62, side)
        * (1.0 - smoothstep(0.04, 0.31, dome));
    let tooth = abs(fract(1.38 * p.x) - 0.5);
    let nodes = exp(-dot(vec2f(tooth, jaw + 0.36), vec2f(tooth, jaw + 0.36)) * 14.6)
        * smoothstep(9.4, 11.61, p.x);
    return (0.15 * seam - 0.066 * rim - 0.051 * bumps - 0.071 * nodes) * (1.0 - smoothstep(14.03, 16.05, p.x))
        + crease + 0.16 * orbit - 0.17 * lid - 0.29 * exp(-eye * eye * 9.38);
}

// A muscular tail stock flares into a broad saddle at the fluke root.
// Falling spray and the skin must share the same radius.
fn bodyRadius(x: f32) -> f32 {
    let stock = 1.0 - smoothstep(-16.75, -7.3, x);
    return 0.57 + 3.26 * smoothstep(-18.0, 4.0, x) + 0.58 * stock;
}

// Return the step, surface group and two coordinates for colour and relief.
fn cetacean(p: vec3f, a: f32) -> vec4f {
    let x = p.x;
    let y = p.y - spine(max(x, -16.7), a);
    let z = abs(p.z);
    let forward = max(0.0, (x - 5.3) / 11.1);
    let torso = bodyRadius(x);
    let keel = 0.70 * smoothstep(-12.0, 3.5, x) * (1.0 - smoothstep(5.5, 15.0, x));
    let side = y + keel;
    let flatten = smoothstep(7.5, 16.4, x);
    let r = length(vec2f(side * (1.0 + 0.63 * flatten),
        z * (1.055 + 0.21 * (1.0 - smoothstep(-15.0, -7.0, x)))));
    let snout = length(vec2f(r, torso * forward)) - torso;
    var body = max(snout / (1.0 + 0.63 * flatten), -17.25 - x);
    if (x > 5.5 && body < 1.1) { body += mouthFolds(p, side, a); }
    // The grooves displace the throat itself. Their projection on a grazing
    // silhouette narrows to nothing at the mouth and along the tail stock.
    if (side < -0.44 && body < 1.11 && x > -9.46 && x < 15.6) {
        let angle = atan2(z, -side * 3.21 / torso);
        let ridges = angle * (52.0 - 0.32 * x) + 0.25 * sin(x + angle * 9.0) +
            0.87 * sin(11.0 * angle) + 0.12 * x + 0.24;
        let outer = smoothstep(0.44, 1.67, -side) * smoothstep(-9.46, 2.98, x)
            * (1.0 - smoothstep(9.66, 15.6, x));
        body += (0.051 * cos(ridges) + 0.007 * cos(2.0 * ridges)) * outer;
    }
    var result = vec4f(body, 0, x, side / max(torso, 0.1));

    // Swept dorsal fin growing out of the caudal ridge.
    let ridge = clamp((y - 1.2) / 2.42, 0.0, 1.0);
    let bladeX = x + 7.24 + ridge * (0.79 + 1.25 * ridge);
    let blade = max(length(vec2f(bladeX * 0.44, z)) - mix(0.65, 0.046, ridge),
        max(y - 3.62, 1.2 - y));


    // Left and right flukes have a waist, a notch and a swept trailing edge.
    {
        let span = clamp(z / 7.25, 0.0, 1.0);
        let lobes = 1.0 - span * span;
        let chord = (1.58 + 1.02 * smoothstep(0.0, 0.27, span)) * lobes + 0.09;
        let serration = 0.095 * sin(39.6 * span) * smoothstep(0.0, 0.17, span);
        let offset = x + 16.75 + 3.99 * span * span + serration;
        let edge = offset / chord;
        let thickness = 0.76 - 0.57 * span + 0.26 * (1.0 - smoothstep(0.0, 0.47, span));
        let twist = smoothstep(0.0, 0.52, span) * (0.46 + sin(a * 2.0) * 0.26);
        let quiver = 0.17 * sin(a * 6.78 - 3.71 * span) * span * span;
        let saddle = mix(spine(max(x, -16.7), a), spine(-16.75, a), smoothstep(0.0, 0.5, span));
        let depth = p.y - saddle - 0.87 * span * span + offset * twist + quiver +
            0.38 * sin(span * 3.56);
        let rays = 0.054 * cos(span * 41.0 + edge * 1.38) * (1.0 - span);
        let sd = max((length(vec2f(edge * thickness, depth)) - thickness - rays) * 0.60, z - 7.25);
        if (sd < result.x) { result = vec4f(sd, 1, span, edge); }
        result.x = softJoin(sd, softJoin(body, blade, 0.34), 0.57);
    }

    // Long asymmetric pectorals, with scallops along the leading edge.
    {
        let s = clamp((z - 2.15) / 9.7, 0.0, 1.0);
        let stroke = sin(a * 1.52 - 1.6 * s + select(0.0, 1.4, p.z > 0.0));
        let tuck = smoothstep(0.94, 1.98, a);
        let lift = select(-3.16, 5.34 - 6.5 * tuck, p.z > 0.0) + stroke * 1.43;
        let chord = max(0.23, 1.74 + 0.32 * sin(3.54 * s) - 1.32 * s * s * s);
        let dx = x - 3.76 + 6.12 * s + (3.21 - 5.73 * tuck) * s * s;
        let u = dx / chord;
        let thickness = 0.68 - s * 0.41 + 0.19 * sin(3.14 * s);
        let v = p.y + 1.41 - s * lift - 0.86 * s * sin(4.5 * s) - (0.21 + 0.11 * s) * dx;
        let edge = 0.095 * smoothstep(0.0, 0.72, u) * sin(s * 64.0) * thickness;
        let knuckles = 0.079 * sin(41.8 * s + 0.57 * u) * smoothstep(0.05, 0.95, u);
        let fingers = 0.056 * cos(u * 8.53 + 0.71 * sin(7.5 * s)) *
            smoothstep(0.07, 0.31, s) * (1.0 - smoothstep(0.77, 1.0, s));
        let fin = max((length(vec2f(u * thickness, v)) - thickness - edge - fingers - knuckles) * 0.74,
            max(2.15 - z, z - 11.85));
        let unionDistance = softJoin(result.x, fin, 0.35);
        if (fin < result.x) { result = vec4f(fin, 2, s, u); }
        result.x = unionDistance;
    }
    return result;
}

// Barnacle-sized photophores in the skin. Jitter their positions within a
// warped skin-space lattice so they follow the same bend as the back.
fn motes(uv: vec2f) -> f32 {
    let cell = vec2u(vec2i(floor(uv)));
    let rnd = latticeHash(cell.x * 1597334677u + cell.y + vec4u(567u, 32u, 1337u, 0u));
    let offset = fract(uv) - 0.22 - 0.56 * rnd.xy;
    let rr = dot(offset, offset);
    let core = exp(-rr * (56.0 + 176.0 * rnd.w));
    return rnd.z * rnd.z * (1.89 * core + 0.26 * exp(-rr * 17.0));
}

fn marineLight(p: vec3f, normal: vec3f, rd: vec3f, info: vec4f, whale: Breach) -> vec3f {
    let tick = whale.beat;
    let back = p.y - spine(max(p.x, -16.7), tick);
    let skinUV = vec2f(p.x + abs(p.z) * 0.57, back + abs(p.z) * 0.32);
    let turbulence = polarCloud(skinUV * vec2f(2.12, 4.45));
    let skin = polarCloud(vec2f(p.x * 2.4 + p.z * 1.62, p.y * 3.2 + p.z));
    let scar = ridgeField(p.xy * vec2f(2.36, 4.13) + p.z * 0.68);
    let grain = polarNoise(p.xy * 18.0 + p.z * 13.0);
    let wet = normalize(normal + vec3f(0.064 * (scar - 0.51),
        0.17 * (turbulence - 0.51), 0.13 * (skin - 0.49)));
    let shine = pow(1.0 - clamp(abs(dot(wet, rd)), 0.0, 1.0), 3.1);
    var ink = vec3f(0.011, 0.047, 0.092) * (0.42 + 0.65 * skin + 0.48 * scar);
    let enamel = vec3f(0.44, 0.69, 0.84) * (0.52 + 0.58 * skin + 0.28 * grain);
    var gleam = 0.0;
    var retina = vec3f(0.0);
    var damp = 1.0;
    if (info.y == 0.0) {
        let side = info.w;
        let throat = side + 0.33 - 0.13 * sin(0.41 * p.x) + 0.22 * (skin - 0.5);
        let ivory = (1.0 - smoothstep(-0.15, 0.13, throat)) * smoothstep(-11.0, 4.0, p.x);
        let angle = atan2(abs(p.z), -side * 3.21);
        let grooves = angle * (52.0 - 0.32 * p.x) + 0.25 * sin(p.x + angle * 9.0) +
            0.87 * sin(11.0 * angle) + 0.12 * p.x + 0.48 * skin;
        let grooveLength = smoothstep(-8.81, -2.13, p.x + 4.6 * sin(floor(grooves / 6.2831853) * 3.81));
        let pleat = smoothstep(-0.53, 0.61, sin(grooves));
        let fold = 1.0 - (0.66 + 0.19 * skin) * smoothstep(0.37 + 0.31 * sin(angle * 4.7), 0.98, abs(cos(grooves * 0.5)));
        let light = enamel * (0.29 + 0.19 * pleat + 0.26 * scar) * (0.19 + 0.84 * fold);
        ink = mix(ink, mix(enamel * 0.24, light, grooveLength), ivory);
        let path = abs(side - 0.21 - 0.1 * sin(p.x * 0.6) + 0.27 * (skin - 0.5));
        let field = vec2f(p.x * 1.7, side * 5.35) + skin * 0.26;
        let spots = motes(field) + 0.84 * motes(field * 2.85 + 64.25) + 0.27 * motes(field * 6.15);
        let filament = exp(-abs(path - 0.069) * 19.0);
        let crest = smoothstep(-0.15, 0.2, side) * (1.0 - smoothstep(0.4, 0.98, side));
        gleam = (0.045 + 0.19 * filament + 2.91 * spots) * (0.22 * crest + exp(-path * 3.89));
        let s = side * (0.57 + 3.26 * smoothstep(-18.0, 4.0, p.x));
        let jaw = jawSeam(p.x, s);
        let lip = smoothstep(7.5, 8.25, p.x) * exp(-abs(jaw) * 7.0);
        let socket = vec2f(p.x - 7.76, s + 0.15);
        let orbit = length(socket * vec2f(0.86, 1.25));
        let ring = smoothstep(0.27, 0.65, orbit);
        let blink = 1.0 - 0.87 * exp(-110.0 * (tick + 0.67) * (tick + 0.67));
        let pupil = socket - vec2f(-0.02 + 0.105 * sin(tick * 1.66), -0.024);
        let lens = length(pupil);
        let lid = 1.0 - smoothstep(0.236, 0.305,
            length(socket * vec2f(0.85, 1.25 / blink)) + 0.091 * abs(socket.x));
        let iris = (1.0 - smoothstep(0.21, 0.26, lens)) * smoothstep(0.114, 0.136, lens);
        let rays = polarNoise(vec2f(atan2(pupil.y, pupil.x) * 14.0, lens * 9.0));
        let sparkle = length(pupil - vec2f(-0.066, 0.068));
        let limbus = abs(length(pupil - vec2f(-0.06, 0.28)) - 0.22);
        let ringGlint = smoothstep(-0.18, 0.09, pupil.y) * exp(-limbus * 71.0);
        let horizon = exp(-abs(pupil.y - 0.092 - 0.31 * pupil.x) * 81.0);
        let halo = exp(-abs(orbit - 0.32) * 58.2);
        let underLid = smoothstep(-0.035, 0.19, socket.y);
        retina = vec3f(1.0, 0.51, 0.12) *
            (1.27 * iris * (0.38 + 1.06 * rays) * lid * (1.0 - 0.78 * underLid) + 0.075 * exp(-orbit * 3.24));
        retina += vec3f(0.32, 0.57, 0.84) * ((0.31 * ringGlint + 0.28 * horizon
            + 0.098 * underLid) * lid + 0.25 * halo * (1.0 - underLid));
        retina += vec3f(1.9, 2.4, 3.5) * exp(-sparkle * sparkle * 1510.0) * lid;
        let wrinkles = sin(orbit * 41.0 + 1.71 * skin + socket.x * 11.0);
        let eyeSkin = (0.04 + 0.96 * ring) * (1.0 + 0.64 * wrinkles * exp(-abs(orbit - 0.48) * 4.72));
        ink *= eyeSkin * (1.0 - lip);
        gleam *= ring * (1.0 - lip);
        damp = mix(0.05, 1.0, smoothstep(0.32, 0.79, orbit)) * (1.0 - lip);
    } else {
        let rim = smoothstep(0.32, 0.96, abs(info.w) + 0.31 * skin);
        let stripe = smoothstep(0.17, 0.75, info.z + (scar - 0.5) * 0.36);
        ink = mix(ink, enamel, (0.32 + 0.58 * rim) * stripe);
        gleam = (0.48 * stripe * rim + 0.61 * motes(p.xz * 1.93)) * (0.11 + 0.81 * scar);
    }
    let moon = normalize(vec3f(0.75, 0.49, -0.37));
    let sky = 0.22 + 0.38 * normal.y + 0.23 * normal.z;
    let spec = pow(max(0.0, dot(wet, normalize(moon - rd))), 47.0) +
        pow(max(0.0, dot(wet, normalize(vec3f(-0.73, 0.41, 0.22) - rd))), 62.0);
    let specular = (0.37 + scar + 0.36 * grain) * vec3f(0.56, 0.83, 1.0);
    let backlight = max(0.0, dot(wet, moon));
    let light = vec3f(0.68, 0.86, 1.0) * (0.37 + sky + 1.15 * backlight);
    let energy = mix(vec3f(0.07, 0.63, 1.0), vec3f(0.14, 1.0, 0.78),
        0.5 + 0.5 * sin(p.x * 0.63 + tick * 3.0));
    return ink * light + specular * damp * (spec + shine * (0.32 + backlight)) +
        energy * gleam + retina + vec3f(0.007, 0.016, 0.032);
}

// Clip each ray against the oriented local bounds before advancing the surface.
fn singer(ro: vec3f, rd: vec3f, far: f32, t: f32) -> vec4f {
    let miss = vec4f(0, 0, 0, far);
    if (t < 5.22 || t > 11.55) { return miss; }
    let whale = breach(t);
    let o = transpose(whale.basis) * (ro - whale.origin);
    let r = transpose(whale.basis) * rd;
    let inv = select(vec3f(-1), vec3f(1), r >= vec3f(0)) / max(abs(r), vec3f(0.00001));
    let lower = (vec3f(-21.7, -13.1, -12.0) - o) * inv;
    let upper = (vec3f(16.6, 8.0, 12.0) - o) * inv;
    let near = min(lower, upper);
    let back = max(lower, upper);
    let limit = min(far, min(min(back.x, back.y), back.z));
    var distance = max(max(0.0, near.x), max(near.y, near.z));
    let a = whale.beat;
    for (var i = 0; i < 102; i++) {
        if (distance > limit) { break; }
        let p = o + r * distance;
        let shape = cetacean(p, a);
        if (shape.x < 0.004 + 0.00018 * distance) {
            if (ro.y + rd.y * distance < 0.0) { return miss; }
            let e = vec2f(0.022 + 0.00029 * distance, 0.0);
            let grad = vec3f(cetacean(p + e.xyy, a).x - cetacean(p - e.xyy, a).x,
                             cetacean(p + e.yxy, a).x - cetacean(p - e.yxy, a).x,
                             cetacean(p + e.yyx, a).x - cetacean(p - e.yyx, a).x);
            let n = normalize(whale.basis * grad);
            return vec4f(marineLight(p, n, rd, shape, whale), distance);
        }
        distance += max(0.009, shape.x * 0.686);
    }
    return miss;
}

// An outward sheet breaks into lobes under gravity. Integrate along the
// view ray between the near and far sides of its swept bounds. The back
// spray is occluded by both the animal and the opposite shore.
fn plume(ro: vec3f, rd: vec3f, limit: f32, event: vec4f, t: f32, reflected: bool,
         background: vec3f) -> vec3f {
    let a = t - event.z;
    let force = event.w;
    if (a <= 0.0 || a >= 3.4 * force) { return background; }
    let age = a / force;
    let slide = select(0.0, 4.4 * smoothstep(0.0, 1.07, a), event.z > 9.3 && event.z < 10.1);
    let o = ro - vec3f(event.x - slide, 0.0, event.y);
    let extent = force * (8.0 + 5.8 * age);
    let axis = vec3f(1, 0.74, 1);
    let closest = -dot(o * axis, rd * axis) / dot(rd * axis, rd * axis);
    let separation = length((o + closest * rd) * axis);
    if (closest + extent < 0.0 || closest - extent > limit ||
        separation > extent || (ro.y > 15.0 && rd.y > 0.0)) { return background; }
    let start = max(0.0, closest - extent);
    let end = min(limit, closest + extent);
    let count = select(21, 10, reflected);
    let stride = (end - start) / f32(count);
    let span = max(0.0, 3.35 - age);
    let rise = min(1.0, age * 4.8);
    let opacity = smoothstep(0.0, 1.15, span) * rise;
    var glow = vec3f(0);
    var tau = 1.0;
    for (var k = 0; k < count; k++) {
        let d = start + stride * (0.5 + f32(k));
        let p = (o + d * rd) / force;
        let h = p.y;
        if (h < 0.0 || h > 4.72 * age * span + 1.68) { continue; }
        let radius = length(p.xz);
        let rim = (1.92 + 1.48 * age + h * 0.478) * rise;
        let wash = abs(radius - rim);
        if (wash > 4.25 + 2.98 * age) { continue; }
        let radial = p.xz / max(radius, 0.19);
        let jets = polarNoise(9.7 * radial + event.xy);
        let spines = polarNoise(28.1 * radial + 0.077 * h);
        let speed = 5.29 + 7.72 * jets + 2.81 * spines;
        let crest = age * (speed - 4.45 * age) - 0.96 * sin(radius * 1.74 + age * 4.7);
        let curl = age * (10.4 - 4.13 * age);
        let q = p.xz * 0.38 + h * vec2f(0.11, 0.24) - radial * (0.31 * h + 1.61 * age);
        let vapor = polarNoise(q) * 0.79 + 0.41 * polarNoise(2.82 * q - 0.35 * curl);
        let wall = radius - rim + 1.6 * (vapor - 0.5);
        let plumeWidth = 0.31 + age * 0.59 + 0.063 * h;
        let plate = exp(-wall * wall / plumeWidth) * smoothstep(-1.85, 1.6, crest - h);
        let fine = vec2f(1.0, 0.33) * vec2f(radial.x * 139.0 + radial.y * 147.0,
                                            5.5 * (h - curl));
        let throat = 0.08 + 2.12 * pow(polarNoise(fine), 3.51);
        let fog = exp(-0.15 * wall * wall / (0.41 + age)) * smoothstep(0.27, 0.83, vapor)
            * smoothstep(-0.76, 2.6, 0.65 * crest + 2.4 - h);
        let flecks = motes((q + h * vec2f(0.08, 0.21)) * 29.27 + vec2f(0.0, 4.83 * curl));
        let dust = smoothstep(-2.2, 0.0, crest + 0.68 - h) * exp(-0.21 * wall * wall) * smoothstep(0.13, 0.84, vapor);
        let density = 0.83 * plate * throat + fog * 0.29 + dust * 2.2 * flecks;
        let alpha = 1.0 - exp(-opacity * stride * density);
        let beams = 0.18 + 0.84 * vapor * vapor + 0.64 * spines * jets;
        let foam = mix(vec3f(0.039, 0.41, 0.69), vec3f(0.61, 0.92, 1.31),
            smoothstep(0.19, 3.4, h));
        glow += tau * alpha * foam * (beams + 1.64 * min(1.0, flecks));
        tau *= 1.0 - alpha;
        if (tau < 0.018) { break; }
    }
    return background * tau + glow;
}

const burst = vec4f(-11.45, -51.6, 5.64, 0.93);
const fluke = vec4f(-15.27, -54.7, 7.21, 0.66);
const landing = vec4f(19.65, -38.59, 9.59, 1.05);
const dive = vec4f(12.65, -41.0, 9.91, 0.93);
// The far tip cuts the surface before the muzzle. The near tip folds
// alongside the torso and strikes a second later, closer to the camera.
const skim = vec4f(2.51, -54.71, 9.26, 0.39);
const slap = vec4f(11.79, -33.13, 10.245, 0.54);

fn surfaceSpray(o: vec3f, ray: vec3f, limit: f32, t: f32, reflected: bool, bg: vec3f) -> vec3f {
    if (t < 5.64 || t > 13.2) { return bg; }
    var color = plume(o, ray, limit, skim, t, reflected, bg);
    color = plume(o, ray, limit, fluke, t, reflected, color);
    color = plume(o, ray, limit, burst, t, reflected, color);
    color = plume(o, ray, limit, dive, t, reflected, color);
    color = plume(o, ray, limit, landing, t, reflected, color);
    return plume(o, ray, limit, slap, t, reflected, color);
}

// Droplets inherit the previous pose, shed momentum and fall away. Each
// stratum is attached to the body at its own release time.
fn slipstream(o: vec3f, rd: vec3f, limit: f32, t: f32) -> vec3f {
    if (t < 5.68 || t > 11.6) { return vec3f(0); }
    var scatter = 0.0;
    for (var k = 0; k < 7; k++) {
        let age = 0.093 + 0.168 * f32(k);
        let past = breach(t - age);
        let fall = (5.12 - 0.38 * age) * age;
        let drift = vec3f(2.84, -2.73 * past.beat - fall, 0.68);
        let centre = past.origin + age * drift;
        let local = transpose(past.basis) * (o - centre);
        let ray = transpose(past.basis) * rd;
        if (abs(ray.z) < 0.078) { continue; }
        let offset = sin(17.52 * f32(k)) * 1.41;
        let distance = (offset - local.z) / ray.z;
        if (distance <= 0.0 || distance > limit || o.y + distance * rd.y < 0.0) { continue; }
        let p = local + distance * ray;
        if (p.x < -21.4 || p.x > 16.71) { continue; }
        let spineY = spine(max(-16.7, p.x), past.beat);
        let f = max(0.0, (p.x - 5.3) / 11.1);
        let spread = bodyRadius(p.x);
        let keel = spread * sqrt(max(0.0, 1.0 - f * f));
        let trail = p.y - spineY + keel;
        let noise = polarNoise(vec2f(p.x * 2.29, 1.61 * trail + 15.0 * age));
        let density = exp(-abs(trail + (noise - 0.38) * 1.6) * 0.93);
        let drops = motes(vec2f(5.62 * p.x, 3.31 * trail) + 77.0 * age);
        let streaks = pow(polarNoise(vec2f(p.x * 17.9, trail * 0.76 + 4.77 * age)), 7.4);
        let fading = 1.0 - smoothstep(7.43, 10.02, t);
        scatter += density * (0.18 * streaks + drops * 0.97) * (0.71 + fading);
    }
    return scatter * vec3f(0.55, 0.92, 1.31);
}

// Foam starts along the actual waterline of the moving skin. March a
// narrow layer above the water, clipped to the nearest visible surface.
// The wider spray follows later and outlives the contact that caused it.
fn whiteWater(ro: vec3f, rd: vec3f, limit: f32, t: f32, bg: vec3f) -> vec3f {
    if (t <= 9.17 || t >= 11.32 || rd.y >= -0.0001) { return bg; }
    let start = max(0.0, (0.96 - ro.y) / rd.y);
    if (start >= limit) { return bg; }
    let whale = breach(t);
    let stride = (limit - start) / 13.0;
    let fall = smoothstep(9.17, 9.245, t) * (1.0 - smoothstep(10.89, 11.32, t));
    var strength = 0.0;
    var crest = 0.0;
    for (var k = 0; k <= 13; k++) {
        let d = limit - f32(k) * stride;
        let p = ro + rd * d;
        let q = transpose(whale.basis) * (p - whale.origin);
        if (q.x < -22.0 || q.x > 17.4 || abs(q.z) > 12.98 || abs(q.y) > 13.8) { continue; }
        let field = cetacean(q, whale.beat);
        let gap = max(0.0, field.x);
        if (gap > 1.46) { continue; }
        let driftFoam = vec2f(2.6, -1.7) * (t - 9.17);
        let noise = polarNoise(p.xz * 4.85 + driftFoam);
        let churn = polarNoise(p.xz * 17.3 - driftFoam * 2.71 + p.y * 1.8);
        let breaker = polarNoise(p.xz * 0.88 - driftFoam);
        let run = 0.065 + 0.23 * noise + 0.18 * churn + 0.11 * breaker;
        let bow = 0.084 + 0.29 * noise + 0.14 * churn + 0.36 * breaker;
        let ribbon = abs(gap - 0.19 * p.y);
        let reach = exp(-1.36 * ribbon / run);
        let coat = smoothstep(-0.10, 0.20, reach * bow - p.y) * smoothstep(0.03, 0.45, reach);
        let fizz = exp(-1.31 * abs(ribbon - run) / run) * exp(-6.19 * p.y);
        let foam = (coat + fizz * 0.65) * (0.19 + churn * 0.70 + breaker * 0.35);
        strength = max(strength, foam);
        crest = max(crest, reach * (1.0 - smoothstep(0.0, 0.94, p.y)));
    }
    let spray = vec3f(0.61, 0.93, 1.42) * strength * 1.92;
    return mix(bg, vec3f(0.023, 0.48, 0.61), crest * 0.62 * fall) + spray * fall;
}

// A travelling crest tilts the reflection ray. Turbulent foam and luminous
// plankton remain for a few seconds behind the leading wave.
fn swellFront(p: vec2f, event: vec4f, t: f32, noise: f32) -> vec4f {
    let dt = t - event.z;
    if (dt <= 0.0 || dt >= 7.43) { return vec4f(0); }
    let age = dt;
    let r = length(p - event.xy);
    let direction = (p - event.xy) / max(0.1, r);
    let front = r - age * 10.21 + 0.93 * noise;
    let band = exp(-abs(front + 1.25) * 0.22) * smoothstep(-2.1, 3.0, -front);
    let fade = smoothstep(0.0, 0.51, dt) * (1.0 - smoothstep(3.21, 7.43, age));
    let rings = sin(1.37 * front + 1.19 * noise) + 0.46 * sin(front * 3.26);
    let foam = smoothstep(0.16, 1.04, rings) * band;
    let caustic = exp(-r * r / 102.0) * (1.0 - smoothstep(0.0, 4.6, age));
    let surge = (0.053 * band + 0.112 * caustic) * rings;
    return event.w * fade * vec4f(direction * surge, foam + 0.25 * caustic, caustic);
}

fn phosphor(p: vec2f, t: f32) -> vec4f {
    if (t <= 0.48 || t > 17.87) { return vec4f(0); }
    let drift = vec2f(0.18, 0.24) * t;
    let s = polarCloud(p * 0.74 + drift);
    var wave = swellFront(p, burst, t, s) + swellFront(p, landing, t, s);
    wave += 0.61 * swellFront(p, dive, t, s) + 0.42 * swellFront(p, fluke, t, s);
    wave += 0.68 * swellFront(p, skim, t, s) + 0.79 * swellFront(p, slap, t, s);
    let below = smoothstep(0.48, 3.83, t) * (1.0 - smoothstep(5.61, 6.54, t));
    let guide = p - burst.xy - (5.61 - t) * vec2f(1.78, 9.72);
    let track = dot(guide * vec2f(0.21, 0.084), guide * vec2f(0.21, 0.084));
    let pulse = below * exp(-track);
    if (wave.z == 0.0 && wave.w == 0.0 && pulse == 0.0) { return wave; }
    let cells = ridgeField(p * vec2f(2.63, 1.84) - drift * 1.28);
    let spark = motes(p * 6.18 + drift);
    let plankton = (0.42 + cells * cells + spark * 4.11) * (0.16 + 1.41 * s * s);
    return vec4f(wave.xy + pulse * vec2f(0.19, 0.041) * (cells - 0.43),
        (wave.z * 1.21 + 0.25 * pulse) * plankton, (wave.w + 1.5 * pulse) * plankton);
}

fn waterNormal(p: vec2f, phase: f32, d: f32) -> vec3f {
    let drift = vec2f(cos(phase), sin(phase));
    var v = vec2f(0.0);
    var u = p * vec2f(1.65, 3.36);
    var amp = vec2f(0.032, 0.068);
    for (var k = 0; k < 5; k++) {
        let q = u + drift * (2.1 + f32(k));
        v += amp * (vec2f(polarNoise(q), polarNoise(q + 48.51)) - 0.5);
        u *= 2.08;
        amp *= 0.61 * (1.0 - smoothstep(4.0, 47.0, d));
    }
    let swell = vec2f(0.016, 0.027) * (vec2f(polarNoise(p * 0.56 + drift), polarNoise(p * 0.72 - drift)) - 0.5);
    let wave = v * (0.046 + 1.41 * exp(-d * 0.083)) + swell * exp(-d * 0.022);
    return normalize(vec3f(wave.x, 1.0, wave.y));
}

fn inlet(p: vec3f, rd: vec3f, phase: f32, d: f32) -> vec3f {
    let t = phase * 2.864789;
    let wave = phosphor(p.xz, t);
    let n = normalize(waterNormal(p.xz, phase, d) + vec3f(wave.x, 0.0, wave.y));
    var r = reflect(rd, n);
    r.y = abs(r.y);
    let fresnel = 0.262 + 0.647 * pow(1.0 - clamp(dot(n, -rd), 0.0, 1.0), 4.3);
    let start = p + vec3f(0.0, 0.046, 0.0);
    let coast = traceCoast(start, r, 390.0, true);
    var sky = vec3f(0.0);
    if (coast < 390.0) {
        sky = coastLight(start + r * coast, r, coast + d, true) * 0.59;
    } else {
        sky = polarSky(r, phase, true);
    }
    sky = station(start, r, coast, phase, sky, true);
    let body = singer(start, r, coast, phase * 2.864789);
    if (body.w < coast) { sky = body.xyz; }
    sky = surfaceSpray(start, r, body.w, t, true, sky);
    let deep = vec3f(0.0002, 0.005, 0.019);
    return mix(deep, sky, fresnel * 0.92) + wave.z * vec3f(0.17, 0.84, 1.08)
        + wave.w * vec3f(0.009, 0.43, 0.55);
}

// A broken ice field. Each cell has room for a rotated piece with an eroded
// shoulder. Return both the height and an estimate for stepping past open water.
fn berg(p: vec2f, phase: f32) -> vec2f {
    let point = p + vec2f(2.41, 1.67) + vec2f(0.13, 0.1) * sin(phase);
    let tile = floor(point / 6.0);
    let id = vec2u(vec2i(tile));
    let r = latticeHash(id.x * 1597334677u + id.y + vec4u(1u, 32u, 271u, 413u));
    let offset = 6.0 * tile + 3.0 + (r.xy - 0.5) * 1.96;
    let q = point - offset;
    let a = r.z * 2.98;
    let axis = vec2f(cos(a), sin(a));
    let uv = vec2f(dot(q, axis), dot(q, vec2f(-axis.y, axis.x)));
    let local = abs(uv);
    let size = 0.14 + 1.59 * pow(r.w, 4.28);
    let reach = max(max(local.x, local.y * 1.18), 0.83 * (local.x + local.y));
    let edge = reach - size;
    if (edge > 0.77) { return vec2f(-1, min((edge - 0.51) * 0.51, 1.13)); }

    // Each floe carries a remnant of a compressed ridge. Three intersecting
    // planes, a terrace at the waterline and a rip define the silhouette.
    let crack = ridgeField(point * vec2f(2.4, 1.94)) - 0.44;
    let grain = ridgeField(uv * vec2f(11.13, 6.78) + tile) - 0.43;
    let jaw = uv.x + 0.41 * uv.y - (r.z - 0.5) * size;
    let cut = abs(jaw + 0.15 * crack) - 0.036;
    let upper = size * (0.117 + 0.18 * r.y) + 0.12 * uv.x + 0.22 * crack;
    let lip = min(upper, -1.87 * edge + 0.32 * crack);
    let slab = min(lip + 0.056 * grain, 3.7 * cut + 0.064 * grain);
    let ridge = min((0.23 + 0.42 * r.y) * size + 0.047 * grain,
                    min(0.13 * size - edge, 0.71 * size - 2.98 * abs(jaw + 0.41 * size)));
    let ledge = min(0.058 + 0.035 * grain, 0.21 - 1.19 * edge + 0.12 * crack);

    // Independent chips have tilted faces and a lower waterline.
    let chip = (uv - vec2f(0.68, 0.095) * size) * vec2f(1.62, 1.81);
    let fracture = floor(chip);
    let seed = polarNoise(fracture + tile * 12.47);
    let flake = abs(fract(chip) - 0.5 + 0.06 * crack);
    let diamond = max(max(flake.x, flake.y), 0.62 * (flake.x + flake.y));
    let shoulder = min((0.072 + 0.19 * seed + 0.13 * grain) * (0.57 + 0.54 * r.w),
        (0.26 + 0.18 * seed - diamond) * 2.19);
    let debris = min(shoulder, min(0.47 + crack * 0.12 - edge, seed - 0.63 + 0.19 * r.w));
    let bob = sin(phase * 3.0 + r.x * 24.0) * 0.023 + 0.039 * uv.y * sin(phase * 2.0 + 7.6 * r.z);
    let crown = max(slab, ridge) + bob;
    return vec2f(max(crown, max(ledge + 0.43 * bob, debris + bob * 0.26)), 0.0);
}

fn brashIce(ro: vec3f, rd: vec3f, phase: f32, limit: f32, background: vec3f) -> vec3f {
    if (rd.y > -0.003) { return background; }
    let maxTravel = min(95.0, limit);
    let water = -ro.y / rd.y;
    var travel = max(0.0, (1.42 - ro.y) / rd.y);
    var previous = travel;
    for (var k = 0; k < 68; k++) {
        if (travel > maxTravel) { break; }
        let p = ro + travel * rd;
        let info = berg(p.xz, phase);
        let gap = p.y - info.x;
        if (gap < 0.0) {
            for (var j = 0; j < 5; j++) {
                let b = 0.5 * (previous + travel);
                let shade = ro + b * rd;
                if (shade.y < berg(shade.xz, phase).x) { travel = b; } else { previous = b; }
            }
            let hit = ro + travel * rd;
            let e = vec2f(0.008 + travel * 0.0013, 0);
            let u = berg(hit.xz - e.xy, phase).x - berg(hit.xz + e.xy, phase).x;
            let v = berg(hit.xz - e.yx, phase).x - berg(hit.xz + e.yx, phase).x;
            let n = normalize(vec3f(u, 2.0 * e.x, v));
            let sky = 0.138 + n.y * 0.39;
            let frost = smoothstep(0.32, 0.89, n.y);
            let glint = pow(max(dot(n, normalize(glacierLight - rd)), 0.0), 20.0);
            let mineral = ridgeField(hit.xz * vec2f(39.2, 22.6) + hit.y * 19.0);
            let sapphire = vec3f(0.016, 0.36, 0.57) * (0.41 + 1.28 * mineral);
            let face = mix(sapphire, vec3f(0.61, 0.77, 0.94) * (0.61 + 0.81 * mineral), frost);
            let sun = max(dot(n,glacierLight), 0.0);
            let iceEdge = pow(clamp(1.0 - abs(dot(n, rd)), 0.0, 1.0), 3.1);
            let light = face * (sky + sun * 0.54) + glint * vec3f(0.93, 1, 1)
                + iceEdge * vec3f(0.043, 0.16, 0.25);
            let contact = 0.55 + 0.45 * smoothstep(0.0, 0.12, hit.y);
            rsDepth = min(travel, rsDepth);
            return mix(light * contact, background, smoothstep(62.0, 95.0, travel));
        }
        previous = travel;
        travel += max(0.044 + 0.005 * travel, max(info.y, gap * 0.23));
    }
    // A soft cool line where the underside meets the water.
    if (water < 86.0 && water <= limit) {
        let v = berg((ro + rd * water).xz, phase);
        let shadow = smoothstep(-0.42, 0.011, v.x);
        let froth = smoothstep(-0.096, -0.02, v.x) * (1.0 - smoothstep(-0.05, 0.003, v.x));
        let foam = polarNoise((ro + rd * water).xz * 81.7);
        return mix(background, vec3f(0.003, 0.057, 0.091), shadow)
            + vec3f(0.24, 0.56, 0.7) * froth * foam * foam;
    }
    return background;
}

// Sample two turbulent inversion layers along the view ray. The last sample
// fades at the hit point so the fog stays on the far side of the near crags.
fn inversion(ro: vec3f, rd: vec3f, limit: f32, phase: f32, background: vec3f) -> vec3f {
    if (limit < 24.0 || rd.y > 0.53 || rd.y < -0.07) { return background; }
    var mass = 0.0;
    let wind = 0.44 * vec2f(sin(phase), cos(phase));
    for (var k = 0; k < 15; k++) {
        let f = f32(k);
        let distance = 24.0 + f * (6.0 + f * 0.76);
        if (distance > limit) { break; }
        let p = ro + distance * rd;
        if (p.y > 34.0 || p.y < 0.0) { continue; }
        let q = p.xz * vec2f(0.093, 0.081) + wind;
        let swell = polarNoise(q * 0.62);
        let low = (p.y - 5.3 - 4.1 * swell) / 2.9;
        let high = (p.y - 16.3 - 8.6 * swell) / 3.8;
        let belt = exp(-low * low) + 1.15 * exp(-high * high);
        let seaSmoke = 1.16 * exp(-0.68 * p.y);
        let wisp = polarCloud(q * 1.718 + p.y * vec2f(0.074, 0.181) + 0.74 * swell);
        let density = smoothstep(0.475, 0.85, wisp) * (1.0 - smoothstep(0.126, 0.31, rd.y));
        let edge = smoothstep(0.0, 5.0 + f, limit - distance);
        mass += (belt + seaSmoke) * density * edge * (0.156 + 0.021 * f);
    }
    let haze = mix(vec3f(0.242, 0.39, 0.63), vec3f(0.47, 0.65, 0.92), smoothstep(25.0, 180.0, limit));
    return mix(haze, background, exp(-mass));
}

fn world(ro: vec3f, rd: vec3f, t: f32, frag: vec2f) -> vec3f {
    let phase = fract(t / 18.0) * 6.283185307;
    var far = 390.0;
    if (rd.y < -0.0001) { far = clamp(-ro.y / rd.y, 0.0, far); }
    let coast = traceCoast(ro, rd, far, false);
    var color = vec3f(0.0);
    if (coast < far) {
        color = coastLight(ro + rd * coast, rd, coast, false);
    } else if (far < 390.0) {
        color = inlet(ro + rd * far, rd, phase, far);
    } else {
        color = polarSky(rd, phase, false);
    }
    color = inversion(ro, rd, coast, phase, color);
    rsDepth = coast;
    color = station(ro, rd, coast, phase, color, false);
    let body = singer(ro, rd, rsDepth, t);
    if (body.w < rsDepth) { color = body.xyz; }
    rsDepth = body.w;
    color = brashIce(ro, rd, phase, body.w, color);
    color = whiteWater(ro, rd, rsDepth, t, color);
    color = surfaceSpray(ro, rd, rsDepth, t, false, color);
    color += slipstream(ro, rd, rsDepth, t);
    return clamp(pow(1.0 - exp(-color * vec3f(0.94, 1.04, 1.18)), vec3f(0.51)), vec3f(0.0), vec3f(1.0));
}
