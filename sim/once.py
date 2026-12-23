import sys,torch
from sim import *; from scenes import make; from room import room
from gate1 import smooth_points
def blur(v,i,q):
    x=torch.zeros(len(v["p"]),1,device=D); x[i]=q[:,None]; return smooth_points(v,x)[i,0]
def err(x,R,k): return ((x-R).abs().sum(1)[k].sum()/R.sum(1)[k].sum().clamp_min(1e-9)).item()
if __name__!="__main__": sys.argv=sys.argv[:1]
tot=[]
for sd in sys.argv[1:]:
    sc=room() if sd=='room' else make(int(sd)); pr=Probes(sc,sc.views[0][0]); rows=[]
    for cam in sc.views[:2]:
        v=view(sc,cam); i=v['ok'].nonzero()[:,0]; p,n,w=v['p'][i],v['n'][i],v['v'][i]; R=exact(sc,p,n,2048); near=torch.zeros(len(p),device=D); g=torch.Generator(D).manual_seed(3)
        for _ in range(8): near+=(trace(sc,p+n*1e-3,around(n,torch.rand(len(p),2,device=D,generator=g)),torch.full((len(p),),.5,device=D))[1]>=0)
        near=near>=1; f=pr.light(p,n,w); sky=(sc.sky[0]+n@sc.sky[1:]).clamp_min(0); B=f['bounce']+f['sky'][:,None]*sky; out=[B]
        for once in(False,True):
            q,f,looks=relight(pr,p,n,w,16,each=True,once=once); out+=[apply_ratio(sc,f,n,q),apply_ratio(sc,f,n,blur(v,i,looks[0]))]
        rows.append([err(x,R,torch.ones_like(near)) for x in out]+[err(x,R,near) for x in out])
    a=torch.tensor(rows).mean(0); tot.append(a); print(f'{sc.name:16} whole B {a[0]:.3f} D {a[1]:.3f} E {a[2]:.3f} D+ {a[3]:.3f} E+ {a[4]:.3f} | near B {a[5]:.3f} D {a[6]:.3f} E {a[7]:.3f} D+ {a[8]:.3f} E+ {a[9]:.3f}',flush=True)
if tot: a=torch.stack(tot); print('median',[round(x,3) for x in a.median(0)[0].tolist()],'worse than B by 5%: E',int((a[:,2]>1.05*a[:,0]).sum()),'E+',int((a[:,4]>1.05*a[:,0]).sum()))
