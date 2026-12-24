// The soft hole that Effects::cutaways opens in draws with DrawStyle::cutaway, around a place that they
// would hide from the camera. Only passes that show the camera's picture call it. Shadows, probes and
// mirrored views keep the whole surface. See docs/cutaways.md.
// Scalar functions also run in the portable device tests.

// The share of the surface that is gone, from 0 to 1. `gap` is how many metres it lies in front of the
// place, along the line of sight. `off` is its distance from that line, in metres at the place.
float cutawayShare(float gap,float off,float radius,float softness,float margin,float strength) {
    if(!(radius>0.f) || !(gap>margin) || !(off<radius)) return 0.f;
    float edge=clamp((radius-off)/max(radius*softness,1e-4f),0.f,1.f);
    // It opens over as much room again, so that a slope towards the place gets no hard line.
    float front=clamp((gap-margin)/max(margin,.05f),0.f,1.f);
    return strength*edge*edge*(3.f-2.f*edge)*front;
}
// A threshold for each pixel, spread evenly between its neighbours. `turn` moves it from frame to frame, so
// that temporal sampling blends the dots into an even edge.
float cutawayGrain(float x,float y,float turn) {
    float inner=.06711056f*x+.00583715f*y;
    float v=52.9829189f*(inner-floor(inner))+turn;
    return v-floor(v);
}
