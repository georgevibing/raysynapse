# The path tracer and the ray query of sim.py as compiled kernels. Same scene, same answers.
import torch, warp as wp, os
wp.config.quiet=True; wp.config.kernel_cache_dir='kernels'; wp.init()
V=wp.vec3f
@wp.struct
class G:
    centre:wp.array(dtype=V); half:wp.array(dtype=V); cs:wp.array(dtype=wp.vec2f); colour:wp.array(dtype=V); glow:wp.array(dtype=V)
    balls:wp.array(dtype=wp.vec4f); lamp:wp.array(dtype=wp.vec3i); sky:wp.array(dtype=V)
    sun:V; power:V; boxes:wp.int32; nb:wp.int32; nl:wp.int32
@wp.func
def turn(g:G,i:int,v:V): # world to box
    c=g.cs[i]; return V(c[0]*v[0]-c[1]*v[2],v[1],c[1]*v[0]+c[0]*v[2])
@wp.func
def back(g:G,i:int,v:V):
    c=g.cs[i]; return V(c[0]*v[0]+c[1]*v[2],v[1],-c[1]*v[0]+c[0]*v[2])
@wp.struct
class Hit:
    r:float; part:int; n:V; back:int
@wp.func
def query(g:G,o:V,d:V,far:float,any:int)->Hit:
    h=Hit(); h.r=far; h.part=-1; h.back=0; h.n=V(0.,1.,0.); axis=int(0); box=int(-1); sign=float(1.)
    for i in range(g.boxes):
        lo=turn(g,i,o-g.centre[i]); ld=turn(g,i,d); t0=float(-1.e9); t1=float(1.e9); k0=int(0); k1=int(0); s=g.half[i]
        for k in range(3):
            q=ld[k]
            if wp.abs(q)<1.e-9: q=1.e-9
            a=(-s[k]-lo[k])/q; b=(s[k]-lo[k])/q; e=wp.min(a,b); l=wp.max(a,b)
            if e>t0:
                t0=e; k0=k
            if l<t1:
                t1=l; k1=k
        if t1<=t0 or t1<=1.e-5: continue
        inside=t0<=1.e-5; r=wp.where(inside,t1,t0)
        if r<h.r:
            h.r=r; h.part=i; box=i
            if inside:
                h.back=1; axis=k1; sign=wp.sign(ld[k1])
            else:
                h.back=0; axis=k0; sign=-wp.sign(ld[k0])
            if any==1: return h
    if box>=0:
        m=V(0.,0.,0.); m[axis]=sign; h.n=back(g,box,m)
    for j in range(g.nb):
        b4=g.balls[j]; bc=V(b4[0],b4[1],b4[2]); oc=o-bc; bb=wp.dot(oc,d); disc=bb*bb-wp.dot(oc,oc)+b4[3]*b4[3]
        if disc<=0.: continue
        sq=wp.sqrt(disc); b0=-bb-sq; bin=b0<=1.e-5; br=wp.where(bin,-bb+sq,b0)
        if br>1.e-5 and br<h.r:
            h.r=br; h.part=g.boxes+j; h.n=wp.normalize(oc+d*br); h.back=wp.where(bin,1,0)
            if any==1: return h
    return h
@wp.func
def skyl(g:G,d:V)->V:
    c=g.sky[0]+(g.sky[1]*d[0]+g.sky[2]*d[1]+g.sky[3]*d[2])*1.5; return V(wp.max(c[0],0.),wp.max(c[1],0.),wp.max(c[2],0.))
@wp.func
def face(g:G,l:wp.vec3i,p:V,x:float,y:float)->wp.vec4f: # direction * 1 and distance; solid comes from faceSolid
    i=l[0]; k=l[1]; u=(k+1)%3; v=(k+2)%3; m=V(0.,0.,0.); s=g.half[i]; m[k]=float(l[2])*s[k]; m[u]=s[u]*(2.*x-1.); m[v]=s[v]*(2.*y-1.)
    q=g.centre[i]+back(g,i,m)-p; r=wp.length(q); q=q/wp.max(r,1.e-6); return wp.vec4f(q[0],q[1],q[2],r)
@wp.func
def direct(g:G,p:V,n:V,x:float,y:float)->V:
    out=V(0.,0.,0.)
    for j in range(g.nl):
        l=g.lamp[j]; i=l[0]; k=l[1]; s=g.half[i]
        w=face(g,l,p,wp.frac(x+float(j)*.7548776662),wp.frac(y+float(j)*.5698402910)); d=V(w[0],w[1],w[2]); r=w[3]
        height=turn(g,i,p-g.centre[i])[k]*float(l[2])-s[k]; c=wp.dot(n,d)
        if height<=0. or c<=0.: continue
        solid=4.*s[(k+1)%3]*s[(k+2)%3]*height/(r*r*r)
        h=query(g,p,d,r-3.e-4,1)
        if h.part>=0 and h.part!=i: continue
        if h.part==i:
            h2=query(g,p,d,r-3.e-4,0)
            if h2.part!=i: continue
        out+=g.glow[i]*(c*solid/wp.pi)
    return out
