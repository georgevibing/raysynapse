# A small light simulator on the GPU, for one question: what can correct probe light, and how cheaply?
#
# Exact light comes from a path tracer over boxes and balls. Probe light follows the renderer's shaders
# (diffuse.slang, diffuse-grid.slang): four nested boxes of 16x8x16 probes, 256 fixed rays each with a
# stored plane, first-order harmonics, the nonlinear bend, and light points at one place per 4x4 pixels.
# Everything is diffuse. Light is irradiance over pi, before the surface's own colour.
import math, torch
from dataclasses import dataclass, field

D = 'cuda'
torch.cuda.set_per_process_memory_fraction(.42)  # Never spill into the PC's own memory
PI = math.pi
F = torch.float32


def t(x): return torch.as_tensor(x, dtype=F, device=D)
def dot(a, b): return (a * b).sum(-1)
def norm(a): return a / a.norm(dim=-1, keepdim=True).clamp_min(1e-9)
def lum(c): return c[..., 0] * .2126 + c[..., 1] * .7152 + c[..., 2] * .0722


@dataclass
class Scene:
    # Boxes: centre, half size, turn about +Y. Balls: centre, radius. Colours and emission per part.
    centre: torch.Tensor
    half: torch.Tensor
    turn: torch.Tensor
    colour: torch.Tensor
    glow: torch.Tensor          # Radiance, zero for most
    balls: torch.Tensor         # n x 4
    ball_colour: torch.Tensor
    lamps: list                 # (box index, axis, sign): faces that shine
    sky: torch.Tensor           # 4 x 3: mean radiance and three slopes of irradiance over pi
    sun: torch.Tensor           # Direction to the sun
    power: torch.Tensor         # Sun irradiance
    views: list = field(default_factory=list)  # (eye, target, vertical field of view in degrees)
    name: str = ''

    def __post_init__(self):
        c, s = torch.cos(self.turn), torch.sin(self.turn)
        z = torch.zeros_like(c)
        # Rows are the box axes in the world.
        self.axes = torch.stack([torch.stack([c, z, -s], -1), torch.stack([z, z + 1, z], -1), torch.stack([s, z, c], -1)], 1)


def boxes_scene(boxes, balls=(), lamps=(), sky=None, sun=None, power=None, views=(), name=''):
    # boxes: (centre, size, degrees, colour, glow)
    return Scene(t([b[0] for b in boxes]), t([b[1] for b in boxes]) / 2, t([math.radians(b[2]) for b in boxes]),
                 t([b[3] for b in boxes]), t([b[4] for b in boxes]),
                 t([(*b[0], b[1]) for b in balls]).reshape(-1, 4), t([b[2] for b in balls]).reshape(-1, 3), list(lamps),
                 t(sky if sky is not None else [[0] * 3] * 4), norm(t(sun if sun is not None else [0, 1, 0])),
                 t(power if power is not None else [0, 0, 0]), list(views), name)


def sky_light(sc, d):
    # Radiance whose irradiance over pi is mean + slopes.n: the cosine lobe keeps 2/3 of a slope.
    return (sc.sky[0] + (d @ sc.sky[1:]) * 1.5).clamp_min(0)


CHUNK = 1 << 19


