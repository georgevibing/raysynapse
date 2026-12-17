// Blue Meridian. Y points up. All lighting and water reflection use linear RGB.
const plateau = vec3f(-25.5, 2.35, -40.5);
const glacierLight = vec3f(-0.38, 0.421, -0.824);
const polarGlow = vec3f(0.038, 0.96, 1.08);
const meridianTwist = mat2x2f(0.8, 0.6, -0.6, 0.8);

fn latticeHash(key: vec4u) -> vec4f {
    var h = key * 747796405u + 2891336453u;
    h = (h ^ (h >> vec4u(16u))) * 277803737u;
    return vec4f(h ^ (h >> vec4u(16u))) * (1.0 / 4294967296.0);
}

fn polarNoise(p: vec2f) -> f32 {
    let ij = vec2u(vec2i(floor(p)));
    let corners = latticeHash(ij.x * 1597334677u + ij.y +
        vec4u(0u, 1597334677u, 1u, 1597334678u));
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
    let center = normalize(vec3f(0.789, 0.352, -1)) * 4.04;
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
        let flow = 0.034 * sin(phase + k);
        let fold = exp(-430.0 * pow(abs(q.y - 0.378 - 0.043 * k - 0.025 * sin(phase)), 2.0));
        let arc = q.x + 0.164 * fold - k * 0.12;
        let u = vec2f(q.x + flow + 0.045 * q.y, 17.4 + k * 4.25 + 0.09 * cos(phase + k));
        let detail = polarNoise(u * vec2f(76, 1)) - 0.5;
        let fine = polarNoise(u * vec2f(264, 1)) - 0.5;
        let h = q.y - 0.24 - k * 0.124 + 0.429 * arc + 0.049 * (polarNoise(u * vec2f(7, 1)) - 0.5) + detail * 0.008;
        let rays = 0.65 + 0.49 * detail + fine * 0.47;
        let sharp = smoothstep(-0.006, 0.015, h) * exp(-max(0.0, h) * 25.0);
        let soft = exp(-abs(h) * 18.0);
        let curtain = smoothstep(-0.012, 0.026, h) * exp(-max(h, 0.0) * 11.0);
        let color = mix(polarGlow, vec3f(0.069, 0.15, 0.76), smoothstep(0.006, 0.22, h));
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
    let emission = aurora(q, phase) * 1.61;
    return air + (flare + vec3f(0.24, 0.32, 0.41)) * exp(-y * 16.0) +
        (body + emission) * smoothstep(0.02, 0.17, y);
}

// Tilt faults towards the channel. The wrinkled rock map is shared by the
// primary ray, the light probe and the reflection ray.
fn ridgeField(p: vec2f) -> f32 {
    var a = 0.66;
    var n = 0.0;
    var q = p;
    for (var k = 0; k < 5; k++) {
        let rib = 1.0 - abs(polarNoise(q) * 2.0 - 1.0);
        n += a * rib * rib;
        a *= 0.51;
        q = meridianTwist * q * 2.17 + vec2f(3.21, 7.72);
    }
    return n;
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

    let iceFront = d - 152.0 - x * 0.71 + 12.0 * blocks + 11.6 * faults;
    let height = 8.6 + 5.0 * blocks + 3.2 * faults - 0.118 * x + 1.75 * sin(0.16 * x);
    let glacier = min(iceFront * 1.48 + 1.51 * talus, height) + 0.39 * talus;
    let range = max(d - 175.0, -d - 83.0);
    let interior = min(range * 0.46, 42.0) + faults * 5.8 + blocks * 20.8;
    let base = max(max(shelf, ridge), max(glacier, interior));
    let pad = abs(p - plateau.xz) - vec2f(5.41, 2.06);
    let edge = length(max(pad, vec2f(0.0)));
    let bench = plateau.y - 0.67 * edge;
    let apron = max(base, bench + (0.89 * faults + 0.64 * talus) * min(edge, 1.0));
    return mix(bench, apron, smoothstep(0.02, 2.88, edge));
}

