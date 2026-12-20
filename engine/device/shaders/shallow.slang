// Optional hydrostatic finite-volume building blocks for an orthogonal grid.
// q = (depth, depth*vx, depth*vz). Bed elevation increases upwards.
// Sum one outward flux per face, then subtract dt/dx times the sum.
// A centered reference pressure cancels between opposing faces. Rewriting
// the two pressure terms as a difference keeps resting water well balanced.
float2 shallowVelocity(float3 q,float dry) {
    return q.x>dry ? q.yz/max(dry,q.x) : float2(0.);
}
float3 shallowFlux(float3 q,float bed,float3 other,float neighborBed,
                   float2 normal,float gravity,float dry) {
    float crest=max(bed,neighborBed);
    float h=max(0.,q.x+bed-crest);
    float k=max(0.,other.x+neighborBed-crest);
    float2 u=shallowVelocity(q,dry);
    float2 v=shallowVelocity(other,dry);
    float un=dot(u,normal), vn=dot(v,normal);
    float speed=max(abs(un)+sqrt(gravity*h),abs(vn)+sqrt(gravity*k));
    float3 left=h*float3(1.,u), right=k*float3(1.,v);
    float3 flux=.5*(un*left+vn*right-speed*(right-left));
    flux.yz+=.25*gravity*(k*k-h*h)*normal;
    return flux;
}
float3 shallowWall(float3 q,float2 normal) {
    return float3(q.x,reflect(q.yz,normal));
}
// For a fully explicit unsplit 2-D Rusanov step on a square grid.
// Bound the signal over both faces on each axis, including forcing.
float shallowTimeStep(float dx,float gravity,float maxDepth,float maxSpeed) {
    return .5*dx/max(.000001,maxSpeed+sqrt(gravity*maxDepth));
}