@torch.no_grad()
def trace(sc, o, d, far=None, any_hit=False, normals=True):
    # Nearest hit. Returns distance (1e5 for none), part, normal facing the ray's origin, and back.
    if len(o) > CHUNK:
        parts = [trace(sc, o[i:i + CHUNK], d[i:i + CHUNK], None if far is None else far[i:i + CHUNK], any_hit, normals) for i in range(0, len(o), CHUNK)]
        return tuple(None if p[0] is None else torch.cat(p) for p in zip(*parts))
    n = len(o)
    nb = len(sc.centre)
    oc = o[:, None] - sc.centre[None]                                   # r x b x 3
    lo = torch.einsum('rbk,bak->rba', oc, sc.axes)
    ld = torch.einsum('rk,bak->rba', d, sc.axes)
    inv = 1 / torch.where(ld.abs() < 1e-9, torch.full_like(ld, 1e-9), ld)
    a, b = (-sc.half - lo) * inv, (sc.half - lo) * inv
    enter, leave = torch.minimum(a, b), torch.maximum(a, b)
    t0, k0 = enter.max(-1)
    t1, k1 = leave.min(-1)
    ok = (t1 > t0) & (t1 > 1e-5)
    inside = t0 <= 1e-5
    dist = torch.where(ok, torch.where(inside, t1, t0), torch.full_like(t0, 1e5))
    if len(sc.balls):
        bc = o[:, None] - sc.balls[None, :, :3]
        bb = torch.einsum('rbk,rk->rb', bc, d)
        disc = bb * bb - (bc * bc).sum(-1) + sc.balls[None, :, 3] ** 2
        root = disc.clamp_min(0).sqrt()
        s0, s1 = -bb - root, -bb + root
        bin_ = s0 <= 1e-5
        sd = torch.where((disc > 0) & (s1 > 1e-5), torch.where(bin_, s1, s0), torch.full_like(s0, 1e5))
        dist = torch.cat([dist, sd], 1)
    best, part = dist.min(1)
    if far is not None:
        miss = best >= far
        best = torch.where(miss, torch.full_like(best, 1e5), best)
    part = torch.where(best >= 1e5, torch.full_like(part, -1), part)
    if not normals:
        return best, part, None, None
    r = torch.arange(n, device=D)
    pb = part.clamp(0, nb - 1)
    is_in = inside[r, pb]
    k = torch.where(is_in, k1[r, pb], k0[r, pb])
    sign = -torch.sign(ld[r, pb, k]) * torch.where(is_in, -1., 1.)
    nrm = sc.axes[pb, k] * sign[:, None]                                 # Outward
    back = is_in
    if len(sc.balls):
        ball = part >= nb
        q = (part - nb).clamp_min(0)
        bn = norm(o + d * best[:, None] - sc.balls[q, :3])
        nrm = torch.where(ball[:, None], bn, nrm)
        back = torch.where(ball, bin_[r, q], back)
    return best, part, nrm, back & (part >= 0)


def part_colour(sc, part):
    return torch.cat([sc.colour, sc.ball_colour])[part.clamp_min(0)] * (part >= 0)[:, None]


def part_glow(sc, part, n=None):
    g = torch.cat([sc.glow, torch.zeros_like(sc.ball_colour)])[part.clamp_min(0)] * (part >= 0)[:, None]
    return g


def lamp_sample(sc, lamp, p, xi):
    # A point on a shining face: direction, distance, radiance, solid angle of the face from there.
    i, k, sign = lamp
    u, v = (k + 1) % 3, (k + 2) % 3
    h, ax = sc.half[i], sc.axes[i]
    at = sc.centre[i] + sign * ax[k] * h[k] + ax[u] * (h[u] * (2 * xi[..., 0:1] - 1)) + ax[v] * (h[v] * (2 * xi[..., 1:2] - 1))
    delta = at - p
    d2 = dot(delta, delta).clamp_min(1e-9)
    r = d2.sqrt()
    d = delta / r[..., None]
    front = ((p - sc.centre[i]) @ ax[k]) * sign - h[k]                    # Height above the face
    area = 4 * h[u] * h[v]
    solid = area * front.clamp_min(0) / (d2 * r)
    return d, r - 3e-4, sc.glow[i] * (front > 0)[..., None], solid


def lamps_direct(sc, p, n, xi):
    # Unbiased light of the lamps over pi, one shadow ray to each. The area estimate can be large close
    # to a lamp, and the mean is exact.
    out = torch.zeros_like(p)
    for j, lamp in enumerate(sc.lamps):
        d, r, glow, solid = lamp_sample(sc, lamp, p, (xi + j * t([.7548776662, .5698402910])) % 1)
        c = dot(n, d).clamp_min(0) * solid / PI
        want = c > 0
        if want.any():
            _, part, _, _ = trace(sc, p[want], d[want], r[want], normals=False)
            c[want] *= ((part == -1) | (part == lamp[0])).to(F)
        out += glow * c[:, None]
    return out


