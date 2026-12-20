// SPDX-License-Identifier: MIT
void materialVertex(MaterialVertexInput i, inout MaterialVertex v) {
    float loose = saturate((4.75 - i.position.y) / 2.5);
    float phase = i.position.x * 5 + i.position.y * 1.8 - i.time * 2.7;
    float wave = .14 * loose * sin(phase);
    v.position.z += wave;
    float dx = .7 * loose * cos(phase);
    float dy = .252 * loose * cos(phase) - .056 * sin(phase);
    v.normal = normalize(i.normal - float3(dx,dy,0) * i.normal.z);
    v.tangent = normalize(i.tangent.xyz + float3(0,0,dot(i.tangent.xy,float2(dx,dy))));
}
void materialSurface(MaterialInput i, inout MaterialSurface s) {}
float3 materialColor(MaterialInput i, MaterialSurface s, float3 view, float3 lit) { return lit; }
