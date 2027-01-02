// Direct expressions preserve the original arithmetic through aggressive
// inlining. Use an unsuffixed literal 0..8 or resolveParameter for a variable.
#define RS_RESOLVE_ARG_0 frame.sun.x
#define RS_RESOLVE_ARG_1 frame.sun.y
#define RS_RESOLVE_ARG_2 frame.sun.z
#define RS_RESOLVE_ARG_3 frame.sun.w
#define RS_RESOLVE_ARG_4 frame.inverseSun.x
#define RS_RESOLVE_ARG_5 frame.inverseSun.y
#define RS_RESOLVE_ARG_6 frame.inverseSun.z
#define RS_RESOLVE_ARG_7 frame.inverseSun.w
#define RS_RESOLVE_ARG_8 frame.reserved[2]
#define resolveEye() frame.eyeTime.xyz
#define resolveTime() frame.eyeTime.w
#define resolveAmbient() frame.ambientExposure.xyz
#define resolveLightDirection() frame.direction.xyz
#define resolveLightRadiance() frame.radiance.xyz
#define resolveScreen() frame.screen
#define resolveExposure() frame.reserved[1].x
#define resolveConstant(i) RS_RESOLVE_ARG_##i

// The only application parameters. Storage in a resolve-only copy keeps
// the normal scene, shadow and material layouts independent of the program.
float4 resolveParameter(uint i) {
    switch(i) {
        case 0u: return resolveConstant(0);
        case 1u: return resolveConstant(1);
        case 2u: return resolveConstant(2);
        case 3u: return resolveConstant(3);
        case 4u: return resolveConstant(4);
        case 5u: return resolveConstant(5);
        case 6u: return resolveConstant(6);
        case 7u: return resolveConstant(7);
        case 8u: return resolveConstant(8);
    }
    return 0.;
}
