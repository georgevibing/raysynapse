// Optional third function of a host surface shader. Stage it with
// raysynapse_stage_material(... VERTEX) and define
//   void materialVertex(MaterialVertexInput i, inout MaterialVertex v);
// It moves each vertex in mesh space before the world transform, in the camera,
// sun map and shadow page passes. See docs/shaders.md.
struct MaterialVertexInput {
    float3 position;   // Mesh space, in the mesh's own units, after skinning, morphs and vertex edits.
    float3 normal;     // Mesh space.
    float4 tangent;    // Mesh space. w is the handedness.
    float2 uv;
    float4 color;      // Vertex colour.
    float4 parameters; // DrawStyle::parameters of the frame being evaluated.
    float time;        // ViewInput::time of the frame being evaluated, in seconds.
    float3 origin;     // World position of the mesh origin in that frame, in world units.
};
struct MaterialVertex {
    float3 position; // Mesh space, in the same units. Starts as the input.
    float3 normal;   // Mesh space. Normalized after the world transform.
    float3 tangent;  // Mesh space. The handedness stays.
};

#ifdef MATERIAL_VERTEX
float hostTime() {
#ifdef PAGE_CAST
    return pageVP.motion.y;
#else
    return frame.eyeTime.w;
#endif
}
bool hostPacked(uint id) {
#ifdef PAGE_CAST
    return pageVP.motion.x>=0 && id>=uint(max(0.,pageVP.motion.x));
#else
    return motionPacked(id);
#endif
}
MaterialVertexInput hostVertexInput(Input v,float3 position,float4 color,float4 parameters,float time,float3 origin) {
    MaterialVertexInput i;
    i.position=position;
    i.normal=v.normal;
    i.tangent=v.tangent;
    i.uv=v.uv;
    i.color=color;
    i.parameters=parameters;
    i.time=time;
    i.origin=origin;
    return i;
}
// Moves v and returns the moved previous mesh-space position. The Pipeline stores the
// change of the parameters since the last frame in the fourth row of the previous transform.
// A restarted draw has the affine row (0,0,0,1), so it moves with this frame's parameters.
float3 moveVertex(inout Input v,inout Instance a,uint id) {
    float4 parameters=a.normal.w;
    float4 change=float4(a.previous.x.w,a.previous.y.w,a.previous.z.w,a.previous.w.w-1.);
    a.previous.x.w=0.; a.previous.y.w=0.; a.previous.z.w=0.; a.previous.w.w=1.;
    bool packed=hostPacked(id);
    float4 color=packed?vertexColor(v.color):v.color;
    MaterialVertex now;
    now.position=v.position; now.normal=v.normal; now.tangent=v.tangent.xyz;
    materialVertex(hostVertexInput(v,v.position,color,parameters,hostTime(),a.world.w.xyz),now);
    // Deformation with packed motion stores the previous posed position in the colour.
    float3 before=packed?v.color.xyz:v.position;
#ifdef TRANSPORT
    MaterialVertex last;
    last.position=before; last.normal=v.normal; last.tangent=v.tangent.xyz;
    materialVertex(hostVertexInput(v,before,color,parameters-change,frame.pointIntensity.w,a.previous.w.xyz),last);
    before=last.position;
#endif
    v.position=now.position;
    v.normal=now.normal;
    v.tangent.xyz=now.tangent;
    return before;
}
#endif