@wp.func
def sunl(g:G,p:V,n:V)->V:
    c=wp.dot(n,g.sun)
    if c<=0. or g.power[0]<=0.: return V(0.,0.,0.)
    h=query(g,p,g.sun,1.e5,1)
    if h.part>=0: return V(0.,0.,0.)
    return g.power*(c/wp.pi)
@wp.func
def around(n:V,x:float,y:float)->V:
    a=V(0.,1.,0.)
    if wp.abs(n[1])>=.9: a=V(1.,0.,0.)
    t=wp.normalize(wp.cross(n,a)); b=wp.cross(n,t); r=wp.sqrt(x); f=2.*wp.pi*y
    return t*(r*wp.cos(f))+b*(r*wp.sin(f))+n*wp.sqrt(wp.max(0.,1.-x))
@wp.kernel
def path(g:G,ps:wp.array(dtype=V),ns:wp.array(dtype=V),out:wp.array(dtype=V),samples:int,bounces:int,seed:int):
    t=wp.tid(); s=wp.rand_init(seed,t); total=V(0.,0.,0.)
    for q in range(samples):
        n=ns[t]; p=ps[t]+n*1.e-3; carry=V(1.,1.,1.); total+=direct(g,p,n,wp.randf(s),wp.randf(s))
        for b in range(bounces):
            d=around(n,wp.randf(s),wp.randf(s)); h=query(g,p,d,1.e5,0)
            if h.part<0:
                total+=wp.cw_mul(carry,skyl(g,d)); break
            if h.back==1: break
            p=p+d*h.r+h.n*1.e-3; n=h.n; carry=wp.cw_mul(carry,g.colour[h.part])
            total+=wp.cw_mul(carry,direct(g,p,n,wp.randf(s),wp.randf(s))+sunl(g,p,n))
            if b>2:
                live=wp.clamp(wp.max(carry[0],wp.max(carry[1],carry[2])),.05,.95)
                if wp.randf(s)>=live: break
                carry=carry/live
    out[t]=total/float(samples)
@wp.kernel
def rays(g:G,ps:wp.array(dtype=V),ds:wp.array(dtype=V),far:wp.array(dtype=float),any:int,r:wp.array(dtype=float),part:wp.array(dtype=int),n:wp.array(dtype=V),b:wp.array(dtype=int)):
    t=wp.tid(); f=float(1.e5)
    if far.shape[0]>0: f=far[t]
    h=query(g,ps[t],ds[t],f,any); part[t]=h.part; n[t]=h.n; b[t]=h.back; r[t]=h.r
    if h.part<0: r[t]=1.e5
def wv(x,d=V): return wp.from_torch(x.contiguous(),dtype=d)
def scene(sc):
    if hasattr(sc,'_g'): return sc._g
    g=G(); g.centre=wv(sc.centre); g.half=wv(sc.half); g.cs=wv(torch.stack([torch.cos(sc.turn),torch.sin(sc.turn)],1),wp.vec2f)
    g.colour=wv(torch.cat([sc.colour,sc.ball_colour])); g.glow=wv(sc.glow); g.boxes=len(sc.centre); g.nb=len(sc.balls); g.nl=len(sc.lamps)
    g.balls=wv(sc.balls if len(sc.balls) else torch.zeros(1,4,device='cuda'),wp.vec4f)
    g.lamp=wp.array([(i,k,int(s)) for i,k,s in sc.lamps] or [(0,0,0)],dtype=wp.vec3i,device='cuda')
    g.sky=wv(sc.sky); g.sun=V(*sc.sun.tolist()); g.power=V(*sc.power.tolist()); sc._g=g; return g
def exact(sc,p,n,samples,bounces=10,seed=1):
    out=torch.zeros_like(p); per=64
    for i in range(0,samples,per): # Short dispatches keep the desktop alive.
        k=min(per,samples-i); o=wp.zeros(len(p),dtype=V,device='cuda')
        wp.launch(path,len(p),[scene(sc),wv(p),wv(n),o,k,bounces,seed*1000+i],device='cuda'); wp.synchronize_device('cuda'); out+=wp.to_torch(o)*(k/samples)
    return out
def trace(sc,o,d,far=None,any_hit=False,normals=True):
    m=len(o); a=[torch.zeros(m,device='cuda'),torch.zeros(m,dtype=torch.int32,device='cuda'),torch.zeros(m,3,device='cuda'),torch.zeros(m,dtype=torch.int32,device='cuda')]
    if m:
        torch.cuda.synchronize()
        wp.launch(rays,m,[scene(sc),wv(o),wv(d),wp.from_torch(far.contiguous()) if far is not None else wp.zeros(0,dtype=float,device='cuda'),0,wp.from_torch(a[0]),wp.from_torch(a[1]),wv(a[2]),wp.from_torch(a[3])],device='cuda'); wp.synchronize_device('cuda')
    return a[0],a[1].long(),a[2],a[3].bool()