def sun_direct(sc, p, n):
    c = dot(n, sc.sun.expand_as(n)).clamp_min(0) / PI
    if not (sc.power > 0).any():
        return torch.zeros_like(p)
    want = c > 0
    if want.any():
        _, part, _, _ = trace(sc, p[want], sc.sun.expand_as(p)[want], normals=False)
        c[want] *= (part == -1).to(F)
    return sc.power * c[:, None]


def around(n, xi):
    # Cosine-weighted direction.
    a = torch.where((n[:, 1:2].abs() < .9), t([[0, 1, 0]]), t([[1, 0, 0]])).expand_as(n)
    x = norm(torch.linalg.cross(n, a))
    y = torch.linalg.cross(n, x)
    r, f = xi[:, 0].sqrt(), 2 * PI * xi[:, 1]
    return x * (r * torch.cos(f))[:, None] + y * (r * torch.sin(f))[:, None] + n * (1 - xi[:, 0]).clamp_min(0).sqrt()[:, None]


@torch.no_grad()
def exact(sc, p, n, samples, bounces=10, seed=1, split=False):
    # Soft light at each place: all but the sun's own. Shining faces count through lamps_direct alone.
    g = torch.Generator(D).manual_seed(seed)
    m = len(p)
    total, direct = torch.zeros(m, 3, device=D), torch.zeros(m, 3, device=D)
    per = max(1, min(samples, 6_000_000 // m))
    done = 0
    while done < samples:
        k = min(per, samples - done)
        o, nn = p.repeat(k, 1) + n.repeat(k, 1) * 1e-3, n.repeat(k, 1)
        who = torch.arange(m, device=D).repeat(k)
        carry = torch.ones_like(o)
        first = lamps_direct(sc, o, nn, torch.rand(len(o), 2, device=D, generator=g))
        direct.index_add_(0, who, first)
        for b in range(bounces):
            d = around(nn, torch.rand(len(o), 2, device=D, generator=g))
            r, part, hn, back = trace(sc, o, d)
            miss = part < 0
            if miss.any():
                total.index_add_(0, who[miss], carry[miss] * sky_light(sc, d[miss]))
            keep = ~miss & ~back
            if not keep.any():
                break
            o, nn, who = o[keep] + d[keep] * r[keep][:, None] + hn[keep] * 1e-3, hn[keep], who[keep]
            carry = carry[keep] * part_colour(sc, part[keep])
            light = lamps_direct(sc, o, nn, torch.rand(len(o), 2, device=D, generator=g)) + sun_direct(sc, o, nn)
            total.index_add_(0, who, carry * light)
            if b > 2:  # Roulette
                q = carry.amax(-1).clamp(.05, .95)
                live = torch.rand(len(q), device=D, generator=g) < q
                o, nn, who, carry = o[live], nn[live], who[live], carry[live] / q[live][:, None]
                if not len(o):
                    break
        done += k
    if split:
        return total / samples, direct / samples
    return (total + direct) / samples


# ---- Probe light, as in the shaders ----------------------------------------------------------------
SIZE = (16, 8, 16)
SHIFT = (.37, .31, .43)
SPACING = .75


def octahedron(uv):
    e = uv * 2 - 1
    z = 1 - e.abs().sum(-1)
    s = torch.where(e >= 0, 1., -1.)
    xy = torch.where((z < 0)[..., None], (1 - e.abs().flip(-1)) * s, e)
    return norm(torch.cat([xy, z[..., None]], -1))


def octahedral(d):
    d = d / d.abs().sum(-1, keepdim=True)
    s = torch.where(d[..., :2] >= 0, 1., -1.)
    e = torch.where((d[..., 2] >= 0)[..., None], d[..., :2], (1 - d[..., :2].abs().flip(-1)) * s)
    return e * .5 + .5


def bend(mean, slope, n):
    # mean: ... x c, slope: ... x 3 x c, n: ... x 3
    strength = (slope.square().sum(-2).sqrt() / mean.clamp_min(1e-6)).clamp_max(.98)
    along = (slope * n[..., None]).sum(-2)
    q = .5 + .5 * (along / (strength * mean).clamp_min(1e-6)).clamp(-1, 1)
    power, even = 1 + 2 * strength, (1 - strength) / (1 + strength)
    return mean * (even + (1 - even) * (power + 1) * q.clamp_min(1e-4) ** power)


def smooth(a, b, x):
    x = ((x - a) / (b - a)).clamp(0, 1)
    return x * x * (3 - 2 * x)


class Probes:
    @torch.no_grad()
    def __init__(self, sc, eye, rounds=10):
        self.sc = sc
        eye = t(eye)
        uv = (torch.stack(torch.meshgrid(torch.arange(16), torch.arange(16), indexing='xy'), -1).reshape(-1, 2).to(D) + .5) / 16
        self.dirs = octahedron(uv)                                       # 256 x 3, x fastest
        e = uv * 2 - 1
        z = 1 - e.abs().sum(-1)
        xy = torch.where((z < 0)[:, None], (1 - e.abs().flip(-1)), e.abs())
        self.w = (xy.square().sum(-1) + z * z) ** -1.5
        self.w = self.w / self.w.sum()
        grid = torch.stack(torch.meshgrid(*[torch.arange(s) for s in SIZE], indexing='ij'), -1).reshape(-1, 3).to(D)
        self.levels = []
        for level in range(4):
            s = SPACING * 2 ** level
            origin = torch.floor(eye / s - t(SHIFT) + .5) - t(SIZE) // 2
            base = (origin + grid + t(SHIFT)) * s
            moved = torch.zeros_like(base)
            for _ in range(4):
                p = base + moved
                o = p[:, None].expand(-1, 256, -1).reshape(-1, 3)
                d = self.dirs[None].expand(len(p), -1, -1).reshape(-1, 3)
                r, part, _, back = trace(sc, o, d)
                r, back = r.view(-1, 256), back.view(-1, 256)
                solid = back.sum(1) > 64
                far = torch.full_like(r, 1e6)
                exit_, out = torch.where(back, r, far).min(1)
                close, near = torch.where(back, far, r).min(1)
                nxt = moved + torch.where(solid[:, None], self.dirs[out] * (exit_ + .1 * s)[:, None],
                                          torch.where((close < .1 * s)[:, None], -self.dirs[near] * (.1 * s - close)[:, None], torch.zeros_like(moved)))
                step = (nxt.abs() < .45 * s).all(1) & (solid | (close < .1 * s))
                if not step.any():
                    break
                moved = torch.where(step[:, None], nxt, moved)
            p = base + moved
            o = p[:, None].expand(-1, 256, -1).reshape(-1, 3)
            d = self.dirs[None].expand(len(p), -1, -1).reshape(-1, 3)
            r, part, n, back = trace(sc, o, d)
            lev = dict(s=s, origin=origin, p=p, r=r.view(-1, 256), n=n.view(-1, 256, 3), open=(part < 0).view(-1, 256),
                       dead=back.view(-1, 256).sum(1) > 64, part=part, back=back,
                       mean=torch.zeros(len(p), 4, device=D), slope=torch.zeros(len(p), 3, 4, device=D))
            hit = (part >= 0) & ~back
            lev['hit'] = hit
            lev['at'] = (o + d * r[:, None] + n * .003)[hit]
            lev['hn'], lev['hv'] = n[hit], -d[hit]
            lev['colour'] = part_colour(sc, part[hit])
            # Sun and lamps' reflection inputs at the hits do not change between rounds.
            lev['sun'] = sun_direct(sc, lev['at'], lev['hn'])
            shine = part_glow(sc, part[hit])
            sampled = torch.zeros(hit.sum(), dtype=torch.bool, device=D)
            for lamp in sc.lamps:
                sampled |= part[hit] == lamp[0]
            lev['own'] = shine * (~sampled)[:, None]
            # The lamps' own light at the probe, the same points every time.
            lamp_mean, lamp_slope = torch.zeros(len(p), 3, device=D), torch.zeros(len(p), 3, 3, device=D)
            count = 32 // max(1, len(sc.lamps))
            for lamp in sc.lamps:
                for i in range(count):
                    xi = t([(i + .5) / count, (i * .61803399 + .5 / count) % 1]).expand(len(p), 2)
                    ld, lr, glow, solid_ = lamp_sample(sc, lamp, p, xi)
                    _, hp, _, _ = trace(sc, p, ld, lr, normals=False)
                    seen = ((hp == -1) | (hp == lamp[0])).to(F)
                    # Mean radiance over the sphere: a face fills solid / 4 pi of it.
                    e = glow * (seen * solid_ / (4 * PI + 2 * solid_) / count)[:, None]
                    lamp_mean += e
                    lamp_slope += ld[:, :, None] * e[:, None]
            lev['lamp_mean'], lev['lamp_slope'] = lamp_mean, lamp_slope
            lev['open_mean'] = (lev['open'] * self.w).sum(1)
            lev['open_slope'] = torch.einsum('pr,rk->pk', lev['open'] * self.w, self.dirs)
            self.levels.append(lev)
        for lev in self.levels:
            self.remember(lev)
        for _ in range(rounds):
            new = []
            for lev in self.levels:
                f = self.again(lev)
                arriving = f['bounce'] + f['sky'][:, None] * (sc.sky[0] + lev['hn'] @ sc.sky[1:]).clamp_min(0) + lev['sun']
                rad = torch.zeros(len(lev['part']), 3, device=D)
                rad[lev['hit']] = arriving * lev['colour'] + lev['own']
                rad = rad.view(-1, 256, 3)
                mean = torch.einsum('prc,r->pc', rad, self.w) + lev['lamp_mean']
                slope = torch.einsum('prc,r,rk->pkc', rad, self.w, self.dirs) + lev['lamp_slope']
                new.append((mean, slope))
            for lev, (mean, slope) in zip(self.levels, new):
                lev['mean'] = torch.cat([mean, lev['open_mean'][:, None]], 1)
                lev['slope'] = torch.cat([slope, lev['open_slope'][:, :, None]], 2)

    def remember(self, lev):
        rows = [[] for _ in range(5)]
        n = len(lev['at'])
        for i in range(0, n, 1 << 18):
            keep = []
            self.light(lev['at'][i:i + (1 << 18)], lev['hn'][i:i + (1 << 18)], lev['hv'][i:i + (1 << 18)], keep=keep)
            for a, b in zip(rows, keep[0]):
                a.append(b)
            rows[0][-1] = rows[0][-1] + i
        lev['who'], lev['slot'], lev['weight'], lev['ln'], lev['outs'] = [torch.cat(a) for a in rows]

    def again(self, lev):
        mean = torch.cat([q['mean'] for q in self.levels])
        slope = torch.cat([q['slope'] for q in self.levels])
        out = torch.zeros(len(lev['at']), 4, device=D)
        for i in range(0, len(lev['who']), 1 << 21):
            j = slice(i, i + (1 << 21))
            out.index_add_(0, lev['who'][j], lev['weight'][j][:, None] * bend(mean[lev['slot'][j]], slope[lev['slot'][j]], lev['ln'][j]))
        return dict(bounce=out[:, :3], sky=(out[:, 3] + lev['outs']).clamp(0, 1))

    def sees(self, lev, slot, p):
        probe = lev['p'][slot]
        uv = octahedral(norm(p - probe)) * 16 - .5
        lo = torch.floor(uv)
        f = uv - lo
        seen = torch.zeros(len(p), device=D)
        for k in range(4):
            o = t([k & 1, k >> 1])
            c = lo + o
            x, y = c[:, 0], c[:, 1]
            wx = (x < 0) | (x > 15)
            x, y = torch.where(wx, x.clamp(0, 15), x), torch.where(wx, 15 - y, y)
            wy = (y < 0) | (y > 15)
            y, x = torch.where(wy, y.clamp(0, 15), y), torch.where(wy, 15 - x, x)
            i = (x.clamp(0, 15) + 16 * y.clamp(0, 15)).long()
            w = torch.where(o == 1, f, 1 - f).prod(1)
            delta = p - probe - self.dirs[i] * lev['r'][slot, i][:, None]
            open_ = 1 - smooth(.15, .35, (-dot(delta, lev['n'][slot, i]) - .01) / (delta.norm(dim=1) + .02))
            seen += w * torch.where(lev['open'][slot, i], torch.ones_like(open_), open_)
        seen = (seen * 1.5 - .5).clamp(0, 1)
        return seen * seen

    @torch.no_grad()
    def light(self, p, n, v, rows=False, keep=None):
        # diffuse-grid.slang, fieldLight. Bounce and sky, the part without the lamps, and the lamps' colour.
        if len(p) > 1 << 19:
            parts = [self.light(p[i:i + (1 << 19)], n[i:i + (1 << 19)], v[i:i + (1 << 19)], rows) for i in range(0, len(p), 1 << 19)]
            return {k: torch.cat([q[k] for q in parts]) for k in parts[0]}
        m = len(p)
        out, rest, lampc = torch.zeros(m, 4, device=D), torch.zeros(m, device=D), torch.zeros(m, 3, device=D)
        left, hidden, outside = torch.ones(m, device=D), torch.zeros(m, device=D), torch.ones(m, device=D)
        guess, dim = torch.zeros(m, 4, device=D), torch.zeros(m, device=D)
        rm, rs = torch.zeros(m, 4, device=D), torch.zeros(m, 3, 4, device=D)
        gm, gs = torch.zeros(m, 4, device=D), torch.zeros(m, 3, 4, device=D)
        far = torch.zeros(m, 4, device=D) # Mean and slope of the light that is not a lamp's
        fars = torch.zeros(m, 4, device=D)
        kept = []
        for index, lev in enumerate(self.levels):
            s, origin = lev['s'], lev['origin']
            seen, at = p + (n * .15 + v * .3) * s, p + n * (.1 * s)
            q = at / s - t(SHIFT)
            ins = q - origin
            fade = torch.minimum(ins, t(SIZE) - 1 - ins).amin(1).clamp(0, 1)
            outside = outside * (1 - fade)
            lo = torch.floor(q)
            f = q - lo
            total, wsum, rsum = torch.zeros(m, 4, device=D), torch.zeros(m, device=D), torch.zeros(m, device=D)
            am, as_ = torch.zeros(m, 4, device=D), torch.zeros(m, 3, 4, device=D)
            fr = torch.zeros(m, 4, device=D)
            trust = torch.ones(m, device=D)
            for look in range(2):
                for k in range(8):
                    o = t([k & 1, (k >> 1) & 1, k >> 2])
                    c = (lo + o - origin)
                    ok = ((c >= 0) & (c < t(SIZE))).all(1)
                    c = torch.minimum(c.clamp_min(0), t(SIZE) - 1).long()
                    slot = c[:, 2] + SIZE[2] * (c[:, 1] + SIZE[1] * c[:, 0])
                    tri = torch.where(o == 1, f, 1 - f).clamp_min(.001).prod(1)
                    w = (.5 + .5 * dot(norm(lev['p'][slot] - p), n)) ** 2 + .05
                    w = w * self.sees(lev, slot, seen) * tri * trust * ok * ~lev['dead'][slot]
                    if keep is not None:
                        some = (w * fade > 1e-7).nonzero()[:, 0]
                        kept.append((index, some, slot[some] + 2048 * index, w[some]))
                        wsum += w
                        continue
                    mean, slope = lev['mean'][slot], lev['slope'][slot]
                    total += w[:, None] * bend(mean, slope, n)
                    lampm, lamps_ = lev['lamp_mean'][slot], lev['lamp_slope'][slot]
                    lampc += (w * fade)[:, None] * lampm
                    grey = (lum(mean[:, :3]) - lum(lampm)).clamp_min(0)
                    gsl = lum(slope[:, :, :3]) - lum(lamps_)
                    rsum += w * bend(grey[:, None], gsl[:, :, None], n)[:, 0]
                    am += w[:, None] * mean
                    fr += w[:, None] * torch.cat([grey[:, None], gsl], 1)
                    as_ += w[:, None, None] * slope
                    wsum += w
                trust = .15 * (1 - smooth(.04, .16, wsum))
                seen = p + n * (.2 * s)
            share = left * fade * smooth(.002, .03, wsum)
            k = share / wsum.clamp_min(1e-9)
            if keep is not None:
                kept.append((index, k, fade, None))
            out += total * k[:, None]
            rest += rsum * k
            rm += am * k[:, None]
            far += fr * k[:, None]
            fars += fr * fade[:, None]
            rs += as_ * k[:, None, None]
            guess += total * fade[:, None]
            dim += rsum * fade
            gm += am * fade[:, None]
            gs += as_ * fade[:, None, None]
            hidden += wsum * fade
            left = left - share
        g = left * smooth(1e-6, 1e-4, hidden) / hidden.clamp_min(1e-9)
        if keep is not None:
            scale = {q[0]: q[1] + g * q[2] for q in kept if q[3] is None}
            some = [(q[1], q[2], q[3] * scale[q[0]][q[1]]) for q in kept if q[3] is not None]
            who = torch.cat([q[0] for q in some])
            keep.append((who, torch.cat([q[1] for q in some]), torch.cat([q[2] for q in some]), n[who], outside))
            return None
        out += g[:, None] * guess
        rest += g * dim
        res = dict(bounce=out[:, :3], sky=(out[:, 3] + outside).clamp(0, 1), rest=rest, lamp=lampc)
        if rows:
            res['mean'], res['slope'] = rm + g[:, None] * gm, rs + g[:, None, None] * gs
            res['far'] = far + g[:, None] * fars
        return res

    def soft(self, p, n, v):
        f = self.light(p, n, v)
        return f['bounce'] + f['sky'][:, None] * (self.sc.sky[0] + n @ self.sc.sky[1:]).clamp_min(0)


# ---- Traced contact, ambient-occlusion.slang under RELIGHT --------------------------------------
@torch.no_grad()
def toward(mean, slope, d):
    # Open sky in one direction from the mean and slope of openness. A steep slope means one round opening
    # with an edge, not a gradient: the ground under a wide sky is fully closed.
    k = slope.norm(dim=1)
    axis = slope / k.clamp_min(1e-6)[:, None]
    edge = 1 - 2 * mean.clamp(0, 1)
    sure = (k / (2 * mean * (1 - mean)).clamp_min(1e-3)).clamp(0, 1) ** 2
    soft = (mean + 1.5 * dot(slope, d)).clamp(0, 1)
    c = dot(axis, d)
    return soft + (smooth(-.1, .1, c - edge) - soft) * sure


def relight(pr, p, n, v, rays, seed=5, each=False, once=False):
    # The mean ratio of `rays` looks to what the probes say, 0 to 2.5 in every look, and how the camera
    # uses it: lamps go first, in their colour, then the rest fades.
    sc = pr.sc
    g = torch.Generator(D).manual_seed(seed)
    f = pr.light(p, n, v, rows=once)
    sky = lum((sc.sky[0] + n @ sc.sky[1:]).clamp_min(0))
    whole = lum(f['bounce']) + f['sky'] * sky
    rest0 = f['rest'] + f['sky'] * sky
    o = p + n * 1e-3
    total = torch.zeros(len(p), device=D)
    looks = []

    def lamp_light(q, m, xi):
        s = torch.zeros(len(q), device=D)
        for j, lamp in enumerate(sc.lamps):
            d, r, glow, solid = lamp_sample(sc, lamp, q, (xi + j * t([.7548776662, .5698402910])) % 1)
            c = lum(glow) * dot(m, d).clamp_min(0) * solid / (PI + solid)
            _, part, _, _ = trace(sc, q, d, r, normals=False)
            s += c * ((part == -1) | (part == lamp[0])).to(F)
        return s
    reach = 1.5 * SPACING
    for _ in range(rays):
        lamps = lamp_light(o, n, torch.rand(len(p), 2, device=D, generator=g))
        d = around(n, torch.rand(len(p), 2, device=D, generator=g))
        r, part, hn, back = trace(sc, o, d, torch.full((len(p),), reach, device=D))
        close = (r / reach).clamp_max(1)
        rest = rest0.clone()
        hit = part >= 0
        inside = hit & back
        rest[inside] *= smooth(.6, 1, close[inside])
        hit &= ~back
        if hit.any():
            at, m = o[hit] + d[hit] * r[hit][:, None] + hn[hit] * .003, hn[hit]
            q = pr.light(at, m, -d[hit] * (3 * r[hit] / SPACING).clamp(0, 1)[:, None])
            light = q['rest'] + lamp_light(at, m, torch.rand(len(at), 2, device=D, generator=g)) + q['sky'] * sky[hit] + lum(sun_direct(sc, at, m))
            c2 = close[hit] ** 2
            if once: # Take out only what the probes thought came from there.
                a = d[hit]
                was = (f['far'][hit, 0] + 1.5 * dot(f['far'][hit, 1:], a)).clamp_min(0) + toward(f['mean'][hit, 3], f['slope'][hit, :, 3], a) * lum((sc.sky[0] + (a @ sc.sky[1:]) * 1.5).clamp_min(0))
                rest[hit] = (rest0[hit] + (light * lum(part_colour(sc, part[hit])) - was) * (1 - c2)).clamp_min(0)
            else:
                rest[hit] = light * lum(part_colour(sc, part[hit])) * (1 - c2) + rest[hit] * c2
        one = torch.where(whole > 1e-7, ((rest + lamps) / whole.clamp_min(1e-7)).clamp(0, 2.5), torch.ones_like(whole))
        total += one
        if each:
            looks.append(one)
    ratio = total / rays
    return (ratio, f, torch.stack(looks)) if each else (ratio, f)


def apply_ratio(sc, f, n, ratio):
    # The camera takes the lamps' colour away first, then fades the rest.
    whole = f['bounce'] + f['sky'][:, None] * (sc.sky[0] + n @ sc.sky[1:]).clamp_min(0)
    w = lum(whole)
    lampshare = (w - f['rest'] - f['sky'] * lum((sc.sky[0] + n @ sc.sky[1:]).clamp_min(0))).clamp_min(0)
    hue = f['lamp'] / lum(f['lamp']).clamp_min(1e-9)[:, None]
    away = torch.minimum((1 - ratio).clamp_min(0) * w, lampshare)
    left = (whole - hue * away[:, None]).clamp_min(0)
    want = ratio * w
    return left * (want / lum(left).clamp_min(1e-9))[:, None]


@torch.no_grad()
def view(sc, cam, width=480, height=270):
    # One light point for each 4x4 block of a 1920x1080 picture.
    eye, target, fov = t(cam[0]), t(cam[1]), math.radians(cam[2])
    f = norm(target - eye)
    r = norm(torch.linalg.cross(f, t([0, 1, 0])))
    u = torch.linalg.cross(r, f)
    y, x = torch.meshgrid(torch.arange(height, device=D), torch.arange(width, device=D), indexing='ij')
    h = math.tan(fov / 2)
    px = (2 * (x + .5) / width - 1) * h * width / height
    py = (1 - 2 * (y + .5) / height) * h
    d = norm(f + px[..., None] * r + py[..., None] * u).reshape(-1, 3)
    dist, part, n, back = trace(sc, eye.expand_as(d), d)
    p = eye + d * dist[:, None]
    ok = (part >= 0) & ~back & (lum(part_glow(sc, part)) == 0)
    return dict(p=p, n=n, v=-d, part=part, ok=ok, dist=dist, z=dist * (d @ f), eye=eye, f=f, r=r, u=u, h=h, width=width, height=height)


# Compiled versions of the two hot loops. The ones above stay as the reference.
slow_trace, slow_exact = trace, exact
import fast
trace, exact = fast.trace, fast.exact
