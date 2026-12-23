# Scenes from a seed. Families 0 to 5 train and validate; 'held' ones are kept for the test alone.
import math,random
from sim import *
TRAIN=['room','flat','corridor','street','yard','table']; HELD=['columns','stairs']
def make(seed,kind=None):
    R=random.Random(seed); u=R.uniform; kind=kind or TRAIN[seed%len(TRAIN)]
    def col(lo=.15,hi=.8,sat=.5):
        b=u(lo,hi); s=u(0,sat) if R.random()<.6 else u(0,.12); c=[b*(1-s*R.random()) for _ in range(3)]
        if R.random()<.18: c=[u(.03,.75) for _ in range(3)]
        return tuple(min(.85,max(.02,x)) for x in c)
    B=[];balls=[];lamps=[]; none=(0,0,0)
    def box(c,s,a=0,k=None,g=none): B.append((tuple(c),tuple(s),a,k or col(),g)); return len(B)-1
    def lamp(c,s,axis,sign,power):
        w=[1,u(.7,1),u(.45,1)] if R.random()<.7 else [u(.2,1) for _ in range(3)]
        if len(lamps)<4: lamps.append((box(c,s,0,none,tuple(power*x for x in w)),axis,float(sign)))
    def furniture(x0,x1,z0,z1,n,y=0.):
        for _ in range(n):
            x,z=u(x0,x1),u(z0,z1); q=R.random()
            if q<.3: # Table
                w,d,h=u(.6,1.8),u(.5,1),u(.4,.9); k=col(); box((x,y+h,z),(w,.05,d),0,k)
                for sx in(-1,1):
                    for sz in(-1,1): box((x+sx*(w/2-.05),y+h/2,z+sz*(d/2-.05)),(.06,h,.06),0,k)
                if R.random()<.6: s=u(.08,.3); box((x+u(-.2,.2),y+h+.025+s/2,z),(s,s,s),u(0,90))
            elif q<.5: r=u(.1,.5); balls.append(((x,y+r,z),r,col()))
            elif q<.75: w,h,d=u(.3,1.5),u(.2,2.2),u(.3,1.1); box((x,y+h/2,z),(w,h,d),u(-45,45) if R.random()<.6 else 0)
            else:
                for _ in range(R.randint(1,3)): s=u(.08,.45); box((x+u(-.6,.6),y+s/2,z+u(-.6,.6)),(s,s,s*u(.5,1.5)),u(0,90))
    def shell(x0,x1,z0,z1,h,roof=True,door=None,wall=None):
        w=.1; k=wall or col(.4,.8); f=col()
        box(((x0+x1)/2,-w/2,(z0+z1)/2),(x1-x0+2*w,w,z1-z0+2*w),0,f)
        if roof: box(((x0+x1)/2,h+w/2,(z0+z1)/2),(x1-x0+2*w,w,z1-z0+2*w),0,col(.5,.85,.2))
        sides=[('x',x0-w/2),('x',x1+w/2),('z',z0-w/2),('z',z1+w/2)]
        for i,(a,at) in enumerate(sides):
            c=k if R.random()<.7 else col()
            lo,hi=(z0,z1) if a=='x' else (x0,x1)
            def part(l,r,y0,y1):
                if r-l<.02 or y1-y0<.02: return
                m=(l+r)/2
                box((at,(y0+y1)/2,m) if a=='x' else (m,(y0+y1)/2,at),(w,y1-y0,r-l) if a=='x' else (r-l,y1-y0,w),0,c)
            if door is not None and i in door:
                g=u(.8,min(2.,hi-lo-.4)); m=u(lo+g/2+.1,hi-g/2-.1); y0=0 if R.random()<.5 else u(.6,1.1); y1=min(h-.1,u(1.9,2.5))
                part(lo,m-g/2,0,h); part(m+g/2,hi,0,h); part(m-g/2,m+g/2,y1,h); part(m-g/2,m+g/2,0,y0)
            else: part(lo,hi,0,h)
    outdoor=False; views=[]
    if kind in('room','flat','table'):
        W,Z,h=u(3,8),u(3,8),u(2.3,4); opens=[R.randrange(4) for _ in range(R.randint(0,2))]
        shell(-W/2,W/2,-Z/2,Z/2,h,door=opens or None); outdoor=bool(opens)
        if kind=='flat':
            z=u(-Z/5,Z/5); g=u(.8,1.3); m=u(-W/2+g,W/2-g); k=col(.4,.8); th=u(.04,.15)
            for l,r,a,b in((-W/2,m-g/2,0,h),(m+g/2,W/2,0,h),(m-g/2,m+g/2,2.05,h)): box(((l+r)/2,(a+b)/2,z),(r-l,b-a,th),0,k)
        furniture(-W/2+.4,W/2-.4,-Z/2+.4,Z/2-.4,R.randint(3,7) if kind!='table' else R.randint(6,9))
        for _ in range(R.randint(1,3) if (not outdoor or R.random()<.6) else 0):
            if R.random()<.65: lamp((u(-W/3,W/3),h-.02,u(-Z/3,Z/3)),(u(.2,1.8),.02,u(.2,1.8)),1,-1,u(3,15))
            else: sx=R.choice((-1,1)); lamp((sx*(W/2-.02),u(.6,h-.4),u(-Z/3,Z/3)),(.02,u(.2,1),u(.3,1.6)),0,-sx,u(2,10))
        span=(-W/2+.3,W/2-.3,-Z/2+.3,Z/2-.3,min(h-.3,2))
    elif kind=='corridor':
        W,Z,h=u(1.4,2.6),u(9,16),u(2.3,3.2); shell(-W/2,W/2,-Z/2,Z/2,h,door=[R.randrange(4) for _ in range(R.randint(0,3))] or None); outdoor=True
        furniture(-W/2+.2,W/2-.2,-Z/2+1,Z/2-1,R.randint(2,6))
        for i in range(R.randint(1,4)): lamp((0,h-.02,-Z/2+Z*(i+.5)/4),(u(.2,.8),.02,u(.4,1.4)),1,-1,u(4,14))
        span=(-W/2+.3,W/2-.3,-Z/2+.5,Z/2-.5,2)
    elif kind=='street':
        W=u(4,9); box((0,-.1,0),(60,.2,60)); outdoor=True
        for s in(-1,1):
            z=-14
            while z<14:
                l,d,h=u(3,8),u(4,8),u(3,12); box((s*(W/2+d/2),h/2,z+l/2),(d,h,l)); 
                if R.random()<.5: box((s*(W/2-.5),u(2.3,3.2),z+l/2),(1.1,.08,l*.7))
                z+=l+(u(.8,3) if R.random()<.35 else 0)
        furniture(-W/2+.4,W/2-.4,-6,6,R.randint(4,8))
        if R.random()<.5: s=R.choice((-1,1)); lamp((s*(W/2-.03),u(1.5,3),u(-3,3)),(.04,u(.4,1.2),u(.8,3)),0,-s,u(1,6))
        span=(-W/2+.4,W/2-.4,-5,5,2)
    elif kind=='yard':
        W,Z,h=u(5,10),u(5,10),u(2.5,6); shell(-W/2,W/2,-Z/2,Z/2,h,roof=False,door=[R.randrange(4)]); outdoor=True
        k=col(); d=u(1.2,2.5); y=u(2.2,min(h,3.2)); box((-W/2+d/2,y,0),(d,.12,Z),0,k)
        for i in range(4): box((-W/2+d-.1,y/2,-Z/2+Z*(i+.5)/4),(.18,y,.18),0,k)
        furniture(-W/2+.5,W/2-.5,-Z/2+.5,Z/2-.5,R.randint(4,8))
        if R.random()<.4: lamp((-W/2+d/2,y-.08,u(-1,1)),(.5,.02,u(.5,2)),1,-1,u(3,10))
        span=(-W/2+.4,W/2-.4,-Z/2+.4,Z/2-.4,2)
    elif kind=='columns':
        W,Z,h=u(8,12),u(8,12),u(3,5); shell(-W/2,W/2,-Z/2,Z/2,h,door=[0,2]); outdoor=True; k=col(.4,.8)
        for i in range(4):
            for j in range(4): box((-W/2+W*(i+.5)/4,h/2,-Z/2+Z*(j+.5)/4),(u(.3,.6),h,u(.3,.6)),45*R.randrange(2),k)
        for _ in range(R.randint(1,3)): lamp((u(-W/3,W/3),h-.02,u(-Z/3,Z/3)),(u(.4,1.5),.02,u(.4,1.5)),1,-1,u(4,14))
        furniture(-W/2+.5,W/2-.5,-Z/2+.5,Z/2-.5,3); span=(-W/2+.4,W/2-.4,-Z/2+.4,Z/2-.4,2)
    elif kind=='stairs':
        W,Z,h=u(3,5),u(6,9),u(4,5.5); shell(-W/2,W/2,-Z/2,Z/2,h,door=[2,3]); outdoor=True; k=col(.3,.8); n=12; w=u(1,W-1)
        for i in range(n): y=.18*(i+1); box((-W/2+w/2,y/2 if i%2 else y-.05,-Z/2+1+.3*i),(w,y if i%2 else .1,.3),0,k)
        box((0,.18*n-.05,-Z/2+1+.3*n+.7),(W,.1,1.4),0,k); furniture(-W/2+w,W/2-.3,-Z/2+.5,Z/2-.5,3)
        for _ in range(R.randint(1,2)): lamp((u(-W/3,W/3),h-.02,u(-Z/3,Z/3)),(u(.3,1.2),.02,u(.3,1.2)),1,-1,u(6,16))
        span=(-W/2+.3,W/2-.3,-Z/2+.4,Z/2-.4,2)
    sky=sun=power=None
    if outdoor:
        b=u(.2,1.5); tint=[u(.6,1),u(.75,1),1.]; up=[.35*b*x for x in tint]; sky=[[b*x for x in tint],[u(-.1,.1)*b]*3,up,[u(-.1,.1)*b]*3]
        if R.random()<.65: a,e=u(0,2*math.pi),u(.35,1.35); sun=(math.cos(a)*math.cos(e),math.sin(e),math.sin(a)*math.cos(e)); q=u(4,18); power=(q,q*u(.8,1),q*u(.6,1))
    sc=boxes_scene(B,balls,lamps,sky,sun,power,name=f'{kind}-{seed}')
    # Cameras near one place, clear of solids, that see something at a sane distance.
    x0,x1,z0,z1,top=span; tries=0; first=None
    while len(sc.views)<3 and tries<400:
        tries+=1; e=(u(x0,x1),u(.5,top),u(z0,z1))
        if first and math.dist(first,e)>3.: continue
        a=u(0,2*math.pi); tg=(e[0]+math.cos(a)*2,e[1]-u(-.1,1.3),e[2]+math.sin(a)*2)
        v=view(sc,(e,tg,u(45,75)),48,27)
        if v['ok'].float().mean()<.6 or v['dist'].quantile(.1)<.5 or (v['dist']<1e5).float().mean()<.75: continue
        sc.views.append((e,tg,u(45,75))); first=first or e
    return sc
