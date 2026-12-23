// SPDX-License-Identifier: MIT
// Wind for the pennants and their trim. The rod holds the top still. The hem swings most.
void materialVertex(MaterialVertexInput i, inout MaterialVertex v) {
    float loose = saturate((4.62 - i.position.y) / 2.3), t = i.time;
    float place = i.position.z * .37 + sign(i.position.x) * .9;
    float gust = .62 + .38 * sin(t * .7 + place * 2);
    float a = i.position.x * 4.2 + i.position.y * 2.1 - t * 2.9 + place * 5;
    float b = i.position.x * 7.5 - i.position.y * 3.4 - t * 4.3 + place * 9;
    float swing = loose * loose * (.10 * sin(t * 1.25 + place * 4) - .07) * gust;
    float wave = loose * gust * (.085 * sin(a) + .030 * sin(b));
    v.position.z += swing + wave;
    v.position.y += .35 * loose * abs(swing);
    float dx = loose * gust * (.357 * cos(a) + .225 * cos(b));
    float dy = loose * gust * (.178 * cos(a) - .102 * cos(b));
    v.normal = normalize(i.normal - float3(dx, dy, 0) * i.normal.z);
    v.tangent = normalize(i.tangent.xyz + float3(0, 0, dot(i.tangent.xy, float2(dx, dy))));
}
void materialSurface(MaterialInput i, inout MaterialSurface s) {}
float3 materialColor(MaterialInput i, MaterialSurface s, float3 view, float3 lit) { return lit; }