fn traceCoast(ro: vec3f, rd: vec3f, far: f32, reflected: bool) -> f32 {
    let budget = select(114, 75, reflected);
    let epsilon = select(0.00055, 0.0015, reflected);
    var t = 0.064;
    var previous = 0.0;
    for (var i = 0; i < budget; i++) {
        let p = ro + rd * t;
        if ((p.y > 77.0 && rd.y >= 0.0) || t >= far) { return far; }
        let h = p.y - seaBed(p.xz);
        if (h < max(t * epsilon, 0.0015)) {
            var b = t;
            for (var j = 0; j < 5; j++) {
                let m = (previous + b) * 0.5;
                let v = ro + rd * m;
                if (v.y <= seaBed(v.xz)) { b = m; } else { previous = m; }
            }
            return b;
        }
        let open = max(0.0, min(min(p.x + 5.7 + max(-p.z, 0.0) * 0.148, 18.0 - p.x),
            min(116.0 + p.z, 25.0 - p.z)));
        previous = t;
        // Widen the final steps to reach the far ridge on grazing rays.
        let correction = max(0.0, f32(i) / f32(budget) - 0.58);
        let floorStep = (0.102 + t * 0.0038) * (1.0 + 300.0 * correction * correction);
        t += max(max(floorStep, h * 0.34), open * 0.71);
    }
    return far;
}

fn snowNormal(p: vec2f, e: f32) -> vec3f {
    let off = vec2f(e, 0.0);
    let x = seaBed(p - off.xy) - seaBed(p + off.xy);
    let z = seaBed(p - off.yx) - seaBed(p + off.yx);
    return normalize(vec3f(x, e * 2.0, z));
}

fn coastLight(p: vec3f, rd: vec3f, distance: f32, reflected: bool) -> vec3f {
    let n = snowNormal(p.xz, 0.007 + distance * 0.00152);
    let q = p.xz + p.y * vec2f(0.21, 0.427);
    let striations = polarCloud(q * vec2f(2.7, 0.84) + 0.5 * polarNoise(q * 0.54));
    let cracks = ridgeField(q * 4.7);
    let dust = striations * 0.68 + 0.32 * cracks;
    let high = smoothstep(0.0, 29.0, p.y);
    let coverage = n.y + 0.189 * high + 0.34 * (dust - 0.5) + 0.39 * (polarNoise(q * 0.19) - 0.5);
    let snow = smoothstep(0.693, 0.867, coverage) * smoothstep(0.03, 0.22, p.y);
    let glacier = smoothstep(107.0, 122.0, -p.z - p.x * 0.71) * (1.0 - smoothstep(16.0, 20.0, p.y));
    let rock = vec3f(0.041, 0.061, 0.091) * (0.092 + dust * dust * 3.2);
    let edge = pow(max(0.0, 1.0 - abs(dot(n, rd))), 4.0);
    let cleft = polarCloud(vec2f(1.6 * p.x, 0.096 * p.y) + 0.28 * striations);
    let frost = vec3f(0.36, 0.82, 0.99) * (0.18 + cleft * cleft * 3.83) * (0.47 + dust);
    let inner = mix(rock, frost, glacier);
    let albedo = mix(inner, vec3f(0.68, 0.83, 1.0) * (0.39 + 0.83 * dust), snow);

    var visibility = select(1.0, 0.19, reflected);
    if (!reflected) {
        var ds = 0.18 + distance * 0.004;
        for (var i = 0; i < 10; i++) {
            let position = p + glacierLight * ds;
            let h = position.y - seaBed(position.xz);
            visibility = min(visibility, clamp(5.5 * h / ds, 0.0, 1.0));
            ds *= 1.66;
        }
    }
    let sky = vec3f(0.097, 0.204, 0.431) * (0.18 + 0.8 * n.y + 0.36 * high + 0.26 * dust);
    let moon = max(0.0, dot(normalize(vec3f(0.62, 0.37, -1.0)), n));
    let direct = vec3f(1.15, 1.17, 1.26) * max(0.0, dot(glacierLight, n)) * visibility +
        vec3f(0.63, 0.77, 1.0) * moon * (0.117 + 0.63 * high);
    let roughness = mix(68.0, 17.0, snow);
    let spec = pow(max(0.0, dot(n, normalize(glacierLight - rd))), roughness);
    let rim = vec3f(0.052, 0.098, 0.163) * edge * (0.13 + cracks * cracks);
    let iceGlow = vec3f(0.054, 0.45, 0.71) * glacier * cleft * cleft;
    let radiance = (sky + direct) * albedo + spec * visibility * vec3f(0.44, 0.52, 0.71) + rim + iceGlow;
    let haze = vec3f(0.113, 0.225, 0.418);
    let fog = 1.0 - exp(-distance * (0.00091 + 0.0022 * exp(-p.y * 0.41)));
    return mix(radiance, haze, fog);
}

