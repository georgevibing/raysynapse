import sys,time,json,torch
from sim import *; from scenes import make,TRAIN; from room import room
def smooth_points(v,x,reach=2,w1=(1,2,2,2,1),off=.03):
    # The renderer's 5x5 average over neighbouring points, by distance off the plane and direction.
    W,H=v['width'],v['height']; P=v['p'].view(H,W,3); N=v['n'].view(H,W,3); X=x.view(H,W,-1); ok=v['ok'].view(H,W)
    s=torch.zeros_like(X); ws=torch.zeros(H,W,1,device=D); w1=w1 if len(w1)==2*reach+1 else [1]*(2*reach+1)
    for j in range(-reach,reach+1):
        for i in range(-reach,reach+1):
            yy=(torch.arange(H,device=D)+j).clamp(0,H-1); xx=(torch.arange(W,device=D)+i).clamp(0,W-1)
            q=P[yy][:,xx]; m=N[yy][:,xx]; gap=((q-P)*N).sum(-1).abs()
            w=(torch.exp(-(gap/off)**2)*((m*N).sum(-1).clamp(0,1)**4)*ok[yy][:,xx]*w1[j+reach]*w1[i+reach])[...,None]
            s+=w*X[yy][:,xx]; ws+=w
    return (s/ws.clamp_min(1e-9)).view(H*W,-1)
def contact(sc,p,n,g):
    # Within half a metre of another surface, over the hemisphere.
    near=torch.zeros(len(p),device=D)
    for _ in range(16):
        _,part,_,_=trace(sc,p+n*1e-3,around(n,torch.rand(len(p),2,device=D,generator=g)),torch.full((len(p),),.5,device=D),normals=False); near+=(part>=0)
    return near>=1.6
def err(x,R,m): return ((x-R).abs().sum(1)[m].mean()/R.sum(1)[m].mean()).item()
if __name__=='__main__':
    ids=[('room',0)]+[(None,1000+i) for i in range(30)]; rows=[]
    for k,seed in ids:
        sc=room() if k=='room' else make(seed); T=time.time(); g=torch.Generator(D).manual_seed(3); acc={}
        pr=Probes(sc,sc.views[0][0])
        for cam in sc.views[:3]:
            v=view(sc,cam); p,n,vv=v['p'],v['n'],v['v']; ok=v['ok']; i=ok.nonzero()[:,0]
            R=torch.zeros(len(p),3,device=D); R[i]=exact(sc,p[i],n[i],1024)
            B=torch.zeros_like(R); B[i]=pr.soft(p[i],n[i],vv[i]); c=torch.zeros_like(ok); c[i]=contact(sc,p[i],n[i],g)
            ratio,f,looks=relight(pr,p[i],n[i],vv[i],16,each=True)
            out={'B':B}
            for name,k_,reach in(("D",16,0),('E1',1,2),('E1w',1,4),('E4',4,2)):
                q=torch.ones(len(p),device=D); q[i]=looks[:k_].mean(0)
                if reach: q=smooth_points(v,q,reach)[:,0]
                x=torch.zeros_like(R); x[i]=apply_ratio(sc,f,n[i],q[i]); out[name]=x
            for name,x in out.items():
                a=acc.setdefault(name,[[],[]]); a[0].append(err(x,R,ok)); a[1].append(err(x,R,ok&c) if (ok&c).sum()>500 else float('nan'))
        torch.cuda.synchronize(); r={a:[float(np) for np in (torch.tensor(b[0]).mean(),torch.tensor(b[1]).nanmean())] for a,b in acc.items()}; rows.append((sc.name,len(sc.centre)+len(sc.balls),r))
        print(f'{sc.name:14} parts {rows[-1][1]:3} lamps {len(sc.lamps)}  '+'  '.join(f'{a} {x[0]:.3f}/{x[1]:.3f}' for a,x in r.items())+f'  {time.time()-T:.0f}s',flush=True)
    for w,name in((0,'whole'),(1,'contact')):
        med={}
        for a in('D','E1','E1w','E4'):
            q=[(r['B'][w]-r[a][w])/(r['B'][w]-r['D'][w]) for _,_,r in rows if r['D'][w]<.8*r['B'][w]]; med[a]=round(float(torch.tensor(q).median()),2) if q else None
        print(name,'gap closed (median, of',len(q),'scenes)',med,' mean error',{a:round(sum(r[a][w] for *_,r in rows)/len(rows),3) for a in rows[0][2]})
    json.dump(rows,open('gate1.json','w'))
