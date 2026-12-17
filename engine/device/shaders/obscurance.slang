// Near-field obscurance from the host's radial distance in alpha (metres
// divided by range). The host supplies the inverse projection basis. Use
// point reads because a foreground silhouette cannot supply background depth.
float3 surfaceDelta(Texture2D<float4> image, int2 size, int2 pixel,
                    float3 centre, float3 axis, float3 stepX, float3 stepY,
                    float range) {
    pixel=clamp(pixel,int2(0),size-int2(1));
    float z=image.Load(int3(pixel,0)).a*range;
    return normalize(axis+stepX*float(pixel.x)+stepY*float(pixel.y))*z-centre;
}

// Average opposed slopes when both neighbours belong to a continuous
// surface. A one-sided subpixel gradient aliases half-float depth steps.
// Fall back to the shorter vector across depth discontinuities.
float3 surfaceTangent(float3 negativeSide, float3 positiveSide) {
    float a=dot(negativeSide,negativeSide);
    float b=dot(positiveSide,positiveSide);
    return max(a,b)<4.*min(a,b) && dot(negativeSide,positiveSide)<0.
        ? .5*(positiveSide-negativeSide) : (a<b ? -negativeSide : positiveSide);
}

float localObscurance(Texture2D<float4> image,float2 uv,int2 size,float distanceMetres,
                      float range,float radius,float3 right,float3 up,float3 forward){
    const int2 c=int2(uv*float2(size));
    const float3 dx=right*(2./size.x);
    const float3 dy=up*(-2./size.y);
    const float3 axis=forward-right+up+.5*(dx+dy);
    const float3 centre=normalize(axis+dx*float(c.x)+dy*float(c.y))*distanceMetres;
    float3 left=surfaceDelta(image,size,c-int2(2,0),centre,axis,dx,dy,range);
    float3 rightD=surfaceDelta(image,size,c+int2(2,0),centre,axis,dx,dy,range);
    float3 top=surfaceDelta(image,size,c-int2(0,2),centre,axis,dx,dy,range);
    float3 bottom=surfaceDelta(image,size,c+int2(0,2),centre,axis,dx,dy,range);
    float3 a=.5*surfaceTangent(left,rightD);
    float3 b=.5*surfaceTangent(top,bottom);
    float3 n=cross(a,b);
    n*=rsqrt(max(1.e-16,dot(n,n)));
    n=dot(n,centre)>0.?-n:n;
    float worldPixel=length(dy)*distanceMetres;
    float reliability=1.-smoothstep(3.,9.,sqrt(max(dot(a,a),dot(b,b)))/max(.0001,worldPixel));
    // Fixed opposed pairs avoid temporal noise on wind-blown leaves.
    float spread=clamp(radius/max(.0001,worldPixel),3.,64.);
    float bias=max(.003,.65*worldPixel);
    float shadow=0.;
    [unroll] for(int pair=0;pair<10;++pair){
        float theta=pair*2.39996323;
        float t=(pair+.5)*.1;
        float2 delta=float2(cos(theta),sin(theta))*(1.5+t*t*spread);
        int2 off=int2(round(delta));
        [unroll] for(int side=0;side<2;++side){
            float3 v=surfaceDelta(image,size,c+(side==0?off:-off),centre,axis,dx,dy,range);
            float d2=max(dot(v,v),.0000001);
            float weight=saturate(1.-d2/(radius*radius));
            float cosine=saturate((dot(v,n)-bias)*rsqrt(d2)-.08);
            shadow+=cosine*weight*weight;
        }
    }
    return min(.58,reliability*shadow*(2.5/20.));
}
