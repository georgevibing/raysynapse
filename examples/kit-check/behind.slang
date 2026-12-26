// Host shader functions behind and behindAlong for kit-check --behind. behind.hpp has the same scene and lens.
// parameters: x = what to show, y = how far to look aside or along, or the blur, z = metres of an orthographic picture from top
// to bottom or 0, w > 0 works the answer out from the known planes instead of asking for it. 2 or -2: the camera leans.
static const float3 EYE = float3(0, 2.4, 5), AHEAD = normalize(float3(0, -2.6, -6));
static float3 RIGHT = normalize(cross(AHEAD, float3(0, 1, 0))), UP = cross(RIGHT, AHEAD);
static const float HALF = tan(.4), ASPECT = 960. / 540.;
static const float3 GROUND = float3(-.35, 1, 0), LOW = float3(0, -1.2, 0); // A beach that rises to the right.
static const float WALL = -4;

float2 placeOf(float3 p, float tall) { // In halves of the picture's height from its middle.
    float3 way = p - EYE;
    return float2(dot(way, RIGHT), dot(way, UP)) / (tall > 0 ? .5 * tall : dot(way, AHEAD) * HALF);
}
// What a look finds that leaves the picture at another place than this surface.
Behind work(float3 from, float2 place, float tall, bool empty) {
    float3 start = EYE, way = AHEAD;
    if (tall > 0) start += (RIGHT * place.x + UP * place.y) * .5 * tall;
    else way += (RIGHT * place.x + UP * place.y) * HALF;
    Behind found;
    float ground = dot(LOW - start, GROUND) / dot(way, GROUND), wall = (WALL - start.z) / way.z;
    bool beach = ground > 0 && (wall <= 0 || ground < wall);
    found.position = start + way * (beach ? ground : wall);
    found.color = beach ? float3(.2, .5, .3) : float3(.6, .3, .1);
    found.distance = empty ? 65504 : length(found.position - from);
    found.depth = empty ? 65504 : max(0, from.y - found.position.y);
    return found;
}
// Half of the way to the edge a look aside is exact.
bool inside(float2 place, float2 moved) {
    float2 side = float2(ASPECT, 1), room = .48 * (side - abs(place)) ;
    return all(abs(moved - place) < room);
}
float3 tell(Behind b) { return float3(b.distance / 8, b.position.x * .1 + .5, b.position.z * .1 + .5); }

void materialVertex(MaterialVertexInput i, inout MaterialVertex v) {
    if (i.parameters.x == 9) v.position.z += .06 * sin(3 * i.position.x + 2 * i.parameters.y) + .04 * cos(4 * i.position.y - i.parameters.y);
}
void materialSurface(MaterialInput i, inout MaterialSurface s) {
    if (i.parameters.x == 7) { // In materialSurface, for the light to use.
        Behind b = i.parameters.w > 0 ? work(i.position, placeOf(i.position, i.parameters.z), i.parameters.z, false) : behind();
        s.color = lerp(float3(.1, .3, .5), .9, saturate(1 - b.depth / .4));
        s.alpha = saturate(b.distance * 2);
    }
    if (i.parameters.x == 9) {
        float t = i.parameters.y;
        s.normal = normalize(float3(.05 * sin(6 * i.position.x + 3 * i.position.z + t), 1, .05 * cos(5 * i.position.z - 2 * i.position.x + t)));
        s.roughness = .06;
        s.color = 0;
    }
}
float3 materialColor(MaterialInput i, MaterialSurface s, float3 view, float3 lit) {
    float4 p = i.parameters;
    bool worked = p.w > 0, empty = p.x == 5;
    if (abs(p.w) > 1) {
        float3 level = RIGHT;
        RIGHT = cos(.3) * level + sin(.3) * UP;
        UP = cos(.3) * UP - sin(.3) * level;
    }
    float2 here = placeOf(i.position, p.z);
    if (p.x == 0) return behind().color;                      // As if nothing were here.
    if (p.x == 1 || p.x == 5) {                               // How far, and how deep.
        Behind b = worked ? work(i.position, here, p.z, empty) : behind();
        return float3(saturate(b.distance / 8), saturate(b.depth / 3), .4);
    }
    if (p.x == 2) {                                           // Where.
        Behind b = worked ? work(i.position, here, p.z, empty) : behind();
        return saturate(b.position * .1 + .5);
    }
    if (p.x == 3 || p.x == 6) {                               // Aside, by pixels of 540. 6: its colour.
        float2 aside = p.y * float2(24, 16) / 540, moved = here + 2 * aside;
        if (!inside(here, moved)) return .4;
        Behind b = worked ? work(i.position, moved, p.z, empty) : behind(aside);
        if (p.x == 3) return saturate(tell(b));
        Behind known = work(i.position, moved, p.z, empty);   // Not where the ground meets the wall.
        return abs(known.position.z - WALL) < .15 && known.position.y < LOW.y + GROUND.x * -known.position.x + .1 ? .4 : b.color;
    }
    if (p.x == 4) {                                           // Along a bent way, to where it meets a plane or ends.
        float3 way = refract(-view, float3(0, 1, 0), 1 / 1.33);
        float ground = dot(LOW - i.position, GROUND) / dot(way, GROUND), wall = way.z < 0 ? (WALL - i.position.z) / way.z : 1e6;
        float reach = min(p.y, min(ground > 0 ? ground : 1e6, wall));
        float2 moved = placeOf(i.position + way * reach, p.z);
        if (!inside(here, moved)) return .4;
        Behind b = worked ? work(i.position, moved, p.z, empty) : behindAlong(way, p.y);
        if (worked && reach == p.y) b.distance = reach + length(b.position - i.position - way * reach); // It ended before.
        return saturate(tell(b));
    }
    if (p.x == 11) {                                          // Blurred. One colour stays, and two mix evenly where they meet.
        float2 apart = 2 * p.y, up = float2(0, .002);
        if (!inside(here, here + 2 * apart) || !inside(here, here - 2 * apart)) return .4;
        float3 own = work(i.position, here, p.z, empty).color, found = worked ? own : behind(0, p.y).color;
        bool same = true, meet = any(work(i.position, here + up, p.z, empty).color != work(i.position, here - up, p.z, empty).color);
        [unroll] for (int k = 0; k < 4; ++k)
            same = same && all(work(i.position, here + 2 * apart * float2((k & 1) * 2 - 1, (k & 2) - 1), p.z, empty).color == own);
        return same ? found : !meet ? .4 : worked || abs(found.r - .4) < .032 ? 1 : 0; // Half of each, within 8 in 100.
    }
    if (p.x == 7) return lit;
    if (p.x == 8) {                                           // The red post in front must not show.
        float3 c = worked ? 0 : behind(float2(p.y, 0), p.z).color;
        return float3(c.r > 4 * c.g + .1 ? 1 : 0, .5, .5);
    }
    if (p.x == 10) return float3(.2, .5, .4);
    Behind below = behind(), seen = behindAlong(refract(-view, s.normal, 1 / 1.33), 4);
    float foam = saturate(1 - below.depth / .08);
    float3 clearness = exp(-seen.distance * float3(1.1, .28, .2));
    return lerp(lerp(float3(.01, .06, .07), seen.color, clearness) + lit, .8, foam);
}