// Observation station. The bench in seaBed is the bearing surface for both
// buildings, the radome and the landing beacons.
fn station(ro: vec3f, rd: vec3f, d: f32, phase: f32, background: vec3f) -> vec3f {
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
            let paint = vec3f(0.038, 0.073, 0.134) * (0.51 + 0.49 * slats);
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
        let rim = pow(max(0.0, 1.0 - abs(dot(n, rd))), 2.8);
        color = vec3f(0.34, 0.48, 0.67) * (0.31 + 0.23 * n.y + rim + max(dot(n, glacierLight), 0.0));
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
    return color;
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
    let n = waterNormal(p.xz, phase, d);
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
    sky = station(start, r, coast, phase, sky);
    let deep = vec3f(0.0002, 0.005, 0.019);
    return mix(deep, sky, fresnel * 0.92);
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
    let local = abs(vec2f(dot(q, axis), dot(q, vec2f(-axis.y, axis.x))));
    let size = 0.16 + 1.49 * pow(r.w, 4.7);
    let reach = max(max(local.x, local.y * 1.33), 0.89 * (local.x + local.y));
    let edge = reach - size;
    if (edge > 0.31) { return vec2f(-1, min(edge * 0.6, 1.3)); }
    let crack = ridgeField(point * vec2f(2.4, 1.94)) - 0.44;
    let top = size * (0.11 + 0.16 * r.y + 0.173 * crack + 0.044 * sin(q.x * 4.7));
    let bob = sin(phase * 3.0 + r.x * 24.0) * 0.023;
    return vec2f(min(-edge * 1.52 + 0.61 * crack, top) + bob, 0);
}

fn brashIce(ro: vec3f, rd: vec3f, phase: f32, limit: f32, background: vec3f) -> vec3f {
    if (rd.y > -0.003) { return background; }
    let maxTravel = min(95.0, limit);
    let water = -ro.y / rd.y;
    var travel = max(0.0, (0.83 - ro.y) / rd.y);
    var previous = travel;
    for (var k = 0; k < 49; k++) {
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
            let face = mix(vec3f(0.066, 0.16, 0.375), vec3f(0.53, 0.74, 0.93), frost);
            let sun = max(dot(n,glacierLight), 0.0);
            let light = face * (sky + sun * 0.54) + glint * vec3f(0.93, 1, 1);
            let contact = 0.55 + 0.45 * smoothstep(0.0, 0.12, hit.y);
            return mix(light * contact, background, smoothstep(62.0, 95.0, travel));
        }
        previous = travel;
        travel += max(0.044 + 0.005 * travel, max(info.y, gap * 0.23));
    }
    // A soft cool line where the underside meets the water.
    if (water < 86.0 && water <= limit) {
        let v = berg((ro + rd * water).xz, phase);
        let shadow = smoothstep(-0.49, 0.15, v.x);
        return mix(background, vec3f(0.003, 0.031, 0.065), shadow);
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
    color = station(ro, rd, coast, phase, color);
    color = brashIce(ro, rd, phase, coast, color);
    return clamp(pow(1.0 - exp(-color), vec3f(0.489)), vec3f(0.0), vec3f(1.0));
}
